// Milestone 3 step3: per-ped ragdoll triggered on death (CPed::SetDie).
// Each dying ped gets an 11-body Jolt ragdoll spawned from its current bone pose;
// every frame its bodies are written back onto its bones. One shared physics world,
// stepped once per frame. Game-side C++11; bone matrices are WORLD space (step1).
// REVC_RAGDOLL_NOW force-ragdolls the player for harness testing without a death.
#ifdef RAGDOLL_JOLT
#include "common.h"
#include "RagdollPhysics.h"
#include "Ped.h"
#include "PedModelInfo.h"
#include "Bones.h"		// ConvertPedNode2BoneTag (works for NECK; m_pFrames[NECK] is nil)
#include "RwHelper.h"
#include "Matrix.h"
#include "World.h"		// sectors + building lists for the M4 collision bubble
#include "ColModel.h"
#include "Pools.h"		// ped pool (debug cam) + vehicle pool (M5 proxies)
#include "Population.h"	// MaxNumberOfPedsInUse: ragdoll cap follows the crowd-density slider
#include "Vehicle.h"		// M5: kinematic vehicle proxies
#include "Timer.h"		// frame counter + time step: one physics step per frame
#include "WaterLevel.h"	// buoyancy: water has no collision to extract
#include "ParticleObject.h"	// splash when a body breaks the surface: the game's own emitter
#include "DMAudio.h"		// ...with the game's own splash sound
#include "Timecycle.h"	// the splash takes its colour from the sky, as the game's own do
#include "General.h"	// GetRandomNumberInRange for the spray
#include "SurfaceTable.h"	// M8: per-surface friction via the adhesion groups
#include "ColPoint.h"		// surfaceB from a vertical-line query
#include "Quaternion.h"	// M10 get-up pose crossfade (slerp)
#include "WeaponInfo.h"	// per-weapon shot knockback scales with m_nDamage
#include "WeaponType.h"
#include "AnimBlendAssociation.h"	// the dead driver's exit anim: which one, and how long
#include "RpAnimBlend.h"	// force the pose for a ped that was never rendered (see RagdollDriver_Start)
#include <cstdlib>	// getenv
#include <chrono>	// baseline: wall-clock cost of the ragdoll step (M6)
#include <cstdio>
#include <math.h>	// isfinite
#include <vector>

// Driven bodies, addressed by BONE_* tag directly (lets us drive the real pelvis and
// spine, which have no PED_ node). Anatomy: legs hang off the PELVIS, arms off the chest.
static const int   kBoneTags[] = { BONE_pelvis, BONE_spine1, BONE_head,
                                   BONE_l_upperarm, BONE_l_forearm, BONE_r_upperarm, BONE_r_forearm,
                                   BONE_l_thigh, BONE_l_calf, BONE_r_thigh, BONE_r_calf };
static const int   kParents[]  = { -1, 0, 1, 1, 3, 1, 5, 0, 7, 0, 9 };
static const float kRadius[]   = { 0.13f, 0.12f, 0.11f, 0.07f, 0.06f, 0.07f, 0.06f, 0.10f, 0.09f, 0.10f, 0.09f };
// The bone marking the far end of each body's capsule (its child joint). The head has
// none — it's sized by its own radius.
static const int   kEndTag[]   = { BONE_spine1, BONE_head, -1,
                                   BONE_l_forearm, BONE_l_hand, BONE_r_forearm, BONE_r_hand,
                                   BONE_l_calf, BONE_l_foot, BONE_r_calf, BONE_r_foot };
static const int   kN = 11;
static const int   kHeadBody = 2;

// Joint model, per body ([0] = the pelvis root, no joint, unused).
//
// Knees and elbows are HINGES — 1-DOF, so they can only fold the way they anatomically
// do. Everything else is a ball joint whose cone is centred on the limb's REST direction
// (`kRestUp`/`kRestFwd` weight the ped's own up/forward axes) rather than on the pose it
// died in. Centring the cone off the rest pose is what gives an asymmetric range: a hip
// rests 30 deg forward of straight-down with a +-60 deg range, i.e. it flexes 90 deg
// forward but extends only 30 deg back, like a real one. (120 deg of flexion — real for
// a live hip with the knee drawn up — let a ped toppling forward fold its torso flat
// onto its thighs and settle as a compact heap.)
//
// The cone is elliptical: kPlaneDeg is the flex/extend half-range about the limb's
// lateral axis, kNormalDeg the sideways half-range (this is what stops the splits, and
// it's now independent of how far the leg may swing forward).
//
// A shoulder, like a hip, reaches far forward and little back, so its cone is centred
// 45 deg ahead of the hanging rest: 155 forward, 65 back. Sideways it really is nearly
// free — what stops an arm swinging across the chest is the torso, not the joint, and
// those bodies collide.
//                                pelvis sp1    head   uaL     faL   uaR     faR   thL    clL   thR    clR
static const int   kHinge[]    = { 0,     0,     0,     0,      1,    0,      1,    0,     1,    0,     1   };
static const float kRestUp[]   = { 0,    +1.0f, +1.0f, -0.71f,  0,   -0.71f,  0,   -0.87f, 0,   -0.87f, 0   };
static const float kRestFwd[]  = { 0,     0,     0,    +0.71f,  0,   +0.71f,  0,   +0.50f, 0,   +0.50f, 0   };
static const float kPlaneDeg[] = { 0,     30,    40,   110,     0,   110,     0,    60,    0,    60,    0   };
static const float kNormalDeg[]= { 0,     20,    30,    85,     0,    85,     0,    22,    0,    22,    0   };
static const float kTwistDeg[] = { 0,     15,    40,    45,     0,    45,     0,    15,    0,    15,    0   };
// Hinge range. Zero is the limb straight, and a few degrees the other way keeps a
// near-straight spawn pose off the limit. Knees AND elbows fold in the same (negative)
// direction about their own lateral axis: the skeleton's arm bones are turned ~180 deg
// about the limb from the leg bones, so "shin folds back" and "forearm folds forward"
// come out the same sign once each is measured in its own bone's frame.
static const float kHingeMinDeg[] = { 0, 0, 0, 0, -140, 0, -140, 0, -140, 0, -140 };
static const float kHingeMaxDeg[] = { 0, 0, 0, 0,   +5, 0,   +5, 0,   +5, 0,   +5 };
// Joint friction (N m). Roughly a fraction of the torque the limb's own weight puts on
// the joint (a thigh is ~12kg at ~0.2m, i.e. ~24 N m), scaled by how heavy the limb is.
// Without this the corpse folds into a ball as it drops: the limits allow the fold and
// nothing resists it. Too much and it freezes mid-air like a mannequin.
//                                pelvis sp1 head uaL faL uaR faR thL clL thR clR
static const float kFrictionNm[] = { 0,   40, 4,  12,  8, 12,  8,  45, 25, 45, 25 };

// Toe/end nodes, one under each foot. Not in Bones.h, but every ped skeleton has them
// (verified by walking the hierarchies: 24 nodes, tags 0..53 plus these two).
static const int   BONE_l_toe = 2000;
static const int   BONE_r_toe = 2001;

// Bones we don't simulate — rigidly carried by a driven parent body so their mesh
// doesn't stretch from the ragdolled skeleton to the frozen anim pose. {tag, body}.
//
// EVERY node the skeleton has must be driven or carried. A ped skeleton has 24, not the
// 21 in Bones.h: BONE_root parents the pelvis, and each foot has a toe node. Leaving the
// root out is what made the pelvis "come away from the skeleton" on some peds — the ones
// with vertices weighted to it: it kept its anim pose (standing) while everything around
// it ragdolled.
static const int   kAttachTag[]    = { BONE_root, BONE_spine, BONE_neck, BONE_l_clavicle, BONE_r_clavicle,
                                       BONE_l_hand, BONE_r_hand, BONE_l_foot, BONE_r_foot,
                                       BONE_l_finger, BONE_r_finger, BONE_l_toe, BONE_r_toe };
static const int   kAttachParent[] = { 0,         0,          1,         1,               1,
                                       4,           6,           8,           10,
                                       4,             6,             8,          10 };
static const int   kNA = 13;

struct RagState {
	CPed       *ped;
	RagRagdoll *rag;
	uint32      seq;            // spawn order — the lowest is the oldest, evicted first when full
	float       spawnJoint01;   // |pelvis - spine1| at spawn: joints stretching = mesh tearing
	// Shared static collision: instead of its own cooked bubble, a corpse holds refs to the
	// SECTOR tiles its reach overlaps (see the tile pool below). The heavy cook is done once
	// per sector per session and shared; a corpse only ever holds keys + a fallback plane.
	int32       heldTiles[9];   // sector keys this corpse references (<=9 for a 30m reach)
	int32       nHeld;
	int32       centerSector;   // pelvis sector last refresh — recompute tiles only on change
	RagBodyId   plane;          // per-corpse flat fallback where a sector has no real ground
	CMatrix     attachRel[kNA];   // end-bone transform relative to its driven parent
	// M10 get-up crossfade: when a living knockdown is released to the get-up animation, the
	// ragdoll's settled pose != the anim's first frame, so a hard handback SNAPS. Instead we
	// snapshot the ragdoll pose at release and blend it into the live get-up anim over
	// getupBlendFrames(). getupBlend counts down: kCapturePending on the release frame (grab
	// the snapshot at the end of that frame), then N..1 while blending, 0 when inactive.
	int         getupBlend;
	RwMatrix    blendPose[kN + kNA];   // world bone matrices snapshotted at release
	CVector     bloodAnchor;    // frozen world pos for the growing blood pool (see RagdollDriver_BloodPos)
	bool        hasBloodAnchor;
	// Splash on falling into water: per body, how high above the surface it got. The spray
	// comes from a FALL from that height, not from any crossing of the surface — otherwise a
	// corpse riding the swell fountains continuously.
	float       airPeak[kN];     // 0 = under water
	uint32      lastSplashTime;  // ms, the gap between one corpse's splashes
	uint32      lastMeleeFrame;  // throttles the melee corpse-shove — a chainsaw grinds every frame
	uint32      spawnFrame;      // start of the joint-friction ramp (and of REVC_RAG_LIMBTRACE)
	bool        limpDone;        // the ramp has written full friction — latched, see stepWorld
	// Render interpolation, see stepWorld. The pose as it was BEFORE the last solver step,
	// so a frame that ran no step of its own can show a point between two states instead of
	// repeating the one it already showed.
	float       prevBones[kN][12];
	bool        hasPrev;
	// Last pelvis position with real ground under it, and the floor we judge that against.
	// A corpse can slide out of its own sector into one that cooks to nothing at all (0 tris,
	// 0 spheres — they exist), where the one-shot 6x6 fallback plane no longer reaches and the
	// game's own ground query is blind too. Seen in play: z ran 9.94 -> -96 and kept going.
	// Rather than paper the whole map with planes, catch the fall and hand the ped back where
	// it was last supported.
	CVector     lastGoodPos;     // last pelvis position that was still inside the world
	CVector     lastClearPos;    // last entity position with nothing solid around it
	bool        hasClearPos;
};
// The live cap is dynamic (ragdollLimit), 1:1 with the ped-density slider. kMaxRagdolls is
// only the ARRAY size / hard safety ceiling: it's set ABOVE the slider's own maximum
// (FEM_PED tops out at 3.4 -> MaxNumberOfPedsInUse = 25*3.4 = 85), so the upper clamp never
// fires in practice and the cap tracks the ped count exactly. Perf headroom is deliberately
// NOT capped here yet — measure on PC and Android first, then lower kMaxRagdolls to a real
// budget if a mass-casualty scene needs it. Settled ragdolls sleep (near-free), so the cost
// tracks how many fall at once, not how many exist.
enum { kMaxRagdolls = 96, kMinRagdolls = 6 };
static RagState  sStates[kMaxRagdolls];
static int       sNumStates = 0;
static uint32    sNextSeq = 0;   // ever-increasing; oldest live ragdoll has the lowest seq
// Ragdolls destroyed since the last broadphase reclaim — see stepWorld.
static int       sDeadSinceReclaim = 0;
void RagdollDriver_Remove(CPed *ped);   // defined below; used by the eviction path
static RagWorld *sWorld = 0;

// How many ragdolls we allow at once = the crowd-density budget, 1:1. The FEM_PED slider
// ("crowd density") -> CIniFile::PedNumberMultiplier -> CPopulation::MaxNumberOfPedsInUse
// = 25 * mult. More peds on the street => proportionally more corpses/knockdowns can pile up,
// so the ragdoll budget follows the ped budget one-for-one (default 0.6 -> 15, ~the old fixed
// 16). kMinRagdolls is a small floor for pathological low-density menu settings; kMaxRagdolls
// is the array-size safety net, above the slider max, so this is effectively uncapped for now.
static int ragdollLimit()
{
	int n = CPopulation::MaxNumberOfPedsInUse;
	if (n < kMinRagdolls) n = kMinRagdolls;
	if (n > kMaxRagdolls) n = kMaxRagdolls;   // inert: MaxNumberOfPedsInUse <= 85 < kMaxRagdolls
	return n;
}

static RagState *findState(CPed *ped) {
	for (int i = 0; i < sNumStates; i++)
		if (sStates[i].ped == ped) return &sStates[i];
	return 0;
}

// A killing/knockdown shot hits a LIVING ped, but the ragdoll doesn't exist yet — it spawns
// next frame in Render (RagdollDriver_Start). So the weapon can't impulse it directly (findState
// is null). Instead record the shot direction here and let RagdollDriver_Start launch the fresh
// corpse off its feet along the shot. Entries expire in a few frames: most shots are non-lethal
// hits that never ragdoll, and their pending entry must not later knock an unrelated death.
// `kb` is the FULL knockback velocity (m/s) to add to the ragdoll seed when it spawns; the
// caller already scaled and aimed it. `keepVertical` marks a launch whose vertical is deliberate
// — a kick's up-and-away arc (vanilla's dir.z), a bike rider thrown off his machine — and must
// survive, whereas a gunshot's incidental vertical is the "jumps up" bug and gets clamped. Vanilla's own ApplyMoveForce decays over the
// frame before the ragdoll spawns, so applying the launch here AT SPAWN is what actually lands.
struct PendingShot { CPed *ped; CVector kb; bool keepVertical; uint32 frame; };
static PendingShot sPending[32];
static int         sNumPending = 0;
static const uint32 kPendingLife = 3;   // frames a recorded shot stays valid

// REVC_SHOTBURST: frames of dense screenshot burst still to grab, armed by a shot. glfw reads
// and counts it down, one shot_<k>.png per frame, so the sequence covers the reaction tightly.
int gRagShotBurst = 0;

// The vehicle REVC_KILL_DRIVER staged, so the debug camera can frame it instead of the player.
// It matters more than framing: a ped in a vehicle is rendered ONLY by the vehicle
// (CRenderer::RenderOneNonRoad), so a test bike outside the frustum leaves its rider's bone
// matrices in the BIND pose — and the death that follows is refused as a degenerate pose. The
// case then reads as "no ragdoll" instead of whatever it was staged to measure.
CEntity *gRagTestVehicle = nil;

static void addPendingShot(CPed *ped, const CVector &kb, bool keepVertical)
{
	uint32 now = CTimer::GetFrameCounter();
	int w = 0;   // compact out this ped's old entry and any stale ones
	for (int i = 0; i < sNumPending; i++)
		if (sPending[i].ped != ped && now - sPending[i].frame <= kPendingLife)
			sPending[w++] = sPending[i];
	sNumPending = w;
	if (sNumPending < 32) {
		sPending[sNumPending].ped = ped;
		sPending[sNumPending].kb = kb;
		sPending[sNumPending].keepVertical = keepVertical;
		sPending[sNumPending].frame = now;
		sNumPending++;
	}
	if (getenv("REVC_SHOTBURST"))
		gRagShotBurst = 18;   // arm a dense screenshot burst so glfw captures the reaction
	if (getenv("REVC_RAGDOLL_TRACE"))
		printf("[RagPend] recorded hit mi %d kb %.1f %.1f %.1f%s frame %u (%d pending)\n",
		       ped->GetModelIndex(), kb.x, kb.y, kb.z, keepVertical ? " launch" : "", now, sNumPending);
}

// Forget every record for this ped — called when it is destroyed (see RagdollDriver_Remove).
static void purgePending(CPed *ped)
{
	int w = 0;
	for (int i = 0; i < sNumPending; i++)
		if (sPending[i].ped != ped)
			sPending[w++] = sPending[i];
	sNumPending = w;
}

static bool takePendingShot(CPed *ped, CVector &kbOut, bool &keepVerticalOut)
{
	uint32 now = CTimer::GetFrameCounter();
	for (int i = 0; i < sNumPending; i++)
		if (sPending[i].ped == ped && now - sPending[i].frame <= kPendingLife) {
			kbOut = sPending[i].kb;
			keepVerticalOut = sPending[i].keepVertical;
			sPending[i] = sPending[--sNumPending];   // swap-remove
			return true;
		}
	return false;
}

// RpHAnimIDGetIndex returns -1 for a tag this model's skeleton doesn't have, and &arr[-1]
// is a write into whatever sits before the matrix array. Never index with it unchecked.
static RwMatrix *getBoneMatByTag(CPed *ped, int tag) {
	RpHAnimHierarchy *hier = GetAnimHierarchyFromSkinClump(ped->GetClump());
	int idx = RpHAnimIDGetIndex(hier, tag);
	if (idx < 0)
		return nil;
	return &RpHAnimHierarchyGetMatrixArray(hier)[idx];
}
static void getBones(CPed *ped, RwMatrix **bones) {
	for (int i = 0; i < kN; i++)
		bones[i] = getBoneMatByTag(ped, kBoneTags[i]);
}

// REVC_PROBE_POSE: how orthonormal is the pose we're about to hand Jolt? Jolt turns each
// bone matrix into a quaternion and asserts it is normalized, so any scale or skew in a bone
// is rejected there (on a debug build) or silently mangles the spawn (on a release one).
// Reports the worst deviation per attempt: column lengths, pairwise orthogonality, NaN.
static void probePose(CPed *ped, RwMatrix **bones, const char *where)
{
	float worst = 0.0f;
	int worstBone = -1;
	bool nan = false;
	for (int i = 0; i < kN; i++) {
		if (!bones[i]) continue;
		CMatrix bm(bones[i]);
		CVector r = bm.GetRight(), f = bm.GetForward(), u = bm.GetUp(), p = bm.GetPosition();
		if (!isfinite(r.x+r.y+r.z+f.x+f.y+f.z+u.x+u.y+u.z+p.x+p.y+p.z))
			nan = true;
		float e = Abs(r.Magnitude() - 1.0f);
		e = Max(e, Abs(f.Magnitude() - 1.0f));
		e = Max(e, Abs(u.Magnitude() - 1.0f));
		e = Max(e, Abs(DotProduct(r, f)));
		e = Max(e, Abs(DotProduct(r, u)));
		e = Max(e, Abs(DotProduct(f, u)));
		if (e > worst) { worst = e; worstBone = i; }
	}
	printf("[PoseProbe] %s mi %d: worst orthonormality error %.6f at bone %d (tag %d)%s\n",
	       where, ped->GetModelIndex(), worst, worstBone,
	       worstBone >= 0 ? kBoneTags[worstBone] : -1, nan ? " NaN!" : "");
	if (worst > 1e-3f || nan)
		for (int i = 0; i < kN; i++) {
			if (!bones[i]) { printf("[PoseProbe]   bone %2d tag %4d MISSING\n", i, kBoneTags[i]); continue; }
			CMatrix bm(bones[i]);
			printf("[PoseProbe]   bone %2d tag %4d |r|%.4f |f|%.4f |u|%.4f rf%.4f ru%.4f fu%.4f pos %.2f %.2f %.2f\n",
			       i, kBoneTags[i], bm.GetRight().Magnitude(), bm.GetForward().Magnitude(),
			       bm.GetUp().Magnitude(), DotProduct(bm.GetRight(), bm.GetForward()),
			       DotProduct(bm.GetRight(), bm.GetUp()), DotProduct(bm.GetForward(), bm.GetUp()),
			       bm.GetPosition().x, bm.GetPosition().y, bm.GetPosition().z);
		}
	fflush(stdout);
}

// Report a model we refuse ONCE, not on every attempt. RagdollDriver_Start is retried from
// CPed::Render every frame for as long as the ped is down, so an unconditional printf here
// is 30 lines a second — plus an fflush — for the whole life of the corpse, on the render
// path. Bounded by model index, since the refusal is a property of the skeleton.
static void reportMissingBone(CPed *ped, int tag, const char *kind)
{
	static int seen[64], nSeen = 0;
	int mi = ped->GetModelIndex();
	for (int i = 0; i < nSeen; i++)
		if (seen[i] == mi) return;
	if (nSeen < (int)ARRAY_SIZE(seen)) seen[nSeen++] = mi;
	printf("[Rag] model %d has no bone tag %d (%s)%s\n", mi, tag, kind,
	       strcmp(kind, "driven") == 0 ? " — no ragdoll for it" : " — that bone is skipped");
	fflush(stdout);
}

// Does this model have every bone the ragdoll drives AND carries? A bone we can't write
// stays in its anim pose while its neighbours ragdoll, which tears the mesh apart at it
// (a missing BONE_spine reads as the pelvis coming away from the torso).
static bool hasAllBones(CPed *ped) {
	for (int i = 0; i < kN; i++)
		if (getBoneMatByTag(ped, kBoneTags[i]) == nil) {
			reportMissingBone(ped, kBoneTags[i], "driven");
			return false;
		}
	// A missing CARRIED bone is not fatal, and refusing the model over one was wrong:
	// mi 6 (fireman) has no toe node (tag 2000) and so never ragdolled at all — 6 bikes,
	// 6 runs, no corpse, the only model of 105 in that state. A carried bone is written
	// from its driven parent and has nothing of its own to lose; if the skeleton does not
	// have it, there are no vertices weighted to it either, so there is nothing to tear.
	// Report it once and skip that bone, here and at the two sites that write it.
	for (int j = 0; j < kNA; j++)
		if (getBoneMatByTag(ped, kAttachTag[j]) == nil)
			reportMissingBone(ped, kAttachTag[j], "carried");
	return true;
}

