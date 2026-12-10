// Jolt (C++17) implementation behind the C++11 ragdoll/RagdollPhysics.h boundary.
// Compiled in the JoltRag static lib (C++17), NOT in the C++11 reVC target.
// Layer/filter boilerplate adapted from Jolt's public-domain HelloWorld sample.
#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/JobSystemThreadPool.h>	// only for the REVC_RAG_THREADED A/B toggle
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Collision/GroupFilterTable.h>
#include <Jolt/Physics/Ragdoll/Ragdoll.h>
#include <Jolt/Skeleton/Skeleton.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <vector>
#include <unordered_map>
#include <cstdint>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>	// getenv (REVC_RAG_THREADED)
#include <algorithm>
#include <thread>	// hardware_concurrency (threaded branch of the A/B toggle)

#include "ragdoll/RagdollPhysics.h"

JPH_SUPPRESS_WARNINGS
using namespace JPH;
using namespace JPH::literals;

namespace Layers {
	static constexpr ObjectLayer NON_MOVING = 0;
	static constexpr ObjectLayer MOVING     = 1;
	static constexpr ObjectLayer NUM_LAYERS = 2;
}
namespace BroadPhaseLayers {
	static constexpr BroadPhaseLayer NON_MOVING(0);
	static constexpr BroadPhaseLayer MOVING(1);
	static constexpr uint NUM_LAYERS(2);
}

class ObjectLayerPairFilterImpl : public ObjectLayerPairFilter {
public:
	virtual bool ShouldCollide(ObjectLayer o1, ObjectLayer o2) const override {
		switch (o1) {
		case Layers::NON_MOVING: return o2 == Layers::MOVING;
		case Layers::MOVING:     return true;
		default: JPH_ASSERT(false); return false;
		}
	}
};
class BPLayerInterfaceImpl final : public BroadPhaseLayerInterface {
public:
	BPLayerInterfaceImpl() {
		mObjectToBroadPhase[Layers::NON_MOVING] = BroadPhaseLayers::NON_MOVING;
		mObjectToBroadPhase[Layers::MOVING]     = BroadPhaseLayers::MOVING;
	}
	virtual uint GetNumBroadPhaseLayers() const override { return BroadPhaseLayers::NUM_LAYERS; }
	virtual BroadPhaseLayer GetBroadPhaseLayer(ObjectLayer l) const override {
		JPH_ASSERT(l < Layers::NUM_LAYERS); return mObjectToBroadPhase[l];
	}
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
	virtual const char *GetBroadPhaseLayerName(BroadPhaseLayer) const override { return "LAYER"; }
#endif
private:
	BroadPhaseLayer mObjectToBroadPhase[Layers::NUM_LAYERS];
};
class ObjectVsBroadPhaseLayerFilterImpl : public ObjectVsBroadPhaseLayerFilter {
public:
	virtual bool ShouldCollide(ObjectLayer l1, BroadPhaseLayer l2) const override {
		switch (l1) {
		case Layers::NON_MOVING: return l2 == BroadPhaseLayers::MOVING;
		case Layers::MOVING:     return true;
		default: JPH_ASSERT(false); return false;
		}
	}
};

static void TraceImpl(const char *fmt, ...) {
	va_list l; va_start(l, fmt); char buf[1024]; vsnprintf(buf, sizeof(buf), fmt, l); va_end(l);
	printf("[Jolt] %s\n", buf);
}
#ifdef JPH_ENABLE_ASSERTS
static bool AssertFailedImpl(const char *e, const char *m, const char *f, uint line) {
	printf("[Jolt] ASSERT %s:%u (%s) %s\n", f, line, e, m ? m : ""); return true;
}
#endif

// One-time Jolt process init. There is no matching shutdown, and no Rag_DestroyWorld: the
// one world is created on the first corpse and lives for the process, on purpose. Its only
// persistent state is the cooked sector cache, which is MAP data — the same across a new
// game or a load, so keeping it is right rather than merely convenient. Everything with a
// lifetime shorter than that (ragdolls, sector bodies, proxies) is already released by the
// game side. If a teardown is ever needed it is four lines; it is not needed today.
static void JoltGlobalInit() {
	static bool done = false;
	if (done) return;
	done = true;
	RegisterDefaultAllocator();
	Trace = TraceImpl;
	JPH_IF_ENABLE_ASSERTS(AssertFailed = AssertFailedImpl;)
	Factory::sInstance = new Factory();
	RegisterTypes();
}

// A cooked sector, cached for the session. `tris` is what the mesh actually cooked to, kept
// alongside the shape because the game side needs it on a cache HIT as well: a sector whose
// only collision is SPHERES (street furniture) has no ground, and a corpse there still needs
// the flat fallback patch under it.
struct SectorShape {
	Ref<Shape> shape;   // null = cooked and found empty
	int        tris;
};

struct RagWorld {
	TempAllocatorImpl                 temp{10 * 1024 * 1024};
	// Single-threaded by default, on purpose. Jolt best-practice: a thread pool only wins
	// with many islands; our whole simulation is a handful of corpses (~24 bodies each),
	// far below where parallelism beats the pool's per-Update barrier/dispatch overhead —
	// and that overhead is paid EVERY frame a ragdoll exists, even when all corpses sleep.
	// Running the step inline also frees the game's other cores. REVC_RAG_THREADED restores
	// the pool for A/B measurement (and to re-check on the phone, where cores are scarcer).
	JobSystem                        *jobs;
	BPLayerInterfaceImpl              bpLayer;
	ObjectVsBroadPhaseLayerFilterImpl bpFilter;
	ObjectLayerPairFilterImpl         pairFilter;
	PhysicsSystem                     system;
	// Session cache of cooked sector collision (see Rag_AddSectorBody). A null Ref means the
	// sector was cooked and found empty — cached so we don't try to re-extract it. Never
	// evicted: static geometry is small (a few MB across a session's visited sectors).
	// ponytail: no LRU cap; add one only if a long session's sector set is seen to bloat.
	std::unordered_map<uint32_t, SectorShape> sectorShapes;
	// One RagdollSettings per ped model (see Rag_CreateRagdoll), same lifetime and reasoning.
	std::unordered_map<uint32_t, Ref<RagdollSettings>> ragdollSettings;

