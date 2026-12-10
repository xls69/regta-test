#ifndef __GTA_LODLIGHTS_H__
#define __GTA_LODLIGHTS_H__

#ifdef LOD_LIGHTS

// Coronas for the map's own 2dfx lights out past the distance at which their buildings stop
// being drawn, so a night skyline keeps its lights instead of going dark at LOD_DISTANCE.
//
// The game already draws these where the building is visible: CEntity::PreRender ->
// ProcessLightsForEntity, once per rendered entity. This picks up where that stops, and
// deliberately cross-fades UNDER it over the last quarter - see the near cutoff in Render.
struct CLodLight
{
	CVector pos;		// world space, computed once: nothing that carries a 2dfx light moves
	CRGBA   col;
	float   size;
	float   dist;		// the light's OWN draw distance from the DFF - where its real corona stops
	float   lodDist;	// the MODEL's draw distance, unscaled by LODDistMultiplier: past this the
				// entity is not rendered at all and its corona stops with it
	uint8   lightType;	// LIGHT_ from 2dEffect.h - only the day/night half of it is used
};

class CPtrList;

class CLodLights
{
	static CLodLight *ms_lights;
	static int32 ms_numLights;
	static void CollectFrom(CPtrList &list, int pass, int32 &count, int32 &instances);
public:
	// The menu switch, bound in MenuScreensCustom.cpp - it owns the ini key too. Read in TWO
	// places: Render skips the pass, and Init skips building the table. That is why the menu
	// entry is disableIfGameLoaded, the way antialiasing is - the table is built when a game
	// starts, so it can only honestly be decided before a game starts, not in the middle of one.
	static bool ms_bEnabled;
	static void Init(void);
	static void Shutdown(void);
	static void Render(void);
	static int32 GetNumLights(void) { return ms_numLights; }
};

#endif	// LOD_LIGHTS

#endif	// __GTA_LODLIGHTS_H__