// Per-bone velocity the ANIMATION was moving the skeleton at, measured while the ped is
// alive. Needed because a ragdoll seeded with one shared velocity translates rigidly in its
// spawn pose — the body flies along the move vector with the arms and legs frozen mid-stride
// ("mannequin"). The limb motion is not in m_vecMoveSpeed at all; it only exists as the
// frame-to-frame delta of the bone transforms, so it has to be sampled before the ped dies.
//
// Sampled in CPed::Render, where the bones are final for the frame (UpdateRpHAnim has run).
// That is also why the velocity is STORED rather than computed at spawn time: SetDie runs in
// ProcessControl, before this frame's UpdateRpHAnim, so the pose it reads is the one the last
// Render already measured — recomputing there would difference a pose against itself.
// Both halves of the motion are needed, not just the linear one. A jointed chain only accepts
// a velocity field where parent and child agree AT THE JOINT POINT; hand a limb a linear
// velocity with no spin and its joint-point velocity no longer matches its parent's, so the
// solver projects the whole thing out on the first step. Measured that way: a seeded 0.96 m/s
// calf read 0.32 one frame later and looked identical to no seed at all. The animation's own
// motion IS admissible — it moves a real skeleton — so carrying over (v, omega) per bone
// passes through the joints instead of being filtered by them.
struct AnimVel {
	CVector prevPos[kN];              // bone world positions as of the last render
	CVector prevBasis[kN][3];         // and its orthonormal basis, for the rotation delta
	CVector vel[kN];                  // world velocity of the bone ORIGIN (m/s)
	CVector omega[kN];                // world angular velocity of the bone (rad/s)
	uint32  frame;                    // frame the pose was captured on
	bool    valid;                    // spans a short enough gap to be motion rather than a jump
};
// How many frames the pose may span and still be differenced. It used to demand strictly
// consecutive frames, which a ped only manages while it stays continuously on screen — measured
// in play, 18 of 377 corpses (5%) hit their death with no previous frame to difference and got
// no limb motion at all, the mannequin case this whole path exists to fix. They come in bursts,
// when the player is driving and peds enter the frustum and die inside a frame or two. Dividing
// by the real span makes a 2-3 frame gap just as valid, only coarser; past that a ped has
// probably been culled and moved somewhere else entirely, and the delta would be fiction.
static const uint32 kMaxTrackGap = 3;
// Keyed by ped pool index: a stable slot per ped for free, no map and no eviction policy.
static AnimVel sAnimVel[NUMPEDS];

static void trackAnimVel(CPed *ped)
{
	int32 idx = CPools::GetPedPool()->GetJustIndex(ped);
	if (idx < 0 || idx >= NUMPEDS)
		return;
	AnimVel *a = &sAnimVel[idx];
	uint32 frame = CTimer::GetFrameCounter();
	if (a->frame == frame)
		return;                      // rendered twice in one frame (mirrors, paused game)
	float dt = CTimer::GetTimeStepInSeconds();
	// frame != 0 keeps the boot frame from differencing against a zeroed prev[]. A pool slot
	// freed and refilled between two renders can still hand us the previous ped's pose here;
	// the relative-to-pelvis subtraction cancels the bulk of it and the spawn clamp eats the
	// rest, which is why this stays a plain frame check instead of an identity check.
	uint32 gap = a->frame != 0 && frame > a->frame ? frame - a->frame : 0;
	bool consecutive = gap >= 1 && gap <= kMaxTrackGap && dt > 1.0e-4f;
	// Divide by the span actually covered, not by one frame's dt, or a 3-frame gap would report
	// three times the real speed.
	float span = dt * (float)(gap ? gap : 1);
	// Hierarchy and matrix array fetched ONCE, not once per bone: this runs for every rendered
	// ped every frame, and getBoneMatByTag would re-walk the clump 11 times over. The ID->index
	// scan below is what is left, and it is the part Bones.h gives no way around.
	RpHAnimHierarchy *hier = ped->GetClump() ? GetAnimHierarchyFromSkinClump(ped->GetClump()) : nil;
	if (!hier)
		return;
	RwMatrix *mats = RpHAnimHierarchyGetMatrixArray(hier);
	for (int i = 0; i < kN; i++) {
		int bi = RpHAnimIDGetIndex(hier, kBoneTags[i]);
		RwMatrix *m = bi < 0 ? nil : &mats[bi];
		// Zero-initialised explicitly: CVector's default constructor leaves the components
		// UNSET, and a model missing one of these bones would otherwise store stack garbage
		// as its basis and cross-multiply it into an angular velocity on the next frame.
		CVector p(0.0f, 0.0f, 0.0f);
		CVector b[3] = { CVector(0.0f, 0.0f, 0.0f), CVector(0.0f, 0.0f, 0.0f), CVector(0.0f, 0.0f, 0.0f) };
		if (m) {
			CMatrix bm(m);
			p = bm.GetPosition();
			// Normalised: the angular-velocity formula below needs an orthonormal basis, and
			// a bone carrying any scale would otherwise inflate the rotation it reports.
			b[0] = bm.GetRight();  b[0].Normalise();
			b[1] = bm.GetForward(); b[1].Normalise();
			b[2] = bm.GetUp();     b[2].Normalise();
		}
		if (consecutive) {
			a->vel[i] = (p - a->prevPos[i]) * (1.0f / span);
			// Angular velocity from the basis delta: for a rotation of angle t about axis n,
			// sum(e_prev x e_now) over the three basis vectors == 2 sin(t) n. So this is
			// (sin t / dt) n where the true value is (t / dt) n — 5% low at 30 deg per frame,
			// and it saturates instead of blowing up on a big one. A quaternion log would be
			// exact and four times the code for an error smaller than the anim's own jitter.
			CVector w = CrossProduct(a->prevBasis[i][0], b[0])
			          + CrossProduct(a->prevBasis[i][1], b[1])
			          + CrossProduct(a->prevBasis[i][2], b[2]);
			a->omega[i] = w * (0.5f / span);
		} else {
			a->vel[i]   = CVector(0.0f, 0.0f, 0.0f);
			a->omega[i] = CVector(0.0f, 0.0f, 0.0f);
		}
		a->prevPos[i] = p;
		for (int k = 0; k < 3; k++)
			a->prevBasis[i][k] = b[k];
	}
	a->frame = frame;
	a->valid = consecutive;
}

// How far around the corpse we mirror collision. The sector walk below covers 3x3 of VC's
// 50m sectors — 150x150m of geometry cooked for a body that never travels more than ~25m
// (worst case: one carried on a car bumper). Cooking is what costs: ~7ms for the 15.7k
// triangles that area holds, per corpse, in one frame — a hitch on desktop and a bad one
// on a phone. Culling to a radius is nearly free and cuts the tree build by the area ratio.
static const float kBubbleRadius = 30.0f;

// M4: feed the collision triangles of nearby buildings into Jolt as a static mesh,
// so the ragdoll hits real walls/floor/stairs instead of just a flat plane. Built
// once at spawn from the sectors around the ped.
// Append one world-space triangle in JOLT's winding: its front face is (b-a)x(c-a), and
// the simulation IGNORES back faces (PhysicsSystem.cpp sets mBackFaceModeTriangles =
// IgnoreBackFaces). Get this backwards and the surface still cooks fine and still shows
// up in the mesh — it just quietly never collides.
static void pushTri(std::vector<float> &v, const CVector &a, const CVector &b, const CVector &c)
{
	float t[9] = { a.x, a.y, a.z, b.x, b.y, b.z, c.x, c.y, c.z };
	v.insert(v.end(), t, t + 9);
}

// A CColBox as 12 triangles. VC stores plenty of collision as boxes rather than meshes —
// including the ground the ped is standing on — and the game's own collision tests
// spheres, boxes AND triangles (CCollision::ProcessVerticalLine), so a triangles-only
// extractor silently drops the floor and the ragdoll falls through the world.
static void pushBox(std::vector<float> &v, const CMatrix &m, const CVector &lo, const CVector &hi)
{
	CVector p[8];
	for (int i = 0; i < 8; i++)
		p[i] = m * CVector(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z);
	// Corner bits: 1=X, 2=Y, 4=Z (set = hi). Each face's 4 corners, wound so Jolt's
	// (b-a)x(c-a) points OUT of the box.
	static const int kFace[6][4] = {
		{0,2,3,1}, {4,5,7,6},   // -Z, +Z
		{0,1,5,4}, {2,6,7,3},   // -Y, +Y
		{0,4,6,2}, {1,3,7,5},   // -X, +X
	};
	for (int f = 0; f < 6; f++) {
		pushTri(v, p[kFace[f][0]], p[kFace[f][1]], p[kFace[f][2]]);
		pushTri(v, p[kFace[f][0]], p[kFace[f][2]], p[kFace[f][3]]);
	}
}

// Returns true if the cooked bubble actually contains the ground the game's own vertical
// ray found (groundZ) under (cx,cy) — i.e. whether the ragdoll has something real to land
// on, or still needs the flat fallback plane.
// M8: the corpse's ground friction, from the surface type it lies on. VC classifies every
// surface into six adhesion groups (CSurfaceTable); map those to a Jolt friction so a body
// slides further on tarmac than it grabs on sand. Untagged geometry (SURFACE_DEFAULT) keeps
// the tuned baseline so this can't regress the anti-ice fix (7bc6b500) on plain ground.
static float frictionForSurface(uint8 surf)
{
	if (surf == SURFACE_DEFAULT)
		return 0.90f;
	switch (CSurfaceTable::GetAdhesionGroup(surf)) {
	case ADHESIVE_SAND:   return 1.10f;   // sand, dune — grabs, stops fast
	case ADHESIVE_LOOSE:  return 1.00f;   // grass, gravel, mud, hedge
	case ADHESIVE_RUBBER: return 1.00f;
	case ADHESIVE_ROAD:   return 0.70f;   // tarmac, pavement — slides
	case ADHESIVE_HARD:   return 0.55f;   // metal, glass, tile — slick
	case ADHESIVE_WET:    return 0.30f;   // water/wet — very slippery
	default:              return 0.90f;
	}
}

// The ground surface under (x,y): one vertical ray through buildings/objects/dummies.
static uint8 surfaceUnder(float x, float y, float z)
{
	CColPoint cp;
	CEntity *ent = nil;
	if (CWorld::ProcessVerticalLine(CVector(x, y, z + 2.0f), z - 2.0f, cp, ent,
	                                true, false, false, true, true, false, nil))
		return cp.surfaceB;
	return SURFACE_DEFAULT;
}

// Extract ONE sector's static collision (buildings + props + dummies), world-space, culled
// to the sector's own XY footprint so each triangle is cooked into exactly one tile even
// though VC lists a straddling entity in every sector it overlaps. Winding: VC's outward
// normal is (c-a)x(b-a), Jolt's the reverse, so swap b/c or nothing collides.
static void extractSector(int sx, int sy, std::vector<float> &verts, std::vector<float> &spheres)
{
	float x0 = WORLD_MIN_X + sx * SECTOR_SIZE_X, x1 = x0 + SECTOR_SIZE_X;
	float y0 = WORLD_MIN_Y + sy * SECTOR_SIZE_Y, y1 = y0 + SECTOR_SIZE_Y;
	CSector *sect = CWorld::GetSector(sx, sy);
	// Buildings AND the world's props (benches, crates, bins, cones — OBJECTS) and static
	// scenery (lamp posts — DUMMIES). Vehicles/peds have their own proxies, so they stay out.
	// ponytail: a movable OBJECT is snapshotted at cook time and cached for the session, so
	// a corpse rests on where a crate WAS. Rare and cosmetic; revisit only if it's seen.
	static const int kLists[] = {
		ENTITYLIST_BUILDINGS, ENTITYLIST_BUILDINGS_OVERLAP,
		ENTITYLIST_OBJECTS,   ENTITYLIST_OBJECTS_OVERLAP,
		ENTITYLIST_DUMMIES,   ENTITYLIST_DUMMIES_OVERLAP,
	};
	for (int li = 0; li < (int)ARRAY_SIZE(kLists); li++) {
		CPtrList &list = sect->m_lists[kLists[li]];
		for (CPtrNode *node = list.first; node; node = node->next) {
			CEntity *e = (CEntity*)node->item;
			CColModel *col = e->GetColModel();
			if (!col) continue;
			CMatrix &m = e->GetMatrix();
			// Whole-entity reject: sphere vs the sector's XY box, expanded by the radius.
			CVector sc = m * col->boundingSphere.center;
			float r = col->boundingSphere.radius;
			if (sc.x + r < x0 || sc.x - r > x1 || sc.y + r < y0 || sc.y - r > y1)
				continue;
			for (int t = 0; t < col->numTriangles; t++) {
				CColTriangle &tri = col->triangles[t];
				CVector a = m * col->vertices[tri.a].Get();
				CVector b = m * col->vertices[tri.b].Get();
				CVector c = m * col->vertices[tri.c].Get();
				float mx = (a.x + b.x + c.x) / 3.0f, my = (a.y + b.y + c.y) / 3.0f;
				if (mx < x0 || mx >= x1 || my < y0 || my >= y1)
					continue;   // centroid outside this sector -> a neighbour tile owns it
				pushTri(verts, a, c, b);   // b/c swapped for Jolt's winding
			}
			// Spheres are the third primitive VC stores collision in, alongside triangles and
			// boxes (CCollision::ProcessVerticalLine tests all three). Street furniture lives
			// here — measured, 38 sphere-carrying entities in the hotel lobby — and dropping
			// them means a corpse falls through the bollard it should be draped over. Handed
			// over as spheres, not tessellated, so this costs the cook nothing.
			// REVC_RAG_NOSPHERES restores the old triangles+boxes-only extraction, for A/B and
			// as a kill switch if a sphere prop ever turns out to sit somewhere it shouldn't.
			static int noSpheres = -1;
			if (noSpheres < 0) noSpheres = getenv("REVC_RAG_NOSPHERES") ? 1 : 0;
			for (int sp = 0; !noSpheres && sp < col->numSpheres; sp++) {
				CVector c = m * col->spheres[sp].center;
				if (c.x < x0 || c.x >= x1 || c.y < y0 || c.y >= y1)
					continue;   // centre outside this sector -> a neighbour tile owns it
				float s4[4] = { c.x, c.y, c.z, col->spheres[sp].radius };
				spheres.insert(spheres.end(), s4, s4 + 4);
			}
			for (int b = 0; b < col->numBoxes; b++) {
				CVector bc = m * ((col->boxes[b].min + col->boxes[b].max) * 0.5f);
				if (bc.x < x0 || bc.x >= x1 || bc.y < y0 || bc.y >= y1)
					continue;
				pushBox(verts, m, col->boxes[b].min, col->boxes[b].max);
			}
		}
	}
}

// Shared sector-collision tiles. One static Jolt body per active sector, refcounted by the
// corpses whose reach overlaps it; the cooked SHAPE is cached for the session in the wrapper,
// so a second corpse entering a sector (or re-entering one) never re-cooks. This replaces the
// old per-corpse 30m bubble — N corpses in a place now share one cook instead of N.
struct SectorTile {
	int32     key;      // sy*NUMSECTORS_X + sx
	RagBodyId body;     // RAG_INVALID_BODY for a cooked-but-empty sector
	int32     tris;     // cooked TRIANGLES only — see sectorHasCollision
	int32     refcount;
};
// Sized well above any realistic on-screen sector set (corpses off-screen are deferred, not
// ragdolling, so the live set is frustum-bounded and shares tiles heavily). Headroom for the
// 1:1 density cap. A full pool just means a corpse misses one distant tile — never a crash.
static SectorTile sTiles[512];
static int        sNumTiles = 0;

static SectorTile *findTile(int32 key) {
	for (int i = 0; i < sNumTiles; i++)
		if (sTiles[i].key == key) return &sTiles[i];
	return 0;
}
// Does this sector have real GROUND — i.e. did it cook any triangles (mesh or box)? Not
// "did it produce a body": since 84a7e52a a body can consist purely of collision SPHERES,
// which is street furniture — a bollard, a parking meter — and standing on a bollard is not
// having a floor. A sphere-only sector must still get the flat fallback patch under the
// corpse, so this deliberately ignores the spheres and asks only about the mesh.
static bool sectorHasCollision(int sx, int sy) {
	SectorTile *t = findTile((int32)sy * NUMSECTORS_X + sx);
	return t && t->tris > 0;
}

// Take a reference to the tile for sector (sx,sy), cooking+adding it on first use. Returns the
// sector key, or -1 if out of range / the tile pool is full. zHint seeds the friction ray.
static int32 acquireTile(int sx, int sy, float zHint)
{
	if (sx < 0 || sy < 0 || sx >= NUMSECTORS_X || sy >= NUMSECTORS_Y) return -1;
	int32 key = (int32)sy * NUMSECTORS_X + sx;
	if (SectorTile *t = findTile(key)) { t->refcount++; return key; }
	if (sNumTiles >= (int)ARRAY_SIZE(sTiles)) return -1;
	// Coarse per-sector friction: sample the surface at the sector centre.
	float cx = WORLD_MIN_X + (sx + 0.5f) * SECTOR_SIZE_X;
	float cy = WORLD_MIN_Y + (sy + 0.5f) * SECTOR_SIZE_Y;
	float fr = frictionForSurface(surfaceUnder(cx, cy, zHint));
	RagBodyId body;
	int cooked = 0, lastSpheres = 0;
	std::vector<float> lastSphereList;
	if (Rag_HasSectorShape(sWorld, (unsigned)key)) {
		// &cooked on the hit path too: the wrapper answers from the cache, and the triangle
		// count is what tells the corpse whether this sector has ground (sectorHasCollision).
		body = Rag_AddSectorBody(sWorld, (unsigned)key, 0, 0, 0, 0, fr, &cooked);
	} else {
		std::vector<float> verts, spheres;
		extractSector(sx, sy, verts, spheres);
		lastSpheres = (int)(spheres.size() / 4);
		lastSphereList = spheres;
		body = Rag_AddSectorBody(sWorld, (unsigned)key, verts.empty() ? 0 : &verts[0],
		                         (int)(verts.size() / 9),
		                         spheres.empty() ? 0 : &spheres[0], (int)(spheres.size() / 4),
		                         fr, &cooked);
	}
	SectorTile *t = &sTiles[sNumTiles++];
	t->key = key; t->body = body; t->tris = cooked; t->refcount = 1;
	if (getenv("REVC_RAGDOLL_TRACE")) {
		printf("[RagTile] +sector %d,%d (key %d) %s cooked=%d tris + %d spheres fr %.2f | %d tiles live\n",
		       sx, sy, key, body == RAG_INVALID_BODY ? "empty" : "body", cooked, lastSpheres, fr, sNumTiles);
		// REVC_RAG_SPHERELOG: verify the spheres against the SOLVER, not the cook count. A shape
		// that cooks and is added but collides with nothing reads identical in every other log —
		// that is exactly how the winding-order trap hid — so each one gets a ray dropped on it.
		// A hit at exactly centre+radius is the sphere itself answering, not the ground under it.
		for (int i = 0; getenv("REVC_RAG_SPHERELOG") && i < lastSpheres; i++) {
			const float *s = &lastSphereList[i * 4];
			float hitZ = 0.0f;
			bool hit = Rag_ProbeDown(sWorld, s[0], s[1], s[2] + 5.0f, 10.0f, &hitZ);
			printf("[RagSphereProbe] r=%.2f at %.1f %.1f %.1f -> %s hitZ=%.2f (sphere top %.2f)\n",
			       s[3], s[0], s[1], s[2], hit ? "HIT" : "MISS", hitZ, s[2] + s[3]);
		}
		fflush(stdout);
	}
	return key;
}
static void releaseTile(int32 key)
{
	SectorTile *t = findTile(key);
	if (!t) return;
	if (--t->refcount > 0) return;
	if (t->body != RAG_INVALID_BODY) Rag_RemoveBody(sWorld, t->body);
	*t = sTiles[--sNumTiles];   // swap-remove; heldTiles store keys, so no dangling indices
}

// The sectors a corpse at (x,y) needs collision for — the ones its kBubbleRadius reach spans.
static int neededSectors(float x, float y, int32 keys[9])
{
	int sxLo = (int)CWorld::GetSectorX(x - kBubbleRadius), sxHi = (int)CWorld::GetSectorX(x + kBubbleRadius);
	int syLo = (int)CWorld::GetSectorY(y - kBubbleRadius), syHi = (int)CWorld::GetSectorY(y + kBubbleRadius);
	int n = 0;
	for (int sy = syLo; sy <= syHi && n < 9; sy++)
	for (int sx = sxLo; sx <= sxHi && n < 9; sx++) {
		if (sx < 0 || sy < 0 || sx >= NUMSECTORS_X || sy >= NUMSECTORS_Y) continue;
		keys[n++] = (int32)sy * NUMSECTORS_X + sx;
	}
	return n;
}

// Reconcile a corpse's held tiles with the ones it now needs: release what it left, acquire
// what it entered. Called at spawn and whenever the corpse crosses a sector boundary.
static void updateCorpseTiles(RagState *s, float x, float y, float zHint)
{
	int32 need[9];
	int nn = neededSectors(x, y, need);
	for (int i = 0; i < s->nHeld; ) {
		bool keep = false;
		for (int j = 0; j < nn; j++) if (need[j] == s->heldTiles[i]) { keep = true; break; }
		if (keep) { i++; continue; }
		releaseTile(s->heldTiles[i]);
		s->heldTiles[i] = s->heldTiles[--s->nHeld];
	}
	for (int j = 0; j < nn; j++) {
		bool have = false;
		for (int i = 0; i < s->nHeld; i++) if (s->heldTiles[i] == need[j]) { have = true; break; }
		if (have) continue;
		int sx = need[j] % NUMSECTORS_X, sy = need[j] / NUMSECTORS_X;
		int32 k = acquireTile(sx, sy, zHint);
		if (k >= 0 && s->nHeld < 9) s->heldTiles[s->nHeld++] = k;
	}
}
static void releaseCorpseTiles(RagState *s)
{
	for (int i = 0; i < s->nHeld; i++) releaseTile(s->heldTiles[i]);
	s->nHeld = 0;
}

static void vecToFloats(const CVector &v, float out[3]) {
	out[0] = v.x; out[1] = v.y; out[2] = v.z;
}

