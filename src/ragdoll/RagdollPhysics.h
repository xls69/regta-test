// C++11-safe wrapper over Jolt Physics (which requires C++17).
// Game code (-std=c++11) includes ONLY this header; no Jolt types leak here.
// The implementation (vendor/JoltPhysics/RagdollPhysics.cpp) is compiled C++17
// in the separate JoltRag static lib. Same compiler both sides -> C++ linkage
// (mangled names) is consistent, so no extern "C" needed.
#ifndef RAGDOLL_PHYSICS_H
#define RAGDOLL_PHYSICS_H

struct RagWorld;                 // opaque
typedef unsigned int RagBodyId;  // == Jolt BodyID index+sequence bits
#define RAG_INVALID_BODY 0xFFFFFFFFu

// gravityZ negative = VC-style Z-up world (e.g. -9.81). There is deliberately no
// Rag_DestroyWorld: the one world is created on the first corpse and lives for the process.
// See the note on JoltGlobalInit in the implementation.
RagWorld  *Rag_CreateWorld(float gravityZ);

// The flat fallback patch under a corpse whose sector cooked no real ground.
// xform, where one appears below, = 12 floats = 3 basis vectors + position, in the GTA
// CMatrix column order [right(3), forward(3), up(3), pos(3)]. The wrapper turns the basis
// into a quaternion (spawn) and reads it back from the body the same way (readback).
RagBodyId  Rag_AddStaticBox (RagWorld *w, float cx, float cy, float cz, float hx, float hy, float hz, float friction);

// Shared, cached static collision keyed by the game's sector index. Static world geometry
// never changes, so a sector is cooked at most ONCE per session; the cooked shape is held in
// a session cache and every later corpse in that sector reuses it (Jolt shapes are refcounted
// and shareable across bodies), turning N corpses-in-a-place from N mesh cooks into one. The
// game owns the refcounting (one static body per active sector, freed when no corpse needs it);
// the wrapper owns the cook cache. Check Rag_HasSectorShape first to skip re-EXTRACTING the
// triangles on a cache hit — on a hit, Rag_AddSectorBody ignores verts and reuses the shape.
// `spheres` = {cx,cy,cz,r} * numSpheres, WORLD space like verts: VC keeps a lot of street
// furniture as collision spheres rather than mesh, and leaving them out drops the prop entirely
// (a corpse falls through a bollard). They are added as real sphere shapes, not tessellated, so
// the cook cost is unchanged. Ignored on a cache hit, as verts are.
bool      Rag_HasSectorShape(RagWorld *w, unsigned int sectorKey);
RagBodyId Rag_AddSectorBody(RagWorld *w, unsigned int sectorKey, const float *verts, int numTris,
                            const float *spheres, int numSpheres, float friction, int *outCooked);

// Kinematic proxy for a game-driven object (M5: vehicles). One-way: the ragdoll is
// shoved by it, the game keeps owning the object's own physics. halfExtent/centre are
// the box in the body's LOCAL frame (a col model's bounding box isn't centred on the
// entity origin). Move it with Rag_MoveKinematic every frame so the move itself gives
// Jolt the velocity to throw a corpse with; Rag_RemoveBody when the object goes away.
// The entity's whole collision in its local space: spheres {cx,cy,cz,r} * n, boxes
// {cx,cy,cz,hx,hy,hz} * nb, and verts as 9 floats per triangle. A VC car is mostly spheres,
// but its roof and pillars are triangles — leave those out and a ragdoll falls through the
// cabin. Move/remove as the box.
RagBodyId  Rag_AddKinematicColAt(RagWorld *w, const float xform[12],
                                 const float *spheres, int n,
                                 const float *boxes, int nb,
                                 const float *verts, int ntris);
RagBodyId  Rag_AddKinematicBoxAt(RagWorld *w, const float xform[12], const float halfExtent[3],
                                 const float centre[3]);
void       Rag_MoveKinematic(RagWorld *w, RagBodyId id, const float xform[12], float dt);
void       Rag_RemoveBody(RagWorld *w, RagBodyId id);

struct RagRagdoll;

// One body of the ragdoll and the joint tying it to its parent. All directions are
// WORLD space at spawn; the wrapper bakes them into each body's frame, so a joint's
// limits keep their anatomical meaning as the body tumbles.
struct RagBoneDesc {
	float xform[12];        // world bone transform, GTA column order (see above)
	int   parent;           // index of the parent body, -1 for the root (no joint)
	float radius, length;   // capsule: runs `length` from the bone's joint along `aim`
	float aim[3];           // the limb's own direction: capsule axis + joint twist axis
	float side[3];          // the limb's lateral axis: hinge axis / swing plane axis

	int   hinge;            // 1 = 1-DOF hinge (knee, elbow), 0 = swing-twist ball joint

	// Max torque (N m) the joint resists motion with. A corpse is limp but not
	// frictionless — with free joints the whole body folds up into a ball as it drops.
	float friction;

	// Ball joint. The swing cone is centred on `rest` (where the limb hangs at rest,
	// NOT where it spawned) and is elliptical: `planeHalf` is the half-range of flex/
	// extension about `side`, `normalHalf` the half-range of sideways swing. Offsetting
	// `rest` from the spawn pose is what buys an asymmetric range out of a symmetric
	// cone (a hip flexes ~120 forward but extends only ~20 back). RADIANS.
	float rest[3];
	float planeHalf, normalHalf, twist;