	RagWorld(float gravityZ) {
		if (getenv("REVC_RAG_THREADED"))
			jobs = new JobSystemThreadPool(cMaxPhysicsJobs, cMaxPhysicsBarriers,
			                               (int)std::max(1u, std::thread::hardware_concurrency() - 1));
		else
			jobs = new JobSystemSingleThreaded(cMaxPhysicsJobs);
		// Sized for the 1:1 density cap: up to ~96 ragdolls * 24 bodies = ~2300 bodies, and a
		// dense mass-casualty pile makes many contacts. Pairs/contacts up from 8192/4096 (which
		// were fine for the old 16-cap) so Jolt doesn't drop contacts and let corpses interpenetrate.
		// cMaxBodies should stay above what the game side can ask for. Running out is no longer
		// fatal anywhere — RagdollSettings::CreateRagdoll returns null and Rag_CreateRagdoll
		// passes that up, every other path uses CreateAndAddBody and gets an invalid id — but a
		// corpse that silently doesn't ragdoll is still a bug. Current worst case is ~1700:
		// kMaxRagdolls 96 x 11 bodies, + 512 sector tiles, + one fallback plane per corpse,
		// + 24 vehicle and 16 ped proxies. Raise any of those caps and re-check this number.
		const uint cMaxBodies = 4096, cNumMutexes = 0, cMaxPairs = 24576, cMaxContacts = 12288;
		system.Init(cMaxBodies, cNumMutexes, cMaxPairs, cMaxContacts, bpLayer, bpFilter, pairFilter);
		system.SetGravity(Vec3(0, 0, gravityZ));   // VC world is Z-up
		// Solver steps at Jolt's defaults (10/2). We ran 16/6 for a while to stiffen joints
		// against limb stretch, but a measured A/B (16/6 vs 10/2, incl. a 2.5x-scale blast)
		// showed NO visible difference in gameplay: normal collision never stretches a joint
		// (x1.00), and even a hard blast peaks at x1.39 with 10/2 vs x1.29 with 16/6 — both
		// well under the x1.5 tear threshold, 0 TORN either way. 10/2 is ~45% fewer solver
		// iterations (22->12), banked as Android headroom for free. All three env-tunable:
		//   REVC_RAG_VSTEPS  velocity solver steps (default 10)
		//   REVC_RAG_PSTEPS  position solver steps (default 2)
		//   REVC_RAG_SLEEPTIME  seconds of near-stillness before a corpse sleeps (default 0.25)
		PhysicsSettings ps = system.GetPhysicsSettings();
		int vs  = getenv("REVC_RAG_VSTEPS") ? atoi(getenv("REVC_RAG_VSTEPS")) : 10;
		int psN = getenv("REVC_RAG_PSTEPS") ? atoi(getenv("REVC_RAG_PSTEPS")) : 2;
		if (vs  < 1) vs  = 10;   // Jolt needs >=1 velocity step
		if (psN < 0) psN = 2;
		ps.mNumVelocitySteps = (uint)vs;
		ps.mNumPositionSteps = (uint)psN;
		// Sleep sooner than Jolt's 0.5s default. A measured gameplay A/B (0.5 vs 0.25, on fresh
		// deaths AND grenade-thrown corpses) showed no visible difference in how a corpse settles
		// or docks to a stop, so 0.25 is banked as Android headroom (a settling body stops eating
		// solver time ~0.25s sooner). REVC_RAG_SLEEPTIME overrides.
		ps.mTimeBeforeSleep = getenv("REVC_RAG_SLEEPTIME") ? (float)atof(getenv("REVC_RAG_SLEEPTIME")) : 0.25f;
		system.SetPhysicsSettings(ps);
		if (getenv("REVC_RAG_VSTEPS") || getenv("REVC_RAG_PSTEPS") || getenv("REVC_RAG_SLEEPTIME")) {
			printf("[RagSolver] velocity=%d position=%d sleepTime=%.2fs\n",
			       vs, psN, ps.mTimeBeforeSleep);
			fflush(stdout);
		}
	}
	~RagWorld() { delete jobs; }
	BodyInterface &bi() { return system.GetBodyInterface(); }
};

// Jolt defaults every body to mFriction = 0.2, so corpse-on-ground combines to
// sqrt(0.2*0.2) = 0.2 — ice. Real numbers: cloth/flesh on asphalt is ~0.6-0.8.
// ponytail: one friction for all ground. VC's own per-surface adhesion groups
// (CSurfaceTable) would need per-triangle Jolt materials + a ContactListener.
static const float kFrictionWorld = 0.9f;   // static world: ground, walls, kerbs
static const float kFrictionBody  = 0.6f;   // ragdoll limbs -> sqrt(0.6*0.9) = 0.73 on ground
static const float kFrictionVeh   = 0.5f;   // a car dragging a body

RagWorld *Rag_CreateWorld(float gravityZ) {
	JoltGlobalInit();
	return new RagWorld(gravityZ);
}

// The flat fallback patch under a corpse whose sector has no real ground.
RagBodyId Rag_AddStaticBox(RagWorld *w, float cx, float cy, float cz, float hx, float hy, float hz, float friction) {
	BoxShapeSettings ss(Vec3(hx, hy, hz));
	ss.SetEmbedded();
	BodyCreationSettings bcs(ss.Create().Get(), RVec3(cx, cy, cz), Quat::sIdentity(),
	                         EMotionType::Static, Layers::NON_MOVING);
	bcs.mFriction = friction > 0.0f ? friction : kFrictionWorld;
	return w->bi().CreateAndAddBody(bcs, EActivation::DontActivate).GetIndexAndSequenceNumber();
}

