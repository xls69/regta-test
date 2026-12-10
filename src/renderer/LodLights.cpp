#include "common.h"

#ifdef LOD_LIGHTS

#include "main.h"
#include "LodLights.h"
#include "2dEffect.h"
#include "Camera.h"
#include "Clock.h"
#include "Coronas.h"
#include "Entity.h"
#include "Game.h"
#include "ModelInfo.h"
#include "Renderer.h"
#include "Sprite.h"
#include "SimpleModelInfo.h"
#include "Weather.h"
#include "Timer.h"
#include "World.h"

CLodLight *CLodLights::ms_lights;
int32 CLodLights::ms_numLights;
bool CLodLights::ms_bEnabled = true;

// Where it stops. project2dfx derives this from the timecycle far clip instead, but it also
// RAISES that far clip itself (an adaptive multiplier driven by the frame rate); this fork
// leaves the far clip alone, so a fixed distance is the honest equivalent - and at night the
// timecycle value is short enough that deriving from it would cut the skyline off.
#define LODLIGHT_FAR  (1200.0f)
// The distance over which one fades out at the far end. project2dfx's 100.
#define LODLIGHT_FADE (100.0f)

static bool
LightIsOnNow(uint8 lightType)
{
	// Only the day/night half of the light types is honoured. The flickers and the flashes
	// are deliberately not reproduced out here: at 300 m and beyond a corona is a couple of
	// pixels, its blink is invisible, and copying that switch out of ProcessLightsForEntity
	// would be duplicating a fair amount of logic to produce nothing anyone can see. If a
	// blinking radio mast ever proves otherwise, the switch belongs in a shared helper -
	// not in a second copy here.
	switch(lightType){
	case LIGHT_ON:
	case LIGHT_FLICKER:
	case LIGHT_FLASH1:
	case LIGHT_FLASH2:
	case LIGHT_FLASH3:
	case LIGHT_RANDOM_FLICKER:
	case LIGHT_BRIDGE_FLASH1:
	case LIGHT_BRIDGE_FLASH2:
		return true;
	case LIGHT_ON_NIGHT:
	case LIGHT_FLICKER_NIGHT:
	case LIGHT_FLASH1_NIGHT:
	case LIGHT_FLASH2_NIGHT:
	case LIGHT_FLASH3_NIGHT:
	case LIGHT_RANDOM_FLICKER_NIGHT:
		return CClock::GetHours() > 18 || CClock::GetHours() < 7;
	}
	return false;
}

// One entity list, both passes: pass 0 counts, pass 1 fills. ms_lights/count are the caller's.
void
CLodLights::CollectFrom(CPtrList &list, int pass, int32 &count, int32 &instances)
{
	for(CPtrNode *node = list.first; node; node = node->next){
		CEntity *ent = (CEntity*)node->item;
		if(ent == nil)
			continue;
		CBaseModelInfo *mi = CModelInfo::GetModelInfo(ent->GetModelIndex());
		if(mi == nil)
			continue;
		int n = mi->GetNum2dEffects();
		bool any = false;
		for(int e = 0; e < n; e++){
			C2dEffect *effect = mi->Get2dEffect(e);
			if(effect->type != EFFECT_LIGHT)
				continue;
			any = true;
			if(pass == 1){
				CLodLight &l = ms_lights[count];
				l.pos = ent->GetMatrix() * effect->pos;
				l.col = effect->col;
				l.size = effect->light.size;
				l.dist = effect->light.dist;
				// Stored unscaled and scaled again at render time, because
				// LODDistMultiplier follows the draw-distance slider and the FOV,
				// both of which move while the game is running. Dividing it back
				// out is the same idiom CSimpleModelInfo::SetupBigBuilding uses on
				// this very value.
				l.lodDist = mi->IsSimple() ?
					((CSimpleModelInfo*)mi)->GetLargestLodDistance()/TheCamera.LODDistMultiplier :
					LOD_DISTANCE/TheCamera.LODDistMultiplier;
				l.lightType = effect->light.lightType;
			}
			count++;
		}
		if(any && pass == 0)
			instances++;
	}
}