static void entToXform(CEntity *e, float xf[12]) {
	CMatrix &m = e->GetMatrix();
	xf[0]=m.rx; xf[1]=m.ry; xf[2]=m.rz;
	xf[3]=m.fx; xf[4]=m.fy; xf[5]=m.fz;
	xf[6]=m.ux; xf[7]=m.uy; xf[8]=m.uz;
	xf[9]=m.px; xf[10]=m.py; xf[11]=m.pz;
}

// M5: vehicles as one-way KINEMATIC proxies. The car keeps being driven entirely by VC's
// own physics; Jolt only mirrors where it is, so a corpse gets hit by it and never pushes
// back. Tracked in a small table keyed by CVehicle*, rebuilt from the pool each frame —
// which is also what keeps a deleted car from dangling here. The model index is kept
// alongside: the pool reuses slots, so the same address can come back as a different car,
// and the proxy's box has to be rebuilt for it.
struct VehState {
	CVehicle *veh;
	int       mi;
	RagBodyId body;
};
static VehState sVehs[24];
static int      sNumVehs = 0;
static const float kVehRange = 25.0f;   // around a ragdoll; a car further off can't touch it

// A living ped near a ragdoll gets a kinematic box proxy too, so a corpse rests against a
// bystander instead of passing through them. Same one-way deal as vehicles: the proxy shoves
// the corpse (a ped walking into a body nudges it) but the ped's own gameplay is untouched.
struct PedProxy {
	CPed     *ped;
	int       mi;    // guards against the ped pool reusing this slot for another ped
	RagBodyId body;
};
static PedProxy sPedProxies[16];
static int      sNumPedProxies = 0;
static const float kPedRange = 3.0f;   // a corpse is ~2m long; a ped closer than this can touch it

// VC's vehicle collision spheres are a gameplay ENVELOPE, not the machine. Measured on a
// faggio: four at 0.35 m for wheels whose own radius is 0.25, and nine at 0.20 m along a
// frame about 0.1 m thick - and on a bike that envelope closes over the volume the RIDER
// occupies. Vanilla never notices, because no vanilla ped is ever a physical body; a corpse
// born in the saddle measures 0.46 m deep inside a machine it is merely sitting on.
//
// So the mirror takes the same spheres in tighter. This is not weakening the machine - it is
// a closer approximation of the same object, and the one the ragdoll needs. Cars keep the
// envelope: a body goes under and between their wheels precisely because it is generous, and
// nothing sits inside a car's collision the way a rider sits inside a bike's.
// 0.6 was tried first and is too far: the corpse then rests INSIDE the machine it is lying
// on, which is the opposite complaint and just as visible. 0.8 keeps the seat and wheels
// about where they are drawn while still not swallowing a rider. REVC_RAG_BIKECOL sets it;
// 1 restores vanilla's envelope.
static float bikeColScale(CVehicle *v)
{
	static float k = -1.0f;
	if (k < 0.0f) {
		const char *e = getenv("REVC_RAG_BIKECOL");
		k = e ? (float)atof(e) : 0.8f;
		if (k < 0.1f) k = 0.1f;
	}
	return v && v->IsBike() ? k : 1.0f;
}

// ...and only where the rider is. The fat part of the envelope is the SEAT half - the nine
// spheres over saddle, tank and bars that close around him; the wheels and the bottom of the
// frame are simply the machine, and they are what a corpse comes to rest ON. Taking those in
// too is what made a body sink into a bike lying on its side, seen in play on 2026-08-05.
// The split is the model's own mid-height, so it follows a toppled machine round with it.
static float bikeSphereRadius(CVehicle *v, CColModel *col, int j)
{
	float r = col->spheres[j].radius;
	if (!v || !v->IsBike())
		return r;
	float mid = (col->boundingBox.min.z + col->boundingBox.max.z) * 0.5f;
	return col->spheres[j].center.z > mid ? r * bikeColScale(v) : r;
}

static void updateVehicles(float dt)
{
	// REVC_RAG_NOVEHS: no vehicle proxies at all. The A/B lever that found the birth overlap —
	// a rider seeded at 5.7 m/s that ends up 2 cm from where it spawned has had that velocity
	// taken from it by something, and this says what.
	static int noVehs = -1;
	if (noVehs < 0) noVehs = getenv("REVC_RAG_NOVEHS") != nil ? 1 : 0;
	if (noVehs) {
		while (sNumVehs > 0) {
			Rag_RemoveBody(sWorld, sVehs[sNumVehs - 1].body);
			sNumVehs--;
		}
		return;
	}
	// Which cars are near a ragdoll right now?
	CVehicle *want[24];
	int nWant = 0;
	int n = CPools::GetVehiclePool()->GetSize();
	for (int i = 0; i < n && nWant < 24; i++) {
		CVehicle *v = CPools::GetVehiclePool()->GetSlot(i);
		if (!v || !v->GetColModel())
			continue;
		for (int j = 0; j < sNumStates; j++) {
			if ((v->GetPosition() - sStates[j].ped->GetPosition()).MagnitudeSqr() < kVehRange * kVehRange) {
				want[nWant++] = v;
				break;
			}
		}
	}

	// Drop the ones that went away (deleted, drove off, or came back as another model).
	for (int i = 0; i < sNumVehs; ) {
		bool keep = false;
		for (int j = 0; j < nWant; j++)
			if (want[j] == sVehs[i].veh && want[j]->GetModelIndex() == sVehs[i].mi) { keep = true; break; }
		if (keep)
			i++;
		else {
			Rag_RemoveBody(sWorld, sVehs[i].body);
			sVehs[i] = sVehs[--sNumVehs];   // swap-remove
		}
	}

	static int vf = 0;
	bool trace = getenv("REVC_RAGDOLL_TRACE") && (vf++ % 30) == 0;
	for (int j = 0; j < nWant; j++) {
		CVehicle *v = want[j];
		if (trace)
			printf("[RagVeh] mi %d at %.1f %.1f %.1f speed %.2f %.2f %.2f status %d\n",
			       v->GetModelIndex(), v->GetPosition().x, v->GetPosition().y, v->GetPosition().z,
			       v->m_vecMoveSpeed.x, v->m_vecMoveSpeed.y, v->m_vecMoveSpeed.z, v->GetStatus());
		VehState *st = 0;
		for (int i = 0; i < sNumVehs; i++)
			if (sVehs[i].veh == v) { st = &sVehs[i]; break; }

		float xf[12];
		entToXform(v, xf);
		if (st) {
			Rag_MoveKinematic(sWorld, st->body, xf, dt);
			continue;
		}
		if (sNumVehs >= 24)
			continue;
		st = &sVehs[sNumVehs++];
		st->veh = v;
		st->mi = v->GetModelIndex();
		// VC cars carry their collision as ~16-20 spheres (0 boxes), so a compound of those
		// spheres is the real silhouette: a corpse can go under the body and between the
		// wheels, where one bounding box was solid roof-to-ground. Fall back to the box for
		// anything that somehow has too few spheres.
		CColModel *col = v->GetColModel();
		enum { kMaxSph = 48, kMaxBox = 16, kMaxTri = 64 };
		int ns = col->numSpheres < kMaxSph ? col->numSpheres : kMaxSph;
		int nb = col->numBoxes < kMaxBox ? col->numBoxes : kMaxBox;
		int nt = col->numTriangles < kMaxTri ? col->numTriangles : kMaxTri;
		if (ns >= 2 || nb > 0 || nt > 0) {
			float sph[kMaxSph * 4];
			for (int i = 0; i < ns; i++) {
				const CVector &c = col->spheres[i].center;
				sph[i*4+0] = c.x; sph[i*4+1] = c.y; sph[i*4+2] = c.z;
				sph[i*4+3] = bikeSphereRadius(v, col, i);
			}
			// The flat panels, which the sphere compound has no way to express: a car's roof
			// and screen pillars are triangles, and without them a corpse dropped on the roof
			// falls into the cabin and out onto the road.
			float box[kMaxBox * 6];
			for (int i = 0; i < nb; i++) {
				CVector c = (col->boxes[i].min + col->boxes[i].max) * 0.5f;
				CVector h = (col->boxes[i].max - col->boxes[i].min) * 0.5f;
				box[i*6+0] = c.x; box[i*6+1] = c.y; box[i*6+2] = c.z;
				box[i*6+3] = h.x; box[i*6+4] = h.y; box[i*6+5] = h.z;
			}
			float tri[kMaxTri * 9];
			for (int i = 0; i < nt; i++) {
				const CColTriangle &t = col->triangles[i];
				const int idx[3] = { t.a, t.b, t.c };
				for (int k = 0; k < 3; k++) {
					CVector p = col->vertices[idx[k]].Get();
					tri[i*9 + k*3 + 0] = p.x;
					tri[i*9 + k*3 + 1] = p.y;
					tri[i*9 + k*3 + 2] = p.z;
				}
			}
			st->body = Rag_AddKinematicColAt(sWorld, xf, sph, ns, box, nb, tri, nt);
		} else {
			CVector lo = col->boundingBox.min, hi = col->boundingBox.max;
			CVector half = (hi - lo) * 0.5f, centre = (hi + lo) * 0.5f;
			float h[3], c[3];
			vecToFloats(half, h);
			vecToFloats(centre, c);
			st->body = Rag_AddKinematicBoxAt(sWorld, xf, h, c);
		}
		if (getenv("REVC_RAGDOLL_TRACE")) {
			printf("[RagVeh] proxy for mi %d at %.1f %.1f %.1f (%d tracked)"
			       " | colmodel: %d boxes %d spheres %d tris -> %s\n",
			       st->mi, xf[9], xf[10], xf[11], sNumVehs,
			       col->numBoxes, col->numSpheres, col->numTriangles,
			       (ns >= 2 || nb > 0 || nt > 0) ? "compound" : "box");
			if (getenv("REVC_PROBE_VEHCOL"))
				for (int i = 0; i < ns; i++)
					printf("[RagVeh]   sphere %2d centre %6.2f %6.2f %6.2f r %.2f\n", i,
					       col->spheres[i].center.x, col->spheres[i].center.y,
					       col->spheres[i].center.z, col->spheres[i].radius);
			fflush(stdout);
		}
	}
}

// Kinematic box proxies for LIVING peds near a ragdoll (mirrors updateVehicles). Dead peds
// are excluded — they are the corpses themselves, driven by the ragdoll, not obstacles.
static void updatePedProxies(float dt)
{
	CPed *want[16];
	int nWant = 0;
	int n = CPools::GetPedPool()->GetSize();
	for (int i = 0; i < n && nWant < 16; i++) {
		CPed *p = CPools::GetPedPool()->GetSlot(i);
		if (!p || p->DyingOrDead() || !p->GetColModel())
			continue;
		// A ped that is ITSELF ragdolling (M10: a living knockdown) is not an obstacle —
		// it's a corpse-in-progress driven by its own ragdoll. Give it a kinematic proxy
		// and the proxy box chases its own pelvis every frame and shoves the ragdoll,
		// a feedback loop that rockets the body across the map. Never proxy a ragdoll.
		if (findState(p))
			continue;
		// Only proxy a ped that's essentially STILL. A standing ped should stop a corpse
		// from passing through it, but a walking one dragged corpses along on its kinematic
		// box (the player, worst of all) — so a moving ped gets no proxy and simply passes
		// through. Vehicles still drag by design (that's the car-carries-a-body case).
		if (p->m_vecMoveSpeed.MagnitudeSqr() > 0.0004f)   // ~0.02 units, below a walk
			continue;
		for (int j = 0; j < sNumStates; j++) {
			if ((p->GetPosition() - sStates[j].ped->GetPosition()).MagnitudeSqr() < kPedRange * kPedRange) {
				want[nWant++] = p;
				break;
			}
		}
	}

	// Drop proxies whose ped walked away or died (a dead one becomes a ragdoll instead).
	for (int i = 0; i < sNumPedProxies; ) {
		bool keep = false;
		for (int j = 0; j < nWant; j++)
			if (want[j] == sPedProxies[i].ped && want[j]->GetModelIndex() == sPedProxies[i].mi) { keep = true; break; }
		if (keep)
			i++;
		else {
			Rag_RemoveBody(sWorld, sPedProxies[i].body);
			sPedProxies[i] = sPedProxies[--sNumPedProxies];   // swap-remove
		}
	}

	for (int j = 0; j < nWant; j++) {
		CPed *p = want[j];
		float xf[12];
		entToXform(p, xf);
		PedProxy *st = 0;
		for (int i = 0; i < sNumPedProxies; i++)
			if (sPedProxies[i].ped == p) { st = &sPedProxies[i]; break; }
		if (st) {
			// MoveKinematic derives velocity from the move, so a walking ped nudges a corpse.
			Rag_MoveKinematic(sWorld, st->body, xf, dt);
			continue;
		}
		if (sNumPedProxies >= 16)
			continue;
		// ponytail: a standing ped is a thin vertical box from its col bounds. Cruder than a
		// capsule, but a one-way proxy a corpse only bumps into — swap for a capsule (needs a
		// Rag_AddKinematicCapsuleAt wrapper) only if bodies catch on the box corners.
		CColModel *col = p->GetColModel();
		CVector lo = col->boundingBox.min, hi = col->boundingBox.max;
		CVector half = (hi - lo) * 0.5f, centre = (hi + lo) * 0.5f;
		float h[3], c[3];
		vecToFloats(half, h);
		vecToFloats(centre, c);
		st = &sPedProxies[sNumPedProxies++];
		st->ped = p;
		st->mi = p->GetModelIndex();
		st->body = Rag_AddKinematicBoxAt(sWorld, xf, h, c);
		if (getenv("REVC_RAGDOLL_TRACE")) {
			printf("[RagPed] proxy for mi %d at %.1f %.1f %.1f, half %.1f %.1f %.1f (%d tracked)\n",
			       p->GetModelIndex(), xf[9], xf[10], xf[11], half.x, half.y, half.z, sNumPedProxies);
			fflush(stdout);
		}
	}
}

// One physics step per FRAME, not per ragdolling ped. CPed::Render runs per ped, so the
// old step-in-render ran the world N times a frame for N corpses — every 4-ped test was
// simulating at 4x speed. Vehicle proxies make this matter twice over: MoveKinematic
// derives a car's velocity from dt, so a wrong dt throws corpses at the wrong speed.
// Water. VC has no collision for it (the ground ray only scans buildings), so without
// this a corpse falls through the sea to the bottom of the world. Buoyancy is an impulse
// per step, so it goes inside the substep loop with that substep's dt.
// Scale on the wave's slope: 1 is the surface as the engine draws it, 0 a flat plane (the
// pre-tilt behaviour, and the control side of any A/B on this).
static float waveTilt()
{
	static float v = -1.0f;
	if (v < 0.0f) {
		const char *e = getenv("REVC_RAG_WAVETILT");
		v = e ? (float)atof(e) : 1.0f;
	}
	return v;
}

// The spray where a body broke the surface, made the same way the game makes it for a LIVING
// ped falling into water (`CPed::ProcessBuoyancy`, Ped.cpp): a POBJECT_PED_WATER_SPLASH
// emitter object plus SOUND_SPLASH. It sheds a ring of CAR_SPLASH and RUBBER_SMOKE over
// several frames by itself, so the splash looks exactly like the vanilla one.
//
// The vanilla path never reaches a ragdolled corpse: everything there hangs off the entity's
// `m_vecMoveSpeed.z`, and under the ragdoll that is not the body's motion but what the sync
// wrote back.
//
// The colour is their formula, typo included (g is taken from Blue, b from Green): one and
// the same splash must not come in two different shades within one game.
static void splashAt(CPed *ped, const CVector &pos, float speed)
{
	CRGBA color;
	color.r = (0.5f * CTimeCycle::GetDirectionalRed()   + CTimeCycle::GetAmbientRed())   * 127.5f;
	color.g = (0.5f * CTimeCycle::GetDirectionalBlue()  + CTimeCycle::GetAmbientBlue())  * 127.5f;
	color.b = (0.5f * CTimeCycle::GetDirectionalGreen() + CTimeCycle::GetAmbientGreen()) * 127.5f;
	color.a = CGeneral::GetRandomNumberInRange(48.0f, 96.0f);

	// The one thing added to vanilla: the emitter lives longer the faster the body came down.
	// The game always uses 200 ms, but there it is a running ped entering the water; a corpse
	// off a bridge hits harder and its column should hold longer. A two-metre free fall is
	// ~6 m/s.
	uint32 life = 150 + (uint32)(Clamp((speed - 1.5f) / 10.0f, 0.0f, 1.0f) * 250.0f);

	CParticleObject::AddObject(POBJECT_PED_WATER_SPLASH, pos, CVector(0.0f, 0.0f, 0.1f),
	                           0.0f, life, color, true);
	if (ped)
		DMAudio.PlayOneShot(ped->m_audioEntityId, SOUND_SPLASH, 0.0f);
}

static void applyWater(float dt)
{
	for (int i = 0; i < sNumStates; i++) {
		const CVector &p = sStates[i].ped->GetPosition();
		float waterZ;
		// WITH waves — the same query the game's own floaters use (Floater.cpp), so a
		// corpse rides the swell a car parked in the shallows is already bobbing on.
		// The wave is analytic (a sin over the 32m sector plus a phase off the clock,
		// amplitude WindClipped*0.4+0.2), so it costs no more than the flat level.
		// bDontCheckZ = true: ignores z, purely "is there water at this x/y, and at what
		// height" — the 3m clearance below is ours and stays ours.
		if (!CWaterLevel::GetWaterLevel(p.x, p.y, p.z, &waterZ, true))
			continue;
		if (p.z - 3.0f > waterZ)
			continue;   // well clear above it
		// The slope of the surface under the body, so the corpse LEANS on a crest instead of
		// riding it flat. Measured by central difference on the very same query rather than
		// by re-deriving the sine here — that copy would go stale the day the engine's wave
		// changes, and this costs four array lookups. A metre against a 32m wavelength puts
		// the difference within a percent of the true gradient.
		const float h = 1.0f;
		float za, zb, dzdx = 0.0f, dzdy = 0.0f;
		if (CWaterLevel::GetWaterLevel(p.x + h, p.y, p.z, &za, true)
		 && CWaterLevel::GetWaterLevel(p.x - h, p.y, p.z, &zb, true))
			dzdx = (za - zb) / (2.0f * h);
		if (CWaterLevel::GetWaterLevel(p.x, p.y + h, p.z, &za, true)
		 && CWaterLevel::GetWaterLevel(p.x, p.y - h, p.z, &zb, true))
			dzdy = (za - zb) / (2.0f * h);
		float tilt = waveTilt();
		dzdx *= tilt;
		dzdy *= tilt;
		// The wave itself cannot exceed amplitude*k = 0.6 * TWOPI/32 = 0.12 per axis. Past
		// that the difference has straddled two water blocks sitting at different heights,
		// and that step would read as a wall of water leaning the corpse on its ear.
		const float maxSlope = 0.15f;
		dzdx = Clamp(dzdx, -maxSlope, maxSlope);
		dzdy = Clamp(dzdy, -maxSlope, maxSlope);
		// The plane is only the surface NEAR where the gradient was taken, so it is anchored
		// at the body, not at the world origin the flat one could get away with.
		float pos[3] = { p.x, p.y, waterZ };
		float normal[3] = { -dzdx, -dzdy, 1.0f };
		// >1 floats: a corpse rides the surface, as vanilla's dead peds do.
		Rag_ApplyBuoyancy(sWorld, sStates[i].rag, pos, normal, 1.15f, 0.5f, 0.01f, dt);

		// The splash. Tested PER BODY, not at the pelvis: a corpse falls however it falls, and
		// what breaks the surface first is usually a leg or the head — spray from the middle of
		// the torso would read as unattached to the picture. The water level is the one taken
		// at the pelvis: over the x/y span of a human body the wave height differs by less
		// than a centimetre.
		RagState &st = sStates[i];
		// A speed threshold alone is not enough: a corpse riding the swell keeps its limbs at
		// the waterline, and they cross it back and forth every frame — while a dangling arm
		// easily does a metre a second. So what counts is not a crossing but a FALL: the bone
		// has to have risen a noticeable height above the water before it comes back in.
		const float kFallHeight = 0.4f;   // above the crest (amplitude up to 0.6, but the body rides it)
		const uint32 kSplashGap = 600;    // ms between one corpse's splashes: the game makes one per ped
		bool splashed = st.lastSplashTime != 0
			&& CTimer::GetTimeInMilliseconds() - st.lastSplashTime < kSplashGap;
		for (int b = 0; b < kN; b++) {
			float xf[12];
			Rag_GetRagdollBone(sWorld, st.rag, b, xf);
			CVector bp(xf[9], xf[10], xf[11]);
			float height = bp.z - waterZ;
			if (height > 0.0f) {
				// Above the water: remember how high it got. Cleared on entry, so the next splash
				// demands a fresh climb rather than the leftovers of the last one.
				if (height > st.airPeak[b])
					st.airPeak[b] = height;
				continue;
			}
			float peak = st.airPeak[b];
			st.airPeak[b] = 0.0f;
			if (splashed || peak < kFallHeight)
				continue;
			float v[3];
			Rag_GetRagdollBoneVelocity(sWorld, st.rag, b, v);
			float speed = -v[2];
			if (speed < 1.0f)
				continue;
			CVector at(bp.x, bp.y, waterZ);
			splashAt(st.ped, at, speed);
			if (getenv("REVC_RAGDOLL_TRACE"))
				printf("[Splash] seq=%u bone=%d at=(%.1f %.1f %.1f) v=%.1f peak=%.2f\n",
				       st.seq, b, at.x, at.y, at.z, speed, peak);
			st.lastSplashTime = CTimer::GetTimeInMilliseconds();
			splashed = true;
		}
	}
}

// Below this a corpse is out of the world, not merely falling. Deliberately absolute rather
// than relative to where the ped died: "dropped N metres below its death spot" would fire on a
// body rolling off a roof, which is a legitimate long fall and must be left alone. Vice City's
// ground never goes under sea level, so nothing legitimate is down here. REVC_RAG_WORLDBOTTOM
// overrides — raise it above the terrain to exercise the recovery path on demand.
static float worldBottomZ() {
	static float v = 1.0e9f;
	if (v > 1.0e8f) {
		const char *e = getenv("REVC_RAG_WORLDBOTTOM");
		v = e ? (float)atof(e) : -50.0f;
	}
	return v;
}

