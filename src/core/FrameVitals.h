#pragma once

// Where a frame's milliseconds went: the development build's own profiler.
//
// It exists because the console cannot be measured from outside. xemon reports fps and
// temperatures and per-hardware-thread load, but it has NO CPU-versus-GPU split, so the one
// question an optimisation pass starts with - "is the frame long because we are computing too
// much or because we are waiting for the GPU" - can only be answered by the title itself. The
// answer is the time spent blocked in the buffer swap: that is where a GPU that cannot keep up
// makes the CPU wait.
//
// Four numbers per frame, three of them measured and one derived:
//   logic    CGame::Process and the audio service - the game's own thinking
//   submit   building and submitting the frame's draw calls
//   present  blocked in RwCameraEndUpdate + RsCameraShowRaster: the GPU's bill
//   other    whatever is left of the frame, which should be small
//
// Reported as a batch (so one unlucky frame does not set the tone) plus a line the moment a
// frame goes long, naming the part that was long. A hitch nobody can name is a hitch nobody
// can fix.
//
// Nothing of this exists in a MASTER build.

#ifndef FRAMEVITALS_H
#define FRAMEVITALS_H

// The logic stage, broken down. A hitch that says only "logic 46 ms" names the stage, not the
// work, so each part that could plausibly hold tens of milliseconds gets its own pair of calls.
// They do not nest, and a part that is not entered in a frame simply reads zero.
enum {
	VITALS_STREAM,      // CStreaming::Update - the disc, and the model/texture conversions
	VITALS_SCRIPT,      // CTheScripts::Process
	VITALS_WORLD,       // CWorld::Process - physics and the entity update
	VITALS_POPULATION,  // CPopulation::Update - peds and the cars that come with them
	VITALS_CAMERA,      // TheCamera.Process
	VITALS_AUDIO,       // DMAudio.Service

	// Inside the streaming part, which is the one that spikes. These overlap VITALS_STREAM on
	// purpose: it stays the total, and these say what the total was spent on.
	VITALS_CONVERT_DFF, // ConvertBufferToObject on a model: building it out of the read buffer
	VITALS_CONVERT_TXD, // the same for a texture dictionary - the upload is in here
	VITALS_DISC_WAIT,   // blocked in CdStreamSync, i.e. waiting for the drive itself
	VITALS_COLLISION,   // CColStore: the collision the player is about to need
	VITALS_ANIM,        // an animation block, which the stream ids put just past the collisions
	VITALS_EVICT,       // MakeSpaceFor - throwing models out to fit the new one in
	VITALS_DELFAR,      // DeleteFarAwayRwObjects
	VITALS_SCAN,        // AddModelsToRequestList - the sweep over what is near the camera
	VITALS_BIGBUILD,    // LoadBigBuildingsWhenNeeded
	VITALS_ZONESTREAM,  // StreamVehiclesAndPeds + StreamZoneModels - what the zone asks for
	VITALS_LOADREQ,     // LoadRequestedModels: the channel bookkeeping around the conversions
	VITALS_PURGE,       // the sweep at the end of Update that drops unwanted requests

	// The submit stage, which is the other half of the frame: the CPU time spent building and
	// handing over the draw calls. Measured on the console it is about 7 ms of an 11 ms frame
	// with the scan-out wait taken out, so it is worth the same treatment the logic stage got.
	VITALS_RENDERLIST,  // CRenderer::ConstructRenderList
	VITALS_PRERENDER,   // CRenderer::PreRender
	VITALS_RENDERSCENE, // RenderScene: the world, everything below included
	VITALS_ROADS,       // CRenderer::RenderRoads
	VITALS_BARROADS,    // CRenderer::RenderEverythingBarRoads - the buildings, peds and cars
	VITALS_WATER,       // CWaterLevel::RenderWater + RenderTransparentWater
	VITALS_CLOUDS,      // CClouds::Render + the horizon
	VITALS_RENDEREFFECTS, // RenderEffects and the motion blur
	VITALS_RENDER2D,    // Render2dStuff: the HUD, the radar, the menus

	VITALS_PART_COUNT
};

#ifndef MASTER

// Called in this order, once each per frame, from Idle (src/core/main.cpp).
void FrameVitals_BeginFrame(void);
void FrameVitals_BeginLogic(void);
void FrameVitals_EndLogic(void);
void FrameVitals_BeginPresent(void);
void FrameVitals_EndPresentAndReport(void);

void FrameVitals_BeginPart(int part);
void FrameVitals_EndPart(int part);




#else

#define FrameVitals_BeginFrame()            ((void)0)
#define FrameVitals_BeginLogic()            ((void)0)
#define FrameVitals_EndLogic()              ((void)0)
#define FrameVitals_BeginPresent()          ((void)0)
#define FrameVitals_EndPresentAndReport()   ((void)0)
#define FrameVitals_BeginPart(part)         ((void)0)
#define FrameVitals_EndPart(part)           ((void)0)

#endif // MASTER

// Outside the MASTER guard, because the call sites are: a scope in a function with several
// returns, which ConvertBufferToObject has. In MASTER it holds nothing and does nothing, and the
// part numbers it is handed have to exist there too - hence the enum above being unguarded.
struct CFrameVitalsPart
{
#ifndef MASTER
	int part;
	CFrameVitalsPart(int p) : part(p) { FrameVitals_BeginPart(p); }
	// Early, for what must not be counted into the part: the "took N ms" line a slow load prints
	// costs milliseconds of its own on the console, and it used to land inside the dff or txd
	// figure the hitch hunt then reads.
	void End(void) { if(part >= 0){ FrameVitals_EndPart(part); part = -1; } }
	~CFrameVitalsPart() { End(); }
#else
	CFrameVitalsPart(int) {}
	void End(void) {}
#endif
};

#endif // FRAMEVITALS_H