// xform columns [right, forward, up, pos] -> Jolt Mat44 (axisX=right, axisY=forward,
// axisZ=up). Same column<->axis mapping on read-back, so the round-trip is consistent
// regardless of how the game labels the axes.
static Mat44 xformToMat44(const float *x) {
	return Mat44(Vec4(x[0], x[1], x[2], 0), Vec4(x[3], x[4], x[5], 0),
	             Vec4(x[6], x[7], x[8], 0), Vec4(x[9], x[10], x[11], 1));
}

// A kinematic proxy for a game-driven object (M5: vehicles). Kinematic, so the ragdoll
// gets shoved by it but never pushes back — the game keeps owning the car's handling.
// The box is offset in the body's local frame because a col model's bounding box isn't
// centred on the entity origin.
RagBodyId Rag_AddKinematicBoxAt(RagWorld *w, const float x[12], const float halfExtent[3],
                                const float centre[3]) {
	Mat44 m = xformToMat44(x);
	BoxShapeSettings box(Vec3(halfExtent[0], halfExtent[1], halfExtent[2]));
	box.SetEmbedded();
	RotatedTranslatedShapeSettings rts(Vec3(centre[0], centre[1], centre[2]), Quat::sIdentity(),
	                                   box.Create().Get());
	rts.SetEmbedded();
	BodyCreationSettings bcs(rts.Create().Get(), m.GetTranslation(), m.GetQuaternion().Normalized(),
	                         EMotionType::Kinematic, Layers::MOVING);
	bcs.mFriction = kFrictionVeh;
	return w->bi().CreateAndAddBody(bcs, EActivation::Activate).GetIndexAndSequenceNumber();
}

// A kinematic proxy shaped like the entity's whole collision model, in its local space:
// spheres = {cx,cy,cz,r} * n, boxes = {cx,cy,cz,hx,hy,hz} * nb, verts = 9 floats per
// triangle. VC vehicles carry most of their volume as ~16-20 spheres, which is what gives
// the silhouette its gap under the body and around the wheels, and the flat panels - roof,
// screen pillars, bonnet - as a handful of triangles. Both are needed: with spheres alone a
// ragdoll drops through the cabin. The compound keeps a ref to each sub-shape's settings, so
// no lifetime juggling here.
RagBodyId Rag_AddKinematicColAt(RagWorld *w, const float x[12], const float *spheres, int n,
                                const float *boxes, int nb, const float *verts, int ntris) {
	Mat44 m = xformToMat44(x);
	StaticCompoundShapeSettings comp;
	comp.SetEmbedded();
	for (int i = 0; i < n; i++) {
		const float *s = &spheres[i * 4];
		comp.AddShape(Vec3(s[0], s[1], s[2]), Quat::sIdentity(), new SphereShapeSettings(s[3]));
	}
	// Boxes and triangles as well as spheres. A VC car keeps its ROOF, screen pillars and
	// bonnet as triangles, and a proxy made of spheres alone leaves the greenhouse open: a
	// corpse dropped on the roof falls through the cabin and out onto the road, which reads
	// exactly like the car having no glass. Reported in play 2026-08-05.
	for (int i = 0; i < nb; i++) {
		const float *b = &boxes[i * 6];
		comp.AddShape(Vec3(b[0], b[1], b[2]), Quat::sIdentity(),
		              new BoxShapeSettings(Vec3(b[3], b[4], b[5])));
	}
	if (ntris > 0) {
		TriangleList tl;
		tl.reserve(ntris);
		for (int i = 0; i < ntris; i++) {
			const float *t = &verts[i * 9];
			// VC's winding is the opposite of Jolt's, and Jolt ignores back faces - the same
			// b/c swap the sector cook does. Without it the shape exists and nothing hits it.
			tl.push_back(Triangle(Float3(t[0], t[1], t[2]),
			                      Float3(t[6], t[7], t[8]),
			                      Float3(t[3], t[4], t[5])));
		}
		ShapeSettings::ShapeResult mr = MeshShapeSettings(tl).Create();
		if (mr.IsValid())
			comp.AddShape(Vec3::sZero(), Quat::sIdentity(), mr.Get());
	}
	BodyCreationSettings bcs(comp.Create().Get(), m.GetTranslation(), m.GetQuaternion().Normalized(),
	                         EMotionType::Kinematic, Layers::MOVING);
	bcs.mFriction = kFrictionVeh;
	return w->bi().CreateAndAddBody(bcs, EActivation::Activate).GetIndexAndSequenceNumber();
}

// Drive a kinematic body to where the game has put it. MoveKinematic (rather than a
// teleport) derives the velocity from the move, which is what lets a car actually throw
// a corpse instead of just displacing it.
// A kinematic body reaches its target by VELOCITY: MoveKinematic sets v = (target - here)/dt.
// That is what makes a car shove a corpse, and it is also a trap — the game teleports entities
// (streaming, respawn, cull-and-recreate), and a 200 m jump in one frame becomes a 6000 m/s
// body that flings anything it touches into orbit. Seen once in play: a corpse thrown 240 m and
// 53 m up, ragdoll shredded across 11 m. Past a speed no VC vehicle can reach, teleport instead:
// the proxy lands in the right place carrying no momentum, which is exactly what a game-side
// teleport means.
static const float kMaxKinematicSpeed = 90.0f;   // m/s (324 km/h)

void Rag_MoveKinematic(RagWorld *w, RagBodyId id, const float x[12], float dt) {
	Mat44 m = xformToMat44(x);
	BodyInterface &bi = w->bi();
	BodyID bid(id);
	Quat rot = m.GetQuaternion().Normalized();
	if (dt > 1.0e-6f) {
		float dist = (Vec3(m.GetTranslation()) - Vec3(bi.GetPosition(bid))).Length();
		if (dist > kMaxKinematicSpeed * dt) {
			bi.SetPositionAndRotation(bid, m.GetTranslation(), rot, EActivation::DontActivate);
			bi.SetLinearAndAngularVelocity(bid, Vec3::sZero(), Vec3::sZero());
			return;
		}
	}
	bi.MoveKinematic(bid, m.GetTranslation(), rot, dt);
}