// A corpse holds collision for the sectors around it. Anything that carries a body — a car
// bumper does ~23m — walks it out of those sectors and, past them, into a world with no
// collision. When the pelvis crosses into a new sector, reconcile its tile refs (acquire the
// sectors it entered, release the ones it left). No work at all while it stays put — the
// common case, since a settled corpse never changes sector — so this is now nearly free.
static void refreshBubbles()
{
	for (int i = 0; i < sNumStates; i++) {
		RagState *s = &sStates[i];
		float x[12];
		Rag_GetRagdollBone(sWorld, s->rag, 0, x);
		if (!isfinite(x[9]) || !isfinite(x[10]) || !isfinite(x[11]))
			continue;
		// Remember where it last had floor under it, and catch it if it leaves the world. A
		// corpse can slide into a sector that cooks to nothing (0 tris, 0 spheres — those
		// exist), where the one-shot 6x6 fallback patch no longer reaches and the game's own
		// ground query is blind too; measured in play, one ran z 9.94 -> -96 and kept going.
		// Papering the map with planes would be the wrong fix; putting the ped back on the
		// last ground it had and handing it to the game is vanilla-shaped and costs nothing.
		if (x[11] > worldBottomZ())
			s->lastGoodPos = CVector(x[9], x[10], x[11]);
		if (x[11] < worldBottomZ()) {
			CPed *fallen = s->ped;
			CVector back = s->lastGoodPos;
			if (getenv("REVC_RAGDOLL_TRACE")) {
				printf("[Rag] ped mi %d left the world (z %.1f) — back to %.1f %.1f %.1f\n",
				       fallen->GetModelIndex(), x[11], back.x, back.y, back.z);
				fflush(stdout);
			}
			RagdollDriver_Remove(fallen);   // swap-remove: slot i now holds a different corpse
			fallen->SetPosition(back);
			i--;
			continue;
		}
		int32 cs = (int32)CWorld::GetSectorY(x[10]) * NUMSECTORS_X + (int)CWorld::GetSectorX(x[9]);
		if (cs == s->centerSector)
			continue;   // same sector, tile set unchanged
		s->centerSector = cs;
		updateCorpseTiles(s, x[9], x[10], x[11]);
		if (getenv("REVC_RAGDOLL_TRACE")) {
			printf("[RagTile] corpse crossed into sector %d,%d — tiles reconciled\n",
			       (int)CWorld::GetSectorX(x[9]), (int)CWorld::GetSectorY(x[10]));
			fflush(stdout);
		}
	}
}

static float sAccum = 0.0f;
// How far the frame being drawn sits between the last two solver states, 0..1. Written by
// stepWorld on EVERY frame - including the ones that run no step at all, which is the whole
// reason it exists - and read by driveState. See the interpolation note in stepWorld.
static float sInterpAlpha = 1.0f;

// Machine-readable snapshot of every live ragdoll (REVC_RAGREPORT). Reports BONE positions,
// not the entity's — the entity is the pelvis but the distinction burned a lot of debug time
// this session. Per ragdoll: pelvis world pos, height above the game's ground, the joint0-1
// stretch vs its spawn length (mesh tearing), and `spread` = the farthest driven bone from
// the pelvis (a torn or exploded ragdoll flings a bone far; a settled body sits ~1m).
// REVC_RAGENTPOS: report where the game-side entity is, alongside the body.
static bool entDrift(void)
{
	static int on = -1;
	if (on < 0) on = getenv("REVC_RAGENTPOS") != nil ? 1 : 0;
	return on != 0;
}

static void ragReport()
{
	printf("[RagReport] BEGIN frame=%u live=%d created=%u\n",
	       CTimer::GetFrameCounter(), sNumStates, sNextSeq);
	int healthy = 0, torn = 0, fell = 0;
	for (int j = 0; j < sNumStates; j++) {
		RagState *s = &sStates[j];
		float pel[12];
		Rag_GetRagdollBone(sWorld, s->rag, 0, pel);
		CVector p(pel[9], pel[10], pel[11]);
		bool found = false;
		float gz = CWorld::FindGroundZFor3DCoord(p.x, p.y, p.z + 1.0f, &found);
		float above = found ? p.z - gz : -999.0f;
		float spread = 0.0f, joint01 = 0.0f, headUp = 0.0f;
		for (int i = 1; i < kN; i++) {
			float b[12];
			Rag_GetRagdollBone(sWorld, s->rag, i, b);
			float d = CVector(b[9] - p.x, b[10] - p.y, b[11] - p.z).Magnitude();
			if (d > spread) spread = d;
			if (i == 1) joint01 = d;
			// How far the head sits ABOVE the pelvis. This is the posture, and it is the number
			// the report used to lack: a corpse lying on the ground carries its head within
			// ~0.2 m of its pelvis, one left standing (the bike wedge: propped upright inside
			// the machine's collision) carries it 0.5-0.7 m up, and both look "healthy" by
			// height, spread and joint stretch alone.
			if (i == kHeadBody) headUp = b[11] - p.z;
		}
		// Judged on SPREAD, not on joint01 against the spawn pose. Measured over 377 corpses of
		// real play: a healthy one spreads 0.5-1.1 and the one genuine tear spread 10.92, while
		// the joint01 test flagged two healthy corpses — its threshold is relative to a spawn
		// value that ranges 0.09-0.31 depending on the pose the ped died in, so a ped that dies
		// compressed trips it merely by relaxing to its natural length.
		bool isTorn = spread > 2.0f || s->spawnJoint01 < 0.05f;   // coincident bones = degenerate
		// Only a body actually below the world. `above` is the height over the GAME's ground
		// query, and that query is blind in places (three corpses lay perfectly still in one
		// such spot, flagged FELL on every tick forever). A real fall-through keeps going and
		// crosses this within a couple of ticks — the one seen in play reached -96 m.
		bool isFell = p.z < -100.0f;
		if (isFell) fell++; else if (isTorn) torn++; else healthy++;
		// Water level under the pelvis, when there is any: the buoyancy assertion is
		// pelvis-z against THIS number, since over open sea the ground query above
		// finds nothing and `above` reads -999.
		char waterBuf[48] = "";	// %.2f of a garbage float can print 40+ chars
		float waterZ;
		// Waves included, matching applyWater: the check is pelvis-vs-surface, and reporting
		// a flat surface against a body floating on a wavy one adds the whole wave amplitude
		// (up to 0.6m) to a difference the water case allows 0.7m of.
		if (CWaterLevel::GetWaterLevel(p.x, p.y, p.z, &waterZ, true))
			sprintf(waterBuf, " water=%.2f", waterZ);
		printf("[RagReport] seq=%u mi=%d pos=%.2f %.2f %.2f above=%.2f headup=%.2f"
		       " joint01=%.3f/%.3f spread=%.2f%s%s%s\n",
		       s->seq, s->ped->GetModelIndex(), p.x, p.y, p.z, above, headUp,
		       joint01, s->spawnJoint01, spread, waterBuf, isTorn ? " TORN" : "", isFell ? " FELL" : "");
		// How far the game-side ENTITY has drifted from the body. A separate line, on purpose:
		// the one above is parsed by tests/ragdoll_test.py and inserting a field into the
		// middle of it silently emptied thirteen checks. Off by default - this is the number
		// that found the drift, not one worth printing for every corpse forever.
		if (entDrift()) {
			CVector ent = s->ped->GetPosition();
			printf("[RagReport]   seq=%u entd=%.2f ent=%.2f %.2f %.2f\n",
			       s->seq, (ent - p).Magnitude(), ent.x, ent.y, ent.z);
		}
	}
	printf("[RagReport] SUMMARY healthy=%d torn=%d fell=%d\n", healthy, torn, fell);
	printf("[RagReport] END\n");
	fflush(stdout);
}

static void stepWorld()
{
	// No physics world until the first ragdoll creates one, and now that this is called every
	// frame rather than off a live ragdoll's render, that is the normal state of the game.
	if (!sWorld)
		return;

	static uint32 lastFrame = 0xFFFFFFFF;
	if (CTimer::GetFrameCounter() == lastFrame)
		return;
	lastFrame = CTimer::GetFrameCounter();

	// A destroyed ragdoll's broadphase nodes come back only on a tree REBUILD, and Jolt skips
	// that rebuild for any tree holding no bodies right now - so bodies that come and go leak
	// nodes until the pool runs dry and Jolt aborts (see Rag_ReclaimBroadphase).
	//
	// Counted, not keyed on the world going empty: that was the first attempt and it never
	// fired, because a scenario that churns corpses always has one alive at this point in the
	// frame. A count catches it either way. 32 is low enough to stay far from the pool and high
	// enough that the rebuild - a few hundred bodies at the very most - disappears into the
	// frame; ordinary play reaches it every few minutes.
	if (sDeadSinceReclaim >= 32) {
		sDeadSinceReclaim = 0;
		Rag_ReclaimBroadphase(sWorld);
	}

	// VC time step: 1.0 == 1/50 s.
	float frameDt = CTimer::GetTimeStep() * 0.02f;
	if (frameDt < 0.001f)
		return;   // paused

	// FIXED 1/60 steps, however fast the game is running. Stepping by the frame time
	// instead makes the corpse's pose depend on the frame rate: at 20 fps (which is what
	// WSLg gives with four of them on screen) a 1/20 step is far too coarse for the
	// solver, the joints sag under it, and the body settles in a folded heap that the
	// same tuning sprawls out flat at 1/60. Catch up over several steps, but cap the
	// backlog: after a streaming hitch, run slow rather than explode.
	// The game itself is locked to 30 (RsGlobal.maxFPS, skeleton.cpp) and stays there —
	// this is the SOLVER's step, not the game's, and the two don't have to match. Bigger
	// steps visibly sag the joints (see the 1/20 vs 1/60 comparison). REVC_RAGDOLL_HZ
	// overrides it for comparing.
	static float kStep = 0.0f;
	if (kStep == 0.0f) {
		const char *hz = getenv("REVC_RAGDOLL_HZ");
		float f = hz ? (float)atof(hz) : 60.0f;
		if (f < 10.0f || f > 240.0f) f = 60.0f;
		kStep = 1.0f / f;
	}
	sAccum += frameDt;
	int steps = (int)(sAccum / kStep);
	// RENDER INTERPOLATION (the other half of Fiedler's fixed timestep, next to the clamp
	// below). A fixed 1/60 solver under a 30 fps game normally runs exactly 2 steps every
	// frame, so the drawn pose is always fresh and nobody notices that it is quantised. Slow
	// the game down and it stops being true: adrenaline sets a 1/3 time scale
	// (CPlayerPed::ProcessControl), CTimer scales the step by it, and the frame then advances
	// 11 ms of game time against a 16.7 ms solver step - so the pattern becomes 0, 1, 1, 0,
	// 1, 1. On the 0-step frames the corpse was written the SAME pose it already had and the
	// motion came out in visible jerks, worst exactly where the player is watching in
	// slow motion. Script slowdowns (Script2.cpp) and any frame rate above 60 land in the
	// same hole.
	// So remember what the pose was before the last step and draw between the two: alpha is
	// the accumulator's leftover, which keeps rising on the frames that run no step. The
	// price is that the picture is up to one step (16.7 ms) behind the solver.
	if (steps <= 0) {
		sInterpAlpha = Min(sAccum / kStep, 1.0f);
		return;
	}
	// Spiral-of-death clamp (Fiedler's "Fix Your Timestep"): a slow frame accumulates backlog,
	// and running MORE catch-up substeps then makes the frame slower still — a feedback spiral.
	// It bit hard on a mass knockdown: a tight pile of falling ragdolls made the solver step ~55ms
	// (16 fps), which pushed steps to the old cap of 4, doubling the solver work and deepening the
	// drop. Cap at 2: at 30 fps the frame already needs exactly 2 (kStep 1/60), so normal play is
	// unchanged, but a spike no longer amplifies itself — it recovers instead of spiralling. The
	// lost catch-up during a spike is a fraction of a second of slightly-behind physics, invisible
	// in the chaos. REVC_RAG_MAXSTEPS tunes it (2 default; 1 = hardest clamp, 4 = old behaviour).
	static int maxSteps = 0;
	if (maxSteps == 0) { const char *e = getenv("REVC_RAG_MAXSTEPS"); maxSteps = e ? atoi(e) : 2; if (maxSteps < 1) maxSteps = 2; }
	if (steps > maxSteps)
		steps = maxSteps;    // drop the rest of the backlog below
	float total = steps * kStep;
	sAccum -= total;
	if (sAccum > 0.25f)
		sAccum = 0.0f;
	// Clamped because the maxSteps clamp above can leave a whole step or more in the
	// accumulator; there is nothing beyond the newest state to interpolate towards.
	sInterpAlpha = Min(sAccum / kStep, 1.0f);

	// Vehicles get the whole span at once: MoveKinematic sets velocity = delta/total, and
	// the substeps then integrate exactly that delta over `total`.
	// Step timing: PC gates on REVC_RAGDOLL_TRACE. Android has no env (harness is glfw-only), so
	// the on-device perf log (logcat "reVC-RagPerf") is a COMPILE opt-in — build with
	// -DREVC_RAG_PERFLOG when measuring the phone; OFF by default so normal builds don't spam.
#if defined ANDROID && defined REVC_RAG_PERFLOG
	bool trace = sNumStates > 0;
#elif defined ANDROID
	bool trace = false;
#else
	bool trace = getenv("REVC_RAGDOLL_TRACE") != nullptr;
#endif
	std::chrono::steady_clock::time_point t0;
	if (trace)
		t0 = std::chrono::steady_clock::now();
	refreshBubbles();
	updateVehicles(total);
	updatePedProxies(total);

	// Adaptive solver quality under load. A tight pile of many awake bodies (a mass knockdown) is
	// the solver spike; but the common case (a few corpses) must keep full quality. So scale the
	// iteration counts by the AWAKE-body count: full 10/2 until a threshold, then drop toward 4/1.
	// Settled corpses sleep (don't count), so this only ever kicks in during the chaos of a big
	// simultaneous fall, where softer joints are invisible. Env: REVC_RAG_ADAPT=0 disables;
	// _ADAPT_THRESH (awake bodies to start reducing, default 72 ≈ 3 ragdolls); the full tier
	// follows REVC_RAG_VSTEPS/PSTEPS (10/2), the reduced tier REVC_RAG_ADAPT_VSTEPS/PSTEPS (4/1).
	{
		static int on = -1, thresh = 0, fullV = 0, fullP = -1, redV = 0, redP = -1;
		if (on < 0) {
			on     = getenv("REVC_RAG_ADAPT") ? atoi(getenv("REVC_RAG_ADAPT")) != 0 : 1;
			thresh = getenv("REVC_RAG_ADAPT_THRESH") ? atoi(getenv("REVC_RAG_ADAPT_THRESH")) : 72;
			fullV  = getenv("REVC_RAG_VSTEPS") ? atoi(getenv("REVC_RAG_VSTEPS")) : 10;
			fullP  = getenv("REVC_RAG_PSTEPS") ? atoi(getenv("REVC_RAG_PSTEPS")) : 2;
			redV   = getenv("REVC_RAG_ADAPT_VSTEPS") ? atoi(getenv("REVC_RAG_ADAPT_VSTEPS")) : 4;
			redP   = getenv("REVC_RAG_ADAPT_PSTEPS") ? atoi(getenv("REVC_RAG_ADAPT_PSTEPS")) : 1;
			if (thresh < 1) thresh = 72;
		}
		if (on) {
			static bool reduced = false;
			int active = Rag_NumActiveBodies(sWorld);
			// Hysteresis so it doesn't flip every frame at the boundary: enter reduced above the
			// threshold, leave it below half.
			bool want = active > thresh ? true : (active < thresh / 2 ? false : reduced);
			if (want != reduced) {
				reduced = want;
				Rag_SetSolverSteps(sWorld, reduced ? redV : fullV, reduced ? redP : fullP);
			}
		}
	}

	// Joint-friction ramp — the other half of the inherited limb velocity, and the half that
	// makes it visible at all. The resting friction (up to 45 N m against a ~3 kg limb) brakes
	// an arriving limb in ~2 solver steps: seeded 0.96 m/s at the calf read 0.32 one frame later,
	// which is why the first version of this was indistinguishable from no seed on screen. So for
	// the first frames of a corpse's life the joints start slack and stiffen to their tuned
	// values. Physically it is the right way round: that friction stands for tissue resisting
	// motion from rest, and a limb that was already swinging when the ped died has no such
	// resistance to overcome. Ramped, not switched, so nothing pops when it reaches full.
	// REVC_RAG_LIMPFRAMES=0 disables (joints tuned from step one), _LIMPSCALE sets the start.
	{
		static int limpFrames = -1;
		static float limpScale = -1.0f;
		if (limpFrames < 0) {
			const char *e = getenv("REVC_RAG_LIMPFRAMES");
			limpFrames = e ? atoi(e) : 6;
			if (limpFrames < 0) limpFrames = 6;
			const char *s = getenv("REVC_RAG_LIMPSCALE");
			limpScale = s ? (float)atof(s) : 0.15f;
			if (limpScale < 0.0f) limpScale = 0.0f;
			if (limpScale > 1.0f) limpScale = 1.0f;
		}
		// Latched on `limpDone` rather than on age alone. This runs only from stepWorld, which
		// only runs when some ragdolling ped RENDERS — so a corpse that goes off-camera right
		// after it spawns is not ticked at all, and an age test would find it already past the
		// window when it comes back and never restore its friction. It would then spend the rest
		// of its life at limpScale, folding up exactly the way the tuned friction exists to
		// prevent. The latch makes the last write full friction whenever the corpse resurfaces.
		if (limpFrames > 0)
			for (int i = 0; i < sNumStates; i++) {
				if (sStates[i].limpDone)
					continue;
				uint32 age = CTimer::GetFrameCounter() - sStates[i].spawnFrame;
				float t = age >= (uint32)limpFrames ? 1.0f : (float)age / (float)limpFrames;
				Rag_SetRagdollJointFrictionScale(sWorld, sStates[i].rag,
				                                 limpScale + (1.0f - limpScale) * t);
				if (t >= 1.0f)
					sStates[i].limpDone = true;
			}
	}

	for (int i = 0; i < steps; i++) {
		// The "before" half of the interpolation, and it belongs before the LAST step
		// rather than before the loop: alpha measures a single step's worth of leftover,
		// so the pair being blended has to be one step apart. Snapshotting once for a
		// whole frame instead would blend across all of its steps and hold the drawn pose
		// a full frame behind the solver at normal speed, where the bug being fixed is not
		// even present. Taken here rather than at the end of the previous frame because a
		// ragdoll can be created in between, and one whose earlier pose was never captured
		// must draw its current one rather than blend with whatever the array held.
		if (i == steps - 1)
			for (int j = 0; j < sNumStates; j++) {
				RagState *s = &sStates[j];
				for (int b = 0; b < kN; b++)
					Rag_GetRagdollBone(sWorld, s->rag, b, s->prevBones[b]);
				s->hasPrev = true;
			}
		applyWater(kStep);
		Rag_Step(sWorld, kStep);
	}
	if (trace) {
		double ms = std::chrono::duration<double, std::milli>(
			std::chrono::steady_clock::now() - t0).count();
		static int df = 0;
		static int every = 0;
		if (every == 0) { const char *e = getenv("REVC_RAGSTEP_EVERY"); every = e ? atoi(e) : 30; if (every < 1) every = 30; }
		if ((df++ % every) == 0) {
			// M6 baseline: ms is the whole step (bubble refresh + vehicles + N solves),
			// the number M11 has to beat. Reported against the live ragdoll count.
#if defined ANDROID
			__android_log_print(ANDROID_LOG_DEBUG, "reVC-RagPerf",
			       "[RagStep] %d ragdolls, step %.2f ms, frame %.4f (%.1f fps)",
			       sNumStates, ms, frameDt, 1.0f / frameDt);
#else
			printf("[RagStep] %d ragdolls, step %.2f ms, frame %.4f (%.1f fps) -> %d x 1/%.0f\n",
			       sNumStates, ms, frameDt, 1.0f / frameDt, steps, 1.0f / kStep);
			fflush(stdout);
#endif
		}
	}

	// Structured per-ragdoll snapshot, throttled, for autonomous debugging.
	// REVC_RAGREPORT_EVERY overrides the 30-frame interval (1 = every frame, to catch a
	// blast/impulse transient that a 30-frame sample settles between).
	if (sNumStates > 0 && getenv("REVC_RAGREPORT")) {
		static int rf = 0;
		static int every = 0;
		if (every == 0) { const char *e = getenv("REVC_RAGREPORT_EVERY"); every = e ? atoi(e) : 30; if (every < 1) every = 30; }
		if ((rf++ % every) == 0)
			ragReport();
	}
}

// Debug camera helper: nearest RAGDOLLING ped to `from`, so the orbit frames wherever a
// ragdoll actually is. Matches by ragdoll state, not death, so it also follows a living
// M10 knockdown (PED_FALL) — the old DyingOrDead-only test lost sight of them the moment
// they slid, and the game then took over off-screen unobserved.
CVector RagdollDriver_NearestDeadPed(const CVector &from, bool &found)
{
	found = false;
	CVector best = from;
	float bestd = 1e18f;
	for (int i = 0; i < sNumStates; i++) {
		CPed *p = sStates[i].ped;
		if (!p) continue;
		float d = (p->GetPosition() - from).MagnitudeSqr();
		if (d < bestd) { bestd = d; best = p->GetPosition(); found = true; }
	}
	if (!found) {
		// No live ragdoll — fall back to any dying/dead ped. Without this the debug
		// camera and a REFUSED ragdoll deadlock each other: a ped that dies off-camera
		// is never rendered, an unrendered ped has no bone pose, no pose means the
		// ragdoll refuses ("degenerate pose") — and the camera keeps pointing at the
		// player because sStates is empty. The water scenario measured ZERO ragdolls
		// for exactly this loop. Aiming the camera at the corpse is what breaks it.
		int n = CPools::GetPedPool()->GetSize();
		for (int i = 0; i < n; i++) {
			CPed *p = CPools::GetPedPool()->GetSlot(i);
			if (!p || p->IsPlayer() || !p->DyingOrDead()) continue;
			float d = (p->GetPosition() - from).MagnitudeSqr();
			if (d < bestd) { bestd = d; best = p->GetPosition(); found = true; }
		}
	}
	return best;
}