	// Hinge joint. Limits about `side`, RADIANS, and measured from the limb-straight
	// pose (not the spawn pose), so a ped that dies mid-stride is limited the same way.
	// Jolt requires hingeMin <= 0 <= hingeMax.
	float hingeMin, hingeMax;
};
// `key` identifies the ped SKELETON — its model index. The skeleton, capsule shapes and
// joint frames are described once per key and shared by every corpse of that model (Jolt
// builds them into a RagdollSettings), so only the instance is per-corpse. That shared
// description is laid out in a REST pose derived from `rest`, not in the pose anyone died
// in, and `pedXform` (the ped entity's world matrix, same 12-float layout as a bone) is the
// frame it is built in. `bones` is still the actual death pose: the instance is posed onto
// it. Returns null when Jolt is out of bodies — the caller must drop the spawn.
RagRagdoll *Rag_CreateRagdoll(RagWorld *w, unsigned int key, const float *pedXform,
                              const RagBoneDesc *bones, int n);
// Give every body the same starting velocity (m/s) — the ped's own, so a corpse keeps
// the momentum it died with instead of dropping straight down from a standstill.
void        Rag_SetRagdollVelocity(RagWorld *w, RagRagdoll *r, float vx, float vy, float vz);
// Per-BODY starting motion: vel (m/s, at the body's CENTRE OF MASS) and omega (rad/s), each
// n*3 floats in Rag_CreateRagdoll's body order. One shared velocity translates the corpse
// rigidly in its frozen pose — the mannequin effect — because the limbs have no motion of
// their own. Passing linear velocity ALONE does not fix it: a jointed chain only accepts a
// field where parent and child agree at the joint point, so the solver filters a spinless
// limb velocity straight back out. Both components, or neither is worth setting.
void        Rag_SetRagdollBoneMotion(RagWorld *w, RagRagdoll *r, const float *vel,
                                     const float *omega, int n);
// Fluid as a PLANE through surfacePos[3] with surfaceNormal[3], applied per step. buoyancy:
// 1 = neutral, <1 sinks, >1 floats. Drags slow the body down in the fluid (Jolt suggests ~0.5
// linear, ~0.01 angular). Jolt derives the submerged volume from each body's own shape.
// A tilted normal is how a corpse gets ROLLED by a wave rather than merely lifted: the lift
// itself is always along -gravity, the normal only decides how much of each bone is under
// water, so the up-slope end takes more lift and the body leans with the surface. Feed it
// the wave's local gradient and pass the point the gradient was measured at — a tilted plane
// is only the surface near that point.
void        Rag_ApplyBuoyancy(RagWorld *w, RagRagdoll *r, const float surfacePos[3],
                              const float surfaceNormal[3], float buoyancy,
                              float linearDrag, float angularDrag, float dt);
void        Rag_GetRagdollBone(RagWorld *w, RagRagdoll *r, int i, float xform_out[12]);
// Diagnostic: what a body is ACTUALLY moving at, after the solver has had its say. A seeded
// velocity that the joints eat in two steps reads identical to no seed at all on screen.
void        Rag_GetRagdollBoneVelocity(RagWorld *w, RagRagdoll *r, int i, float out[3]);
// What the SOLVER thinks is under (x,y): cast down from zFrom for `dist`, true on a hit.
// Cooked-and-added is not the same as colliding — the winding-order trap proved that — so this
// is how extracted geometry gets verified against the physics world instead of the cook log.
bool        Rag_ProbeDown(RagWorld *w, float x, float y, float zFrom, float dist, float *outZ);
// Scale every joint's friction torque relative to its RagBoneDesc::friction. 1 = as built.
// Measured: the resting friction brakes an inherited limb velocity away in one frame, so the
// limbs need it eased in over the first moments or the animation's momentum never shows.
void        Rag_SetRagdollJointFrictionScale(RagWorld *w, RagRagdoll *r, float scale);
// Impulse (kg*m/s) at a world point, to the ragdoll body nearest it — gunfire/explosions.
void        Rag_ApplyImpulseNearest(RagWorld *w, RagRagdoll *r, const float point[3], const float impulse[3]);
// Explosion: per-body radial velocity from `point` (m/s peak at centre) with `radius`
// falloff — mass-independent. Near limbs fly harder and each goes its own way, so the
// solver flails the ragdoll instead of translating it rigidly in a frozen pose.
void        Rag_ApplyBlast(RagWorld *w, RagRagdoll *r, const float point[3], float speed, float radius);
void        Rag_DestroyRagdoll(RagWorld *w, RagRagdoll *r);
// Hand the broadphase back the nodes destroyed bodies left behind. Call it when the world
// empties out — see the .cpp for why removing a body is not enough on its own.
void        Rag_ReclaimBroadphase(RagWorld *w);

void       Rag_Step(RagWorld *w, float dt);
// Adaptive solver quality: awake-body count (the real load) + live retune of iteration counts.
int        Rag_NumActiveBodies(RagWorld *w);
void       Rag_SetSolverSteps(RagWorld *w, int velSteps, int posSteps);
void       Rag_GetBodyPos(RagWorld *w, RagBodyId id, float out_xyz[3]);

#endif // RAGDOLL_PHYSICS_H