void Rag_RemoveBody(RagWorld *w, RagBodyId id) {
	w->bi().RemoveBody(BodyID(id));
	w->bi().DestroyBody(BodyID(id));
}

static void mat44ToOut(RMat44Arg m, float out[12]) {
	Vec3 ax = m.GetAxisX(), ay = m.GetAxisY(), az = m.GetAxisZ();
	RVec3 t = m.GetTranslation();
	out[0] = ax.GetX(); out[1] = ax.GetY(); out[2] = ax.GetZ();
	out[3] = ay.GetX(); out[4] = ay.GetY(); out[5] = ay.GetZ();
	out[6] = az.GetX(); out[7] = az.GetY(); out[8] = az.GetZ();
	out[9] = (float)t.GetX(); out[10] = (float)t.GetY(); out[11] = (float)t.GetZ();
}

// Cook a world-space triangle soup into a MeshShape (null on empty/error). Degenerate
// (zero-area) tris are dropped — Jolt's cooker rejects them anyway.
static Ref<Shape> cookMesh(const float *verts, int numTris, int *outCooked) {
	if (outCooked) *outCooked = 0;
	if (numTris <= 0 || !verts) return Ref<Shape>();
	TriangleList tris;
	tris.reserve(numTris);
	for (int i = 0; i < numTris; i++) {
		const float *v = verts + i * 9;
		Vec3 a(v[0], v[1], v[2]), b(v[3], v[4], v[5]), c(v[6], v[7], v[8]);
		if ((b - a).Cross(c - a).LengthSq() < 1e-8f) continue;
		tris.push_back(Triangle(Float3(v[0], v[1], v[2]), Float3(v[3], v[4], v[5]), Float3(v[6], v[7], v[8])));
	}
	if (tris.empty()) return Ref<Shape>();
	MeshShapeSettings mss(tris);
	mss.SetEmbedded();
	ShapeSettings::ShapeResult res = mss.Create();
	if (res.HasError()) {
		printf("[Jolt] static mesh cook FAILED: %s\n", res.GetError().c_str());
		fflush(stdout);
		return Ref<Shape>();
	}
	if (outCooked) *outCooked = (int)tris.size();
	return res.Get();
}

// Cook a whole sector: the triangle soup PLUS the collision SPHERES. VC keeps a lot of street
// furniture (bollards, meters, posts) as sphere primitives rather than mesh — measured, 38
// sphere-carrying entities in the hotel lobby alone — and a triangles-and-boxes extractor drops
// every one of them, so corpses fall straight through. Spheres go in as real SphereShapes in a
// compound rather than tessellated triangles: exact, and it leaves the cook cost where it was.
// Offsets are world space, matching the mesh vertices (the sector body sits at the origin).
static Ref<Shape> cookSector(const float *verts, int numTris,
                             const float *spheres, int numSpheres, int *outCooked) {
	Ref<Shape> mesh = cookMesh(verts, numTris, outCooked);
	if (numSpheres <= 0 || !spheres)
		return mesh;

	std::vector<Vec3>       pos;
	std::vector<Ref<Shape>> sub;
	if (mesh) { pos.push_back(Vec3::sZero()); sub.push_back(mesh); }
	for (int i = 0; i < numSpheres; i++) {
		float r = spheres[i*4 + 3];
		if (!(r > 0.0f)) continue;
		SphereShapeSettings ss(r);
		ss.SetEmbedded();
		ShapeSettings::ShapeResult sr = ss.Create();
		if (sr.HasError()) continue;
		pos.push_back(Vec3(spheres[i*4], spheres[i*4 + 1], spheres[i*4 + 2]));
		sub.push_back(sr.Get());
	}
	if (sub.empty())
		return Ref<Shape>();
	// A Jolt compound needs at least two children, so a lone shape is returned on its own —
	// wrapped only if it carries an offset the compound would otherwise have applied.
	if (sub.size() == 1) {
		if (pos[0].IsNearZero())
			return sub[0];
		RotatedTranslatedShapeSettings rts(pos[0], Quat::sIdentity(), sub[0]);
		rts.SetEmbedded();
		ShapeSettings::ShapeResult one = rts.Create();
		return one.HasError() ? Ref<Shape>() : one.Get();
	}
	StaticCompoundShapeSettings cs;
	cs.SetEmbedded();
	for (size_t i = 0; i < sub.size(); i++)
		cs.AddShape(pos[i], Quat::sIdentity(), sub[i]);
	ShapeSettings::ShapeResult res = cs.Create();
	if (res.HasError()) {
		printf("[Jolt] sector compound cook FAILED: %s\n", res.GetError().c_str());
		fflush(stdout);
		return mesh;               // fall back to the triangles alone rather than nothing
	}
	return res.Get();
}

// Add a static body from a cooked shape. mEnhancedInternalEdgeRemoval: Jolt best-practice for
// meshes — suppress ghost collisions on the internal edges between adjacent triangles so a
// sliding corpse doesn't snag on a seam in the floor.
static RagBodyId addStaticShape(RagWorld *w, const Shape *shape, float friction) {
	if (!shape) return RAG_INVALID_BODY;
	BodyCreationSettings bcs(shape, RVec3::sZero(), Quat::sIdentity(), EMotionType::Static, Layers::NON_MOVING);
	bcs.mFriction = friction > 0.0f ? friction : kFrictionWorld;
	bcs.mEnhancedInternalEdgeRemoval = true;
	return w->bi().CreateAndAddBody(bcs, EActivation::DontActivate).GetIndexAndSequenceNumber();
}

bool Rag_HasSectorShape(RagWorld *w, unsigned int key) {
	return w->sectorShapes.find(key) != w->sectorShapes.end();
}