static bool finite3(const CVector &v) {
	return isfinite(v.x) && isfinite(v.y) && isfinite(v.z);
}

// Ceiling on a limb's own starting speed, relative to the pelvis. A swinging arm or leg runs
// ~2-5 m/s; past this it isn't animation but a discontinuity — an anim blend pop, a ped moved
// by streaming, or a pool slot reused between two renders. Clamping the RELATIVE part only is
// what makes that safe: a whole-body warp is identical on every bone and cancels itself.
//
// Raised 8 -> 16 on measurement: over 377 corpses of real play it engaged 15 times, all of them
// vehicle impacts, peaking at 21.66 m/s — a ped struck at 78 km/h was keeping under a third of
// the speed its own animation carried. None of those correlated with a tear, so the old value
// was costing look for safety it wasn't buying. REVC_RAG_LIMBCLAMP overrides.
static float limbSpeedClamp() {
	static float v = -1.0f;
	if (v < 0.0f) {
		const char *e = getenv("REVC_RAG_LIMBCLAMP");
		v = e ? (float)atof(e) : 16.0f;
		if (v <= 0.0f) v = 16.0f;
	}
	return v;
}
// And on its spin. The linear clamp alone does not bound this: a bone whose capsule centre sits
// close to its joint (the head, a short limb) turns a violent spin into only a small centre-of-
// mass velocity, so it slips past a speed test untouched. Jolt's own default ceiling (~47 rad/s)
// would catch the worst of it, but relying on another library's default is not a safety net.
// A real limb swing is 10-15 rad/s; 25 leaves headroom and still refuses an anim pop.
static const float kMaxLimbSpin = 25.0f;

// REVC_RAG_LIMBVEL: scale on the animation's limb velocity. 0 = off (the old uniform seed),
// 1 = as animated, >1 exaggerates the flail. A/B lever, same style as the other tuning knobs.
static float animLimbScale()
{
	static float s = -1.0f;
	if (s < 0.0f) {
		const char *e = getenv("REVC_RAG_LIMBVEL");
		s = e ? (float)atof(e) : 1.0f;
		if (s < 0.0f) s = 0.0f;
	}
	return s;
}

// Hand the animation's limb motion to the fresh ragdoll. `seed` is the whole-body velocity
// already applied uniformly, and it stays exactly that for the pelvis: what gets added is each
// limb's motion RELATIVE to the pelvis, both linear and angular.
//
// The reference that gets subtracted is the pelvis's whole RIGID motion, v0 + w0 x (com - com0),
// not just its linear velocity. Subtracting a rigid-body field is the one operation that keeps
// the result admissible to the joints (the joint constraint is linear in (v, omega), and a rigid
// field satisfies it trivially), so the limbs' own articulation survives the first solver step
// while the ped's overall spin is deliberately not inherited — same as before this change.
static void addAnimLimbVelocity(CPed *ped, RagState *s, const CVector &seed, const RagBoneDesc *d)
{
	float scale = animLimbScale();
	if (scale <= 0.0f || !finite3(seed))
		return;
	int32 idx = CPools::GetPedPool()->GetJustIndex(ped);
	if (idx < 0 || idx >= NUMPEDS)
		return;
	const AnimVel *a = &sAnimVel[idx];
	if (!a->valid)
		return;                       // never measured across two live frames — nothing to add

	// Jolt's linear velocity is the CENTRE OF MASS velocity, and a limb's capsule is centred
	// half its length down the limb (RotatedTranslatedShapeSettings in the wrapper), not on the
	// joint the bone matrix sits at. So each bone's origin velocity has to be carried out to
	// that centre through its own spin, or the offset alone reintroduces the mismatch.
	CVector com[kN], vcom[kN];
	for (int i = 0; i < kN; i++) {
		CVector origin(d[i].xform[9], d[i].xform[10], d[i].xform[11]);
		CVector aim(d[i].aim[0], d[i].aim[1], d[i].aim[2]);
		CVector arm = aim * (d[i].length * 0.5f);
		com[i]  = origin + arm;
		vcom[i] = a->vel[i] + CrossProduct(a->omega[i], arm);
	}

	float vel[kN * 3], om[kN * 3];
	float worst = 0.0f;
	for (int i = 0; i < kN; i++) {
		CVector relv = (vcom[i] - (vcom[0] + CrossProduct(a->omega[0], com[i] - com[0]))) * scale;
		CVector relw = (a->omega[i] - a->omega[0]) * scale;
		float mag = relv.Magnitude();
		if (!finite3(relv) || !finite3(relw)) {
			relv = CVector(0.0f, 0.0f, 0.0f);
			relw = CVector(0.0f, 0.0f, 0.0f);
			mag = 0.0f;
		} else {
			if (mag > limbSpeedClamp()) {
				// Scale the spin by the same factor, so a clamped limb stays a consistent rigid
				// motion rather than a fast rotation glued to a slowed translation.
				float k = limbSpeedClamp() / mag;
				relv *= k;
				relw *= k;
			}
			float wmag = relw.Magnitude();
			if (wmag > kMaxLimbSpin)
				relw *= kMaxLimbSpin / wmag;
		}
		if (mag > worst) worst = mag;
		vel[i*3+0] = seed.x + relv.x;
		vel[i*3+1] = seed.y + relv.y;
		vel[i*3+2] = seed.z + relv.z;
		om[i*3+0] = relw.x;
		om[i*3+1] = relw.y;
		om[i*3+2] = relw.z;
	}
	Rag_SetRagdollBoneMotion(sWorld, s->rag, vel, om, kN);
	if (getenv("REVC_RAGDOLL_TRACE")) {
		// `seeded` is what the solver gets: corrected to the capsule's centre of mass and with
		// the pelvis's whole rigid motion subtracted. The per-bone figures after it are the RAW
		// animation delta from the pelvis, before either. They are different quantities and
		// legitimately diverge in both directions — a fast-spinning bone reads low raw and high
		// seeded, a whole-body spin reads high raw and low seeded. Labelled so, because reading
		// them as comparable wasted time twice.
		printf("[RagLimb] mi %d scale %.2f seeded-max %.2f m/s (clamp %.1f) | raw: head %.2f l_forearm %.2f l_calf %.2f\n",
		       ped->GetModelIndex(), scale, worst, limbSpeedClamp(),
		       (a->vel[kHeadBody] - a->vel[0]).Magnitude(),
		       (a->vel[4] - a->vel[0]).Magnitude(),      // BONE_l_forearm: the fastest swing
		       (a->vel[8] - a->vel[0]).Magnitude());     // BONE_l_calf: the stride
		fflush(stdout);
	}
}

// Debug audit (REVC_PROBE_BONES): report which ragdoll bones a model's skeleton lacks.
void RagdollDriver_AuditBones(CPed *ped)
{
	static int seen[64], nSeen = 0;
	if (!ped->GetClump()) return;
	for (int i = 0; i < nSeen; i++)
		if (seen[i] == ped->GetModelIndex()) return;
	if (nSeen < 64) seen[nSeen++] = ped->GetModelIndex();

	int missing = 0;
	for (int i = 0; i < kN; i++)
		if (getBoneMatByTag(ped, kBoneTags[i]) == nil) {
			printf("[BoneAudit] model %d MISSING driven tag %d\n", ped->GetModelIndex(), kBoneTags[i]);
			missing++;
		}
	for (int j = 0; j < kNA; j++)
		if (getBoneMatByTag(ped, kAttachTag[j]) == nil) {
			printf("[BoneAudit] model %d MISSING carried tag %d\n", ped->GetModelIndex(), kAttachTag[j]);
			missing++;
		}
	// Bone matrix scale. Invert() is a transpose-inverse: only right for an orthonormal
	// matrix. Any scale here and attachRel (Invert(parent) * child) is wrong, which
	// misplaces every carried bone — the mesh tears at the pelvis.
	float worst = 1.0f;
	int worstTag = -1;
	for (int i = 0; i < kN; i++) {
		RwMatrix *m = getBoneMatByTag(ped, kBoneTags[i]);
		if (!m) continue;
		CMatrix bm(m);
		float sr = bm.GetRight().Magnitude(), sf = bm.GetForward().Magnitude(), su = bm.GetUp().Magnitude();
		float dev = Max(Max(Abs(sr - 1.0f), Abs(sf - 1.0f)), Abs(su - 1.0f));
		if (dev > Abs(worst - 1.0f)) { worst = 1.0f + dev; worstTag = kBoneTags[i]; }
	}
	// How many bones does this skeleton actually have? We drive 11 and carry 10 = 21.
	// Any node beyond those keeps its anim pose while the rest ragdolls, so the mesh
	// tears at it.
	RpHAnimHierarchy *hier = GetAnimHierarchyFromSkinClump(ped->GetClump());
	int nodes = hier->numNodes;
	printf("[BoneAudit] model %d: %d missing, scale %.4f, %d nodes (we handle %d)\n",
	       ped->GetModelIndex(), missing, worst, nodes, kN + kNA);
	// Walk the hierarchy in order with its push/pop flags: that's the tree, and it says
	// where the nodes we don't handle actually sit.
	RwMatrix *arr = RpHAnimHierarchyGetMatrixArray(hier);
	for (int i = 0; i < nodes; i++) {
		int tag = hier->nodeInfo[i].id;
		bool known = false;
		for (int k = 0; k < kN; k++) if (kBoneTags[k] == tag) known = true;
		for (int k = 0; k < kNA; k++) if (kAttachTag[k] == tag) known = true;
		CVector p = CMatrix(&arr[i]).GetPosition();
		printf("[BoneAudit]   node %2d tag %4d flags %d %s pos %.2f %.2f %.2f\n",
		       i, tag, hier->nodeInfo[i].flags, known ? "     " : "<<-- UNHANDLED",
		       p.x, p.y, p.z);
	}
	fflush(stdout);
}

// REVC_RAGDOLL_OFF: refuse every ragdoll, so a ragdoll BUILD behaves like a stock one for
// A/B — every ped dies by VC's own animation, with its own collision, and nothing here
// touches it. Cheaper and better controlled than building without RAGDOLL_JOLT, which also
// takes the whole debug harness (it lives inside the same #ifdef) and with it any repeatable
// way to stage the comparison. Checked in each hook that can change what the game does.
bool RagdollDriver_Disabled(void)
{
	static int off = -1;
	if (off < 0)
		off = getenv("REVC_RAGDOLL_OFF") != 0;
	return off != 0;
}

// A rider knocked off his bike gets the same treatment as a dead driver spilling from a car:
// vanilla's own animation plays the throw, and physics takes over the frame the body is clear
// of the bike. Starting the ragdoll AT the knock-off instead replaces the throw with a limp
// collapse on the spot - reported 2026-08-01, and visible because M10 ragdolls the fall as
// well as the death, so this fires for a rider who never dies at all.
//
// Deferring here rather than at the call sites covers both of them at once: SetFall's hook and
// RagdollDriver_Render's per-frame retry, which is what actually spawned it a frame later anyway.
// REVC_RAG_BIKESPILL is how long the animation keeps the body, in seconds; negative
// disables the deferral entirely.
// A bike throw, stamped by CBike::KnockOffRider itself rather than read off bKnockedOffBike.
// That flag is only set on some of the branches, so keying on it deferred the sideways swipe
// and missed the jump-on-from-the-front entirely - which is what the second round of this
// reported.
struct BikeThrow { const CPed *ped; uint32 t0; const CEntity *bike; CVector ride; };
static BikeThrow gBikeThrow[8];

void RagdollDriver_BikeThrowBegin(CPed *ped)
{
	if (!ped || RagdollDriver_Disabled())
		return;
	uint32 now = CTimer::GetTimeInMilliseconds();
	BikeThrow *slot = 0;
	for (int i = 0; i < 8; i++) {
		if (gBikeThrow[i].ped == ped) { slot = &gBikeThrow[i]; break; }
		if (!slot && (gBikeThrow[i].ped == 0 || now - gBikeThrow[i].t0 > 5000)) slot = &gBikeThrow[i];
	}
	if (!slot)
		return;
	slot->ped = ped;
	slot->t0 = now;
	slot->bike = ped->m_pMyVehicle;   // whose hull the fresh corpse will be born inside
	// The machine's own velocity, kept apart from the throw KnockOffRider is about to add.
	// A bullet redirects the throw; it does not cancel the ride, and separating them is the
	// only way to say so at spawn, where m_vecMoveSpeed holds the two already summed.
	slot->ride = ped->m_pMyVehicle ? ped->m_pMyVehicle->m_vecMoveSpeed : CVector(0.0f, 0.0f, 0.0f);
}

// Hold the body on the animation for a moment before physics takes it, the way a dead driver
// spilling out of a car does. Unlike that one the criterion is TIME, not clearance: a throw
// leaves the bike's hull in under a tenth of a second, so no clearance worth setting buys the
// animation any time. The car's exit anim parks the body AT the door, which is why clearance
// is the meaningful moment there and not here.
//
// REVC_RAG_BIKESPILL is the fraction of the throw animation to play first; negative
// disables the deferral.
// Is the body clear of the bike's footprint? Horizontal distance from the machine's centre
// against its widest box extent - deliberately not a box containment test, because a seated
// pelvis sits ABOVE the box and would read as "outside" without having moved at all.
static bool riderOutOfBikeFootprint(CPed *ped, const CEntity *bike)
{
	CEntity *ent = (CEntity*)bike;
	if (!ent || !ent->IsVehicle() || !((CVehicle*)ent)->IsBike())
		return true;
	CColModel *col = ent->GetColModel();
	RwMatrix *pelvisMat = getBoneMatByTag(ped, kBoneTags[0]);
	if (!col || !pelvisMat)
		return true;
	CVector d = CMatrix(pelvisMat).GetPosition() - ent->GetPosition();
	d.z = 0.0f;
	return d.Magnitude() > Max(col->boundingBox.max.x, col->boundingBox.max.y);
}

static bool bikeThrowClear(CPed *ped)
{
	static float frac = -1e9f;
	if (frac < -1e8f) {
		const char *e = getenv("REVC_RAG_BIKESPILL");
		frac = e ? (float)atof(e) : 0.15f;
	}
	if (frac < 0.0f)
		return true;
	BikeThrow *slot = 0;
	for (int i = 0; i < 8; i++)
		if (gBikeThrow[i].ped == ped) { slot = &gBikeThrow[i]; break; }
	if (!slot)
		return true;   // not a bike throw

	// A DEAD rider is let out on the animation first and physics second, the same shape as
	// the live rider below - the user's call, 2026-08-05, after both alternatives had been
	// tried in one evening.
	//
	// What he waits for is NOT his own animation: it never carries him off the machine, and
	// waiting for it on 2026-08-02 left three of four directions with no ragdoll at all.
	// KnockOffRider hands him to CPed::PedSetOutCarCB, and THAT calls
	// PositionPedOutOfCollision - the game putting the body down beside its machine. The
	// trouble was only ever the order: PedSetOutCarCB reaches SetDie, and so this ragdoll, in
	// its second statement and repositions eight lines later, so the corpse was physicalised
	// in the saddle and had to be shoved out of it afterwards.
	//
	// Measured: the body leaves the bike's footprint in 102 ms, three frames, every time. The
	// cap is there because a wait that never ends is far worse than a jump - past it the
	// ragdoll spawns regardless and bikeBirthPush is still behind it.
	// A DEAD rider gets NO stock animation: physics from the frame he dies, which is the
	// method the improved collision was built for and the one the user kept. Handing over at a
	// fraction of the throw was tried the other way round on 2026-08-05 and rejected in play.
	// What replaces the animation's look is the arc at spawn - see the lift in
	// RagdollDriver_Start - not a canned fall.
	if (ped->DyingOrDead())
		return true;

	// Measured against the ANIMATION, not the clock: the throw animations differ in length
	// (a fall-back is not a spin-forward), a fraction of each is the same visual moment in
	// all of them, and it does not shift with the frame rate the way a timer does.
	float played = 1.0f;
	CAnimBlendAssociation *a = RpAnimBlendClumpGetMainAssociation_N(ped->GetClump(), 0);
	if (a && a->hierarchy && a->hierarchy->totalLength > 0.0f)
		played = a->currentTime / a->hierarchy->totalLength;

	// Still require the body to be out of the bike, so physics never starts inside it. The
	// entity here is the one the ped is COLLIDING with, not the recorded machine: only some
	// of KnockOffRider's branches set it, and where it is nil this has always defaulted to
	// "outside" - keep that, this path is measured.
	bool outside = riderOutOfBikeFootprint(ped, ped->m_pCollidingEntity);
	bool go = played >= frac && outside;
	if (go)
		slot->ped = 0;
	if (getenv("REVC_RAGDOLL_TRACE"))
		printf("[RagBikeSpill] mi %d anim %d played %.2f of %.2f, outside %d -> %s\n",
		       ped->GetModelIndex(), a ? (int)a->animId : -1, played, frac, (int)outside,
		       go ? "hand over" : "wait"), fflush(stdout);
	return go;
}


// A rider is physicalised WHERE HE SAT, which is inside his own machine, and Jolt spends the
// whole throw pushing the two apart: measured on a faggio, the body travels 0.07 m with the
// bike present against 4.15 m without it, so it keeps the riding posture and settles on the
// seat. Vanilla never has this problem — it throws the rider clear before he is a physical
// thing at all.
//
// So put him outside before he exists, rather than letting the solver do it afterwards with
// his momentum. One translation of the whole spawn pose, along whichever axis of the bike's
// own box costs least, far enough that every bone clears it. The machine itself is never
// switched off: from the first step the body collides with it normally, and what happens
// next is physics — head down with the legs still over the saddle is a perfectly good answer.
//
// REVC_RAG_BIKEPUSH=0 disables it, for the A/B.
// The machine this ped was just thrown from, while the throw is still recent.
static const CEntity *bikeThrownFrom(const CPed *ped)
{
	uint32 now = CTimer::GetTimeInMilliseconds();
	for (int i = 0; i < 8; i++)
		if (gBikeThrow[i].ped == ped && now - gBikeThrow[i].t0 < 5000)
			return gBikeThrow[i].bike;
	return 0;
}

// How much of the machine's speed a thrown rider keeps (REVC_RAG_BIKESEED, 1 = all of it,
// which is what the wedge used to swallow). Set by eye in play, not derived.
static float bikeSeedScale()
{
	static float f = -1.0f;
	if (f < 0.0f) {
		const char *e = getenv("REVC_RAG_BIKESEED");
		f = e ? (float)atof(e) : 1.0f;
		if (f < 0.0f) f = 0.0f;
	}
	return f;
}

// Did KnockOffRider run for this ped, recently? The diagnostic half of bikeThrownFrom, for
// the death trace in CPed::SetDie - a rider who dies without one was never thrown at all.
bool RagdollDriver_WasThrownOffBike(CPed *ped)
{
	return bikeThrownFrom(ped) != 0;
}

// The machine's velocity when this rider was knocked off it, m/s.
static bool bikeThrowRide(const CPed *ped, CVector &out)
{
	uint32 now = CTimer::GetTimeInMilliseconds();
	for (int i = 0; i < 8; i++)
		if (gBikeThrow[i].ped == ped && now - gBikeThrow[i].t0 < 5000) {
			out = gBikeThrow[i].ride * 50.0f;
			out.z = 0.0f;
			return true;
		}
	return false;
}

// Rodrigues: v turned by `ang` about the unit axis k.
static CVector turnAbout(const CVector &v, const CVector &k, float c, float s)
{
	return v * c + CrossProduct(k, v) * s + k * (DotProduct(k, v) * (1.0f - c));
}

// Turn one bone's whole frame about a pivot. The bone transforms handed to Jolt are world
// space, so a child does NOT follow its parent here - callers turn the calf with the thigh.
static void turnBoneAbout(RagBoneDesc *b, const CVector &pivot, const CVector &axis, float ang)
{
	float c = Cos(ang), sn = Sin(ang);
	CVector r(b->xform[0], b->xform[1], b->xform[2]);
	CVector f(b->xform[3], b->xform[4], b->xform[5]);
	CVector u(b->xform[6], b->xform[7], b->xform[8]);
	CVector p(b->xform[9], b->xform[10], b->xform[11]);
	vecToFloats(turnAbout(r, axis, c, sn), b->xform + 0);
	vecToFloats(turnAbout(f, axis, c, sn), b->xform + 3);
	vecToFloats(turnAbout(u, axis, c, sn), b->xform + 6);
	vecToFloats(pivot + turnAbout(p - pivot, axis, c, sn), b->xform + 9);
}

// Open the rider's stance at the hip, so the legs stop straddling the saddle.
//
// A ROTATION at the joint, never a sideways slide of the leg: Jolt builds each joint from the
// model's rest pose, so a thigh translated away from its own pelvis spawns the hip already
// stretched and the solver snaps it back on the first step - a flick far more visible than
// the straddle it was meant to cure. Turned about the hip the joint is untouched, and the
// foot follows because attachRel is taken after this runs.
//
// The sign of "outward" is measured, not assumed: the leg is turned one way, and if that
// carried it TOWARDS the machine's centre line the turn is taken back and doubled the other
// way. Which sign opens a stance depends on the handedness of the frame the bones are in,
// and that is not worth asserting from memory.
// How deep this one bone still is inside the machine, summed over every sphere it touches.
// The score spreadLegs minimises.
static float legDepth(CEntity *be, RagBoneDesc *b)
{
	CColModel *col = be->GetColModel();
	if (!col)
		return 0.0f;
	CVehicle *bv = be->IsVehicle() ? (CVehicle*)be : 0;
	CMatrix m = be->GetMatrix();
	CVector p(b->xform[9], b->xform[10], b->xform[11]);
	float sum = 0.0f;
	for (int j = 0; j < col->numSpheres; j++) {
		float want = b->radius + bikeSphereRadius(bv, col, j);
		float dist = (p - m * col->spheres[j].center).Magnitude();
		if (dist < want)
			sum += want - dist;
	}
	return sum;
}