void
CLodLights::Init(void)
{
	// Off means the sweep below does not happen at all - that is the whole reason the menu
	// switch cannot be changed while a game is loaded. This runs from CGame::Initialise, i.e.
	// when a game STARTS, and the settings were read long before that (LoadSettings, at
	// startup), so the flag is already the player's. Shutdown rather than a bare return: a
	// player who turns it off between games should get the table's memory back too.
	if(!ms_bEnabled){
		Shutdown();
		return;
	}
	if(ms_lights)
		return;

	// Count, so the table is allocated once at the size it needs, then fill it.
	//
	// Nothing has to be paged in first. III's 2dfx live in the 2dfx sections of the IDE files
	// (CFileLoader::Load2dEffect), which are read for every model at startup; no DFF carries
	// any. An earlier sweep streamed every simple model before this walk, believing the effects
	// came from the DFFs, and on the Xbox 360 the same sweep in reVC held the loading screen for
	// minutes. Without it the walk finds the same lights on the same instances.
	//
	// The three OWN lists only. CEntity::Add puts an entity in its middle sector's list and
	// in the OVERLAP list of every other sector its bound rect touches, so walking the
	// overlap lists as well counts a wide building once per sector it covers - and every
	// copy draws, additively, on top of the last. That is a bug this had until reading how
	// project2dfx collects (it hooks CWorld::Add, so it sees each entity exactly once).
	//
	// And CWorld::Add does not put a BIG BUILDING in a sector list at all - those go to
	// ms_bigBuildingsList - so a sector-only sweep cannot see them. Measured, before writing
	// down what that costs: TWO of 5781 come from there. The big
	// buildings are largely LOD stand-ins carrying no 2dfx; the lights live on the detailed
	// models, which are in the sector lists. The loop stays because it is correct and free, but the
	// distant skyline was never missing for this reason - the duplicates were the whole bug.
	static const int lists[3] = { ENTITYLIST_BUILDINGS, ENTITYLIST_OBJECTS, ENTITYLIST_DUMMIES };
	int32 count = 0;
	int32 instances = 0;
	int32 sectorLights = 0;
	for(int pass = 0; pass < 2; pass++){
		if(pass == 1){
			ms_lights = new CLodLight[count];
			count = 0;
		}
		for(int sy = 0; sy < NUMSECTORS_Y; sy++)
		for(int sx = 0; sx < NUMSECTORS_X; sx++){
			CSector *sect = CWorld::GetSector(sx, sy);
			for(int li = 0; li < 3; li++)
				CollectFrom(sect->m_lists[lists[li]], pass, count, instances);
		}
		sectorLights = count;
		for(int lvl = 0; lvl < NUM_LEVELS; lvl++)
			CollectFrom(CWorld::GetBigBuildingList((eLevelName)lvl), pass, count, instances);
	}
	ms_numLights = count;
	debug("CLodLights: %d lights on %d placed instances (%d of them on big buildings)\n",
	      ms_numLights, instances, ms_numLights - sectorLights);
}

void
CLodLights::Shutdown(void)
{
	delete[] ms_lights;
	ms_lights = nil;
	ms_numLights = 0;
}