// Cook (on a cache miss) and add a static body for one sector's collision, sharing the cooked
// shape across every corpse that ever needs that sector. On a cache HIT verts/numTris are
// ignored — the caller should skip re-extracting them (Rag_HasSectorShape). A sector that
// cooks empty is cached as a null shape (known-empty) so it's never re-extracted.
// `outCooked` reports the TRIANGLE count either way, hit or miss: the caller uses a nonzero
// count to mean "this sector has real ground", and a cache hit must not answer zero to that.
RagBodyId Rag_AddSectorBody(RagWorld *w, unsigned int key, const float *verts, int numTris,
                            const float *spheres, int numSpheres, float friction, int *outCooked) {
	if (outCooked) *outCooked = 0;
	auto it = w->sectorShapes.find(key);
	if (it != w->sectorShapes.end()) {            // hit (shape may be null = known-empty)
		if (outCooked) *outCooked = it->second.tris;
		return addStaticShape(w, it->second.shape, friction);
	}
	int tris = 0;
	SectorShape cooked;
	cooked.shape = cookSector(verts, numTris, spheres, numSpheres, &tris);
	cooked.tris  = tris;
	w->sectorShapes[key] = cooked;                // cache the cook, even when empty
	if (outCooked) *outCooked = tris;
	return addStaticShape(w, cooked.shape, friction);
}

struct RagRagdoll {
	Ref<Ragdoll>                 rag;             // owns the bodies and the parent->child joints
	Ref<RagdollSettings>         settings;        // skeleton + shapes + joints they were built from
	std::vector<BodyID>          bodies;          // mirror of rag->GetBodyIDs(), in bone order
	std::vector<Ref<Constraint>> constraints;     // mirror of the joints, in child-bone order
	std::vector<float>           jointFriction;   // per-constraint base torque, parallel to `constraints`
};

// Component of v perpendicular to unit `axis`, normalized. Constraint frames need
// exactly perpendicular axes; the anatomical directions we're handed are only nearly so.
static Vec3 orthoTo(Vec3Arg v, Vec3Arg axis, Vec3Arg fallback) {
	return (v - axis * v.Dot(axis)).NormalizedOr(fallback);
}