static void spreadLegs(CEntity *be, RagBoneDesc *d, int n, const CVector &pedFwd,
                      const CVector &pedRight, const CVector &pelvis, float ang)
{
	static const int kLeg[2][2] = { { 7, 8 }, { 9, 10 } };   // thigh, calf - left, right
	// Four ways out of a machine, not one. Turning the thigh sideways is the way off a bike
	// a rider STRADDLES; on a step-through moped his legs are in front of him in a footwell,
	// where sideways is into the same frame he is stuck in, and only swinging them back or up
	// frees anything. Which is which is not worth deciding from the model - it is cheaper to
	// try all four and keep whichever leaves the leg least buried, scored against the same
	// spheres the solver will use.
	const CVector axis[4] = { pedFwd, -pedFwd, pedRight, -pedRight };
	for (int side = 0; side < 2; side++) {
		int thigh = kLeg[side][0], calf = kLeg[side][1];
		if (thigh >= n || calf >= n)
			continue;
		CVector hip(d[thigh].xform[9], d[thigh].xform[10], d[thigh].xform[11]);
		float best = legDepth(be, &d[thigh]) + legDepth(be, &d[calf]);
		int bestAxis = -1;
		RagBoneDesc keepT = d[thigh], keepC = d[calf];
		for (int k = 0; k < 4; k++) {
			d[thigh] = keepT; d[calf] = keepC;
			turnBoneAbout(&d[thigh], hip, axis[k], ang);
			turnBoneAbout(&d[calf],  hip, axis[k], ang);
			float score = legDepth(be, &d[thigh]) + legDepth(be, &d[calf]);
			if (score < best) { best = score; bestAxis = k; }
		}
		d[thigh] = keepT; d[calf] = keepC;
		if (bestAxis >= 0) {
			turnBoneAbout(&d[thigh], hip, axis[bestAxis], ang);
			turnBoneAbout(&d[calf],  hip, axis[bestAxis], ang);
		}
		(void)pelvis;
	}
}

// The separation that gets the pose out of the machine's REAL collision - the sphere compound
// updateVehicles builds, which is what the corpse will actually hit, rather than the bounding
// box. The difference is the whole of this problem: a bike's box is a 2.0 x 0.8 x 1.4 m brick
// around a thin frame, so measuring against it asked for ~0.74 m of clearance to escape a
// volume the physics does not have. Against the spheres the same body is a few centimetres
// inside a saddle, and a few centimetres is what it takes to leave.
//
// Returned as one translation, the largest single overlap plus a margin, along the direction
// that overlap points - out of the frame, which is where a body actually goes. Two passes,
// because moving clear of the deepest sphere can leave a shallower one touching.
static bool bikeSphereEscape(CEntity *be, RagBoneDesc *d, int n, CVector &push)
{
	CColModel *col = be->GetColModel();
	push = CVector(0.0f, 0.0f, 0.0f);
	if (!col || col->numSpheres < 2)
		return false;   // no compound to measure against - the caller falls back to the box
	// The SAME radii the solver was given, or this measures one machine and the corpse hits
	// another.
	CVehicle *bv = be->IsVehicle() ? (CVehicle*)be : 0;
	CMatrix m = be->GetMatrix();
	bool any = false;
	for (int pass = 0; pass < 2; pass++) {
		CVector best(0.0f, 0.0f, 0.0f);
		float bestDepth = 0.0f;
		for (int i = 0; i < n; i++) {
			CVector bp(d[i].xform[9] + push.x, d[i].xform[10] + push.y, d[i].xform[11] + push.z);
			for (int j = 0; j < col->numSpheres; j++) {
				CVector sc = m * col->spheres[j].center;
				CVector away = bp - sc;
				float dist = away.Magnitude();
				float want = d[i].radius + bikeSphereRadius(bv, col, j);
				if (dist >= want)
					continue;
				float depth = want - dist;
				if (depth <= bestDepth)
					continue;
				bestDepth = depth;
				// Straight through the centre of a sphere: no direction to escape along, so
				// take the machine's up axis rather than dividing by zero.
				best = dist > 0.001f ? away * (1.0f / dist) : be->GetUp();
			}
		}
		// Under the slack, leave it to the solver. A pelvis resting on a seat overlaps it by
		// a couple of centimetres by definition, and Jolt eases that apart over a frame or
		// two without anyone seeing it. Moving the pose for that is how a fix becomes a jump.
		static float slack = -1.0f;
		if (slack < 0.0f) {
			const char *e = getenv("REVC_RAG_BIKESLACK");
			slack = e ? (float)atof(e) : 0.12f;
		}
		if (bestDepth <= slack)
			break;
		any = true;
		// Leave the machine UPWARDS rather than by the shortest way out - the shortest way out
		// of the deepest sphere is usually sideways into the rest of the frame. Measured on a
		// faggio, whose rider has his legs in a footwell: the throw goes 1.35 m sideways
		// against 4.19 m upwards, from the same 8.58 m/s launch. The machines that never had
		// the problem are unchanged (angel 6.57 either way) because the cap below binds first.
		// REVC_RAG_BIKEUP=0 restores the shortest way out.
		static int upward = -1;
		if (upward < 0) {
			const char *e = getenv("REVC_RAG_BIKEUP");
			upward = e ? atoi(e) != 0 : 1;
		}
		if (upward) {
			CVector up = be->GetUp();
			float along = DotProduct(best, up);
			if (along < 0.2f) along = 0.2f;
			float dist = bestDepth / along + 0.02f;
			// Capped, because going up is the one direction with no natural limit: on a
			// step-through moped the sums ask for 0.41 m and on a chopper for 0.99, and the
			// second is a body visibly hopping off the seat before it falls. The cap costs
			// the chopper nothing - its own sideways escape was 0.46 - and leaves the moped
			// whole.
			static float upMax = -1.0f;
			if (upMax < 0.0f) {
				const char *e = getenv("REVC_RAG_BIKEUPMAX");
				upMax = e ? (float)atof(e) : 0.45f;
			}
			// Capped on the TOTAL, not per pass: there are two, and capping each let a chopper
			// climb 0.82 m in two steps of under half a metre.
			float already = push.Magnitude();
			if (already + dist > upMax) dist = upMax - already;
			if (dist <= 0.0f)
				break;
			best = up;
			push += best * dist;
		} else
			push += best * (bestDepth + 0.02f);
	}
	if (any)
		for (int i = 0; i < n; i++) {
			d[i].xform[9]  += push.x;
			d[i].xform[10] += push.y;
			d[i].xform[11] += push.z;
		}
	return any;
}

// Get the rider out of his own machine before physics starts, in the order a body would
// leave it rather than the order that is cheapest to compute.
//
// The first version of this took the cheapest face of the bike's box and slid the WHOLE pose
// along it. It cured the wedge (194 of 630 riders left sitting upright went to 0) and it was
// rejected on sight in play, for the reason it deserved: on a bike the cheapest face is the
// side, so a corpse teleported 0.74 m to the left in one frame. Measured in the log, twice,
// at exactly that distance.
//
// So: open the stance at the hips, then lift, and only slide as a last resort. The first two
// are what a rider coming off a machine actually does, which is why they read as motion and
// the slide read as a jump. The slide stays because nothing guarantees the other two are
// enough - a rider wedged under a fallen bike has no way up.
//
// REVC_RAG_BIKEPUSH=0 disables the lot, REVC_RAG_BIKESPREAD sets the hip angle in degrees.
static bool bikeBirthPush(CPed *ped, const CEntity *bike, RagBoneDesc *d, int n, CVector &out)
{
	static int off = -1;
	if (off < 0) off = getenv("REVC_RAG_BIKEPUSH") && atoi(getenv("REVC_RAG_BIKEPUSH")) == 0;
	out = CVector(0.0f, 0.0f, 0.0f);
	if (off || !bike)
		return false;
	CEntity *be = (CEntity*)bike;

	// Opening the stance at the hips, ON at 20 degrees. It earns its place on the STEP-THROUGH
	// machines: a faggio's rider has his legs threaded between the frame's spheres, and no
	// translation of the whole pose can ever pull them out of a gap they are inside - measured,
	// with the full 8.58 m/s launch applied, the body never left the moped at all (peak 1.02 m,
	// 0.78 m of travel) while the same seed on an angel threw it 8.19 m. Shrinking the
	// collision further did not help; a rotation at the hip does, because it takes the legs out
	// the way they went in.
	//
	// The cost is on the machines that did not need it: an angel's throw goes 8.19 m -> 6.56 m,
	// the arc surviving. REVC_RAG_BIKESPREAD sets the angle, 0 turns it off.
	static float spreadDeg = -1.0f;
	if (spreadDeg < 0.0f) {
		const char *e = getenv("REVC_RAG_BIKESPREAD");
		spreadDeg = e ? (float)atof(e) : 20.0f;
	}
	if (spreadDeg > 0.0f && n > 10) {
		CMatrix pedMat = ped->GetMatrix();
		CVector pelvis(d[0].xform[9], d[0].xform[10], d[0].xform[11]);
		spreadLegs(be, d, n, pedMat.GetForward(), pedMat.GetRight(), pelvis, DEGTORAD(spreadDeg));
	}

	// The machine as physics has it. Everything below is a fallback for a model with no
	// sphere compound, where the proxy in the Jolt world is a box too - see updateVehicles.
	if (bikeSphereEscape(be, d, n, out)) {
		if (getenv("REVC_RAGDOLL_TRACE"))
			printf("[RagBirth] mi %d out of vehicle mi %d by %.2f m (collision spheres)\n",
			       ped->GetModelIndex(), be->GetModelIndex(), out.Magnitude()), fflush(stdout);
		return true;
	}
	return false;   // nothing of the machine to measure against
}

void RagdollDriver_Start(CPed *ped)
{
	if (RagdollDriver_Disabled())
		return;
	// Diagnostic: log the decisive fields once per ped, so a single trace explains why
	// a given death did or didn't ragdoll (the guards below otherwise return silently).
	if (getenv("REVC_RAGDOLL_TRACE") && ped && !findState(ped)) {
		static const CPed *seen[32]; static int nSeen = 0;
		bool logged = false;
		for (int i = 0; i < nSeen; i++) if (seen[i] == ped) logged = true;
		if (!logged) {
			if (nSeen < 32) seen[nSeen++] = ped;
			CVehicle *v = ped->m_pMyVehicle;
			printf("[RagWhy] mi %d state %d dyingdead %d | inVeh %d myVeh %p isDriver %d isPass %d"
			       " | removeFromWorld %d clump %d | collidingEnt %p\n",
			       ped->GetModelIndex(), ped->m_nPedState, ped->DyingOrDead(),
			       ped->bInVehicle, (void*)v, v ? v->IsDriver(ped) : 0, v ? v->IsPassenger(ped) : 0,
			       ped->bRemoveFromWorld, ped->GetClump() != nil, (void*)ped->m_pCollidingEntity);
			fflush(stdout);
		}
	}
	if (findState(ped) || !ped->GetClump())
		return;
	if (!bikeThrowClear(ped))
		return;
	// A ped the game is about to delete gets no ragdoll — it would cook a whole
	// collision bubble for one frame and then be removed. SetDie flags exactly this
	// for a driver killed while actively driving (FlagToDestroyWhenNextProcessed:
	// bRemoveFromWorld = true, and it also nils the vehicle link, so the seat guard
	// below would otherwise wave it through).
	if (ped->bRemoveFromWorld) {
		if (getenv("REVC_RAGDOLL_TRACE")) {
			printf("[Rag] ped mi %d flagged bRemoveFromWorld — no ragdoll (game deletes it)\n",
			       ped->GetModelIndex());
			fflush(stdout);
		}
		return;
	}
	// The player never ragdolls outside debug: on death it runs the wasted/hospital
	// respawn and teleports away, so its corpse is the one body guaranteed to be
	// somewhere the game no longer agrees with. REVC_RAGDOLL_NOW forces it for testing.
	if (ped->IsPlayer() && !getenv("REVC_RAGDOLL_NOW"))
		return;
	// A ped killed in a car keeps the game's own death, as in vanilla. The vehicle is a
	// kinematic box in the physics world and the occupant sits inside it, so ragdolling
	// there puts a dynamic body inside a solid volume that is moved every frame — it can
	// only be squeezed out or made to jitter.
	//
	// Gate on the VEHICLE'S occupant slots, not the ped's InVehicle() flag. CPed::SetDead
	// leaves bInVehicle/m_pMyVehicle set on a shot driver (it only hides him), so
	// InVehicle() stays true long after the body has left the seat — which refused the
	// ragdoll for the whole fall and started it only once the body was already flat.
	// IsDriver/IsPassenger read pDriver/pPassengers, which RemoveDriver/RemovePassenger
	// clear the moment the body is ejected, so the refusal lifts exactly when the corpse
	// separates and the per-frame retry can take over. RagdollDriver_Render already retries.
	CVehicle *veh = ped->m_pMyVehicle;
	if (veh && (veh->IsDriver(ped) || veh->IsPassenger(ped))) {
		if (getenv("REVC_RAGDOLL_TRACE")) {
			printf("[Rag] ped seated in vehicle (mi %d) — no ragdoll, game keeps the death\n",
			       ped->GetModelIndex());
			fflush(stdout);
		}
		return;
	}
	if (!hasAllBones(ped)) {
		if (getenv("REVC_RAGDOLL_TRACE")) {
			printf("[Rag] ped mi %d missing bones — no ragdoll\n", ped->GetModelIndex());
			fflush(stdout);
		}
		return;
	}

	// Compute the pose we are about to spawn from, instead of hoping something already did.
	// VC evaluates a pose only for what it is about to DRAW, in two steps that both skip an
	// unseen ped: CWorld::Process passes doRender = !bOffscreen to the anim system, which
	// then advances keyframes without writing any frame matrices, and CPed::PreRender
	// (UpdateRpHAnim) runs only for entities in the visibility list. So a ped that dies out
	// of shot — or one seated in a vehicle that is out of shot, since a vehicle's occupants
	// are rendered by the vehicle alone (CRenderer::RenderOneNonRoad) — carries a stale
	// matrix array, or the bind pose if it was never on screen at all. That is the source of
	// two bugs: such a death was refused by the guards below and, having no render, never
	// retried; and a pose that passed them anyway reached Jolt as a non-orthonormal matrix,
	// which SetPose asserts on (caught on Android) and a release build silently mangles into
	// a torn or wedged corpse.
	//
	// timeDelta 0 makes this a pure pose evaluation: no animation time passes, nothing is
	// blended on, so the pose is exactly what the ped would have been drawn in this frame.
	// It is the game's own come-back-on-screen path (the UPDATE_KEYFRAMES flag the offscreen
	// branch left set is what makes it catch up), and it costs one clump walk per spawn.
	RpAnimBlendClumpUpdateAnimations(ped->GetClump(), 0.0f);
	ped->UpdateRpHAnim();

	RwMatrix *bones[kN];
	getBones(ped, bones);

	if (getenv("REVC_PROBE_POSE"))
		probePose(ped, bones, "start");

	// Both guards below are now a NET rather than the normal path — the update above gives
	// every spawn a real pose. They stay because a pose that is somehow still unusable must
	// never reach Jolt: the corpse would land at the world origin, or collapsed to a point.
	//
	// Zero pose: a matrix array nothing has ever written (a ped killed the frame it streams
	// in). Bail out; CPed::Render retries.
	if (CMatrix(bones[0]).GetPosition().MagnitudeSqr() < 1e-6f)
		return;

	// Degenerate pose: pelvis and spine1 sitting on top of each other means the skeleton
	// is still in its bind/rest pose (bones not yet spread by a real animated frame), not
	// a zero pose the guard above catches. Spawn from it and every joint is coincident, so
	// the ragdoll is collapsed to a point (spawnJoint01≈0) — it reads as TORN and can drop
	// through the world. It used to fire for peds at the render-frustum edge, in a crowd
	// (torn=14/16 in the 20-ped stress test) and for every knocked-off bike rider.
	if ((CMatrix(bones[1]).GetPosition() - CMatrix(bones[0]).GetPosition()).Magnitude() < 0.05f) {
		if (getenv("REVC_RAGDOLL_TRACE"))
			printf("[Rag] ped mi %d degenerate pose (pelvis==spine1) — no ragdoll yet, retry\n",
			       ped->GetModelIndex());
		return;
	}

	if (!sWorld)
		sWorld = Rag_CreateWorld(-9.81f);

	// Full: evict the OLDEST ragdoll so the newest death — most likely the one in front of
	// the player — always ragdolls, instead of silently dropping it and leaving a fresh
	// corpse in its animation pose while a stale one lingers off-screen. The limit follows
	// the crowd-density setting (ragdollLimit), so denser streets keep more corpses.
	if (getenv("REVC_RAGDOLL_TRACE")) {
		static int lastLimit = -1;
		int lim = ragdollLimit();
		if (lim != lastLimit) {
			printf("[RagLimit] crowd-density MaxPeds=%d -> ragdoll cap %d (array max %d)\n",
			       CPopulation::MaxNumberOfPedsInUse, lim, kMaxRagdolls);
			fflush(stdout);
			lastLimit = lim;
		}
	}
	if (sNumStates >= ragdollLimit()) {
		int oldest = 0;
		for (int i = 1; i < sNumStates; i++)
			if (sStates[i].seq < sStates[oldest].seq)
				oldest = i;
		RagdollDriver_Remove(sStates[oldest].ped);   // swap-remove frees a slot
	}

	RagState *s = &sStates[sNumStates++];
	s->ped = ped;
	s->seq = sNextSeq++;
	// The slot is reused after a swap-remove, so the water memory is cleared explicitly:
	// otherwise a corpse spawned in a former one's place would inherit its height above the
	// water and splash without ever having fallen.
	for (int b = 0; b < kN; b++)
		s->airPeak[b] = 0.0f;
	s->lastSplashTime = 0;

	// The ped's own frame is the anatomical reference the joint limits are written
	// against (it stays upright and facing whatever the limbs happen to be doing).
	CVector pedUp = ped->GetUp(), pedFwd = ped->GetForward();

	RagBoneDesc d[kN];
	float minz = 1e9f;
	for (int i = 0; i < kN; i++) {
		CMatrix bm(bones[i]);
		float *xf = d[i].xform;
		xf[0]=bm.rx; xf[1]=bm.ry; xf[2]=bm.rz;
		xf[3]=bm.fx; xf[4]=bm.fy; xf[5]=bm.fz;
		xf[6]=bm.ux; xf[7]=bm.uy; xf[8]=bm.uz;
		xf[9]=bm.px; xf[10]=bm.py; xf[11]=bm.pz;
		if (bm.pz < minz) minz = bm.pz;

		d[i].parent = kParents[i];
		d[i].radius = kRadius[i];
		// A bone's own local X axis IS its limb direction (verified against the end
		// bones: dot == 1.000). Taking it from the bone beats deriving it from the
		// joint positions, which is off by up to 28 deg for a bone with no child body.
		CVector aim = bm.GetRight();
		d[i].length = kEndTag[i] < 0 ? 2.0f * kRadius[i]
		                             : (CMatrix(getBoneMatByTag(ped, kEndTag[i])).GetPosition() - bm.GetPosition()).Magnitude();
		CVector rest = pedUp * kRestUp[i] + pedFwd * kRestFwd[i];
		vecToFloats(aim,  d[i].aim);
		// Lateral axis (hinge axis / swing plane): the bone's OWN local Z. Every bone
		// carries its lateral axis there — but the arm bones are turned ~32 deg about
		// the limb from the ped's own lateral axis, so using the ped's would hinge the
		// elbow in a plane 32 deg off the anatomical one.
		vecToFloats(bm.GetUp(), d[i].side);
		vecToFloats(rest,       d[i].rest);
		d[i].hinge      = kHinge[i];
		d[i].planeHalf  = DEGTORAD(kPlaneDeg[i]);
		d[i].normalHalf = DEGTORAD(kNormalDeg[i]);
		d[i].twist      = DEGTORAD(kTwistDeg[i]);
		d[i].hingeMin   = DEGTORAD(kHingeMinDeg[i]);
		d[i].hingeMax   = DEGTORAD(kHingeMaxDeg[i]);
		d[i].friction   = kFrictionNm[i];
	}

	const float *root = d[0].xform;   // pelvis position: where the ragdoll is
	// Where the game itself says the ground is. Query it by ray, not from the spawn
	// pose's lowest bone — a ped that dies mid-stride/on a step has its feet off the
	// ground, which would float the body.
	bool foundGround = false;
	float groundZ = CWorld::FindGroundZFor3DCoord(root[9], root[10], root[11], &foundGround);
	if (!foundGround) groundZ = minz;

	// Real nearby geometry: walls, kerbs, steps, and the ground itself — as shared sector
	// tiles now, not a private cooked bubble. Acquire the sectors the corpse's reach spans.
	s->nHeld = 0;
	int csx = (int)CWorld::GetSectorX(root[9]), csy = (int)CWorld::GetSectorY(root[10]);
	s->centerSector = (int32)csy * NUMSECTORS_X + csx;
	updateCorpseTiles(s, root[9], root[10], root[11]);
	// "Real ground" now means the corpse's own sector cooked to actual collision. The old
	// point-in-triangle test is unneeded: extraction is whole-sector (no 30m cull), so if the
	// game's ray found ground the tile has it too — same source geometry.
	bool realGround = sectorHasCollision(csx, csy);
	// Fall back to a flat plane only where the sector has no ground under the ped AND
	// the game's own ray did find something to stand on. Over water the ray finds
	// nothing (water is not a building), and a plane at the ped's feet then reads as an
	// invisible floor at sea level. Nothing there means nothing there — let it fall.
	// Keep it small: it flattens every kerb and step it covers, so it's a patch under
	// this one corpse, not a slab over the district.
	// ponytail: no water support, a corpse sinks instead of floating like vanilla's.
	s->plane = RAG_INVALID_BODY;
	if (!realGround && foundGround && !getenv("REVC_RAGDOLL_NOPLANE"))
		// Same per-surface friction as the cooked bubble, so a corpse on the fallback
		// plane (bare sand, where there's no col geometry to extract) still grabs/slides
		// by its surface rather than the flat default.
		s->plane = Rag_AddStaticBox(sWorld, root[9], root[10], groundZ - 0.5f, 3, 3, 0.5f,
		                            frictionForSurface(surfaceUnder(root[9], root[10], groundZ)));

	// The ped's own frame, in the same column layout as a bone transform: it is the frame
	// the anatomical rest directions above are written against, so it is the frame the
	// shared rest pose gets built in.
	CMatrix pedMat = ped->GetMatrix();
	float pedXf[12];
	vecToFloats(pedMat.GetRight(),    pedXf + 0);
	vecToFloats(pedMat.GetForward(),  pedXf + 3);
	vecToFloats(pedMat.GetUp(),       pedXf + 6);
	vecToFloats(pedMat.GetPosition(), pedXf + 9);

	// Out of the machine before the first step, not by the solver afterwards at the cost of
	// the throw. The reference frame moves with the bones so the shared rest pose still lines
	// up with them.
	CVector birthPush;
	const CEntity *thrownFrom = bikeThrownFrom(ped);
	if (bikeBirthPush(ped, thrownFrom, d, kN, birthPush)) {
		pedXf[9]  += birthPush.x;
		pedXf[10] += birthPush.y;
		pedXf[11] += birthPush.z;
	}

	s->rag = Rag_CreateRagdoll(sWorld, (unsigned int)ped->GetModelIndex(), pedXf, d, kN);
	// Jolt is out of bodies. Give the slot back rather than leaving a half-built state
	// behind — Remove drops the sector tiles and the fallback plane we just took.
	if (!s->rag) {
		if (getenv("REVC_RAGDOLL_TRACE"))
			printf("[Rag] ped mi %d — Jolt out of bodies, no ragdoll\n", ped->GetModelIndex());
		RagdollDriver_Remove(ped);
		return;
	}
	s->getupBlend = 0;
	s->hasBloodAnchor = false;
	s->lastMeleeFrame = 0;
	s->spawnFrame = CTimer::GetFrameCounter();
	s->limpDone = false;
	s->hasPrev = false;   // nothing to interpolate from until this corpse has been stepped once
	s->lastGoodPos = CVector(root[9], root[10], root[11]);
	// The spot the ped was knocked down ON is clear by construction - it was standing there.
	s->lastClearPos = ped->GetPosition();
	s->hasClearPos = true;

	s->spawnJoint01 = (CVector(d[1].xform[9], d[1].xform[10], d[1].xform[11])
	                 - CVector(d[0].xform[9], d[0].xform[10], d[0].xform[11])).Magnitude();

	// Carry over the momentum the ped died with. VC speeds are per 1/50 s
	// (CTimer::ms_fTimeStep = frameTime/1000 * 50), so x50 gives m/s. Without this a
	// corpse always drops from a standstill: with no horizontal momentum the only way
	// down is to buckle at the knees, so even a sprinting ped collapses into a heap
	// on the spot instead of tumbling.
	CVector v = ped->m_vecMoveSpeed * 50.0f;
	// A recorded hit (gun/melee, taken before this ped ragdolled) adds its knockback to the seed
	// so the fresh body is thrown the way it was hit instead of crumpling in place. Applied AT
	// SPAWN (not via moveSpeed, which decays over the frame before the ragdoll exists).
	CVector kb(0.0f, 0.0f, 0.0f);
	bool keepVertical = false;
	bool hadPending = takePendingShot(ped, kb, keepVertical);
	if (hadPending) {
		v.x += kb.x;
		v.y += kb.y;
	}
	// Vertical:
	// - DELIBERATE LAUNCH (melee arc, bike knock-off): kb.z is meant to be there — the dramatic
	//   "kick sends them flying", or vanilla throwing a rider clear of his machine. Use it
	//   directly, overriding the incidental moveSpeed vertical.
	// - GUN / none: a small incidental vertical moveSpeed x50 becomes a ~3 m/s hop ("jumps up"
	//   bug). Clamp it hard so the shot topples the body, not hops it.
	if (keepVertical) {
		v.z = kb.z;
	} else {
		if (v.z >  0.5f) v.z =  0.5f;
		if (v.z < -3.0f) v.z = -3.0f;
	}
	// WHICH WAY a shot rider leaves his machine. Vanilla answers this with a quadrant:
	// CPed::GetLocalDirection buckets the hit into front/left/back/right relative to the
	// rider's own facing, and KnockOffRider maps the four onto three throws - a frontal hit
	// throws him back, a hit from the left or FROM BEHIND throws him right, one from the
	// right throws him left. There is no forward case at all. So a shot that lands anywhere
	// in the front 90-degree wedge produces the same backward fall, which is what was
	// reported: from the front it looks right, from the side it looks wrong, and it is one
	// bucket doing both.
	//
	// We have the real thing - the bullet's own travel direction, recorded by
	// RagdollDriver_Impulse. Vanilla's animation keeps its quadrant, so the fall still LOOKS
	// like the game's; the body goes where it was actually hit. Original look, upgraded
	// physics.
	//
	// The machine's momentum is held out of the rotation and added back: a bullet redirects
	// the throw, it does not cancel a ride. Without the split a rider shot in the side of a
	// speeding bike would fly sideways instead of tumbling on down the road.
	// REVC_RAG_BIKEAIM=0 restores vanilla's direction, for the A/B.
	if (thrownFrom && hadPending && !(getenv("REVC_RAG_BIKEAIM") && atoi(getenv("REVC_RAG_BIKEAIM")) == 0)) {
		CVector ride(0.0f, 0.0f, 0.0f);
		bikeThrowRide(ped, ride);
		CVector thrown(v.x - ride.x, v.y - ride.y, 0.0f);
		CVector aim(kb.x, kb.y, 0.0f);
		if (aim.MagnitudeSqr() > 1e-4f && thrown.MagnitudeSqr() > 1e-4f) {
			float mag = thrown.Magnitude();
			aim.Normalise();
			v.x = ride.x + aim.x * mag;
			v.y = ride.y + aim.y * mag;
			if (getenv("REVC_RAGDOLL_TRACE"))
				printf("[RagBikeAim] mi %d throw %.2f m/s aimed %.2f %.2f (ride %.2f %.2f)\n",
				       ped->GetModelIndex(), mag, aim.x, aim.y, ride.x, ride.y), fflush(stdout);
		}
	}
	// A rider inherits his machine's speed, and on a bike that is the whole of it: 5.7 m/s
	// forward, 2.9 up. Nobody ever chose that number — it was cancelled by the wedge, which
	// spent it all pushing the body out of the hull it was born inside (0.07 m of travel with
	// the machine present against 4.15 m without). Clearing the body first makes the seed
	// land in full for the first time, and it throws the corpse far past anything the game
	// does: falling off a bike is a fall, not a launch. So damp it here rather than putting
	// the wedge back — the two are separate illnesses and only one of them was ever cured.
	if (thrownFrom) {
		// IMITATE THE STOCK THROW WITH PHYSICS - the user's framing, 2026-08-05. So take
		// vanilla's own launch whole instead of a third of it: KnockOffRider has already put
		// its ApplyMoveForce into m_vecMoveSpeed (5*up - 6*forward and its siblings), and that
		// vertical is the animation's arc expressed as a velocity. The gun clamp above exists
		// for a ped shot on his feet, where a stray vertical reads as a hop; a rider thrown off
		// a machine is the case it was never meant to cover.
		// REVC_RAG_BIKEVERT scales just the vertical, so the arc can be judged apart from the
		// throw - BIKESEED moves all three together and cannot answer "is it better flat".
		static float vert = -1.0f;
		if (vert < 0.0f) {
			const char *e = getenv("REVC_RAG_BIKEVERT");
			vert = e ? (float)atof(e) : 1.0f;
			if (vert < 0.0f) vert = 0.0f;
		}
		v.z = ped->m_vecMoveSpeed.z * 50.0f * vert;
		v *= bikeSeedScale();
	}
	if (getenv("REVC_RAGDOLL_TRACE"))
		printf("[RagKB] mi %d state %d spawn frame %u pending=%d keepz=%d seedz=%.2f\n",
		       ped->GetModelIndex(), ped->m_nPedState, CTimer::GetFrameCounter(), hadPending, keepVertical, v.z);
	if (finite3(v))
		Rag_SetRagdollVelocity(sWorld, s->rag, v.x, v.y, v.z);
	// ...but a single velocity for all 11 bodies is a rigid translation: the corpse flies off
	// along the move vector with its arms and legs frozen exactly where the animation left
	// them. m_vecMoveSpeed doesn't contain the limb motion — it only ever existed as the
	// per-bone delta trackAnimVel has been recording — so add it back per body here.
	addAnimLimbVelocity(ped, s, v, d);
	if (getenv("REVC_RAGDOLL_TRACE"))
		printf("[RagSeed] mi %d state %d moveSpeed %.3f %.3f %.3f kb %.1f %.1f %.1f -> seed %.2f %.2f %.2f m/s\n",
		       ped->GetModelIndex(), ped->m_nPedState,
		       ped->m_vecMoveSpeed.x, ped->m_vecMoveSpeed.y, ped->m_vecMoveSpeed.z, kb.x, kb.y, kb.z, v.x, v.y, v.z);

	for (int j = 0; j < kNA; j++) {
		RwMatrix *att = getBoneMatByTag(ped, kAttachTag[j]);	// absent on some skeletons
		if (att != nil)
			s->attachRel[j] = Invert(CMatrix(bones[kAttachParent[j]])) * CMatrix(att);
	}

}