void
CLodLights::Render(void)
{
	if(!ms_bEnabled || ms_lights == nil || ms_numLights == 0)
		return;

	PUSH_RENDERGROUP("CLodLights::Render");

	// One batch for the lot. CCoronas cannot be used for this at all - NUMCORONAS is far too small
	// and there are thousands of these - so this follows the shape of CCoronas::RenderReflections
	// instead: buffer the sprites, set the states once, flush.
	CSprite::InitSpriteBuffer();

	RwRenderStateSet(rwRENDERSTATEFOGENABLE, (void*)FALSE);
	RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void*)FALSE);
	// Depth test ON - this is what stops a light shining through the building in front of it,
	// and it is the whole reason the pass runs here rather than with the 2D overlays. It works
	// because RenderBufferedOneXLUSprite converts the view depth CalcScreenCoors returns into
	// a real screen z (the 1/z map against the near and far clip) and puts that in the vertex.
	// The world is already in the depth buffer by the time RenderEffects runs, and nothing was
	// drawn where the sky is, so an unobstructed light still passes.
	//
	// An earlier note here claimed the test could not work because the sprite carries view
	// depth. That was wrong, and it was wrong for the usual reason: it was written from a run
	// where this pass was hooked into RenderEffects_new, the renderer this fork does not run,
	// so BOTH arms drew nothing. Measured properly from one viewpoint at 23:00 outside the
	// Ocean View - the band of street lights that used to lie across the hotel's facade is
	// gone, its own door coronas are untouched, and two open-sky yaws changed 0.0003% and
	// 0.0000035% of their pixels, i.e. the lights that should stay, stay.
	//
	// The game's own coronas are drawn WITHOUT the test and use a line-of-sight check instead;
	// that is right for them (a corona sits on the lamp it belongs to and would z-fight it) and
	// wrong here, where the light is hundreds of metres away and the occluder is a whole
	// building. Throwing rays was tried anyway and over-culled badly: 1579 in range over open
	// water, 3 judged visible.
	RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void*)TRUE);
	RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void*)TRUE);
	RwRenderStateSet(rwRENDERSTATESRCBLEND, (void*)rwBLENDONE);
	RwRenderStateSet(rwRENDERSTATEDESTBLEND, (void*)rwBLENDONE);
	RwRenderStateSet(rwRENDERSTATETEXTURERASTER, RwTextureGetRaster(gpCoronaTexture[0]));

	int32 nOn = 0, nDist = 0, nProj = 0, nDrawn = 0;
	const CVector &campos = TheCamera.GetPosition();
	float recipz = 1.0f/RwCameraGetNearClipPlane(Scene.camera);


	for(int32 i = 0; i < ms_numLights; i++){
		CLodLight &l = ms_lights[i];

		if(!LightIsOnNow(l.lightType))
			continue;
		nOn++;

		// Cheap rejection before the projection: distance costs nothing and throws away
		// most of the table on any given frame.
		//
		// Where the real corona stops is the NEARER of two things, which is the min
		// project2dfx takes as well (its fObjectDrawDistance vs m_lodDistances[2]): the
		// light's own draw distance out of the DFF, and the distance at which the entity
		// itself stops being rendered - past that PreRender never runs and the corona is
		// gone whatever the DFF says.
		float dist = (l.pos - campos).Magnitude();
		float nearDist = Min(l.dist, l.lodDist*TheCamera.LODDistMultiplier);
		// Deliberately OVERLAPPING the real corona and cross-fading under it, which is what
		// project2dfx does over its last 30 m. This used to start exactly where the real one
		// stopped, and CCoronas has already faded that one down over its own last half, so
		// the handover went through a dip. Starting a quarter early fills it.
		float fadeStart = nearDist*0.75f;
		if(dist < fadeStart || dist > LODLIGHT_FAR)
			continue;
		nDist++;

		CVector spriteCoors;
		float spritew, spriteh;
		if(!CSprite::CalcScreenCoors(l.pos, &spriteCoors, &spritew, &spriteh, true))
			continue;	// behind the camera or past the far clip
		nProj++;

		float fade = Min((dist - fadeStart)/Max(nearDist - fadeStart, 1.0f), 1.0f);
		fade *= Min((LODLIGHT_FAR - dist)/LODLIGHT_FADE, 1.0f);
		int32 intensity = 255.0f*fade;
		if(intensity <= 0)
			continue;

		// In fog a corona spreads and dims - straight out of project2dfx, which is the only
		// place the weather reaches this pass at all.
		float fogMult = 1.0f + Min(40.0f, spriteCoors.z)*CWeather::Foggyness*0.025f;
		float h = spriteh * l.size * fogMult;
		// Under a third of a pixel there is nothing to see and the blend still costs. The
		// same 0.35 cutoff project2dfx uses, and out here it throws away a lot.
		if(h < 0.35f)
			continue;
		nDrawn++;

		CSprite::RenderBufferedOneXLUSprite(
			spriteCoors.x, spriteCoors.y, spriteCoors.z,
			spritew * l.size * fogMult, h,
			(intensity * l.col.r)/(256.0f*fogMult), (intensity * l.col.g)/(256.0f*fogMult),
			(intensity * l.col.b)/(256.0f*fogMult),
			255, recipz, 255);
	}

	CSprite::FlushSpriteBuffer();

#ifndef MASTER
	// Which filter is eating them, once a second. Printed rather than guessed at: every one of
	// these counters has caught something - a pass hooked into the wrong renderer printed
	// nothing at all rather than zeros, and that is what gave it away.
	if(getenv("LODLIGHT_TRACE") && (CTimer::GetFrameCounter() % 30) == 0){
		printf("[LodLight] total %d on %d inrange %d projected %d drawn %d"
		       " | loddist %.0f far %.0f camfar %.0f\n",
		       ms_numLights, nOn, nDist, nProj, nDrawn,
		       LOD_DISTANCE, LODLIGHT_FAR, RwCameraGetFarClipPlane(Scene.camera));
		fflush(stdout);
	}
#endif

	RwRenderStateSet(rwRENDERSTATESRCBLEND, (void*)rwBLENDSRCALPHA);
	RwRenderStateSet(rwRENDERSTATEDESTBLEND, (void*)rwBLENDINVSRCALPHA);
	RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void*)FALSE);
	RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void*)TRUE);
	RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void*)TRUE);

	POP_RENDERGROUP();
}

#endif	// LOD_LIGHTS