// Build the shared description of one ped skeleton: shapes, joint frames and limits, laid
// out in a REST pose rather than in the pose some corpse happened to die in.
//
// Why a rest pose. A constraint frame is baked into its body's local space when the
// constraint is created, so whatever pose the settings are laid out in becomes the pose the
// joint limits are measured from. Building them from the first corpse of a model would hand
// every later corpse of that model the cone centres of whatever that one was doing. The rest
// pose is derived instead: each bone is turned the shortest way so its limb points along its
// own anatomical `rest` direction, and the positions are then rebuilt down the chain by
// forward kinematics so the joints still meet. That is also what the joint-limit comments
// have always claimed — limits measured from the limb's rest, not from the spawn pose.
static Ref<RagdollSettings> buildRagdollSettings(const float *pedXform, const RagBoneDesc *desc,
                                                 int n) {
	// Everything below is in the PED's own frame: it stays upright and facing forward while
	// the limbs do whatever they do, so it is the frame the anatomical directions are
	// written against. SetPose puts the instance back into world space afterwards.
	Mat44 pedInv = xformToMat44(pedXform).InversedRotationTranslation();
	auto aimOf  = [&](int i) { return pedInv.Multiply3x3(Vec3(desc[i].aim[0], desc[i].aim[1], desc[i].aim[2])).NormalizedOr(Vec3::sAxisX()); };
	auto restOf = [&](int i) { return pedInv.Multiply3x3(Vec3(desc[i].rest[0], desc[i].rest[1], desc[i].rest[2])).NormalizedOr(aimOf(i)); };

	std::vector<Mat44> meas(n), ref(n);
	for (int i = 0; i < n; i++)
		meas[i] = pedInv * xformToMat44(desc[i].xform);

	for (int i = 0; i < n; i++) {
		// Rotation: shortest turn that puts the limb on its rest direction. The bone keeps its
		// own roll about the limb, which is a property of the skeleton (the arm bones are ~32
		// deg off the ped's lateral axis) and not of the pose. The root has no rest of its own.
		Quat rot = meas[i].GetQuaternion().Normalized();
		if (desc[i].parent >= 0)
			rot = (Quat::sFromTo(aimOf(i), restOf(i)) * rot).Normalized();
		// Position: keep the measured offset from the parent, but expressed in the parent's
		// REST orientation, so the chain stays connected. Parent-first order guarantees ref[p].
		Vec3 pos;
		int p = desc[i].parent;
		if (p < 0)
			pos = meas[i].GetTranslation();
		else {
			Vec3 local = meas[p].GetQuaternion().Normalized().Conjugated()
			           * (meas[i].GetTranslation() - meas[p].GetTranslation());
			pos = ref[p].GetTranslation() + ref[p].GetQuaternion().Normalized() * local;
		}
		ref[i] = Mat44::sRotationTranslation(rot, pos);
	}

	Ref<Skeleton> skel = new Skeleton();
	for (int i = 0; i < n; i++) {
		char name[16];
		snprintf(name, sizeof(name), "b%d", i);
		skel->AddJoint(name, desc[i].parent);   // our bone table is already parent-before-child
	}

	Ref<RagdollSettings> settings = new RagdollSettings();
	settings->mSkeleton = skel;
	settings->mParts.resize(n);

	// Group filter: disable collision between bodies that share a joint — parent<->child AND
	// siblings (same parent). Those overlap at the joint, so colliding them makes them repel
	// and stretch the ragdoll apart. Non-adjacent bodies (e.g. arm vs leg) still collide,
	// giving volume so it doesn't clump. RagdollSettings::DisableParentChildCollisions would
	// build this table from shape overlap in the rest pose instead — deliberately not used:
	// it would also disable whatever else happens to touch there (an upper arm resting against
	// the chest), which is exactly the volume we want kept. Topological beats pose-derived here.
	// One table per skeleton, shared by every corpse of the model; CreateRagdoll stamps a
	// unique group ID per instance, which is what keeps two corpses colliding with each other.
	Ref<GroupFilterTable> filter = new GroupFilterTable((uint)n);
	for (int i = 0; i < n; i++)
		for (int j = i + 1; j < n; j++) {
			bool connected = desc[i].parent == j || desc[j].parent == i;
			bool siblings  = desc[i].parent >= 0 && desc[i].parent == desc[j].parent;
			if (connected || siblings)
				filter->DisableCollision((CollisionGroup::SubGroupID)i, (CollisionGroup::SubGroupID)j);
		}

	// Each body is a capsule running from its own joint along the limb to the child joint, so
	// the shape has the limb's real volume and its surface (not a joint point) touches the floor.
	for (int i = 0; i < n; i++) {
		Vec3 aimR  = ref[i].GetAxisX();          // the bone's own limb direction
		Vec3 sideR = ref[i].GetAxisZ();          // and its lateral axis (hinge / swing plane)
		// In the body's LOCAL frame the limb is +X by construction: a bone's own X axis IS
		// its limb direction, and the rest pose only ever turns the whole bone frame.
		const Vec3 localAim = Vec3::sAxisX();
		float hc = std::max(0.01f, desc[i].length * 0.5f - desc[i].radius);
		CapsuleShapeSettings cap(hc, desc[i].radius);   // capsule axis is +Y
		cap.SetEmbedded();
		RotatedTranslatedShapeSettings rts(localAim * (desc[i].length * 0.5f),
		                                   Quat::sFromTo(Vec3::sAxisY(), localAim), cap.Create().Get());
		rts.SetEmbedded();

		RagdollSettings::Part &part = settings->mParts[i];
		part.SetShape(rts.Create().Get());
		part.mPosition       = ref[i].GetTranslation();
		part.mRotation       = ref[i].GetQuaternion().Normalized();
		part.mMotionType     = EMotionType::Dynamic;
		part.mObjectLayer    = Layers::MOVING;
		part.mFriction       = kFrictionBody;
		part.mCollisionGroup = CollisionGroup(filter, 0, (CollisionGroup::SubGroupID)i);

		int p = desc[i].parent;
		if (p < 0)
			continue;                            // root: no joint
		// Frames in world space of the REST pose, which is the pose the parts are laid out in.
		RVec3 joint(ref[i].GetTranslation());

		if (desc[i].hinge) {
			// Knee/elbow: 1-DOF, so it can't bend sideways or backwards. Zero angle is where
			// the child's limb lines up with the PARENT's limb, i.e. limb straight.
			HingeConstraintSettings *h = new HingeConstraintSettings();
			h->mSpace = EConstraintSpace::WorldSpace;
			h->mPoint1 = h->mPoint2 = joint;
			h->mHingeAxis1 = h->mHingeAxis2 = sideR;
			h->mNormalAxis1 = orthoTo(ref[p].GetAxisX(), sideR, sideR.GetNormalizedPerpendicular());
			h->mNormalAxis2 = orthoTo(aimR, sideR, sideR.GetNormalizedPerpendicular());
			h->mLimitsMin = desc[i].hingeMin;
			h->mLimitsMax = desc[i].hingeMax;
			h->mMaxFrictionTorque = desc[i].friction;
			part.mToParent = h;
		} else {
			// Ball joint, cone centred on the limb's rest direction — which in this pose IS
			// the limb direction, so the rest pose reads as zero swing and every real pose
			// reads as its true swing away from anatomical rest. Plane axis = the lateral axis
			// on both sides, so swing about it is flexion/extension (mPlaneHalfConeAngle) and
			// swing about the remaining axis is sideways (mNormalHalfConeAngle); same axis on
			// both frames means the twist reads zero at rest.
			SwingTwistConstraintSettings *st = new SwingTwistConstraintSettings();
			st->mSpace = EConstraintSpace::WorldSpace;
			st->mPosition1 = st->mPosition2 = joint;
			st->mTwistAxis1 = st->mTwistAxis2 = aimR;
			st->mPlaneAxis1 = st->mPlaneAxis2 = orthoTo(sideR, aimR, aimR.GetNormalizedPerpendicular());
			st->mPlaneHalfConeAngle  = desc[i].planeHalf;
			st->mNormalHalfConeAngle = desc[i].normalHalf;
			st->mTwistMinAngle = -desc[i].twist;
			st->mTwistMaxAngle =  desc[i].twist;
			st->mMaxFrictionTorque = desc[i].friction;
			part.mToParent = st;
		}
	}

	// Stabilize caps the parent/child mass ratios and inflates a parent's inertia to cover its
	// children (Strunk, "Stop my Constraints from Blowing Up!") — the standard cure for a light
	// limb hanging off a heavy one. Priorities make the solver do the root before the leaves.
	//
	// It looked like it made a 2.5x grenade blast tear worse (x1.23 -> x2.18 peak pelvis-spine
	// stretch). It does not: that stretch is BIMODAL and the first A/B was one sample per side.
	// Repeated n=4 each, the blow-up shows up 1/4 with it off and 2/4 with it on, at the same
	// x2.15-2.18 either way. Not the discriminator — kept on, as Jolt intends.
	// REVC_RAG_NOSTABILIZE=1 turns it off for a re-check.
	if (!getenv("REVC_RAG_NOSTABILIZE"))
		settings->Stabilize();
	settings->CalculateConstraintPriorities();
	settings->CalculateBodyIndexToConstraintIndex();
	return settings;
}