// Frames to crossfade the ragdoll pose into the get-up animation (REVC_M10_BLEND, default 8
// ~= 0.27 s at 30 fps). 0 disables the blend = the old hard handback, for A/B.
static int getupBlendFrames()
{
	static int n = -1;
	if (n < 0) { const char *e = getenv("REVC_M10_BLEND"); n = e ? atoi(e) : 8; if (n < 0) n = 8; }
	return n;
}

// Shortest-path slerp of two unit quaternions (t: 0 -> a, 1 -> b).
static CQuaternion slerpQ(CQuaternion a, CQuaternion b, float t)
{
	float d = DotProduct(a, b);
	if (d < 0.0f) { b = -b; d = -d; }          // take the short arc
	if (d > 0.9995f) {                          // nearly aligned: nlerp (slerp is unstable here)
		CQuaternion r = a * (1.0f - t) + b * t;
		r.Normalise();
		return r;
	}
	float theta = Acos(d);
	CQuaternion r;
	r.Slerp(a, b, theta, 1.0f / Sin(theta), t);
	return r;
}

// Every bone the ragdoll touches, in one array: kN driven then kNA carried.
static void getAllBones(CPed *ped, RwMatrix **out)
{
	getBones(ped, out);
	for (int j = 0; j < kNA; j++)
		out[kN + j] = getBoneMatByTag(ped, kAttachTag[j]);
}

// Snapshot the current (ragdoll-driven) world bone matrices, for the get-up crossfade.
static void captureGetupPose(RagState *s)
{
	RwMatrix *bones[kN + kNA];
	getAllBones(s->ped, bones);
	for (int i = 0; i < kN + kNA; i++)
		if (bones[i]) s->blendPose[i] = *bones[i];
}

// Crossfade the whole skeleton from the captured ragdoll pose (t=0) toward the live get-up
// animation pose already sitting in the bone matrices this frame (t=1): slerp each bone's
// rotation, lerp its translation. ponytail: blended in WORLD space per bone, not parent-
// local, so a bone under a large rotation can look slightly loose mid-blend; over ~0.3 s on
// a get-up it reads fine. Upgrade to a local-space blend only if it looks wrong.
static void blendGetup(RagState *s, float t)
{
	RwMatrix *bones[kN + kNA];
	getAllBones(s->ped, bones);
	for (int i = 0; i < kN + kNA; i++) {
		RwMatrix *b = bones[i];
		if (!b) continue;
		CQuaternion qr; qr.Set(s->blendPose[i]);   // captured ragdoll rotation
		CQuaternion qa; qa.Set(*b);                // live anim rotation
		CQuaternion q = slerpQ(qr, qa, t);
		const RwV3d &pr = s->blendPose[i].pos, &pa = b->pos;
		CVector p(pr.x + t * (pa.x - pr.x), pr.y + t * (pa.y - pr.y), pr.z + t * (pa.z - pr.z));
		if (!finite3(p)) continue;
		RwMatrix rot; q.Get(&rot);
		CMatrix dst; dst.Attach(b);
		dst.GetRight()   = CVector(rot.right.x, rot.right.y, rot.right.z);
		dst.GetForward() = CVector(rot.up.x,    rot.up.y,    rot.up.z);
		dst.GetUp()      = CVector(rot.at.x,     rot.at.y,     rot.at.z);
		dst.GetPosition() = p;
		dst.UpdateRW();
	}
}

// Drag the game-side entity along with the ragdoll. The mesh renders from the bone
// matrices, which are world space, so it LOOKS right without this — but to the game the ped
// would still be lying where it died: wrong sector, wrong distance for culling and streaming,
// wrong GetPosition() for everything that asks (a corpse carried 23m on a car bumper never
// left the spot it was hit). A ped's origin sits at its pelvis (verified: entity pos ==
// pelvis bone pos at spawn), so the pelvis body's position IS the entity's, no offset.
//
// RemoveAndAdd is the game's own "I moved, re-register my sectors" path — it recycles its
// list nodes and CPhysical calls it every frame for everything that moves.
// Is there something solid where this ped is standing? Vanilla's own test, with vanilla's
// own arguments - the ones CPed::PedSetOutCarCB uses to decide whether a ped leaving a car
// has to be repositioned. Buildings and vehicles, not peds: a body among a crowd is not
// stuck, a body inside a wall is.
static bool posBlocked(CPed *ped, const CVector &p)
{
	CWorld::pIgnoreEntity = ped;
	bool hit = CWorld::TestSphereAgainstWorld(p, 0.35f, ped, true, true, false, false, false, false) != nil;
	CWorld::pIgnoreEntity = nil;
	return hit;
}

static void syncEntityToBody(RagState *s)
{
	float x[12];
	Rag_GetRagdollBone(sWorld, s->rag, 0, x);
	CVector p(x[9], x[10], x[11]);
	// M10: a LIVING knockdown (PED_FALL) has to be handed back to the get-up animation, and
	// the game's get-up checks assume a standing-height entity — IsPositionClearOfCars probes
	// a 0.25 m sphere at the origin, and if the origin is sunk to the lying pelvis (~0.2 m
	// above ground) that sphere hits the FLOOR, which the get-up mistakes for a car and
	// refuses to stand, freezing the ped in PED_GETUP forever. So keep a living ragdoll's
	// origin at capsule height above the ground (XY still tracks the body for streaming); the
	// mesh lies correctly regardless, since it renders from the world-space bones. A corpse
	// never gets up, so it keeps the true pelvis position (a body carried on a bumper must
	// move sectors with the mesh).
	if (!s->ped->DyingOrDead()) {
		bool g = false;
		float gz = CWorld::FindGroundZFor3DCoord(p.x, p.y, p.z + 1.5f, &g);
		if (g && p.z < gz + 1.0f)
			p.z = gz + 1.0f;
	}
	if (finite3(p) && (p - s->ped->GetPosition()).MagnitudeSqr() > 1e-6f) {
		s->ped->SetPosition(p);
		s->ped->GetMatrix().UpdateRW();
		s->ped->UpdateRwFrame();   // else culling still uses the old spot
		s->ped->RemoveAndAdd();
	}
}

static void driveState(RagState *s)
{
	RwMatrix *bones[kN];
	getBones(s->ped, bones);

	// A body spawns at its bone's full transform, so its transform IS the bone's —
	// copy it straight across, no orientation reconstruction.
	for (int i = 0; i < kN; i++) {
		float x[12];
		Rag_GetRagdollBone(sWorld, s->rag, i, x);
		// Draw between the last two solver states (see stepWorld). The axes are blended
		// linearly and re-normalised rather than slerped: one step turns a bone by a few
		// degrees, and over an angle that small the two differ by far less than the mesh
		// can show, while a quaternion round-trip per bone per frame does not.
		if (s->hasPrev && sInterpAlpha < 1.0f) {
			const float *p = s->prevBones[i];
			for (int k = 0; k < 12; k++)
				x[k] = p[k] + (x[k] - p[k]) * sInterpAlpha;
		}
		CVector right(x[0], x[1], x[2]), fwd(x[3], x[4], x[5]);
		CVector up(x[6], x[7], x[8]), pos(x[9], x[10], x[11]);
		if (s->hasPrev && sInterpAlpha < 1.0f) {
			right.Normalise(); fwd.Normalise(); up.Normalise();
		}
		// Never let a non-finite value reach the skinner (it hard-hangs librw/mesa). A
		// skipped bone keeps its anim pose while its neighbours ragdoll, which tears the
		// mesh at it — so shout, don't swallow it.
		if (!finite3(right) || !finite3(fwd) || !finite3(up) || !finite3(pos)) {
			printf("[Rag] NON-FINITE driven bone %d (tag %d) — skipped, mesh will tear there\n",
			       i, kBoneTags[i]);
			fflush(stdout);
			continue;
		}

		CMatrix dst; dst.Attach(bones[i]);
		dst.GetRight() = right; dst.GetForward() = fwd; dst.GetUp() = up;
		dst.GetPosition() = pos;
		dst.UpdateRW();
	}

	// Keep a shot-off head off. The game decapitates a headshot ped by scaling its head
	// bone to zero (CPed::UpdateRpHAnim, guarded by bBodyPartJustCameOff) — but that runs
	// before this per-frame writeback, which re-drives the head from Jolt and brings it
	// back. Re-apply the zero-scale here so the head stays gone (the blood fountain is the
	// game's, already firing). Same matrix trick the game uses.
	if (s->ped->bBodyPartJustCameOff && s->ped->m_bodyPartBleeding == PED_HEAD) {
		RwMatrix *head = getBoneMatByTag(s->ped, BONE_head);
		if (head) {
			RwV3d zero = { 0.0f, 0.0f, 0.0f };
			RwMatrixScale(head, &zero, rwCOMBINEPRECONCAT);
		}
	}


	// A corpse Jolt already owns must not also be a collision obstacle. Vanilla clears
	// bUsesCollision in SetDead, which is a whole death animation after PED_DIE, and the
	// drag-out-of-a-car path sets it back to true on the way (PedSetDraggedOutCarPositionCB)
	// — so for seconds the player and the traffic bump into a body that has no game-side
	// physics left. Cleared every frame because those two write it after we do. A LIVING
	// ragdoll (the M10 knockdown) keeps its collision: it gets up and walks away.
	if (s->ped->DyingOrDead())
		s->ped->bUsesCollision = false;

	// Carry the end bones (hands/feet) rigidly with their now-driven parent.
	for (int j = 0; j < kNA; j++) {
		// Ask for the bone first: a skeleton without it never had an attachRel captured
		// either, so composing one would be reading uninitialised state.
		RwMatrix *att = getBoneMatByTag(s->ped, kAttachTag[j]);
		if (att == nil)
			continue;
		CMatrix child = CMatrix(bones[kAttachParent[j]]) * s->attachRel[j];
		if (!finite3(child.GetRight()) || !finite3(child.GetForward()) ||
		    !finite3(child.GetUp()) || !finite3(child.GetPosition())) {
			printf("[Rag] NON-FINITE carried bone tag %d — skipped, mesh will tear there\n",
			       kAttachTag[j]);
			fflush(stdout);
			continue;
		}
		CMatrix dst; dst.Attach(att);
		dst.CopyOnlyMatrix(child);
		dst.UpdateRW();
	}
}

// Called from CPed::~CPed: free the ragdoll state so a deleted ped's CPed* can't
// dangle in the pool (dead NPCs get removed from the world).
void RagdollDriver_Remove(CPed *ped)
{
	// Drop any bike-throw record too. The table keys on the pointer and never dereferences it,
	// so a stale entry cannot crash - but the pools reuse addresses, and a fresh ped landing on
	// a dead one's slot would be held back from ragdolling for the rest of the 5s window.
	for (int i = 0; i < 8; i++)
		if (gBikeThrow[i].ped == ped) gBikeThrow[i].ped = 0;

	// Drop any shot recorded against this ped BEFORE the state test — most stale entries
	// belong to peds that never ragdolled at all, so they'd never reach the code below.
	// sPending only compares the CPed*, never dereferences it, but the ped pool reuses
	// slots: without this, a fresh ped born into the same address inside the 3-frame
	// window inherits a stranger's knockback.
	purgePending(ped);
	RagState *s = findState(ped);
	if (!s)
		return;
	if (sWorld && s->rag) {
		Rag_DestroyRagdoll(sWorld, s->rag);
		sDeadSinceReclaim++;
	}
	if (sWorld)
		releaseCorpseTiles(s);   // drop this corpse's sector refs (frees a tile at refcount 0)
	if (sWorld && s->plane != RAG_INVALID_BODY)
		Rag_RemoveBody(sWorld, s->plane);
	*s = sStates[--sNumStates];   // swap-remove
}

// Is this ped currently driven by a Jolt ragdoll? (M11) When it is, VC's own physics
// integration on the entity is wasted — Jolt owns the position and overwrites it in Render.
bool RagdollDriver_IsRagdolling(CPed *ped)
{
	return findState(ped) != 0;
}

// M10 "check pose": which get-up animation matches the ragdoll's ACTUAL final pose? VC picks
// front/back from the old fall-anim flag, which the physics may have rolled away from, so a ped
// that ended on its back plays the get-up-from-front and vice versa. Read the pelvis body's
// belly normal (its up-axis, xf[3..5]): its Z tells which way the torso faces — +Z means the
// chest points at the sky (lying on the BACK), -Z means it faces the ground (on the FRONT). A
// ped on its side leans one way or the other, so the sign still picks the nearer of back/belly.
// Returns false (no opinion) if the ped isn't ragdolling, leaving vanilla's choice untouched.
bool RagdollDriver_GetupIsFront(CPed *ped, bool &isFront)
{
	RagState *s = findState(ped);
	if (!s || !s->rag)
		return false;
	float xf[12];
	Rag_GetRagdollBone(sWorld, s->rag, 0, xf);   // pelvis
	isFront = xf[5] < 0.0f;   // belly-normal.z < 0 => face down => get up from the front
	return true;
}

// Frozen world position for a corpse's growing blood pool. Vanilla re-stamps the pool each
// frame at the DEAD ped's position, which is static in the original — but a ragdoll MOVES the
// entity as the corpse settles/slides, so the pool tracks it and visibly drifts. Freeze the
// position at the first query and reuse it. Returns false (leaving `out` untouched) for a ped
// that isn't ragdolling, so the vanilla GetPosition() path stands.
bool RagdollDriver_BloodPos(CPed *ped, CVector &out)
{
	RagState *s = findState(ped);
	if (!s)
		return false;
	if (!s->hasBloodAnchor) {
		s->bloodAnchor = ped->GetPosition();
		s->hasBloodAnchor = true;
	}
	out = s->bloodAnchor;
	return true;
}

// M9: a weapon shot reacts on a ped. Two cases: an ALREADY-ragdolling ped (a corpse, or an
// M10 knockdown) gets its struck limb jerked at the hit point; a still-living ped (about to
// die or be knocked down by this shot) has the shot direction RECORDED, so the ragdoll that
// spawns next frame launches off its feet along it (see addPendingShot / the seed velocity).
// A dead occupant leaving a car should be PUSHED out of the doorway by physics, not slid out
// by an animation and then handed to the ragdoll once it is already on the tarmac. Called from
// the eject path just before SetDie, which is where the game clears the seat and then plays
// ANIM_STD_HIT_FLOOR: SetDie spawns the ragdoll, and this shove is waiting for it.
//
// Direction is outward from the car's centre line, so the body leaves by the side it was
// sitting on rather than through the chassis, and the car's own velocity is added on top —
// without it a body leaving a moving car is dropped on the spot while the car drives out from
// under it. REVC_RAG_EJECT tunes the push, 0 disables it and leaves only the car's motion.
void RagdollDriver_EjectFromVehicle(CPed *ped, CVehicle *veh)
{
	if (!ped || !veh || RagdollDriver_Disabled())
		return;
	CVector out = ped->GetPosition() - veh->GetPosition();
	out.z = 0.0f;
	if (out.MagnitudeSqr() < 0.01f)
		out = veh->GetRight();      // sitting on the centre line: pick a side rather than divide by zero
	out.Normalise();
	float push = 2.5f;
	if (const char *e = getenv("REVC_RAG_EJECT"))
		push = (float)atof(e);
	CVector v = out * push + veh->m_vecMoveSpeed * 50.0f;
	addPendingShot(ped, v, false);
	if (getenv("REVC_RAGDOLL_TRACE")) {
		printf("[RagEject] mi %d out of vehicle: push %.1f + car %.1f m/s -> %.1f m/s\n",
		       ped->GetModelIndex(), push, (veh->m_vecMoveSpeed * 50.0f).Magnitude(), v.Magnitude());
		fflush(stdout);
	}
}

// A driver shot at the wheel is not killed on the spot: VC gives him OBJECTIVE_LEAVE_CAR_AND_DIE
// and plays the whole "jacked out of the car" animation, which lays the body neatly on the road,
// and only its finish callback calls SetDie — so the ragdoll took over a corpse that had already
// landed, with a groan, seconds after the shot. This says when to cut that animation short and
// hand the fall to physics instead.
//
// The window is bounded at both ends. Too early and the body is still in the seat, inside the
// car's kinematic proxy, which can only squeeze it out — measured: handing over at 0.3s leaves
// the corpse folded up inside the cabin. Too late and there is nothing left to fall.
//
// So the cue is geometric, not a timer: hand over the frame the PELVIS clears the car's side.
// Measured on ANIM_STD_JACKEDCAR_LHS (2.20s): the pelvis sits 0.43m off the car's centre line
// while seated and crosses the 1.20m half-width at ~1.1s, three quarters of a second before the
// animation would have laid the body down. Reading the bone rather than the entity matters —
// LineUpPedWithCar parks the ENTITY beside the door for the whole animation (lateral 1.41 ->
// 1.60, clear from the first frame), so it says nothing about where the body actually is. Being
// geometric it also carries across anims that run twice as long and across car widths, which no
// single time constant did. REVC_RAG_SPILL sets the clearance margin; negative keeps vanilla's
// end-of-animation handover.
bool RagdollDriver_SpillFromCarNow(CPed *ped, float animTime)
{
	if (RagdollDriver_Disabled())
		return false;
	static float margin = -1e9f;
	if (margin < -1e8f) {
		const char *e = getenv("REVC_RAG_SPILL");
		margin = e ? (float)atof(e) : 0.05f;
	}
	CVehicle *v = ped ? ped->m_pMyVehicle : 0;
	if (!v || margin < 0.0f)
		return false;
	CColModel *col = v->GetColModel();
	RwMatrix *pelvisMat = getBoneMatByTag(ped, kBoneTags[0]);
	if (!col || !pelvisMat)
		return false;
	CVector pelvis = CMatrix(pelvisMat).GetPosition();
	float lateral = DotProduct(pelvis - v->GetPosition(), v->GetRight());
	if (lateral < 0.0f)
		lateral = -lateral;   // driver's side is -x, a passenger's +x
	if (getenv("REVC_RAGDOLL_TRACE")) {
		printf("[RagSpill] mi %d anim %d t %.2f/%.2f | pelvis lateral %.2f (car half-width %.2f)\n",
		       ped->GetModelIndex(), ped->m_pVehicleAnim ? (int)ped->m_pVehicleAnim->animId : -1,
		       animTime, ped->m_pVehicleAnim ? ped->m_pVehicleAnim->hierarchy->totalLength : -1.0f,
		       lateral, col->boundingBox.max.x);
		fflush(stdout);
	}
	return lateral > col->boundingBox.max.x + margin;
}

void RagdollDriver_Impulse(CPed *ped, const CVector &point, const CVector &dir, float force, int weaponType)
{
	RagState *s = findState(ped);
	if (!s || !s->rag) {
		// Not ragdolling yet — record the shot so RagdollDriver_Start knocks it off its feet.
		// Knockback speed scales with the weapon's own damage (VC's power balance): a Python
		// (dmg 135) ~4 m/s, a Colt45 (25) ~0.75, a shotgun (80) ~2.4. REVC_RAGDOLL_KNOCKBACK
		// is a global multiplier (default 1).
		CWeaponInfo *wi = CWeaponInfo::GetWeaponInfo((eWeaponType)weaponType);
		float dmg = wi ? (float)wi->m_nDamage : 25.0f;
		float mult = 1.0f;
		if (const char *e = getenv("REVC_RAGDOLL_KNOCKBACK")) mult = (float)atof(e);
		float speed = dmg * 0.03f * mult;
		CVector kb(dir.x, dir.y, 0.0f);   // gun knockback is horizontal (vertical = the hop bug)
		kb.Normalise();
		addPendingShot(ped, kb * speed, false);
		return;
	}
	float p[3]   = { point.x, point.y, point.z };
	float imp[3] = { dir.x * force, dir.y * force, dir.z * force };
	Rag_ApplyImpulseNearest(sWorld, s->rag, p, imp);
	if (getenv("REVC_RAGDOLL_TRACE")) {
		printf("[RagKick] mi %d force %.1f at %.1f %.1f %.1f dir %.2f %.2f %.2f\n",
		       ped->GetModelIndex(), force, point.x, point.y, point.z, dir.x, dir.y, dir.z);
		fflush(stdout);
	}
}

// M9 melee: a kick/punch/bat/knife hit throws a ped off its feet — the dramatic vanilla kickback
// the ragdoll otherwise swallows. `kbSpeed` is the horizontal launch speed (m/s, caller-scaled by
// weapon/kick/adrenaline). Unlike a gun, a melee blow launches UP-and-away (vanilla's dir.z = 1),
// so we add a vertical arc that survives to the seed (the seed keeps a melee vertical, clamps a
// gun one). If the ped is already ragdolling, shove the corpse; otherwise record it so the ragdoll
// that spawns on knockdown launches. A hit that doesn't knock the ped down lets the record expire.
void RagdollDriver_MeleeImpulse(CPed *ped, const CVector &point, const CVector &dir, float kbSpeed)
{
	CVector h(dir.x, dir.y, 0.0f);
	h.Normalise();
	float up = kbSpeed * 0.6f;   // up-and-away arc; ~0.6 of the horizontal reads like a launch
	if (up > 6.0f) up = 6.0f;
	CVector kb = h * kbSpeed + CVector(0.0f, 0.0f, up);
	RagState *s = findState(ped);
	if (!s || !s->rag) {
		addPendingShot(ped, kb, true);
		return;
	}
	// Already a corpse/ragdoll on the ground: shove it. But a CHAINSAW (and any continuous melee)
	// contacts every frame it's held on the body, and the impulses ACCUMULATE into a 10m catapult.
	// Throttle to one shove per ~0.5s per corpse: a single kick still shoves, a grinding weapon
	// doesn't launch. Impulse ~ kg*m/s; scale by a nominal body mass so one hit visibly moves it.
	if (CTimer::GetFrameCounter() - s->lastMeleeFrame < 15)
		return;
	s->lastMeleeFrame = CTimer::GetFrameCounter();
	float p[3]   = { point.x, point.y, point.z };
	float imp[3] = { kb.x * 40.0f, kb.y * 40.0f, kb.z * 40.0f };
	Rag_ApplyImpulseNearest(sWorld, s->rag, p, imp);
	if (getenv("REVC_RAGDOLL_TRACE"))
		printf("[RagMelee] mi %d kb %.1f m/s at %.1f %.1f %.1f\n",
		       ped->GetModelIndex(), kbSpeed, point.x, point.y, point.z);
}

// M9: an explosion throws a ragdolling corpse. `point` is the blast centre (game world =
// Jolt world, 1:1), `speed` the peak COM Δv in m/s at the centre (fPower/28 from the game's
// ApplyMoveForce, where mass cancels), `radius` the blast radius. The wrapper distributes a
// per-body radial velocity with falloff so the ragdoll flails instead of sailing rigidly in
// its lying pose — the old uniform-velocity path was the frozen-pose bug.
void RagdollDriver_Blast(CPed *ped, const CVector &point, float speed, float radius)
{
	RagState *s = findState(ped);
	if (!s || !s->rag)
		return;
	float p[3] = { point.x, point.y, point.z };
	Rag_ApplyBlast(sWorld, s->rag, p, speed, radius);
	if (getenv("REVC_RAGDOLL_TRACE")) {
		printf("[RagBlast] mi %d peak %.1f m/s at %.1f %.1f %.1f r %.1f\n",
		       ped->GetModelIndex(), speed, point.x, point.y, point.z, radius);
		fflush(stdout);
	}
}

// Called from CPed::Render for every ped. Steps the shared world once per frame.
// Who still owns this skeleton? A corpse (DyingOrDead), a living ped the game is holding down
// in PED_FALL (M10), or the forced-player debug case. The instant the game moves a living ped
// on — up into PED_GETUP, or into death (DyingOrDead catches that) — the ragdoll is handed back
// and the animation system drives the get-up. This is also the revive path: paramedics' CPR
// (health 100, PED_NONE, SetGetUp) leaves the ped neither dead nor falling, so its skeleton
// returns to animation.
static bool ownedByRagdoll(CPed *ped)
{
	return ped->DyingOrDead() || ped->m_nPedState == PED_FALL
	    || (ped->IsPlayer() && getenv("REVC_RAGDOLL_NOW"));
}

// Once per frame, for every live ragdoll, whether or not it is on screen: ownership, the M10
// release schedule and the solver step. None of it may hang off a ped being RENDERED — a corpse
// that slides out of shot would then freeze mid-air with its physics stopped, and a knockdown
// that leaves the frame would never be handed back to the animation. (Writing the BONES is a
// different matter and stays in Render: UpdateRpHAnim recomputes them pre-render and would
// clobber anything written earlier in the frame.)
void RagdollDriver_Frame(void)
{
	if (RagdollDriver_Disabled())
		return;

	// A deferred bike throw has to be retried from HERE, not only from Render. bikeThrowClear
	// answers "wait" for the first few frames, and the only thing that asked again was
	// RagdollDriver_Render - which runs per DRAWN ped. A rider who is not on screen in those
	// frames therefore never ragdolled at all: measured in the harness, one [RagBikeSpill]
	// line and then silence, no body, no report. In play it works, because the body being
	// shot at is by definition being drawn - which is exactly how this kind of bug hides.
	//
	// The pose may be a frame or two stale off-screen (UpdateRpHAnim runs pre-draw), and that
	// is a far smaller price than a corpse that stays an animation.
	uint32 now = CTimer::GetTimeInMilliseconds();
	for (int i = 0; i < 8; i++) {
		CPed *waiting = (CPed*)gBikeThrow[i].ped;
		if (waiting && now - gBikeThrow[i].t0 < 5000
		    && waiting->DyingOrDead() && !findState(waiting) && waiting->GetClump())
			RagdollDriver_Start(waiting);
	}

	for (int i = 0; i < sNumStates; ) {
		RagState *s = &sStates[i];
		CPed *ped = s->ped;
		if (!ownedByRagdoll(ped)) {
			// The get-up crossfade runs its countdown here, so it finishes even off screen;
			// Render applies the visual blend on whatever frames it does get drawn.
			if (s->getupBlend > 0 && --s->getupBlend > 0) {
				i++;
				continue;
			}
			if (getenv("REVC_RAGDOLL_TRACE"))
				printf("[RagM10] mi %d HAND BACK: state %d dyingdead %d standing %d — removing ragdoll\n",
				       ped->GetModelIndex(), ped->m_nPedState, ped->DyingOrDead(), ped->bIsStanding);
			RagdollDriver_Remove(ped);   // swap-removes: the slot now holds another state
			continue;
		}

		// Release a living knockdown on the GAME's own schedule, never our own: m_getUpTimer is
		// set by SetFall from the fall anim's length + a tuned delay, exactly as vanilla. When it
		// elapses, hand the ped to SetGetUp — which itself decides get-up vs. die from health and
		// pose, so difficulty can't move. bIsStanding is asserted first because a ragdoll lying
		// flat doesn't always trip the game's own standing test, and a ped left in PED_FALL past
		// its timer would be stranded down forever (the one failure the plan calls unacceptable).
		// UINT32_MAX is vanilla's "stay down" sentinel — leave those alone.
		// While a living knockdown is still in the air, keep the last place it passed through
		// that had nothing solid in it. Every fifth frame, and only for the living: a corpse
		// never gets up, so it never needs one. The offset is per-slot so two ragdolls do not
		// both pay on the same frame.
		if (!ped->DyingOrDead() && ((CTimer::GetFrameCounter() + i) % 5) == 0) {
			CVector here = ped->GetPosition();
			if (!posBlocked(ped, here)) {
				s->lastClearPos = here;
				s->hasClearPos = true;
			}
		}

		if (!ped->DyingOrDead() && ped->m_nPedState == PED_FALL
		    && ped->m_getUpTimer != 0xFFFFFFFFu
		    && CTimer::GetTimeInMilliseconds() > ped->m_getUpTimer) {
			// A body thrown hard can come to rest INSIDE something - reported in play on
			// 2026-08-05 as ragdolls that fly into a wall and cannot get up though they are
			// alive. Handing back is not the problem: the release runs, the ped reaches
			// PED_GETUP, and it is the POSITION that traps it, because no get-up animation
			// can climb out of a wall. So check the spot with the same test vanilla uses
			// before it stands a ped up out of a car, and if it is solid, hand the ped back
			// where it last had room. Never a teleport for its own sake: this fires only when
			// the alternative is a ped stuck for good.
			if (s->hasClearPos && posBlocked(ped, ped->GetPosition())) {
				if (getenv("REVC_RAGDOLL_TRACE"))
					printf("[RagM10] mi %d released inside geometry at %.1f %.1f %.1f"
					       " - back to clear ground %.1f %.1f %.1f\n",
					       ped->GetModelIndex(), ped->GetPosition().x, ped->GetPosition().y,
					       ped->GetPosition().z, s->lastClearPos.x, s->lastClearPos.y,
					       s->lastClearPos.z), fflush(stdout);
				ped->SetPosition(s->lastClearPos);
				ped->GetMatrix().UpdateRW();
				ped->UpdateRwFrame();
				ped->RemoveAndAdd();
			}
			if (getenv("REVC_RAGDOLL_TRACE"))
				printf("[RagM10] mi %d RELEASE: timer up (now %u > %u), standing %d -> ClearFall\n",
				       ped->GetModelIndex(), CTimer::GetTimeInMilliseconds(), ped->m_getUpTimer, ped->bIsStanding);
			ped->bIsStanding = true;
			ped->ClearFall();   // == SetGetUp(); next frame it isn't owned -> blend/handback
		}
		i++;
	}

	stepWorld();

	// The entity position is NOT a rendering concern and must not wait for a draw. It used
	// to be written from driveState, i.e. only on frames the ped was rendered - so a corpse
	// out of frame kept whatever position vanilla's physics slid it to, drifted away from
	// its own body, and being far from the body made it likelier to stay culled. Measured
	// before this moved: bone at y -1043.9 with the entity at -1021.6, 22 m apart, and 44 m
	// in the worst run. Bone writing genuinely does belong to Render (UpdateRpHAnim
	// recomputes the pose pre-draw and would clobber it); this does not.
	for (int i = 0; i < sNumStates; i++)
		if (ownedByRagdoll(sStates[i].ped))
			syncEntityToBody(&sStates[i]);
}

void RagdollDriver_Render(CPed *ped)
{
	if (ped->IsPlayer() && getenv("REVC_RAGDOLL_NOW") && !findState(ped))
		RagdollDriver_Start(ped);

	// Catch a death OR a living knockdown (M10) whose Start couldn't spawn the ragdoll
	// because the bones weren't computed yet. By Render time they are, so this retries
	// until it takes. RagdollDriver_Start skips the player and seated peds on its own.
	// Cached, not read per call: this runs for EVERY rendered ped every frame (the other getenvs
	// below sit behind the `s` test, so they only cost on an actual ragdoll), and getenv is a
	// linear walk of the environment. Same idiom the rest of the file already uses for its levers.
	static int m10off = -1;
	if (m10off < 0) m10off = getenv("REVC_M10_OFF") ? 1 : 0;
	bool m10 = !m10off;
	if ((ped->DyingOrDead() || (m10 && ped->m_nPedState == PED_FALL)) && !findState(ped)) {
		if (getenv("REVC_RAGDOLL_TRACE"))
			printf("[RagRetry] f%u mi %d dyingdead %d state %d clump %d\n",
			       CTimer::GetFrameCounter(), ped->GetModelIndex(), (int)ped->DyingOrDead(),
			       ped->m_nPedState, ped->GetClump() != nil), fflush(stdout);
		RagdollDriver_Start(ped);
	}

	RagState *s = findState(ped);
	if (!s) {
		// Alive and animation-driven: keep measuring what the animation is doing to the
		// bones, so whenever this ped does go down the ragdoll starts with its limbs already
		// in motion. Deliberately stops at DyingOrDead/PED_FALL — the death or fall anim's
		// first frame is a pose SWITCH (the walk blends out, the new anim starts at t=0), and
		// differencing across it measures a discontinuity, not the limb's real speed.
		if (!ped->DyingOrDead() && ped->m_nPedState != PED_FALL)
			trackAnimVel(ped);
		return;
	}

	// Ownership, the release schedule and the solver step all ran in RagdollDriver_Frame, off
	// the render path. What is left here is what genuinely belongs to rendering: writing the
	// bones (and the get-up crossfade, which writes them too).
	if (!ownedByRagdoll(ped)) {
		// M10 get-up crossfade: for getupBlendFrames() after release the ped is already in
		// PED_GETUP (so not "owned"), but the anim starts from a pose that isn't the ragdoll's
		// settled one. Blend the snapshot into the live anim instead of snapping. The game
		// state/timing is untouched — this is purely the N-frame visual bridge; Frame owns the
		// countdown and the removal.
		if (s->getupBlend > 0) {
			int nBlend = getupBlendFrames();
			float t = 1.0f - (float)(s->getupBlend - 1) / (float)nBlend;   // 1/N .. 1
			blendGetup(s, t);
		}
		return;
	}

	driveState(s);

	// REVC_RAG_LIMBTRACE: what the limbs are actually DOING for the first frames of a corpse's
	// life, read back out of the solver. Seeding a velocity the joints absorb in two steps
	// looks exactly like seeding nothing at all, and only a readback tells the two apart.
	if (getenv("REVC_RAG_LIMBTRACE")) {
		uint32 age = CTimer::GetFrameCounter() - s->spawnFrame;
		if (age <= 12) {
			float vp[3], vf[3], vc[3];
			Rag_GetRagdollBoneVelocity(sWorld, s->rag, 0, vp);   // pelvis
			Rag_GetRagdollBoneVelocity(sWorld, s->rag, 4, vf);   // l_forearm
			Rag_GetRagdollBoneVelocity(sWorld, s->rag, 8, vc);   // l_calf
			CVector rf(vf[0]-vp[0], vf[1]-vp[1], vf[2]-vp[2]);
			CVector rc(vc[0]-vp[0], vc[1]-vp[1], vc[2]-vp[2]);
			printf("[RagDecay] seq=%u age=%u rel forearm %.2f calf %.2f m/s\n",
			       s->seq, age, rf.Magnitude(), rc.Magnitude());
			fflush(stdout);
		}
	}

	// Prime the get-up crossfade every frame the ragdoll owns the skeleton: snapshot the pose and
	// arm the blend counter. When ownership ENDS, the !ownedByRagdoll branch crossfades this last
	// snapshot into the animation instead of snapping. TWO cases reach it: a living knockdown
	// getting up (PED_FALL -> PED_GETUP), and a CORPSE revived by a medic (DyingOrDead -> alive).
	// The capture must be here, every owned frame — by the first not-owned frame UpdateRpHAnim has
	// already overwritten the bones with the animation pose. getupBlendFrames()==0 disables it.
	if (getupBlendFrames() > 0) {
		captureGetupPose(s);
		s->getupBlend = getupBlendFrames();
	}

	if (getenv("REVC_RAGDOLL_TRACE")) {
		static int tf = 0;
		if ((tf++ % 10) == 0) {
			float x[12], y[12];
			Rag_GetRagdollBone(sWorld, s->rag, 0, x);
			Rag_GetRagdollBone(sWorld, s->rag, 1, y);
			float d = CVector(x[9] - y[9], x[10] - y[10], x[11] - y[11]).Magnitude();
			printf("[RagTrace] ped %p pelvis %.2f %.2f %.2f | joint0-1 %.3f vs spawn %.3f%s\n",
			       (void*)ped, x[9], x[10], x[11], d, s->spawnJoint01,
			       d > s->spawnJoint01 * 1.5f + 0.05f ? "  <<< STRETCHED" : "");
			fflush(stdout);
		}
	}
}
#endif