RagRagdoll *Rag_CreateRagdoll(RagWorld *w, unsigned int key, const float *pedXform,
                              const RagBoneDesc *desc, int n) {
	// One group ID per ragdoll. GroupFilterTable::CanCollide collides different group IDs,
	// but for the SAME group ID it consults the table — and every ragdoll used to get group 0
	// with its own filter, so two corpses passed straight through each other. cInvalidGroup
	// (~0u) means "always collide", so skip it.
	static CollisionGroup::GroupID s_nextGroup = 0;
	CollisionGroup::GroupID group = s_nextGroup++;
	if (s_nextGroup == CollisionGroup::cInvalidGroup) s_nextGroup = 0;

	// One RagdollSettings per ped model, built once and shared — the whole point of Jolt's
	// Ragdoll class. Everything expensive about describing a ragdoll (11 capsule shapes, the
	// joint frames, Stabilize's mass-property pass) happens on the first corpse of a model
	// and is free for every one after it.
	// ponytail: keyed by model alone, so the first corpse's bone lengths win for that model.
	// They come from the same skeleton, so they match; if a model ever animates with scaled
	// bones this needs the lengths in the key.
	Ref<RagdollSettings> settings;
	auto it = w->ragdollSettings.find(key);
	if (it != w->ragdollSettings.end())
		settings = it->second;
	else {
		settings = buildRagdollSettings(pedXform, desc, n);
		w->ragdollSettings[key] = settings;
		if (getenv("REVC_RAGDOLL_TRACE"))
			printf("[RagSettings] built rest-pose settings for ped model %u (%d bodies), "
			       "%d cached\n", key, n, (int)w->ragdollSettings.size());
	}

	Ragdoll *rag = settings->CreateRagdoll(group, 0, &w->system);
	if (rag == nullptr)
		return nullptr;                 // out of bodies — the caller drops the spawn

	// The instance is born in the shared rest pose; move it onto the pose the ped died in.
	// Bone matrices are world space, so the root offset is zero. Canonical order (see Jolt's
	// RigPileTest): create, pose, then add — SetPose before the bodies are in the broadphase.
	std::vector<Mat44> world(n);
	for (int i = 0; i < n; i++)
		world[i] = xformToMat44(desc[i].xform);
	rag->SetPose(RVec3::sZero(), world.data());
	rag->ResetWarmStart();              // the rest pose's impulses mean nothing in this one
	rag->AddToPhysicsSystem(EActivation::Activate);   // batch bodies, then batch constraints

	RagRagdoll *r = new RagRagdoll();
	r->rag      = rag;
	r->settings = settings;
	// Mirrors, so everything downstream keeps indexing by bone as it always has.
	r->bodies.assign(rag->GetBodyIDs().begin(), rag->GetBodyIDs().end());
	for (int i = 0, cn = (int)rag->GetConstraintCount(); i < cn; i++)
		r->constraints.push_back(rag->GetConstraint(i));
	for (int i = 0; i < n; i++)
		if (desc[i].parent >= 0)
			r->jointFriction.push_back(desc[i].friction);   // base value the ramp scales
	return r;
}
// Fluid, applied per step: Jolt works out each body's submerged volume from its shape,
// so a corpse hitting water slows, half-sinks and floats instead of dropping through it.
void Rag_ApplyBuoyancy(RagWorld *w, RagRagdoll *r, const float surfacePos[3],
                       const float surfaceNormal[3], float buoyancy,
                       float linearDrag, float angularDrag, float dt) {
	RVec3 pos(surfacePos[0], surfacePos[1], surfacePos[2]);
	Vec3 normal = Vec3(surfaceNormal[0], surfaceNormal[1], surfaceNormal[2]).NormalizedOr(Vec3::sAxisZ());
	for (BodyID id : r->bodies)
		w->bi().ApplyBuoyancyImpulse(id, pos, normal, buoyancy,
		                             linearDrag, angularDrag, Vec3::sZero(),
		                             w->system.GetGravity(), dt);
}

void Rag_SetRagdollVelocity(RagWorld *w, RagRagdoll *r, float vx, float vy, float vz) {
	for (BodyID id : r->bodies)
		w->bi().SetLinearVelocity(id, Vec3(vx, vy, vz));
}

// Per-body motion — the limbs keep the speed AND the spin the animation was swinging them at.
// Both are required: the joints only accept a velocity field where parent and child agree at
// the joint point, and linear-only fails that test, so the solver filters it out on the first
// step (measured: ~80% gone in one frame). Same lesson as Rag_ApplyBlast, one level deeper.
void Rag_SetRagdollBoneMotion(RagWorld *w, RagRagdoll *r, const float *vel, const float *omega, int n) {
	if (!r || !vel || !omega) return;
	BodyInterface &bi = w->bi();
	int count = (int)r->bodies.size();
	if (n < count) count = n;
	for (int i = 0; i < count; i++)
		bi.SetLinearAndAngularVelocity(r->bodies[i],
		                               Vec3(vel[i*3], vel[i*3+1], vel[i*3+2]),
		                               Vec3(omega[i*3], omega[i*3+1], omega[i*3+2]));
}

// An explosion throws a ragdolling corpse. A UNIFORM COM velocity flings the whole body
// rigidly in its frozen pose (the bug: a settled corpse sailed off still lying flat). A real
// blast is a point impulse — so give each body a radial velocity from the blast centre with
// the game's own distance falloff: near limbs fly harder and each limb goes its own way, and
// the constraint solver turns that differential into tumbling/flailing. Mass-independent via
// SetLinearVelocity (matches ApplyMoveForce, where mass cancels). Z is up (as buoyancy uses).
void Rag_ApplyBlast(RagWorld *w, RagRagdoll *r, const float point[3], float speed, float radius) {
	if (!r || r->bodies.empty()) return;
	BodyInterface &bi = w->bi();
	Vec3 c(point[0], point[1], point[2]);
	// Wake the WHOLE island first — a settled corpse is asleep and won't move otherwise.
	for (BodyID id : r->bodies)
		bi.ActivateBody(id);
	for (BodyID id : r->bodies) {
		Vec3 d = Vec3(bi.GetCenterOfMassPosition(id)) - c;
		float dist = d.Length();
		Vec3 dir = dist > 1.0e-3f ? d / dist : Vec3::sAxisZ();
		dir = (dir + Vec3(0, 0, 0.4f)).Normalized();     // bias up so limbs launch, not skid
		float fall = radius > 1.0e-3f ? (radius - dist) * 2.0f / radius : 1.0f;
		if (fall > 1.0f) fall = 1.0f;
		if (fall <= 0.0f) continue;                       // this limb is outside the blast
		bi.SetLinearVelocity(id, bi.GetLinearVelocity(id) + dir * (speed * fall));
	}
}

// Scale every joint's friction torque, as a fraction of the value it was created with.
// The tuned friction (up to 45 N m) is what stops a corpse folding into a ball at rest —
// but it also brakes a limb that arrives already moving: measured, it eats ~80% of an
// inherited limb velocity in the first frame. Easing it in over the first moments lets the
// animation's momentum play out before the joints stiffen to their resting values.
void Rag_SetRagdollJointFrictionScale(RagWorld *w, RagRagdoll *r, float scale) {
	if (!r) return;
	for (size_t i = 0; i < r->constraints.size(); i++) {
		float f = r->jointFriction[i] * scale;
		Constraint *c = r->constraints[i];
		switch (c->GetSubType()) {
		case EConstraintSubType::Hinge:
			static_cast<HingeConstraint*>(c)->SetMaxFrictionTorque(f);
			break;
		case EConstraintSubType::SwingTwist:
			static_cast<SwingTwistConstraint*>(c)->SetMaxFrictionTorque(f);
			break;
		default:
			break;   // no other kind is built here
		}
	}
}

// Ask the physics world itself what is under (x,y), starting at zFrom and casting `dist` down.
// The point of it: a shape can cook, be added, and report a sane triangle count while colliding
// with nothing at all — that is exactly how the winding-order trap hid — so "is this geometry
// really there" has to be answered by the solver, not by the cook log.
bool Rag_ProbeDown(RagWorld *w, float x, float y, float zFrom, float dist, float *outZ) {
	RRayCast ray{ RVec3(x, y, zFrom), Vec3(0, 0, -dist) };
	RayCastResult hit;
	if (!w->system.GetNarrowPhaseQuery().CastRay(ray, hit))
		return false;
	if (outZ) *outZ = zFrom - dist * hit.mFraction;
	return true;
}

void Rag_GetRagdollBoneVelocity(RagWorld *w, RagRagdoll *r, int i, float out[3]) {
	Vec3 v = w->bi().GetLinearVelocity(r->bodies[i]);
	out[0] = v.GetX(); out[1] = v.GetY(); out[2] = v.GetZ();
}

void Rag_GetRagdollBone(RagWorld *w, RagRagdoll *r, int i, float out[12]) {
	mat44ToOut(w->bi().GetWorldTransform(r->bodies[i]), out);
}

// Shove the ragdoll: apply an impulse (kg*m/s) at a world point to the body nearest that
// point — a bullet or blast jolting the limb it struck, without needing a piece->body map.
// Wakes the body first, since a settled corpse is asleep.
void Rag_ApplyImpulseNearest(RagWorld *w, RagRagdoll *r, const float point[3], const float impulse[3]) {
	if (!r || r->bodies.empty()) return;
	BodyInterface &bi = w->bi();
	RVec3 p(point[0], point[1], point[2]);
	int best = 0;
	float bestd = 1e30f;
	for (size_t i = 0; i < r->bodies.size(); i++) {
		float d = (float)(bi.GetCenterOfMassPosition(r->bodies[i]) - p).LengthSq();
		if (d < bestd) { bestd = d; best = (int)i; }
	}
	// Wake the WHOLE ragdoll, not just the struck limb: activating one body of a sleeping
	// island leaves the rest asleep and the impulse does nothing visible.
	for (size_t i = 0; i < r->bodies.size(); i++)
		bi.ActivateBody(r->bodies[i]);
	bi.AddImpulse(r->bodies[best], Vec3(impulse[0], impulse[1], impulse[2]), p);
}

void Rag_DestroyRagdoll(RagWorld *w, RagRagdoll *r) {
	// RemoveFromPhysicsSystem drops the constraints then the bodies as a batch; ~Ragdoll
	// (when the last Ref goes) destroys the bodies. So releasing r is the whole teardown.
	(void)w;
	if (r->rag != nullptr)
		r->rag->RemoveFromPhysicsSystem();
	delete r;
}
// Removing a body does NOT give the broadphase its quadtree nodes back. Jolt frees them only
// when it REBUILDS a tree, and BroadPhaseQuadTree::UpdatePrepare - the rebuild that rides along
// with every PhysicsSystem::Update - skips any tree that currently holds no bodies:
//
//     if (tree.HasBodies() && tree.IsDirty() && tree.CanBeUpdated())
//
// So a ragdoll that is created and destroyed while it is the only thing in the moving tree
// leaves its nodes behind for good. The pool is sized from the max body count handed to
// PhysicsSystem::Init (4096 here, which works out at 5462 nodes shared by both trees), and when
// it runs dry Jolt calls std::abort() from QuadTree::AllocateNode - no assert, no message that
// survives the buffered stdout, just a SIGABRT inside Ragdoll::AddToPhysicsSystem.
//
// OptimizeBroadPhase is the way out: it tests `HasBodies() || IsDirty()`, so unlike the
// piggy-backed rebuild it will clean an emptied tree, and it FrameSyncs either side. Cheap on
// the world this is called for - the moving tree is empty by definition and the static one
// holds at most the nine sector tiles.
void Rag_ReclaimBroadphase(RagWorld *w) {
	w->system.OptimizeBroadPhase();
}
void Rag_Step(RagWorld *w, float dt) {
	w->system.Update(dt, 1, &w->temp, w->jobs);
}

// Number of awake (simulating) rigid bodies — the real solver load. Settled corpses sleep and
// don't count, so this spikes exactly during a mass knockdown, which is what the caller adapts to.
int Rag_NumActiveBodies(RagWorld *w) {
	return (int)w->system.GetNumActiveBodies(EBodyType::RigidBody);
}

// Retune the solver iteration counts live (adaptive quality under load). Cheap — just sets fields.
void Rag_SetSolverSteps(RagWorld *w, int velSteps, int posSteps) {
	PhysicsSettings ps = w->system.GetPhysicsSettings();
	ps.mNumVelocitySteps = (uint)(velSteps < 1 ? 1 : velSteps);
	ps.mNumPositionSteps = (uint)(posSteps < 0 ? 0 : posSteps);
	w->system.SetPhysicsSettings(ps);
}
