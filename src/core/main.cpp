#include "common.h"
#include <time.h>
#include "rpmatfx.h"
#include "rphanim.h"
#include "rpskin.h"
#include "rtbmp.h"
#include "rtpng.h"
#ifdef ANISOTROPIC_FILTERING
#include "rpanisot.h"
#endif

#include "main.h"
#include "CdStream.h"
#include "General.h"
#include "RwHelper.h"
#include "Clouds.h"
#include "Draw.h"
#include "Sprite2d.h"
#include "Renderer.h"
#include "Coronas.h"
#include "LodLights.h"
#include "WaterLevel.h"
#include "Weather.h"
#include "Glass.h"
#include "WaterCannon.h"
#include "SpecialFX.h"
#include "Shadows.h"
#include "Skidmarks.h"
#include "Antennas.h"
#include "Rubbish.h"
#include "Particle.h"
#include "Pickups.h"
#include "WeaponEffects.h"
#include "WeaponInfo.h"
#include "Weapon.h"
#include "PlayerPed.h"
#include "CivilianPed.h"
#include "PointLights.h"
#include "Fluff.h"
#include "Replay.h"
#include "Camera.h"
#include "World.h"
#include "Ped.h"
#include "Font.h"
#include "Pad.h"
#include "Hud.h"
#include "User.h"
#include "Messages.h"
#include "Darkel.h"
#include "Garages.h"
#include "MusicManager.h"
#include "VisibilityPlugins.h"
#include "NodeName.h"
#include "DMAudio.h"
#include "CutsceneMgr.h"
#include "Lights.h"
#include "Credits.h"
#include "ZoneCull.h"
#include "Timecycle.h"
#include "FrameVitals.h"
#include "TxdStore.h"
#include "FileMgr.h"
#include "Text.h"
#include "RpAnimBlend.h"
#include "Frontend.h"
#include "AnimViewer.h"
#include "Script.h"
#include "PathFind.h"
#include "CarCtrl.h"
#include "sampman.h"
#include "Debug.h"
#include "Console.h"
#include "timebars.h"
#include "GenericGameStorage.h"
#include "PCSave.h"
#include "Pools.h"
#include "Streaming.h"
#include "ModelInfo.h"
#include "Automobile.h"
#include "MemoryCard.h"
#include "MemoryHeap.h"
#include "SceneEdit.h"
#include "debugmenu.h"
#include "Clock.h"
#include "Occlusion.h"
#include "Ropes.h"
#include "postfx.h"
#include "custompipes.h"
#include "PlayerSkin.h"
#include "Radar.h"
#include "screendroplets.h"
#include "VarConsole.h"
#ifdef USE_OUR_VERSIONING
#include "GitSHA1.h"
#endif

GlobalScene Scene;

uint8 work_buff[55000];
char gString[256];
char gString2[512];
wchar gUString[256];
wchar gUString2[256];

float FramesPerSecond = 30.0f;

#ifdef _XBOX
// The end of the frame's 3D part: librw replays the multisampled EDRAM bands there and puts the
// picture in the backbuffer, so the colour filter and the HUD draw into a plain frame. Does nothing
// when multisampling is off (librw, d3ddevice.cpp).
// Only frames marked with TILED_FRAME() before their clear are tiled: the ones that draw the 3D scene.
// The menus and loading screens are 2D and draw into the backbuffer as without multisampling.
namespace rw { namespace d3d { void tileNextFrame(void); void endTiledScene(void); } }
#define TILED_FRAME() rw::d3d::tileNextFrame()
#define END_TILED_SCENE() rw::d3d::endTiledScene()
#else
#define TILED_FRAME()
#define END_TILED_SCENE()
#endif

bool gbPrintShite = false;
bool gbModelViewer;
bool gbAimTrace;	// the aimtrace dev switch, read by the weapon code as well as by the loop below.
			// Outside TIMEBARS on purpose: Weapon.cpp reads it in every configuration.
#ifdef TIMEBARS
bool gbShowTimebars;
#endif
#ifdef DRAW_GAME_VERSION_TEXT
bool gbDrawVersionText; // Our addition, we think it was always enabled on !MASTER builds
#endif
#ifdef NO_MOVIES
bool gbNoMovies;
#endif

volatile int32 frameCount;

RwRGBA gColourTop;

bool gameAlreadyInitialised;

float NumberOfChunksLoaded;
#define TOTALNUMCHUNKS 95.0f

bool g_SlowMode = false;
char version_name[64];


void GameInit(void);
void SystemInit(void);
void TheGame(void);

#ifdef DEBUGMENU
void DebugMenuPopulate(void);
#endif

#ifndef FINAL
bool gbPrintMemoryUsage;
#endif

#ifdef GTA_PS2
#define WANT_TO_LOAD TheMemoryCard.m_bWantToLoad
#define FOUND_GAME_TO_LOAD TheMemoryCard.b_FoundRecentSavedGameWantToLoad
#else
#define WANT_TO_LOAD FrontEndMenuManager.m_bWantToLoad
#define FOUND_GAME_TO_LOAD b_FoundRecentSavedGameWantToLoad
#endif

#ifdef NEW_RENDERER
bool gbNewRenderer;
#endif
#ifdef FIX_BUGS
// need to clear stencil for mblur fx. no idea why it works in the original game
// also for clearing out water rects in new renderer
#define CLEARMODE (rwCAMERACLEARZ | rwCAMERACLEARSTENCIL)
#else
#define CLEARMODE (rwCAMERACLEARZ)
#endif

bool bDisplayNumOfAtomicsRendered = false;
bool bDisplayPosn = false;

#ifdef __MWERKS__
void
debug(char *fmt, ...)
{
#ifndef MASTER
	// TODO put something here
#endif
}

void
Error(char *fmt, ...)
{
#ifndef MASTER
	// TODO put something here
#endif
}
#endif

void
ValidateVersion()
{
	int32 file = CFileMgr::OpenFile("models\\coll\\peds.col", "rb");
	char buff[128];

#ifdef FIX_BUGS
	if ( file != 0 )	// OpenFile returns 0, not -1, when the file does not open
#else
	if ( file != -1 )
#endif
	{
		CFileMgr::Seek(file, 100, SEEK_SET);
		
		for ( int i = 0; i < 128; i++ )
		{
			CFileMgr::Read(file, &buff[i], sizeof(char));
			buff[i] -= 23;
			if ( buff[i] == '\0' )
				break;
			CFileMgr::Seek(file, 99, SEEK_CUR);
		}
		
		if ( !strncmp(buff, "grandtheftauto3", 15) )
		{
			strncpy(version_name, &buff[15], 64);
			CFileMgr::CloseFile(file);
			return;
		}
	}

#ifdef _XBOX
	// Before the loading screen, not after it: nothing is drawn on the console this early, and
	// LoadingScreen never returns here, so a message put after it was never reached.
	USERERROR("Invalid version: could not read the game version from models\\coll\\peds.col (missing, or not GTA: Vice City data)");
#endif
	LoadingScreen("Invalid version", NULL, NULL);

	while(true)
	{
		;
	}
}

bool
DoRWStuffStartOfFrame(int16 TopRed, int16 TopGreen, int16 TopBlue, int16 BottomRed, int16 BottomGreen, int16 BottomBlue, int16 Alpha)
{
	CRGBA TopColor(TopRed, TopGreen, TopBlue, Alpha);
	CRGBA BottomColor(BottomRed, BottomGreen, BottomBlue, Alpha);

	CDraw::CalculateAspectRatio();
	CameraSize(Scene.camera, nil, SCREEN_VIEWWINDOW, SCREEN_ASPECT_RATIO);
	CVisibilityPlugins::SetRenderWareCamera(Scene.camera);
	RwCameraClear(Scene.camera, &TopColor.rwRGBA, CLEARMODE);

	if(!RsCameraBeginUpdate(Scene.camera))
		return false;

	CSprite2d::InitPerFrame();

	if(Alpha != 0)
		CSprite2d::DrawRect(CRect(0.0f, 0.0f, SCREEN_WIDTH, SCREEN_HEIGHT), BottomColor, BottomColor, TopColor, TopColor);

	return true;
}

bool
DoRWStuffStartOfFrame_Horizon(int16 TopRed, int16 TopGreen, int16 TopBlue, int16 BottomRed, int16 BottomGreen, int16 BottomBlue, int16 Alpha)
{
	CDraw::CalculateAspectRatio();
	CameraSize(Scene.camera, nil, SCREEN_VIEWWINDOW, SCREEN_ASPECT_RATIO);
	CVisibilityPlugins::SetRenderWareCamera(Scene.camera);
	RwCameraClear(Scene.camera, &gColourTop, CLEARMODE);

	if(!RsCameraBeginUpdate(Scene.camera))
		return false;

	TheCamera.m_viewMatrix.Update();
	CClouds::RenderBackground(TopRed, TopGreen, TopBlue, BottomRed, BottomGreen, BottomBlue, Alpha);

	return true;
}

// This is certainly a very useful function
void
DoRWRenderHorizon(void)
{
	CClouds::RenderHorizon();
}

void
DoFade(void)
{
	if(CTimer::GetIsPaused())
		return;

#ifdef PS2_MENU
	if(TheMemoryCard.JustLoadedDontFadeInYet){
		TheMemoryCard.JustLoadedDontFadeInYet = false;
		TheMemoryCard.TimeStartedCountingForFade = CTimer::GetTimeInMilliseconds();
	}
#else
	if(JustLoadedDontFadeInYet){
		JustLoadedDontFadeInYet = false;
		TimeStartedCountingForFade = CTimer::GetTimeInMilliseconds();
	}
#endif

#ifdef PS2_MENU
	if(TheMemoryCard.StillToFadeOut){
		if(CTimer::GetTimeInMilliseconds() - TheMemoryCard.TimeStartedCountingForFade > TheMemoryCard.TimeToStayFadedBeforeFadeOut){
			TheMemoryCard.StillToFadeOut = false;
#else
	if(StillToFadeOut){
		if(CTimer::GetTimeInMilliseconds() - TimeStartedCountingForFade > TimeToStayFadedBeforeFadeOut){
			StillToFadeOut = false;
#endif
			TheCamera.Fade(3.0f, FADE_IN);
			TheCamera.ProcessFade();
			TheCamera.ProcessMusicFade();
		}else{
			TheCamera.SetFadeColour(0, 0, 0);
			TheCamera.Fade(0.0f, FADE_OUT);
			TheCamera.ProcessFade();
		}
	}

	if(CDraw::FadeValue != 0 || FrontEndMenuManager.m_PrefsBrightness < 256){
		CSprite2d *splash = LoadSplash(nil);

		CRGBA fadeColor;
		CRect rect;
		int fadeValue = CDraw::FadeValue;
		float brightness = Min(FrontEndMenuManager.m_PrefsBrightness, 256);
		if(brightness <= 50)
			brightness = 50;
		if(FrontEndMenuManager.m_bMenuActive)
			brightness = 256;

		if(TheCamera.m_FadeTargetIsSplashScreen)
			fadeValue = 0;

		float fade = fadeValue + 256 - brightness;
		if(fade == 0){
			fadeColor.r = 0;
			fadeColor.g = 0;
			fadeColor.b = 0;
			fadeColor.a = 0;
		}else{
			fadeColor.r = fadeValue * CDraw::FadeRed / fade;
			fadeColor.g = fadeValue * CDraw::FadeGreen / fade;
			fadeColor.b = fadeValue * CDraw::FadeBlue / fade;
			int alpha = 255 - brightness*(256 - fadeValue)/256;
			if(alpha < 0)
				alpha = 0;
			fadeColor.a = alpha;
		}

		TheCamera.GetScreenRect(rect);
		CSprite2d::DrawRect(rect, fadeColor);

		if(CDraw::FadeValue != 0 && TheCamera.m_FadeTargetIsSplashScreen){
			RwRenderStateSet(rwRENDERSTATETEXTUREFILTER, (void*)rwFILTERLINEAR);
			fadeColor.r = 255;
			fadeColor.g = 255;
			fadeColor.b = 255;
			fadeColor.a = CDraw::FadeValue;
			splash->Draw(CRect(0.0f, 0.0f, SCREEN_WIDTH, SCREEN_HEIGHT), fadeColor, fadeColor, fadeColor, fadeColor);
		}
	}
}

bool
RwGrabScreen(RwCamera *camera, RwChar *filename)
{
	char temp[255];
	RwImage *pImage = RsGrabScreen(camera);
	bool result = true;

	if (pImage == nil)
		return false;

	strcpy(temp, CFileMgr::GetRootDirName());
	strcat(temp, filename);

#ifndef LIBRW
	if (RtBMPImageWrite(pImage, &temp[0]) == nil)
#else
	if (RtPNGImageWrite(pImage, &temp[0]) == nil)
#endif
		result = false;
	RwImageDestroy(pImage);
	return result;
}

#define TILE_WIDTH 576
#define TILE_HEIGHT 432

void
DoRWStuffEndOfFrame(void)
{
	CDebug::DisplayScreenStrings();	// custom
	CDebug::DebugDisplayTextBuffer();
	FlushObrsPrintfs();
	// The swap. Whatever the CPU waits here is the GPU's bill, and it is the one number that
	// says whether a long frame is too much computing or too much drawing - a question xemon
	// cannot answer, because it has no CPU-versus-GPU split.
	FrameVitals_BeginPresent();
	RwCameraEndUpdate(Scene.camera);
	RsCameraShowRaster(Scene.camera);
	FrameVitals_EndPresentAndReport();
#ifndef MASTER
	char s[48];
#ifdef THIS_IS_STUPID
	if (CPad::GetPad(1)->GetLeftShockJustDown()) {
		// try using both controllers for this thing... crazy bastards
		if (CPad::GetPad(0)->GetRightStickY() > 0) {
			sprintf(s, "screen%d%d.ras", CClock::ms_nGameClockHours, CClock::ms_nGameClockMinutes);
			// TODO
			//RtTileRender(Scene.camera, TILE_WIDTH * 2, TILE_HEIGHT * 2, TILE_WIDTH, TILE_HEIGHT, &NewTileRendererCB, nil, s);
		} else {
			sprintf(s, "screen%d%d.bmp", CClock::ms_nGameClockHours, CClock::ms_nGameClockMinutes);
			RwGrabScreen(Scene.camera, s);
		}
	}
#else
#ifdef GTA_PC_CONTROLS
	if (CPad::GetPad(1)->GetLeftShockJustDown() || CPad::GetPad(0)->GetFJustDown(11))
#else
	if (CPad::GetPad(1)->GetLeftShockJustDown())
#endif
	{
		sprintf(s, "screen_%011lld.png", time(nil));
		RwGrabScreen(Scene.camera, s);
	}
#endif
#endif // !MASTER
}

static RwBool 
PluginAttach(void)
{
	if( !RpWorldPluginAttach() )
	{
		printf("Couldn't attach world plugin\n");
		
		return FALSE;
	}
	
	if( !RpSkinPluginAttach() )
	{
		printf("Couldn't attach RpSkin plugin\n");
		
		return FALSE;
	}
#ifndef LIBRW
	if (!RtAnimInitialize())
	{
		return FALSE;
	}
#endif
	if( !RpHAnimPluginAttach() )
	{
		printf("Couldn't attach RpHAnim plugin\n");
		
		return FALSE;
	}
	
	if( !NodeNamePluginAttach() )
	{
		printf("Couldn't attach node name plugin\n");
		
		return FALSE;
	}
	
	if( !CVisibilityPlugins::PluginAttach() )
	{
		printf("Couldn't attach visibility plugins\n");
		
		return FALSE;
	}
	
	if( !RpAnimBlendPluginAttach() )
	{
		printf("Couldn't attach RpAnimBlend plugin\n");
		
		return FALSE;
	}
	
	if( !RpMatFXPluginAttach() )
	{
		printf("Couldn't attach RpMatFX plugin\n");
		
		return FALSE;
	}
#ifdef ANISOTROPIC_FILTERING
	RpAnisotPluginAttach();
#endif
#ifdef EXTENDED_PIPELINES
	CustomPipes::CustomPipeRegister();
#endif

	return TRUE;
}

#ifdef GTA_PS2
#define NUM_PREALLOC_ATOMICS 1800
#define NUM_PREALLOC_CLUMPS 80
#define NUM_PREALLOC_FRAMES 2600
#define NUM_PREALLOC_GEOMETRIES 850
#define NUM_PREALLOC_TEXDICTS 121
#define NUM_PREALLOC_TEXTURES 1700
#define NUM_PREALLOC_MATERIALS 2600
bool preAlloc;

void
PreAllocateRwObjects(void)
{
	int i;

	PUSH_MEMID(MEMID_PRE_ALLOC);
	void **tmp = new void*[0x8000];
	preAlloc = true;

	for(i = 0; i < NUM_PREALLOC_ATOMICS; i++)
		tmp[i] = RpAtomicCreate();
	for(i = 0; i < NUM_PREALLOC_ATOMICS; i++)
		RpAtomicDestroy((RpAtomic*)tmp[i]);

	for(i = 0; i < NUM_PREALLOC_CLUMPS; i++)
		tmp[i] = RpClumpCreate();
	for(i = 0; i < NUM_PREALLOC_CLUMPS; i++)
		RpClumpDestroy((RpClump*)tmp[i]);

	for(i = 0; i < NUM_PREALLOC_FRAMES; i++)
		tmp[i] = RwFrameCreate();
	for(i = 0; i < NUM_PREALLOC_FRAMES; i++)
		RwFrameDestroy((RwFrame*)tmp[i]);

	for(i = 0; i < NUM_PREALLOC_GEOMETRIES; i++)
		tmp[i] = RpGeometryCreate(0, 0, 0);
	for(i = 0; i < NUM_PREALLOC_GEOMETRIES; i++)
		RpGeometryDestroy((RpGeometry*)tmp[i]);

	for(i = 0; i < NUM_PREALLOC_TEXDICTS; i++)
		tmp[i] = RwTexDictionaryCreate();
	for(i = 0; i < NUM_PREALLOC_TEXDICTS; i++)
		RwTexDictionaryDestroy((RwTexDictionary*)tmp[i]);

	for(i = 0; i < NUM_PREALLOC_TEXTURES; i++)
		tmp[i] = RwTextureCreate(RwRasterCreate(0, 0, 0, 0));
	for(i = 0; i < NUM_PREALLOC_TEXDICTS; i++)
		RwTextureDestroy((RwTexture*)tmp[i]);

	for(i = 0; i < NUM_PREALLOC_MATERIALS; i++)
		tmp[i] = RpMaterialCreate();
	for(i = 0; i < NUM_PREALLOC_MATERIALS; i++)
		RpMaterialDestroy((RpMaterial*)tmp[i]);

	delete[] tmp;
	preAlloc = false;
	POP_MEMID();
}
#endif

static RwBool 
Initialise3D(void *param)
{
	PUSH_MEMID(MEMID_RENDER);

#ifndef MASTER
	VarConsole.Add("Display number of atomics rendered", &bDisplayNumOfAtomicsRendered, true);
	VarConsole.Add("Display posn and framerate", &bDisplayPosn, true);
#endif

	if (RsRwInitialize(param))
	{
		POP_MEMID();

#ifdef DEBUGMENU
		DebugMenuInit();
		DebugMenuPopulate();
#endif // !DEBUGMENU
		return CGame::InitialiseRenderWare();
	}
	POP_MEMID();

	return (FALSE);
}

static void 
Terminate3D(void)
{
	CGame::ShutdownRenderWare();
#ifdef DEBUGMENU
	DebugMenuShutdown();
#endif // !DEBUGMENU
	
	RsRwTerminate();

	return;
}

CSprite2d splash;
int splashTxdId = -1;

CSprite2d*
LoadSplash(const char *name)
{
	RwTexDictionary *txd;
	char filename[140];
	RwTexture *tex = nil;

	if(name == nil)
		return &splash;
	if(splashTxdId == -1)
		splashTxdId = CTxdStore::AddTxdSlot("splash");

	txd = CTxdStore::GetSlot(splashTxdId)->texDict;
	if(txd)
		tex = RwTexDictionaryFindNamedTexture(txd, name);
	// if texture is found, splash was already set up below

	if(tex == nil){
		CFileMgr::SetDir("TXD\\");
		sprintf(filename, "%s.txd", name);
		if(splash.m_pTexture)
			splash.Delete();
		if(txd)
			CTxdStore::RemoveTxd(splashTxdId);
		CTxdStore::LoadTxd(splashTxdId, filename);
		CTxdStore::AddRef(splashTxdId);
		CTxdStore::PushCurrentTxd();
		CTxdStore::SetCurrentTxd(splashTxdId);
		splash.SetTexture(name);
		CTxdStore::PopCurrentTxd();
		CFileMgr::SetDir("");
	}

	return &splash;
}

void
DestroySplashScreen(void)
{
	splash.Delete();
	if(splashTxdId != -1)
		CTxdStore::RemoveTxdSlot(splashTxdId);
	splashTxdId = -1;
}

Const char*
GetRandomSplashScreen(void)
{
	int index;
	static int index2 = 0;
	static char splashName[128];
	static int splashIndex[12] = {
		1, 2,
		3, 4,
		5, 11,
		6, 8,
		9, 10,
		7, 12
	};

	index = splashIndex[2*index2 + CGeneral::GetRandomNumberInRange(0, 2)];
	index2++;
	if(index2 == 6)
		index2 = 0;
	sprintf(splashName, "loadsc%d", index);
	return splashName;
}

Const char*
GetLevelSplashScreen(int level)
{
	static Const char *splashScreens[4] = {
		nil,
		"splash1",
		"splash2",
		"splash3",
	};

	return splashScreens[level];
}

void
ResetLoadingScreenBar()
{
	NumberOfChunksLoaded = 0.0f;
}

void
LoadingScreen(const char *str1, const char *str2, const char *splashscreen)
{
	CSprite2d *splash;

#ifndef MASTER
	{	// the stage a load stopped at and the memory left then, when the screen says no more
		char mem[32] = "";
#ifdef _XBOX
		extern unsigned xenon_free_memory_kb(void);	// skel/xenon/xenon.cpp
		sprintf(mem, ", free %u KB", xenon_free_memory_kb());
#endif
		debug("loading: %s / %s%s\n", str1 ? str1 : "", str2 ? str2 : "", mem);
	}
#endif

#ifdef DISABLE_LOADING_SCREEN
	if (str1 && str2)
		return;
#endif

#ifndef RANDOMSPLASH
	splashscreen = "LOADSC0";
#endif

	splash = LoadSplash(splashscreen);

#ifndef GTA_PS2
	if(RsGlobal.quit)
		return;
#endif

	if(DoRWStuffStartOfFrame(0, 0, 0, 0, 0, 0, 255)){
		CSprite2d::SetRecipNearClip();
		CSprite2d::InitPerFrame();
		CFont::InitPerFrame();
		DefinedState();
		RwRenderStateSet(rwRENDERSTATETEXTUREADDRESS, (void*)rwTEXTUREADDRESSCLAMP);
		splash->Draw(CRect(0.0f, 0.0f, SCREEN_WIDTH, SCREEN_HEIGHT), CRGBA(255, 255, 255, 255));

		if(str1){
			NumberOfChunksLoaded += 1;

#ifndef RANDOMSPLASH
			float hpos = SCREEN_SCALE_X(40);
			float length = SCREEN_WIDTH - SCREEN_SCALE_X(80);
			float top = SCREEN_HEIGHT - SCREEN_SCALE_Y(14);
			float bottom = top + SCREEN_SCALE_Y(5);
#else
			float hpos = SCREEN_STRETCH_X(40);
			float length = SCREEN_STRETCH_X(440);
			// this is rather weird
			float top = SCREEN_STRETCH_Y(407.4f - 7.0f/3.0f);
			float bottom = SCREEN_STRETCH_Y(407.4f + 7.0f/3.0f);
#endif

			CSprite2d::DrawRect(CRect(hpos-1.0f, top-1.0f, hpos+length+1.0f, bottom+1.0f), CRGBA(40, 53, 68, 255));

			CSprite2d::DrawRect(CRect(hpos, top, hpos+length, bottom), CRGBA(155, 50, 125, 255));

			length *= NumberOfChunksLoaded/TOTALNUMCHUNKS;
			CSprite2d::DrawRect(CRect(hpos, top, hpos+length, bottom), CRGBA(255, 150, 225, 255));

			// this is done by the game but is unused
			CFont::SetBackgroundOff();
			CFont::SetScale(SCREEN_SCALE_X(2), SCREEN_SCALE_Y(2));
			CFont::SetPropOn();
			CFont::SetRightJustifyOn();
			CFont::SetDropShadowPosition(1);
			CFont::SetDropColor(CRGBA(0, 0, 0, 255));
			CFont::SetFontStyle(FONT_HEADING);

#ifdef CHATTYSPLASH
			// my attempt
			static wchar tmpstr[80];
			float yscale = SCREEN_SCALE_Y(0.9f);
			top -= 45*yscale;
			CFont::SetScale(SCREEN_SCALE_X(0.75f), yscale);
			CFont::SetPropOn();
			CFont::SetRightJustifyOff();
			CFont::SetFontStyle(FONT_STANDARD);
			CFont::SetColor(CRGBA(255, 255, 255, 255));
			AsciiToUnicode(str1, tmpstr);
			CFont::PrintString(hpos, top, tmpstr);
			top += 22*yscale;
			if (str2) {
				AsciiToUnicode(str2, tmpstr);
				CFont::PrintString(hpos, top, tmpstr);
			}
#endif
		}

		CFont::DrawFonts();
 		DoRWStuffEndOfFrame();
	}
}

void
LoadingIslandScreen(const char *levelName)
{
	CSprite2d *splash;

	splash = LoadSplash(nil);
	if(!DoRWStuffStartOfFrame(0, 0, 0, 0, 0, 0, 255))
		return;

	CSprite2d::SetRecipNearClip();
	CSprite2d::InitPerFrame();
	CFont::InitPerFrame();
	DefinedState();
	CRGBA col = CRGBA(255, 255, 255, 255);
	CRGBA col2 = CRGBA(0, 0, 0, 255);
	CSprite2d::DrawRect(CRect(0.0f, 0.0f, SCREEN_WIDTH, SCREEN_HEIGHT), col2);
	splash->Draw(CRect(0.0f, 0.0f, SCREEN_WIDTH, SCREEN_HEIGHT), col, col, col, col);
	CFont::DrawFonts();
	DoRWStuffEndOfFrame();
}

void
ProcessSlowMode(void)
{  
	int16 lX = CPad::GetPad(0)->NewState.LeftStickX;
	int16 lY = CPad::GetPad(0)->NewState.LeftStickY;
	int16 rX = CPad::GetPad(0)->NewState.RightStickX;
	int16 rY = CPad::GetPad(0)->NewState.RightStickY;
	int16 L1 = CPad::GetPad(0)->NewState.LeftShoulder1;
	int16 L2 = CPad::GetPad(0)->NewState.LeftShoulder2;
	int16 R1 = CPad::GetPad(0)->NewState.RightShoulder1;
	int16 R2 = CPad::GetPad(0)->NewState.RightShoulder2;
	int16 up = CPad::GetPad(0)->NewState.DPadUp;
	int16 down = CPad::GetPad(0)->NewState.DPadDown;
	int16 left = CPad::GetPad(0)->NewState.DPadLeft;
	int16 right = CPad::GetPad(0)->NewState.DPadRight;
	int16 start = CPad::GetPad(0)->NewState.Start;
	int16 select = CPad::GetPad(0)->NewState.Select;
	int16 square = CPad::GetPad(0)->NewState.Square;
	int16 triangle = CPad::GetPad(0)->NewState.Triangle;
	int16 cross = CPad::GetPad(0)->NewState.Cross;
	int16 circle = CPad::GetPad(0)->NewState.Circle;
	int16 L3 = CPad::GetPad(0)->NewState.LeftShock;
	int16 R3 = CPad::GetPad(0)->NewState.RightShock;
	int16 networktalk = CPad::GetPad(0)->NewState.NetworkTalk;
	int16 stop = true;
	
	do
	{
		if ( CPad::GetPad(1)->GetSelectJustDown() || CPad::GetPad(1)->GetStart() )
			break;
		
		if ( stop )
		{
			CTimer::Stop();
			stop = false;
		}
		
		CPad::UpdatePads();
		
		RwCameraBeginUpdate(Scene.camera);
		RwCameraEndUpdate(Scene.camera);
		
	} while (!CPad::GetPad(1)->GetSelectJustDown() && !CPad::GetPad(1)->GetStart());
	
	
	CPad::GetPad(0)->OldState.LeftStickX = lX;
	CPad::GetPad(0)->OldState.LeftStickY = lY;
	CPad::GetPad(0)->OldState.RightStickX = rX;
	CPad::GetPad(0)->OldState.RightStickY = rY;
	CPad::GetPad(0)->OldState.LeftShoulder1 = L1;
	CPad::GetPad(0)->OldState.LeftShoulder2 = L2;
	CPad::GetPad(0)->OldState.RightShoulder1 = R1;
	CPad::GetPad(0)->OldState.RightShoulder2 = R2;
	CPad::GetPad(0)->OldState.DPadUp = up;
	CPad::GetPad(0)->OldState.DPadDown = down;
	CPad::GetPad(0)->OldState.DPadLeft = left;
	CPad::GetPad(0)->OldState.DPadRight = right;
	CPad::GetPad(0)->OldState.Start = start;
	CPad::GetPad(0)->OldState.Select = select;
	CPad::GetPad(0)->OldState.Square = square;
	CPad::GetPad(0)->OldState.Triangle = triangle;
	CPad::GetPad(0)->OldState.Cross = cross;
	CPad::GetPad(0)->OldState.Circle = circle;
	CPad::GetPad(0)->OldState.LeftShock = L3;
	CPad::GetPad(0)->OldState.RightShock = R3;
	CPad::GetPad(0)->OldState.NetworkTalk = networktalk;
	CPad::GetPad(0)->NewState.LeftStickX = lX;
	CPad::GetPad(0)->NewState.LeftStickY = lY;
	CPad::GetPad(0)->NewState.RightStickX = rX;
	CPad::GetPad(0)->NewState.RightStickY = rY;
	CPad::GetPad(0)->NewState.LeftShoulder1 = L1;
	CPad::GetPad(0)->NewState.LeftShoulder2 = L2;
	CPad::GetPad(0)->NewState.RightShoulder1 = R1;
	CPad::GetPad(0)->NewState.RightShoulder2 = R2;
	CPad::GetPad(0)->NewState.DPadUp = up;
	CPad::GetPad(0)->NewState.DPadDown = down;
	CPad::GetPad(0)->NewState.DPadLeft = left;
	CPad::GetPad(0)->NewState.DPadRight = right;
	CPad::GetPad(0)->NewState.Start = start;
	CPad::GetPad(0)->NewState.Select = select;
	CPad::GetPad(0)->NewState.Square = square;
	CPad::GetPad(0)->NewState.Triangle = triangle;
	CPad::GetPad(0)->NewState.Cross = cross;
	CPad::GetPad(0)->NewState.Circle = circle;
	CPad::GetPad(0)->NewState.LeftShock = L3;
	CPad::GetPad(0)->NewState.RightShock = R3;
	CPad::GetPad(0)->NewState.NetworkTalk = networktalk;
}


float FramesPerSecondCounter;
int32 FrameSamples;

#ifndef MASTER
struct tZonePrint
{
	char name[11];
	char area[5];
	CRect rect;
};

tZonePrint ZonePrint[] =
{
	{ "DOWNTOWN", "GM", CRect(-1500.0f, 1500.0f, -300.0f, 980.0f)},
	{ "DOWNTOWS", "KB", CRect(-1200.0f, 980.0f, -300.0f, 435.0f)},
	{ "GOLF", "NT", CRect(-300.0f, 660.0f, 320.0f, -255.0f)},
	{ "LITTLEHA", "AG", CRect(-1250.0f, -310.0f, -746.0f, -926.0f)},
	{ "HAITI", "CJ", CRect(-1355.0f, 30.0f, -637.0f, -304.0f)},
	{ "HAITIN", "SM", CRect(-1355.0f, 435.0f, -637.0f, 30.0f)},
	{ "DOCKS", "AW", CRect(-1122.0f, -926.0f, -609.0f, -1575.0f)},
	{ "AIRPORT", "NT", CRect(-2000.0f, 200.0f, -871.0f, -2000.0f)},
	{ "STARISL", "CJ", CRect(-724.0f, -320.0f, -40.0f, -380.0f)},
	{ "CENT.ISLA", "NT", CRect(-163.0f, 1260.0f,  120.0f, 830.0f)},
	{ "MALL", "AW", CRect( 300.0f, 1266.0f,  483.0f, 995.0f)},
	{ "MANSION", "KB", CRect(-724.0f, -500.0f, -40.0f, -670.0f)},
	{ "NBEACH", "AS", CRect( 120.0f,  1340.0f,  900.0f,  600.0f)},
	{ "NBEACHBT", "AS", CRect( 200.0f, 680.0f,  660.0f, -50.0f)},
	{ "NBEACHW", "AS", CRect(-93.0f, 80.0f,  410.0f, -680.0f)},
	{ "OCEANDRV", "AC", CRect( 200.0f, -964.0f,  955.0f, -1797.0f)},
	{ "OCEANDN", "WS", CRect( 400.0f, 50.0f,  955.0f,  -964.0f)},
	{ "WASHINGTN", "AC", CRect(-320.0f, -487.0f,  500.0f, -1200.0f)},
	{ "WASHINBTM", "AC", CRect(-255.0f, -1200.0f,  500.0f, -1690.0f)}
};

void
PrintMemoryUsage(void)
{
// little hack
if(CPools::GetPtrNodePool() == nil)
return;

	// Style taken from LCS, modified for III
//	CFont::SetFontStyle(FONT_PAGER);
	CFont::SetFontStyle(FONT_BANK);
	CFont::SetBackgroundOff();
	CFont::SetWrapx(640.0f);
//	CFont::SetScale(0.5f, 0.75f);
	CFont::SetScale(0.4f, 0.75f);
	CFont::SetCentreOff();
	CFont::SetCentreSize(640.0f);
	CFont::SetJustifyOff();
	CFont::SetPropOn();
	CFont::SetColor(CRGBA(200, 200, 200, 200));
	CFont::SetBackGroundOnlyTextOff();
	CFont::SetDropShadowPosition(0);

	float y;

#ifdef USE_CUSTOM_ALLOCATOR
	y = 24.0f;
	sprintf(gString, "Total: %d blocks, %d bytes", gMainHeap.m_totalBlocksUsed, gMainHeap.m_totalMemUsed);
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Game: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_GAME), gMainHeap.GetMemoryUsed(MEMID_GAME));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "World: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_WORLD), gMainHeap.GetMemoryUsed(MEMID_WORLD));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Render: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_RENDER), gMainHeap.GetMemoryUsed(MEMID_RENDER));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "PreAlloc: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_PRE_ALLOC), gMainHeap.GetMemoryUsed(MEMID_PRE_ALLOC));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Default Models: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_DEF_MODELS), gMainHeap.GetMemoryUsed(MEMID_DEF_MODELS));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Textures: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_TEXTURES), gMainHeap.GetMemoryUsed(MEMID_TEXTURES));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Streaming: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_STREAM), gMainHeap.GetMemoryUsed(MEMID_STREAM));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Streamed Models: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_STREAM_MODELS), gMainHeap.GetMemoryUsed(MEMID_STREAM_MODELS));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Streamed LODs: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_STREAM_LODS), gMainHeap.GetMemoryUsed(MEMID_STREAM_LODS));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Streamed Textures: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_STREAM_TEXUTRES), gMainHeap.GetMemoryUsed(MEMID_STREAM_TEXUTRES));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Streamed Collision: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_STREAM_COLLISION), gMainHeap.GetMemoryUsed(MEMID_STREAM_COLLISION));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Streamed Animation: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_STREAM_ANIMATION), gMainHeap.GetMemoryUsed(MEMID_STREAM_ANIMATION));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Ped Attr: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_PED_ATTR), gMainHeap.GetMemoryUsed(MEMID_PED_ATTR));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Animation: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_ANIMATION), gMainHeap.GetMemoryUsed(MEMID_ANIMATION));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Pools: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_POOLS), gMainHeap.GetMemoryUsed(MEMID_POOLS));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Collision: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_COLLISION), gMainHeap.GetMemoryUsed(MEMID_COLLISION));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Game Process: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_GAME_PROCESS), gMainHeap.GetMemoryUsed(MEMID_GAME_PROCESS));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Script: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_SCRIPT), gMainHeap.GetMemoryUsed(MEMID_SCRIPT));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Cars: %d blocks, %d bytes", gMainHeap.GetBlocksUsed(MEMID_CARS), gMainHeap.GetMemoryUsed(MEMID_CARS));
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(24.0f, y, gUString);
	y += 12.0f;
#endif

	y = 132.0f;
	AsciiToUnicode("Pools usage:", gUString);
	CFont::PrintString(400.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "PtrNode: %d/%d", CPools::GetPtrNodePool()->GetNoOfUsedSpaces(), CPools::GetPtrNodePool()->GetSize());
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(400.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "EntryInfoNode: %d/%d", CPools::GetEntryInfoNodePool()->GetNoOfUsedSpaces(), CPools::GetEntryInfoNodePool()->GetSize());
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(400.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Ped: %d/%d", CPools::GetPedPool()->GetNoOfUsedSpaces(), CPools::GetPedPool()->GetSize());
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(400.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Vehicle: %d/%d", CPools::GetVehiclePool()->GetNoOfUsedSpaces(), CPools::GetVehiclePool()->GetSize());
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(400.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Building: %d/%d", CPools::GetBuildingPool()->GetNoOfUsedSpaces(), CPools::GetBuildingPool()->GetSize());
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(400.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Treadable: %d/%d", CPools::GetTreadablePool()->GetNoOfUsedSpaces(), CPools::GetTreadablePool()->GetSize());
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(400.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Object: %d/%d", CPools::GetObjectPool()->GetNoOfUsedSpaces(), CPools::GetObjectPool()->GetSize());
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(400.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "Dummy: %d/%d", CPools::GetDummyPool()->GetNoOfUsedSpaces(), CPools::GetDummyPool()->GetSize());
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(400.0f, y, gUString);
	y += 12.0f;

	sprintf(gString, "AudioScriptObjects: %d/%d", CPools::GetAudioScriptObjectPool()->GetNoOfUsedSpaces(), CPools::GetAudioScriptObjectPool()->GetSize());
	AsciiToUnicode(gString, gUString);
	CFont::PrintString(400.0f, y, gUString);
	y += 12.0f;
}

void
DisplayGameDebugText()
{
	static bool bDisplayCheatStr = false; // custom

#ifndef FINAL
#ifdef DEBUGMENU	// the tweak macros come with the debug menu, which a build can leave out
	{
		SETTWEAKPATH("Debug");
		TWEAKBOOL(bDisplayPosn);
		TWEAKBOOL(bDisplayCheatStr);
	}
#endif

	if(gbPrintMemoryUsage)
		PrintMemoryUsage();
#endif

	char str[200];
	wchar ustr[200];

#ifdef DRAW_GAME_VERSION_TEXT
	wchar ver[200];

	if(gbDrawVersionText) // This realtime switch is our thing
	{

#ifdef USE_OUR_VERSIONING
	char verA[200];
	sprintf(verA,
#if defined _WIN32
			"Win "
#elif defined __linux__ && !defined ANDROID
		    "Linux "
#elif defined(ANDROID)
            "Android "
#elif defined __APPLE__
		    "Mac OS X "
#elif defined __FreeBSD__
		    "FreeBSD "
#else
		    "Posix-compliant "
#endif
#if defined __LP64__ || defined _WIN64 || defined __aarch64__
#if defined ANDROID
            "arm64-v8a "
#else
			"64-bit "
#endif
#elif defined ANDROID
            "armeabi-v7a "
#else
			"32-bit "
#endif
#if defined RW_D3D9
		    "D3D9 "
#elif defined RWLIBS
		    "D3D8 "
#elif defined RW_GL3
		    "OpenGL "
#elif defined RW_VULKAN
		    "Vulkan "
#endif
#if defined AUDIO_OAL
		    "OAL "
#elif defined AUDIO_MSS
		    "MSS "
#endif
#if defined _DEBUG || defined DEBUG
		    "DEBUG "
#endif
		    "%.8s",
		    g_GIT_SHA1);
	AsciiToUnicode(verA, ver);
	CFont::SetScale(SCREEN_SCALE_X(0.5f), SCREEN_SCALE_Y(0.7f));
#else
	AsciiToUnicode(version_name, ver);
	CFont::SetScale(SCREEN_SCALE_X(0.5f), SCREEN_SCALE_Y(0.5f));
#endif

	CFont::SetPropOn();
	CFont::SetBackgroundOff();
	CFont::SetFontStyle(FONT_STANDARD);
	CFont::SetCentreOff();
	CFont::SetRightJustifyOff();
	CFont::SetWrapx(SCREEN_WIDTH);
	CFont::SetJustifyOff();
	CFont::SetBackGroundOnlyTextOff();
	CFont::SetColor(CRGBA(255, 108, 0, 255));
	CFont::PrintString(SCREEN_SCALE_X(10.0f), SCREEN_SCALE_Y(10.0f), ver);
	}
#endif // #ifdef DRAW_GAME_VERSION_TEXT

	FrameSamples++;
#ifdef FIX_BUGS
	// this is inaccurate with over 1000 fps
	static uint32 PreviousTimeInMillisecondsPauseMode = 0;
	FramesPerSecondCounter += (CTimer::GetTimeInMillisecondsPauseMode() - PreviousTimeInMillisecondsPauseMode) / 1000.0f; // convert to seconds
	PreviousTimeInMillisecondsPauseMode = CTimer::GetTimeInMillisecondsPauseMode();
	FramesPerSecond = FrameSamples / FramesPerSecondCounter;
#ifdef REVC_DEVTOOLS
	// REVC_FPSLOG=<frames>: the average frame rate, printed. It is the only honest
	// number a phone can give - there is no window to watch and no fixture to run -
	// and it compares two BACKENDS only with the frame limiter off, since the game
	// otherwise sits at its 30 and the difference hides in the wait.
	if (const char *fl = getenv("REVC_FPSLOG")) {
		static int32 n, every = atoi(fl) > 0 ? atoi(fl) : 300;
		static float sum;
		sum += FramesPerSecond;
		if (++n >= every) {
			printf("[FPS] %.1f average over %d frames (%.2f ms)\n",
			       sum/n, n, 1000.0f/(sum/n));
			fflush(stdout);
			n = 0;
			sum = 0.0f;
		}
	}
#endif
#else
	FramesPerSecondCounter += 1000.0f / CTimer::GetTimeStepNonClippedInMilliseconds();
	FramesPerSecond = FramesPerSecondCounter / FrameSamples;
#endif
	
	if ( FrameSamples > 30 )
	{
		FramesPerSecondCounter = 0.0f;
		FrameSamples = 0;
	}

	if ( bDisplayPosn )
	{
		CVector pos = FindPlayerCoors();
		int32 ZoneId = ARRAY_SIZE(ZonePrint)-1; // no zone
		
		for ( int32 i = 0; i < ARRAY_SIZE(ZonePrint)-1; i++ )
		{
			if ( pos.x > ZonePrint[i].rect.left
				&& pos.x < ZonePrint[i].rect.right
				&& pos.y > ZonePrint[i].rect.bottom
				&& pos.y < ZonePrint[i].rect.top )
			{
				ZoneId = i;
			}
		}

		//NOTE: fps should be 30, but its 29 due to different fp2int conversion 
		sprintf(str, "X:%4.0f Y:%4.0f Z:%4.0f F-%d %s-%s", pos.x, pos.y, pos.z, (int32)FramesPerSecond,
			ZonePrint[ZoneId].name, ZonePrint[ZoneId].area);

		AsciiToUnicode(str, ustr);
		
		CFont::SetPropOn();
		CFont::SetBackgroundOff();
		CFont::SetScale(SCREEN_SCALE_X(0.6f), SCREEN_SCALE_Y(0.8f));
		CFont::SetCentreOff();
		CFont::SetRightJustifyOff();
		CFont::SetJustifyOff();
		CFont::SetBackGroundOnlyTextOff();
		CFont::SetWrapx(SCREEN_STRETCH_X(DEFAULT_SCREEN_WIDTH));
		CFont::SetFontStyle(FONT_STANDARD);
		CFont::SetDropColor(CRGBA(0, 0, 0, 255));
		CFont::SetDropShadowPosition(2);
		CFont::SetColor(CRGBA(0, 0, 0, 255));
		CFont::PrintString(41.0f, 41.0f, ustr);
		
		CFont::SetColor(CRGBA(205, 205, 0, 255));
		CFont::PrintString(40.0f, 40.0f, ustr);
	}

	// custom
	if (bDisplayCheatStr)
	{
		sprintf(str, "%s", CPad::KeyBoardCheatString);
		AsciiToUnicode(str, ustr);

		CFont::SetPropOn();
		CFont::SetBackgroundOff();
		CFont::SetScale(SCREEN_SCALE_X(0.6f), SCREEN_SCALE_Y(0.8f));
		CFont::SetCentreOn();
		CFont::SetBackGroundOnlyTextOff();
		CFont::SetWrapx(SCREEN_STRETCH_X(DEFAULT_SCREEN_WIDTH));
		CFont::SetFontStyle(FONT_STANDARD);

		CFont::SetColor(CRGBA(0, 0, 0, 255));
		CFont::PrintString(SCREEN_SCALE_X(DEFAULT_SCREEN_WIDTH * 0.5f)+2.f, SCREEN_SCALE_FROM_BOTTOM(20.0f)+2.f, ustr);

		CFont::SetColor(CRGBA(255, 150, 225, 255));
		CFont::PrintString(SCREEN_SCALE_X(DEFAULT_SCREEN_WIDTH * 0.5f), SCREEN_SCALE_FROM_BOTTOM(20.0f), ustr);
	}
}
#endif

#ifdef NEW_RENDERER
bool gbRenderRoads = true;
bool gbRenderEverythingBarRoads = true;
bool gbRenderFadingInUnderwaterEntities = true;
bool gbRenderFadingInEntities = true;
bool gbRenderWater = true;
bool gbRenderBoats = true;
bool gbRenderVehicles = true;
bool gbRenderWorld0 = true;
bool gbRenderWorld1 = true;
bool gbRenderWorld2 = true;

void
MattRenderScene(void)
{
	// this calls CMattRenderer::Render
	/// CWorld::AdvanceCurrentScanCode();
	// CMattRenderer::ResetRenderStates
	/// CRenderer::ClearForFrame();		// before ConstructRenderList
	// CClock::CalcEnvMapTimeMultiplicator
	RwRenderStateSet(rwRENDERSTATECULLMODE, (void*)rwCULLMODECULLNONE);
	CWaterLevel::RenderWater();	// actually CMattRenderer::RenderWater
	// CClock::ms_EnvMapTimeMultiplicator = 1.0f;
	// cWorldStream::ClearDynamics
	/// CRenderer::ConstructRenderList();	// before PreRender
if(gbRenderWorld0)
	CRenderer::RenderWorld(0);	// roads
	// CMattRenderer::ResetRenderStates
	/// CRenderer::PreRender();	// has to be called before BeginUpdate because of cutscene shadows
	CCoronas::RenderReflections();
if(gbRenderWorld1)
	CRenderer::RenderWorld(1);	// opaque
if(gbRenderRoads)
	CRenderer::RenderRoads();

	CRenderer::RenderPeds();

	// not sure where to put these since LCS has no underwater entities
if(gbRenderBoats)
	CRenderer::RenderBoats();
if(gbRenderFadingInUnderwaterEntities)
	CRenderer::RenderFadingInUnderwaterEntities();
	RwRenderStateSet(rwRENDERSTATECULLMODE, (void*)rwCULLMODECULLNONE);
if(gbRenderWater)
	CRenderer::RenderTransparentWater();

if(gbRenderEverythingBarRoads)
	CRenderer::RenderEverythingBarRoads();
	// seam fixer
	// moved this:
	// CRenderer::RenderFadingInEntities();
}

void
RenderScene_new(void)
{
	PUSH_RENDERGROUP("RenderScene_new");
	CClouds::Render();
	DoRWRenderHorizon();

	MattRenderScene();
	DefinedState();
	// CMattRenderer::ResetRenderStates
	// moved CRenderer::RenderBoats to before transparent water
	POP_RENDERGROUP();
}

// TODO
bool FredIsInFirstPersonCam(void) { return false; }
void
RenderEffects_new(void)
{
	PUSH_RENDERGROUP("RenderEffects_new");
/*	// stupid to do this before the whole world is drawn!
	CShadows::RenderStaticShadows();
	// CRenderer::GenerateEnvironmentMap
	CShadows::RenderStoredShadows();
	CSkidmarks::Render();
	CRubbish::Render();
*/

	// these aren't really effects
	DefinedState();
	if(FredIsInFirstPersonCam()){
		DefinedState();
		C3dMarkers::Render();	// normally rendered in CSpecialFX::Render()
if(gbRenderWorld2)
		CRenderer::RenderWorld(2);	// transparent
if(gbRenderVehicles)
		CRenderer::RenderVehicles();
	}else{
		// flipped these two, seems to give the best result
if(gbRenderWorld2)
		CRenderer::RenderWorld(2);	// transparent
if(gbRenderVehicles)
		CRenderer::RenderVehicles();
	}
	// better render these after transparent world
if(gbRenderFadingInEntities)
	CRenderer::RenderFadingInEntities();

	// actual effects here

	// from above
	CShadows::RenderStaticShadows();
	CShadows::RenderStoredShadows();
	CSkidmarks::Render();
	CRubbish::Render();

	CGlass::Render();
	// CMattRenderer::ResetRenderStates
	DefinedState();
	CCoronas::RenderSunReflection();
	CWeather::RenderRainStreaks();
	// CWeather::AddSnow
	CWaterCannons::Render();
	CAntennas::Render();
	CSpecialFX::Render();
	CRopes::Render();
#ifdef LOD_LIGHTS
	// Before CCoronas, so a light the building's own 2dfx is still drawing wins the overlap
	// rather than being drawn over - the two cross-fade through each other, see LodLights.cpp.
	CLodLights::Render();
#endif
	CCoronas::Render();
	CParticle::Render();
	CPacManPickups::Render();
	CWeaponEffects::Render();
	CPointLights::RenderFogEffect();
	CMovingThings::Render();
	CRenderer::RenderFirstPersonVehicle();
	POP_RENDERGROUP();
}
#endif

void
RenderScene(void)
{
#ifdef NEW_RENDERER
	if(gbNewRenderer){
		RenderScene_new();
		return;
	}
#endif
	PUSH_RENDERGROUP("RenderScene");
	FrameVitals_BeginPart(VITALS_CLOUDS);
	CClouds::Render();
	DoRWRenderHorizon();
	FrameVitals_EndPart(VITALS_CLOUDS);
	FrameVitals_BeginPart(VITALS_ROADS);
	CRenderer::RenderRoads();
	FrameVitals_EndPart(VITALS_ROADS);
	CCoronas::RenderReflections();
	FrameVitals_BeginPart(VITALS_BARROADS);
	CRenderer::RenderEverythingBarRoads();
	FrameVitals_EndPart(VITALS_BARROADS);
	RwRenderStateSet(rwRENDERSTATECULLMODE, (void*)rwCULLMODECULLNONE);
	FrameVitals_BeginPart(VITALS_WATER);
	CWaterLevel::RenderWater();
	FrameVitals_EndPart(VITALS_WATER);
	CRenderer::RenderBoats();
	CRenderer::RenderFadingInUnderwaterEntities();
	RwRenderStateSet(rwRENDERSTATECULLMODE, (void*)rwCULLMODECULLNONE);
	FrameVitals_BeginPart(VITALS_WATER);
	CWaterLevel::RenderTransparentWater();
	FrameVitals_EndPart(VITALS_WATER);
	CRenderer::RenderFadingInEntities();
	RwRenderStateSet(rwRENDERSTATECULLMODE, (void*)rwCULLMODECULLNONE);
	CWeather::RenderRainStreaks();
	CCoronas::RenderSunReflection();
	POP_RENDERGROUP();
}

void
RenderDebugShit(void)
{
	PUSH_RENDERGROUP("RenderDebugShit");
	CTheScripts::RenderTheScriptDebugLines();
#ifndef FINAL
	if(gbShowCollisionLines)
		CRenderer::RenderCollisionLines();
	ThePaths.DisplayPathData();
	CDebug::DrawLines();
	DefinedState();
#endif
	POP_RENDERGROUP();
}

void
RenderEffects(void)
{
#ifdef NEW_RENDERER
	if(gbNewRenderer){
		RenderEffects_new();
		return;
	}
#endif
	PUSH_RENDERGROUP("RenderEffects");
	CGlass::Render();
	CWaterCannons::Render();
	CSpecialFX::Render();
	CRopes::Render();
	CShadows::RenderStaticShadows();
	CShadows::RenderStoredShadows();
	CSkidmarks::Render();
	CAntennas::Render();
	CRubbish::Render();
#ifdef LOD_LIGHTS
	// The CLASSIC path, which is the one this fork actually runs (reVC.ini ships
	// NewRenderer=0). The copy in RenderEffects_new above is the other renderer's - and
	// putting it only there is exactly the mistake that made this look like a subsystem
	// that draws nothing: Init built its 10063 lights, the pass was never called at all,
	// and the trace inside it printed nothing, which is what gave it away.
	CLodLights::Render();
#endif
	CCoronas::Render();
	CParticle::Render();
	CPacManPickups::Render();
	CWeaponEffects::Render();
	CPointLights::RenderFogEffect();
	CMovingThings::Render();
	CRenderer::RenderFirstPersonVehicle();
	POP_RENDERGROUP();
}

void
Render2dStuff(void)
{
	PUSH_RENDERGROUP("Render2dStuff");
	RwRenderStateSet(rwRENDERSTATEZTESTENABLE, (void*)FALSE);
	RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void*)FALSE);
	RwRenderStateSet(rwRENDERSTATEVERTEXALPHAENABLE, (void*)TRUE);
	RwRenderStateSet(rwRENDERSTATESRCBLEND, (void*)rwBLENDSRCALPHA);
	RwRenderStateSet(rwRENDERSTATEDESTBLEND, (void*)rwBLENDINVSRCALPHA);
	RwRenderStateSet(rwRENDERSTATECULLMODE, (void*)rwCULLMODECULLNONE);

	CReplay::Display();
	CPickups::RenderPickUpText();

	if(TheCamera.m_WideScreenOn
#ifdef CUTSCENE_BORDERS_SWITCH
		&& CMenuManager::m_PrefsCutsceneBorders
#endif
		)
		TheCamera.DrawBordersForWideScreen();

	CPed *player = FindPlayerPed();
	int weaponType = 0;
	if(player)
		weaponType = player->GetWeapon()->m_eWeaponType;

	bool firstPersonWeapon = false;
	int cammode = TheCamera.Cams[TheCamera.ActiveCam].Mode;
	if(cammode == CCam::MODE_SNIPER ||
	   cammode == CCam::MODE_SNIPER_RUNABOUT ||
	   cammode == CCam::MODE_ROCKETLAUNCHER ||
	   cammode == CCam::MODE_ROCKETLAUNCHER_RUNABOUT ||
	   cammode == CCam::MODE_CAMERA)
		firstPersonWeapon = true;

	// Draw black border for sniper and rocket launcher
	if((weaponType == WEAPONTYPE_SNIPERRIFLE || weaponType == WEAPONTYPE_ROCKETLAUNCHER || weaponType == WEAPONTYPE_LASERSCOPE) && firstPersonWeapon){
		CRGBA black(0, 0, 0, 255);

		// top and bottom strips
		if (weaponType == WEAPONTYPE_ROCKETLAUNCHER) {
			CSprite2d::DrawRect(CRect(0.0f, 0.0f, SCREEN_WIDTH, SCREEN_HEIGHT / 2 - SCREEN_SCALE_Y(180)), black);
			CSprite2d::DrawRect(CRect(0.0f, SCREEN_HEIGHT / 2 + SCREEN_SCALE_Y(170), SCREEN_WIDTH, SCREEN_HEIGHT), black);
		}
		else {
			CSprite2d::DrawRect(CRect(0.0f, 0.0f, SCREEN_WIDTH, SCREEN_HEIGHT / 2 - SCREEN_SCALE_Y(210)), black);
			CSprite2d::DrawRect(CRect(0.0f, SCREEN_HEIGHT / 2 + SCREEN_SCALE_Y(210), SCREEN_WIDTH, SCREEN_HEIGHT), black);
		}
		CSprite2d::DrawRect(CRect(0.0f, 0.0f, SCREEN_WIDTH / 2 - SCREEN_SCALE_X(210), SCREEN_HEIGHT), black);
		CSprite2d::DrawRect(CRect(SCREEN_WIDTH / 2 + SCREEN_SCALE_X(210), 0.0f, SCREEN_WIDTH, SCREEN_HEIGHT), black);
	}

	MusicManager.DisplayRadioStationName();
	TheConsole.Display();
#ifdef GTA_SCENE_EDIT
	if(CSceneEdit::m_bEditOn)
		CSceneEdit::Draw();
	else
#endif
		CHud::Draw();

	CSpecialFX::Render2DFXs();
	CUserDisplay::OnscnTimer.ProcessForDisplay();
	CMessages::Display();
	CDarkel::DrawMessages();
	CGarages::PrintMessages();
	CPad::PrintErrorMessage();
	CFont::DrawFonts();
#ifndef MASTER
	COcclusion::Render();
#endif

#ifdef DEBUGMENU
	DebugMenuRender();
#endif
	POP_RENDERGROUP();
}

void
RenderMenus(void)
{
	if (FrontEndMenuManager.m_bMenuActive)
	{
		PUSH_RENDERGROUP("RenderMenus");
		FrontEndMenuManager.DrawFrontEnd();
		POP_RENDERGROUP();
	}
#ifndef MASTER
	else
		VarConsole.Check();
#endif
}

void
Render2dStuffAfterFade(void)
{
	PUSH_RENDERGROUP("Render2dStuffAfterFade");
#ifndef MASTER
	DisplayGameDebugText();
#endif

#ifdef MOBILE_IMPROVEMENTS
	if (CDraw::FadeValue != 0)
#endif
	CHud::DrawAfterFade();
#ifdef _XBOX
	// The console's own pause: the guide blade or a pad out of its socket (skel/xenon). Here, after the
	// fade, because the pause can begin with the screen faded to black, when Render2dStuff does not run.
	{ extern void xenon_system_pause_draw(void); xenon_system_pause_draw(); }
#endif
	CFont::DrawFonts();
	CCredits::Render();
	POP_RENDERGROUP();
}

#ifndef MASTER
// Development switches: files in the game directory (autostart, autoload, autosave, clock, weather, vehicle),
// for runs with nobody at the controls - the Xbox 360 build under Xenia, and the PC reference build
// its frames are compared with. Both skeletons pass through FrontendIdle and Idle, so both get them.
// Not under REVC_DEVTOOLS: the 360 build opts out of that env-hook harness.
static bool
DevSwitch(const char *name, char *text = nil, int size = 0)
{
	CFileMgr::SetDir("");
	int32 f = CFileMgr::OpenFile(name, "rb");
	if(f == 0)
		return false;
	if(text){
		int n = CFileMgr::Read(f, text, size - 1);
		text[n > 0 ? n : 0] = '\0';
	}
	CFileMgr::CloseFile(f);
	return true;
}

static void
DevSwitchesInGame(void)
{
	// With no picture, a line every 5 s of game time is the only view of a run. A player falling
	// through the world, a NaN position or an empty street shows up here.
	static uint32 nextVitals = 0;
	uint32 now = CTimer::GetTimeInMilliseconds();
	// The spread of the physics step between two lines: frames of uneven length give uneven steps,
	// and cars pitch and shake on them.
	static float stepMin = 1000.0f, stepMax = 0.0f;
	stepMin = Min(stepMin, CTimer::GetTimeStep());
	stepMax = Max(stepMax, CTimer::GetTimeStep());
	// A frame over 100 ms of real time: a stutter on the console, with the log lines around it for a cause.
	// Only between two frames in a row: a load from the menu passes frontend frames, not a stutter.
	static uint32 lastFrameMs, lastFrameNo;
	uint32 frameMs = RsTimer(), frameNo = CTimer::GetFrameCounter();
	if(lastFrameMs && frameNo == lastFrameNo + 1 && frameMs - lastFrameMs > 100)
		debug("slow frame: %u ms\n", frameMs - lastFrameMs);
	lastFrameMs = frameMs;
	lastFrameNo = frameNo;
	if(now >= nextVitals || now + 5000 < nextVitals){	// the clock restarts with a new game
		nextVitals = now + 5000;
		CVector pos = FindPlayerPed() ? FindPlayerCoors() : CVector(0.0f, 0.0f, 0.0f);
		// Frame rate over the real time since the last line, and on the 360 the free physical
		// memory: what a run on the console has to tell about itself. Real time is the platform's
		// millisecond timer: CTimer's cycles are the performance counter cut to 32 bits, which
		// wrap within seconds on the 360.
		static uint32 lastMs, lastFrame;
		uint32 realNow = RsTimer();
		uint32 frame = CTimer::GetFrameCounter();
		float fps = lastMs && realNow != lastMs ? (frame - lastFrame) * 1000.0f / (realNow - lastMs) : 0.0f;
		lastMs = realNow;
		lastFrame = frame;
		char memText[32] = "";
#ifdef _XBOX
		extern unsigned xenon_free_memory_kb(void);	// skel/xenon/xenon.cpp
		sprintf(memText, ", free %u KB", xenon_free_memory_kb());
#endif
		debug("vitals: %u ms, frame %u, player %.2f %.2f %.2f, cutscene %d, peds %d, vehicles %d, streaming %u KB, fps %.1f, step %.2f-%.2f%s\n",
			now, frame, pos.x, pos.y, pos.z, CCutsceneMgr::IsRunning(),
			CPools::GetPedPool()->GetNoOfUsedSpaces(), CPools::GetVehiclePool()->GetNoOfUsedSpaces(),
			(uint32)(CStreaming::ms_memoryUsed / 1024), fps, stepMin, stepMax, memText);
		stepMin = 1000.0f;
		stepMax = 0.0f;
	}

	// clock ("12:00") and weather ("0" sunny, 1 cloudy, 2 rainy, 3 foggy) are pinned every frame, so
	// two builds render the same light. Otherwise the clock drifts apart between them: the intro
	// cutscenes, which stop it, do not last the same time with and without sound.
	static char clockText[16], weatherText[16];
	static bool pinClock = DevSwitch("clock", clockText, sizeof(clockText));
	static bool pinWeather = DevSwitch("weather", weatherText, sizeof(weatherText));
	if(pinClock){
		int h = 12, m = 0;
		sscanf(clockText, "%d:%d", &h, &m);
		CClock::SetGameClock((uint8)h, (uint8)m);
	}
	if(pinWeather){
		int w = atoi(weatherText);
		if(w >= WEATHER_SUNNY && w < WEATHER_TOTAL)
			CWeather::ForceWeatherNow((int16)w);
	}

	// vehicle ("175", a car's model id) parks that car once, 6 m ahead of the player and side-on to
	// the camera: a close-up of paint and environment map to compare between builds. It is black,
	// since the random colour pick differs between builds, and a mission vehicle, so it stays.
	// It waits 60 frames: on the first frame after a load the player's matrix still faces +y, not
	// the saved heading.
#ifdef MAP_ENHANCEMENTS
	// waypoint puts the map's target marker 60 m north-east of the player once a game is up, so the
	// radar shows the waypoint icon (CRadar::LoadTextures draws it) without walking the pause map.
	static bool waypoint = DevSwitch("waypoint");
	static int waypointWait = 60;
	if(waypoint && FindPlayerPed() && !CCutsceneMgr::IsRunning() && --waypointWait < 0){
		waypoint = false;
		CVector at = FindPlayerCoors() + CVector(60.0f, 60.0f, 0.0f);
		CRadar::ToggleTargetMarker(at.x, at.y);
		debug("waypoint: marker %d at %.2f %.2f\n", CRadar::TargetMarkerId, at.x, at.y);
	}
#endif
	static char vehicleText[16];
	static bool spawnVehicle = DevSwitch("vehicle", vehicleText, sizeof(vehicleText));
	static int32 launchHandle = -1;	// the spawned car, for launch below
	static int vehicleWait = 60;
	if(spawnVehicle && FindPlayerPed() && !CCutsceneMgr::IsRunning() && --vehicleWait < 0){
		spawnVehicle = false;
		int model = atoi(vehicleText);
		CBaseModelInfo *mi = model > 0 && model < MODELINFOSIZE ? CModelInfo::GetModelInfo(model) : nil;
		bool isCar = mi && mi->GetModelType() == MITYPE_VEHICLE && ((CVehicleModelInfo*)mi)->m_vehicleType == VEHICLE_TYPE_CAR;
		if(isCar){
			CStreaming::RequestModel(model, STREAMFLAGS_DONT_REMOVE);
			CStreaming::LoadAllRequestedModels(false);
		}
		if(isCar && CStreaming::HasModelLoaded(model)){
			// In front of the camera, not of the body, the way ped places its civilian: the save's
			// camera looks at Tommy's face, and a car 6 m ahead of him was behind the camera.
			CVector fwd = TheCamera.Cams[TheCamera.ActiveCam].Front;
			fwd.z = 0.0f;
			fwd.Normalise();
			CAutomobile *car = new CAutomobile(model, MISSION_VEHICLE);
			car->SetPosition(FindPlayerCoors() + 6.0f*fwd);
			car->SetHeading(Atan2(-fwd.x, fwd.y) + HALFPI);
			car->PlaceOnRoadProperly();
			car->m_currentColour1 = car->m_currentColour2 = 1;	// white: the reflections show on it
			car->SetStatus(STATUS_ABANDONED);
			CWorld::Add(car);
			launchHandle = CPools::GetVehicleRef(car);
			debug("vehicle: %s at %.2f %.2f %.2f\n", mi->GetModelName(),
				car->GetPosition().x, car->GetPosition().y, car->GetPosition().z);
		}else
			debug("vehicle: model %d is not a car\n", model);
	}

	// launch (with vehicle) sends the spawned car off on its own 3 s after it lands and logs its pitch
	// every frame for the next 3 s. The same pull-away in the 360 build and the PC reference shows
	// whether the port changed how a car squats on its suspension.
	static bool launch = DevSwitch("launch");
	static int launchFrame = -90;
	if(launch && launchHandle >= 0){
		CVehicle *car = CPools::GetVehicle(launchHandle);
		if(car == nil)
			launch = false;
		else if(++launchFrame == 0){
			CCarCtrl::JoinCarWithRoadSystem(car);
			car->AutoPilot.m_nCarMission = MISSION_CRUISE;
			car->AutoPilot.m_nCruiseSpeed = 30;
			car->AutoPilot.m_nAntiReverseTimer = CTimer::GetTimeInMilliseconds();
			car->bEngineOn = true;
			car->SetStatus(STATUS_PHYSICS);
		}else if(launchFrame > 0){
			debug("launch: frame %d, step %.2f, pitch %.4f, speed %.3f, z %.3f\n", launchFrame, CTimer::GetTimeStep(),
				car->GetForward().z, car->GetMoveSpeed().Magnitude(), car->GetPosition().z);
			if(launchFrame >= 90)
				launch = false;
		}
	}

	// weapon ("19", an id from WeaponType.h, empty for the Colt45) puts that gun in the player's
	// hands with the ammo to keep it: fists take a different aiming path entirely, so no aiming
	// question can be answered from a save that happens to carry no gun.
	// routerec writes the player's position into the log four times a second, and route plays one
	// back: the lap stops depending on somebody driving it, and two builds can be compared over
	// the same streets at the same speed. The samples go through the log rather than a file the
	// game writes, so recording one costs nothing on the console - the log comes over webdav
	// anyway, and tools/xroute turns those lines into route.txt.
	static bool routeRec = DevSwitch("routerec");
	static uint32 nextRouteSample = 0;
	if(routeRec && FindPlayerPed() && !CCutsceneMgr::IsRunning()){
		if(now >= nextRouteSample || now + 250 < nextRouteSample){
			nextRouteSample = now + 250;
			CVector pos = FindPlayerCoors();
			debug("routerec: %u %.2f %.2f %.2f\n", now, pos.x, pos.y, pos.z);
		}
	}

	// route replays route.txt: "<ms> <x> <y> <z>" a line, the timestamps from the recording, so
	// the player is carried along the same path at the same speed. He is teleported rather than
	// driven - the streaming, which is what these runs measure, asks where the player IS.
	static bool routePlay = DevSwitch("route");
	static float *routeData;	// ms, x, y, z per sample
	static int32 numRouteSamples;
	static uint32 routeStart;
	if(routePlay && FindPlayerPed() && !CCutsceneMgr::IsRunning()){
		if(routeData == nil){
			// 64 KB holds about an hour of samples at four a second.
			const int32 routeMax = 64*1024;
			char *text = (char*)malloc(routeMax);
			CFileMgr::SetDir("");
			int32 n = text ? (int32)CFileMgr::LoadFile("route.txt", (uint8*)text, routeMax - 1, "rb") : 0;
			if(n <= 0){
				debug("route: no route.txt\n");
				routePlay = false;
				free(text);
			}else{
				text[n] = '\0';
				// Four floats a line, as many lines as the file has.
				int32 maxSamples = (n > 0 ? n : 0)/8 + 1;
				routeData = (float*)malloc(maxSamples*4*sizeof(float));
				for(char *line = text; line && *line && routeData; ){
					char *end = strchr(line, '\n');
					if(end)
						*end = '\0';
					// Room first: sscanf writes the sample, so a full table has to stop the
					// parse rather than be noticed afterwards.
					if(numRouteSamples >= maxSamples)
						break;
					float *s = &routeData[numRouteSamples*4];
					if(sscanf(line, "%f %f %f %f", &s[0], &s[1], &s[2], &s[3]) == 4)
						numRouteSamples++;
					line = end ? end + 1 : nil;
				}
				free(text);
				routeStart = now;
				debug("route: %d samples, %.1f s\n", (int)numRouteSamples,
					numRouteSamples ? (routeData[(numRouteSamples-1)*4] - routeData[0])/1000.0f : 0.0f);
				if(numRouteSamples < 2)
					routePlay = false;
			}
		}
		if(routePlay && numRouteSamples >= 2){
			// Nobody is driving, and a pad left alone must not steer what the route carries.
			CPad::GetPad(0)->SetDisablePlayerControls(PLAYERCONTROL_PLAYERINFO);
			float t = routeData[0] + (float)(now - routeStart);
			static int32 at = 0;
			while(at + 2 < numRouteSamples && routeData[(at+1)*4] <= t)
				at++;
			float *a = &routeData[at*4], *b = &routeData[(at+1)*4];
			float span = b[0] - a[0];
			float f = span > 0.0f ? (t - a[0])/span : 0.0f;
			f = Max(0.0f, Min(1.0f, f));
			CVector pos(a[1] + (b[1]-a[1])*f, a[2] + (b[2]-a[2])*f, a[3] + (b[3]-a[3])*f);
			// The vehicle when there is one: routerec records FindPlayerCoors, which is the
			// car's position while driving, and streaming reads the same thing. Moving the ped
			// out of a car it is sitting in leaves the car - and the streaming origin - behind.
			if(FindPlayerVehicle())
				FindPlayerVehicle()->Teleport(pos);
			else
				FindPlayerPed()->Teleport(pos);
			if(t >= routeData[(numRouteSamples-1)*4]){
				routePlay = false;
				CPad::GetPad(0)->SetEnablePlayerControls(PLAYERCONTROL_PLAYERINFO);
				debug("route: done after %u ms\n", now - routeStart);
			}
		}
	}

	static char weaponText[16];
	static bool giveWeapon = DevSwitch("weapon", weaponText, sizeof(weaponText));
	static int weaponWait = 60;
	if(giveWeapon && FindPlayerPed() && !CCutsceneMgr::IsRunning() && --weaponWait < 0){
		giveWeapon = false;
		int type = weaponText[0] != '\0' ? atoi(weaponText) : WEAPONTYPE_COLT45;
		if(type > WEAPONTYPE_UNARMED && type < WEAPONTYPE_TOTALWEAPONS){
			CStreaming::RequestModel(CWeaponInfo::GetWeaponInfo((eWeaponType)type)->m_nModelId, STREAMFLAGS_DEPENDENCY);
			CStreaming::LoadAllRequestedModels(false);
			FindPlayerPed()->GiveWeapon((eWeaponType)type, 30000, true);
			FindPlayerPed()->SetCurrentWeapon((eWeaponType)type);
			debug("weapon: gave weapon %d\n", type);
		}else
			debug("weapon: %d is not a weapon\n", type);
	}

	// ped puts a civilian 6 m in front of the player, once, standing still and owned by no
	// population manager: the aiming lock needs a target that is actually there, and wandering
	// pedestrians make a test that cannot be repeated.
	static bool spawnPed = DevSwitch("ped");
	static int pedWait = 60;
	if(spawnPed && FindPlayerPed() && !CCutsceneMgr::IsRunning() && --pedWait < 0){
		if(!CStreaming::HasModelLoaded(MI_MALE01)){
			CStreaming::RequestModel(MI_MALE01, STREAMFLAGS_DONT_REMOVE);
			CStreaming::LoadAllRequestedModels(true);
		}else{
			spawnPed = false;
			CPed *player = FindPlayerPed();
			// In front of the CAMERA, not of the body: under the free camera the two point
			// different ways, and a target has to be where the player is looking.
			CVector fwd = TheCamera.Cams[TheCamera.ActiveCam].Front;
			fwd.z = 0.0f;
			fwd.Normalise();
			CVector at = player->GetPosition() + 6.0f*fwd;
			bool found = false;
			float gz = CWorld::FindGroundZFor3DCoord(at.x, at.y, at.z + 1.0f, &found);
			if(found) at.z = gz + 1.0f;
			CCivilianPed *ped = new CCivilianPed(PEDTYPE_CIVMALE, MI_MALE01);
			ped->SetPosition(at.x, at.y, at.z);
			ped->SetOrientation(0.0f, 0.0f, player->m_fRotationCur + PI);
			ped->CharCreatedBy = MISSION_CHAR;	// so the population manager cannot take him away
			CWorld::Add(ped);
			debug("ped: civilian at %.2f %.2f %.2f\n", at.x, at.y, at.z);
		}
	}

	// aimtrace says, once a second while the aim button is held, what the free aiming mode sees.
	// Pad.cpp's own trace needs the GL3 pad manager, so the console has nothing to answer "aiming
	// broke" with, and every one of these columns can break it on its own.
	static bool aimtrace = gbAimTrace = DevSwitch("aimtrace");
	static int aimFrame = 0;
	if(aimtrace && FindPlayerPed() && CPad::GetPad(0)->GetTarget()){
		if(aimFrame++ % 15 == 0){
			CPlayerPed *player = FindPlayerPed();
			CWeaponInfo *info = CWeaponInfo::GetWeaponInfo(player->GetWeapon()->m_eWeaponType);
			debug("aimtrace: freecam %d 3rdmouse %d aimcam %d method %d cammode %d weapon %d slot %d selslot %d curwep %d free %d active %d lock %d rstick %d %d justdown %d zoom %d\n",
				(int)CCamera::bFreeCam, (int)TheCamera.Cams[0].Using3rdPersonMouseCam(),
				(int)TheCamera.Cams[0].Using3rdPersonAimCam(), (int)FrontEndMenuManager.m_ControlMethod,
				(int)TheCamera.Cams[TheCamera.ActiveCam].Mode, (int)player->GetWeapon()->m_eWeaponType,
				(int)info->m_nWeaponSlot, (int)player->m_nSelectedWepSlot, (int)player->m_currentWeapon,
				(int)player->IsFreeAiming(), (int)player->m_bFreeAimActive, (int)(player->m_pPointGunAt != nil),
				(int)CPad::GetPad(0)->NewState.RightStickX, (int)CPad::GetPad(0)->NewState.RightStickY,
				(int)CPad::GetPad(0)->TargetJustDown(), (int)TheCamera.PedZoomIndicator);
			debug("aimtrace: heading %.1f dest %.1f camorient %.1f beta %.1f alpha %.1f pos %.1f %.1f lstick %d %d\n",
				RADTODEG(player->m_fRotationCur), RADTODEG(player->m_fRotationDest),
				RADTODEG(TheCamera.Orientation), RADTODEG(TheCamera.Cams[0].Beta),
				RADTODEG(TheCamera.Cams[0].Alpha), player->GetPosition().x, player->GetPosition().y,
				(int)CPad::GetPad(0)->NewState.LeftStickX, (int)CPad::GetPad(0)->NewState.LeftStickY);
		}
	}else
		aimFrame = 0;

#ifdef _XBOX
	// syspause ("pad", or "guide") brings up the console's own pause five seconds into the game, as
	// if the pad had come out or the guide blade had opened. The emulator has neither a blade nor a
	// pad to pull, and this is how the message gets looked at off the console. The guide's stays up;
	// the pad's ends when a pad connects (xpad serve), as a pad plugged back in would end it.
	static char syspauseText[16];
	static bool syspause = DevSwitch("syspause", syspauseText, sizeof(syspauseText));
	// A number after the word is the wait in frames instead ("pad 1": the black hold after a load).
	static int syspauseWait = strchr(syspauseText, ' ') ? atoi(strchr(syspauseText, ' ') + 1) : 150;
	if(syspause && FindPlayerPed() && --syspauseWait < 0){
		syspause = false;
		extern void xenon_system_pause_test(bool guide);
		xenon_system_pause_test(strstr(syspauseText, "guide") != nil);
	}
#endif

	// autosave saves to slot 1 once, 190 s into the game, which is past the intro cutscenes of a
	// new game. A later boot with autoload brings that save back.
	static bool autosave = DevSwitch("autosave");
	if(autosave && now > 190000 && !CCutsceneMgr::IsRunning()){
		autosave = false;
		CVector pos = FindPlayerPed() ? FindPlayerCoors() : CVector(0.0f, 0.0f, 0.0f);
		FrontEndMenuManager.m_nCurrSaveSlot = 0;
		int8 err = PcSaveHelper.SaveSlot(0);
		PcSaveHelper.PopulateSlotInfo();
		debug("autosave: slot 1 %s, player %.2f %.2f %.2f\n", err ? "FAILED" : "saved", pos.x, pos.y, pos.z);
	}
}
#endif

void
Idle(void *arg)
{
	FrameVitals_BeginFrame();

	CTimer::Update();

	tbInit();

	CSprite2d::InitPerFrame();
	CFont::InitPerFrame();

	PUSH_MEMID(MEMID_GAME_PROCESS);
	CPointLights::InitPerFrame();

	FrameVitals_BeginLogic();
	tbStartTimer(0, "CGame::Process");
	CGame::Process();
	tbEndTimer("CGame::Process");
	POP_MEMID();

#ifndef MASTER
	DevSwitchesInGame();
#endif

#ifdef RAGDOLL_JOLT
	// Step the ragdolls once per frame, after the game's own physics and before anything
	// renders. This used to hang off CPed::Render, which meant no ragdoll advanced at all
	// unless one of them was on screen — a corpse that slid out of shot froze in mid-air.
	// Not while the menu owns the screen: the solver would idle on a zero time step anyway,
	// but the ownership pass also hands peds back to the animation system, and that is a game
	// state change which has no business happening while the game is paused.
	if (!FrontEndMenuManager.m_bMenuActive)
		{ extern void RagdollDriver_Frame(void); RagdollDriver_Frame(); }
#endif

	tbStartTimer(0, "DMAudio.Service");
	FrameVitals_BeginPart(VITALS_AUDIO);
	DMAudio.Service();
	FrameVitals_EndPart(VITALS_AUDIO);
	tbEndTimer("DMAudio.Service");
	// The game's own thinking ends here; everything after it, up to the swap, is the frame
	// being built and submitted.
	FrameVitals_EndLogic();

	if(CGame::bDemoMode && CTimer::GetTimeInMilliseconds() > (3*60 + 30)*1000 && !CCutsceneMgr::IsCutsceneProcessing()){
		WANT_TO_LOAD = false;
		FrontEndMenuManager.m_bWantToRestart = true;
		return;
	}

	if(FrontEndMenuManager.m_bWantToRestart || FOUND_GAME_TO_LOAD)
	{
		return;
	}
	
	SetLightsWithTimeOfDayColour(Scene.world);

	if(arg == nil)
		return;

	PUSH_MEMID(MEMID_RENDER);

	if(!FrontEndMenuManager.m_bMenuActive && TheCamera.GetScreenFadeStatus() != FADE_2)
	{
		// This is from SA, but it's nice for windowed mode
#if defined(GTA_PC) && !defined(LIBRW_SKEL)
		RwV2d pos;
		pos.x = SCREEN_WIDTH / 2.0f;
		pos.y = SCREEN_HEIGHT / 2.0f;
		RsMouseSetPos(&pos);
#endif

		FrameVitals_BeginPart(VITALS_RENDERLIST);
		tbStartTimer(0, "CnstrRenderList");
#ifdef PC_WATER
		CWaterLevel::PreCalcWaterGeometry();
#endif
#ifdef NEW_RENDERER
		if(gbNewRenderer){
			CWorld::AdvanceCurrentScanCode();	// don't think this is even necessary
			CRenderer::ClearForFrame();
		}
#endif
#ifdef RAGDOLL_JOLT
		// Debug orbit camera (env-gated): override the RW camera to look at the player
		// from REVC_DEBUGCAM_YAW degrees, so ragdoll screenshots can view the ped from
		// any angle. Placed after CGame::Process positioned the camera and before the
		// render list is built from the (now overridden) frustum.
		if (const char *dcm = getenv("REVC_DEBUGCAM")) {
			CVector target = FindPlayerCoors();
			// Prefer the nearest dying/dead ped (that's where a ragdoll is) so the
			// orbit frames the corpse, not the player. Failing that, the vehicle a
			// KILL_DRIVER run staged — its occupant is rendered by the vehicle alone, so
			// keeping it in the frustum is what gives the rider a real pose to die from.
			//
			// REVC_DEBUGCAM=car pins it to that vehicle instead. "Nearest corpse wins" hands
			// the frame to whoever traffic ran over while the fixture was still setting up,
			// and it does: every angle of a freeway wedge came back showing a bloodstain at
			// the player's feet and no bike anywhere in shot.
			{
				extern CEntity *gRagTestVehicle;
				bool wantCar = strcmp(dcm, "car") == 0;
				if (wantCar) {
					if (gRagTestVehicle) target = gRagTestVehicle->GetPosition();
				} else {
					extern CVector RagdollDriver_NearestDeadPed(const CVector &from, bool &found);
					bool found = false;
					CVector dp = RagdollDriver_NearestDeadPed(target, found);
					if (found) target = dp;
					else if (gRagTestVehicle) target = gRagTestVehicle->GetPosition();
				}
			}
			// REVC_DEBUGCAM_AT=x,y,z overrides everything: the last word on framing, for when
			// a trace has already printed the exact spot worth looking at. Both automatic
			// targets pick an ENTITY, and an entity is not always where the thing you want to
			// see ended up.
			if (const char *at = getenv("REVC_DEBUGCAM_AT")) {
				float ax = 0.0f, ay = 0.0f, az = 0.0f;
				if (sscanf(at, "%f,%f,%f", &ax, &ay, &az) == 3)
					target = CVector(ax, ay, az);
			} else
				target.z += 0.5f;
			const char *ys = getenv("REVC_DEBUGCAM_YAW");
			float yaw   = DEGTORAD(ys ? (float)atof(ys) : 150.0f);
			const char *ps = getenv("REVC_DEBUGCAM_PITCH");
			float pitch = DEGTORAD(ps ? (float)atof(ps) : 18.0f);
			const char *ds = getenv("REVC_DEBUGCAM_DIST");
			float dist  = ds ? (float)atof(ds) : 4.0f;
			CVector campos = target + CVector(Sin(yaw)*Cos(pitch)*dist,
			                                  Cos(yaw)*Cos(pitch)*dist,
			                                  Sin(pitch)*dist);
			CVector at = target - campos; at.Normalise();
			CVector right = CrossProduct(CVector(0.0f, 0.0f, 1.0f), at); right.Normalise();
			CVector up = CrossProduct(at, right);

			// Once: what the orbit actually got. A fixture that sets DIST and AT and
			// gets neither is indistinguishable from a backend that ignores the
			// camera - and the two were told apart by this line, not by staring at
			// screenshots.
			static bool camSaid = false;
			if (!camSaid) {
				camSaid = true;
				printf("[DebugCam] target %.1f %.1f %.1f dist %.1f yaw %.1f pitch %.1f -> pos %.1f %.1f %.1f\n",
					target.x, target.y, target.z, dist, RADTODEG(yaw), RADTODEG(pitch),
					campos.x, campos.y, campos.z);
				fflush(stdout);
			}
			RwFrame *cf = RwCameraGetFrame(Scene.camera);
			RwMatrix *m = RwFrameGetMatrix(cf);
			m->right.x = right.x; m->right.y = right.y; m->right.z = right.z;
			m->up.x = up.x;       m->up.y = up.y;       m->up.z = up.z;
			m->at.x = at.x;       m->at.y = at.y;       m->at.z = at.z;
			m->pos.x = campos.x;  m->pos.y = campos.y;  m->pos.z = campos.z;
			RwMatrixUpdate(m);
			RwFrameUpdateObjects(cf);
		}
#endif

		CRenderer::ConstructRenderList();
		tbEndTimer("CnstrRenderList");
		FrameVitals_EndPart(VITALS_RENDERLIST);

		FrameVitals_BeginPart(VITALS_PRERENDER);
		tbStartTimer(0, "PreRender");
		CRenderer::PreRender();
		tbEndTimer("PreRender");
		FrameVitals_EndPart(VITALS_PRERENDER);

#ifdef EXTENDED_PIPELINES
		// The Neo vehicle pipe's environment map, from the render list just built, before the screen
		// camera's update begins (see EnvMapRender).
		CustomPipes::EnvMapRender();
#endif

#ifdef FIX_BUGS
		RwRenderStateSet(rwRENDERSTATEZWRITEENABLE, (void *)FALSE); // TODO: temp? this fixes OpenGL render but there should be a better place for this
		// This has to be done BEFORE RwCameraBeginUpdate
		RwCameraSetFarClipPlane(Scene.camera, CTimeCycle::GetFarClip());
		RwCameraSetFogDistance(Scene.camera, CTimeCycle::GetFogStart());
#endif

		TILED_FRAME();
		if(CWeather::LightningFlash && !CCullZones::CamNoRain()){
			if(!DoRWStuffStartOfFrame_Horizon(255, 255, 255, 255, 255, 255, 255))
				goto popret;
		}else{
			if(!DoRWStuffStartOfFrame_Horizon(CTimeCycle::GetSkyTopRed(), CTimeCycle::GetSkyTopGreen(), CTimeCycle::GetSkyTopBlue(),
						CTimeCycle::GetSkyBottomRed(), CTimeCycle::GetSkyBottomGreen(), CTimeCycle::GetSkyBottomBlue(),
						255))
				goto popret;
		}

		DefinedState();

#ifndef FIX_BUGS
		RwCameraSetFarClipPlane(Scene.camera, CTimeCycle::GetFarClip());
		RwCameraSetFogDistance(Scene.camera, CTimeCycle::GetFogStart());
#endif

		FrameVitals_BeginPart(VITALS_RENDERSCENE);
		tbStartTimer(0, "RenderScene");
		RenderScene();
		tbEndTimer("RenderScene");
		FrameVitals_EndPart(VITALS_RENDERSCENE);

		FrameVitals_BeginPart(VITALS_RENDEREFFECTS);
		RenderDebugShit();
		RenderEffects();

		if((TheCamera.m_BlurType == MOTION_BLUR_NONE || TheCamera.m_BlurType == MOTION_BLUR_LIGHT_SCENE) &&
		   TheCamera.m_ScreenReductionPercentage > 0.0f)
		        TheCamera.SetMotionBlurAlpha(150);

		END_TILED_SCENE();

#ifdef SCREEN_DROPLETS
		// The copy of the frame is only wanted when there is a drop to distort it
		// through, which in dry weather is never. It used to be taken every frame,
		// before the drops were even stepped: a full-screen copy, and on Vulkan a
		// render pass ended and restarted around it, for nothing. Process first,
		// so a drop born this frame still gets its buffer.
		// After the tiled scene, where the desktop drew them before its (empty) end: on the 360 the
		// frame behind the drops comes from a Resolve, which belongs outside the tiling bracket, as
		// CPostFX::Render's copy for the colour filter does.
		ScreenDroplets::Process();
		if(ScreenDroplets::ms_numDrops > 0){
			CPostFX::GetBackBuffer(Scene.camera);
			ScreenDroplets::Render();
		}
#endif

		tbStartTimer(0, "RenderMotionBlur");
		TheCamera.RenderMotionBlur();
		tbEndTimer("RenderMotionBlur");
		FrameVitals_EndPart(VITALS_RENDEREFFECTS);

		FrameVitals_BeginPart(VITALS_RENDER2D);
		tbStartTimer(0, "Render2dStuff");
		Render2dStuff();
		tbEndTimer("Render2dStuff");
		FrameVitals_EndPart(VITALS_RENDER2D);
	}else{
		CDraw::CalculateAspectRatio();
#ifdef ASPECT_RATIO_SCALE
		CameraSize(Scene.camera, nil, SCREEN_VIEWWINDOW, SCREEN_ASPECT_RATIO);
#else
		CameraSize(Scene.camera, nil, SCREEN_VIEWWINDOW, DEFAULT_ASPECT_RATIO);
#endif
		CVisibilityPlugins::SetRenderWareCamera(Scene.camera);
		RwCameraClear(Scene.camera, &gColourTop, CLEARMODE);
		if(!RsCameraBeginUpdate(Scene.camera))
			goto popret;
	}

	tbStartTimer(0, "RenderMenus");
	RenderMenus();
	tbEndTimer("RenderMenus");

#ifdef PS2_MENU
	if ( TheMemoryCard.m_bWantToLoad )
		goto popret;
#endif

	tbStartTimer(0, "DoFade");
	DoFade();
	tbEndTimer("DoFade");

	tbStartTimer(0, "Render2dStuff-Fade");
	Render2dStuffAfterFade();
	tbEndTimer("Render2dStuff-Fade");
	// CCredits::Render(); // They added it to function above and also forgot it here
#ifdef XBOX_MESSAGE_SCREEN
	FrontEndMenuManager.DrawOverlays();
#endif

	if (gbShowTimebars)
		tbDisplay();

	DoRWStuffEndOfFrame();

	POP_MEMID();	// MEMID_RENDER

	if(g_SlowMode) 
		ProcessSlowMode();
	return;

popret:	POP_MEMID();	// MEMID_RENDER
}

void
FrontendIdle(void)
{
	CDraw::CalculateAspectRatio();
	CTimer::Update();
	CSprite2d::SetRecipNearClip(); // this should be on InitialiseRenderWare according to PS2 asm. seems like a bug fix
	CSprite2d::InitPerFrame();
	CFont::InitPerFrame();
	CPad::UpdatePads();
	FrontEndMenuManager.Process();

#ifndef MASTER
	// autoload loads save slot 1 as if chosen in the menu, autostart starts a new game. Each acts
	// once per boot.
	static bool autoload = DevSwitch("autoload"), autostart = DevSwitch("autostart");
	if((autoload || autostart) && FrontEndMenuManager.m_bMenuActive){
		FrontEndMenuManager.m_nCurrSaveSlot = 0;
		if(autoload && CheckSlotDataValid(0)){	// which also names the file to load
			debug("autoload: loading save slot 1\n");
			FrontEndMenuManager.DoSettingsBeforeStartingAGame();
			FrontEndMenuManager.m_bWantToLoad = true;
		}else{
			if(autoload)
				debug("autoload: save slot 1 is missing or damaged\n");
			if(autostart){
				debug("autostart: starting a new game\n");
				FrontEndMenuManager.DoSettingsBeforeStartingAGame();
			}
		}
		autoload = autostart = false;
	}
	// menupage opens a settings page once the menu is up: the virtual pad's button presses do not
	// get through to the frontend under Xenia, and walking a menu with timed presses caught pages
	// mid-fade. The file's text is the page number from eMenuScreen (4 display, 41 graphics on this
	// build); an empty file keeps the controller settings page a pad reaches through Options.
	static char menupageText[8] = "";
	static bool menupage = DevSwitch("menupage", menupageText, sizeof(menupageText));
	if(menupage && FrontEndMenuManager.m_bMenuActive){
		menupage = false;
#ifdef GAMEPAD_MENU
		int page = menupageText[0] != '\0' ? atoi(menupageText) : MENUPAGE_CONTROLLER_SETTINGS;
		debug("menupage: opening page %d\n", page);
		if(page == MENUPAGE_SKIN_SELECT){
			// what MENUACTION_PLAYERSETUP does before it switches: the page draws the player clump
			CPlayerSkin::BeginFrontendSkinEdit();
			FrontEndMenuManager.m_bSkinsEnumerated = false;
			FrontEndMenuManager.m_nCurrExLayer = HOVEROPTION_LIST;
		}
		FrontEndMenuManager.m_nCurrScreen = page;
		FrontEndMenuManager.m_nCurrOption = 0;
#endif
	}
	// halt raises a user error from the menu, to see what a stopped title looks like.
	static bool halt = DevSwitch("halt");
	if(halt && FrontEndMenuManager.m_bMenuActive){
		halt = false;
		re3_usererror("halt switch");
	}
	// pantest plays the fast siren from 10 m to the listener's +X for 3 s, then from -X, then from
	// behind (-Y, which four speakers put in the rear outputs), 3 s each, on
	// the player-engine channel, which the menu leaves alone. A recording of each build's mix shows
	// which side it puts the sound on, like for like, with nothing else playing.
	// With positions in the file ("10,0,0 7.07,7.07,0 ..."), it plays the siren from each of them in turn,
	// 3 s apiece, to measure the panning and the distance rolloff against the reference build.
	static char panText[512];
	static bool pantest = DevSwitch("pantest", panText, sizeof(panText));
	static int panFrame = 0;
	if(pantest && panText[0] != '\0' && FrontEndMenuManager.m_bMenuActive && SampleManager.IsSampleBankLoaded(SFX_BANK_0)){
		const uint32 ch = NUM_CHANNELS_GENERIC;
		static char *panNext = panText;
		static uint32 panAt = 0;
		if(panAt == 0){
			panAt = RsTimer() + 3000;	// the menu's own sounds settle first
			SampleManager.InitialiseChannel(ch, SFX_SIREN_FAST, SFX_BANK_0);
			SampleManager.SetChannelFrequency(ch, SampleManager.GetSampleBaseFrequency(SFX_SIREN_FAST));
			SampleManager.SetChannelEmittingVolume(ch, MAX_VOLUME);
			SampleManager.SetChannelLoopPoints(ch, 0, -1);
			SampleManager.SetChannelLoopCount(ch, 0);
			SampleManager.SetChannel3DDistances(ch, 100.0f, 25.0f);
		}else if(RsTimer() >= panAt){
			// x,y,z by hand with strtod: the 360's sscanf %n is broken
			char *end;
			float v[3];
			int n = 0;
			for(; n < 3; n++){
				v[n] = (float)strtod(panNext, &end);
				if(end == panNext)
					break;
				panNext = *end == ',' ? end + 1 : end;
			}
			if(n < 3){
				SampleManager.StopChannel(ch);
				pantest = false;
				debug("pantest: done\n");
			}else{
				SampleManager.SetChannel3DPosition(ch, v[0], v[1], v[2]);
				if(!SampleManager.GetChannelUsedFlag(ch))
					SampleManager.StartChannel(ch);
				debug("pantest: siren at %.2f %.2f %.2f\n", v[0], v[1], v[2]);
				panAt = RsTimer() + 3000;
			}
		}
	}else if(pantest && FrontEndMenuManager.m_bMenuActive && SampleManager.IsSampleBankLoaded(SFX_BANK_0)){
		const uint32 ch = NUM_CHANNELS_GENERIC;
		if(panFrame == 30){
			SampleManager.InitialiseChannel(ch, SFX_SIREN_FAST, SFX_BANK_0);
			SampleManager.SetChannelFrequency(ch, SampleManager.GetSampleBaseFrequency(SFX_SIREN_FAST));
			SampleManager.SetChannelEmittingVolume(ch, MAX_VOLUME);
			SampleManager.SetChannelLoopPoints(ch, 0, -1);
			SampleManager.SetChannelLoopCount(ch, 0);
			SampleManager.SetChannel3DDistances(ch, 100.0f, 25.0f);
			SampleManager.SetChannel3DPosition(ch, 10.0f, 0.0f, 0.0f);
			SampleManager.StartChannel(ch);
			debug("pantest: siren at +X\n");
		}else if(panFrame == 120){
			SampleManager.SetChannel3DPosition(ch, -10.0f, 0.0f, 0.0f);
			debug("pantest: siren at -X\n");
		}else if(panFrame == 210){
			SampleManager.SetChannel3DPosition(ch, 0.0f, -10.0f, 0.0f);
			debug("pantest: siren behind\n");
		}else if(panFrame == 300){
			SampleManager.StopChannel(ch);
			pantest = false;
			debug("pantest: done\n");
		}
		panFrame++;
	}
	// verbtest fires a pistol shot into the reverb for each room the file names ("0 0.5 1": the
	// EAX 3 slide from StartEAX3 to FinishEAX3, with the send the game gives that room), 12 s apart, on
	// the player-engine channel the menu leaves alone. A recording of each build's mix shows every
	// room's wet level, decay, width and echo like for like, with no place in the map to stand in.
	// "1@50" puts the shot 50 m away (the sample's reference distance is 25 m), for the room rolloff.
	// On the 360 a room can carry reverb tweaks for calibration, "1,LowEQGain=2" (SetReverbTestRoom).
#if defined AUDIO_OAL || defined AUDIO_XAUDIO2
	static char verbText[1024];
	static bool verbtest = DevSwitch("verbtest", verbText, sizeof(verbText));
	static char *verbNext = verbText;
	static uint32 verbAt = 0;
	if(verbtest && FrontEndMenuManager.m_bMenuActive && SampleManager.IsSampleBankLoaded(SFX_BANK_0)){
		const uint32 ch = NUM_CHANNELS_GENERIC;
		if(verbAt == 0)
			verbAt = RsTimer() + 3000;	// the menu's own sounds settle first
		else if(RsTimer() >= verbAt){
			SampleManager.StopChannel(ch);
			char *end;
			float room = (float)strtod(verbNext, &end);
			if(end == verbNext){
				verbtest = false;
				debug("verbtest: done\n");
			}else{
				float dist = 10.0f;
				if(*end == '@')
					dist = (float)strtod(end + 1, &end);
				SampleManager.SetReverbTestRoom(room, end);
				while(*end && *end != ' ' && *end != '\t' && *end != '\r' && *end != '\n')
					end++;
				debug("verbtest: %.*s at %u ms\n", (int)(end - verbNext), verbNext, (uint32)RsTimer());
				verbNext = end;
				SampleManager.InitialiseChannel(ch, SFX_COLT45_LEFT, SFX_BANK_0);
				SampleManager.SetChannelFrequency(ch, SampleManager.GetSampleBaseFrequency(SFX_COLT45_LEFT));
				SampleManager.SetChannelEmittingVolume(ch, MAX_VOLUME);
				SampleManager.SetChannelLoopPoints(ch, 0, -1);
				SampleManager.SetChannelLoopCount(ch, 1);
				SampleManager.SetChannel3DDistances(ch, 100.0f, 25.0f);
				SampleManager.SetChannel3DPosition(ch, dist, 0.0f, 0.0f);
				SampleManager.SetChannelReverbFlag(ch, TRUE);
				SampleManager.StartChannel(ch);
				verbAt = RsTimer() + 12000;	// the far room's tail is 50 dB down by then
			}
		}
	}
#endif
	// streamtest plays the streamed tracks the switch file names ("WILD.ADF MOBR1.WAV", as in
	// StreamedNameTable), 5 s each, on mission stream 1, which the menu leaves alone: a way to hear
	// the decoders a new game's intro never reaches. "name@ms" starts a track that far in.
	static char streamText[128];
	static bool streamtest = DevSwitch("streamtest", streamText, sizeof(streamText));
	static char *streamNext = streamText;
	static uint32 streamAt = 0;
	if(streamtest && FrontEndMenuManager.m_bMenuActive && RsTimer() >= streamAt){
		SampleManager.StopStreamedFile(1);
		// The next name by hand: the 360's CRT left sscanf's %n at 0, so the first name repeated.
		char name[32];
		int len = 0;
		while(*streamNext == ' ' || *streamNext == '\t' || *streamNext == '\r' || *streamNext == '\n')
			streamNext++;
		while(streamNext[len] && streamNext[len] != ' ' && streamNext[len] != '\t' &&
		      streamNext[len] != '\r' && streamNext[len] != '\n' && len < (int)sizeof(name) - 1){
			name[len] = streamNext[len];
			len++;
		}
		name[len] = '\0';
		if(len == 0){
			streamtest = false;
			debug("streamtest: done\n");
		}else{
			streamNext += len;
			uint32 startMs = 0;
			int pan = 63;
			char *hash = strchr(name, '#');	// "name#pan": the stream's pan, 0-127
			if(hash){
				pan = atoi(hash + 1);
				*hash = '\0';
			}
			char *at = strchr(name, '@');
			if(at){
				startMs = atoi(at + 1);
				*at = '\0';
			}
			// "MP3" is the MP3 player station, which has no file of its own in the table.
			int32 track = strcmp(name, "MP3") == 0 ? STREAMED_SOUND_RADIO_MP3_PLAYER : -1;
			for(int32 i = 0; i < TOTAL_STREAMED_SOUNDS && track < 0; i++){
				const char *file = strrchr(StreamedNameTable[i], '\\');
				if(file && strcmp(file + 1, name) == 0)
					track = i;
			}
			if(track < 0)
				debug("streamtest: no track %s\n", name);
			else{
				SampleManager.SetStreamedFileLoopFlag(FALSE, 1);
				SampleManager.StartStreamedFile(track, startMs, 1);
				SampleManager.SetStreamedVolumeAndPan(MAX_VOLUME, pan, TRUE, 1);
				debug("streamtest: %s at %d ms, pan %d, track %d\n", name, startMs, pan, track);
			}
			streamAt = RsTimer() + 5000;
		}
	}
#endif

	if(RsGlobal.quit)
		return;

	CameraSize(Scene.camera, nil, SCREEN_VIEWWINDOW, SCREEN_ASPECT_RATIO);
	CVisibilityPlugins::SetRenderWareCamera(Scene.camera);
	RwCameraClear(Scene.camera, &gColourTop, CLEARMODE);
	if(!RsCameraBeginUpdate(Scene.camera))
		return;

	DefinedState(); // seems redundant, but breaks resolution change.
	RenderMenus();
#ifdef XBOX_MESSAGE_SCREEN
	FrontEndMenuManager.DrawOverlays();
#endif
	DoFade();
	Render2dStuffAfterFade();
	CFont::DrawFonts();
	DoRWStuffEndOfFrame();
}

void
InitialiseGame(void)
{
	LoadingScreen(nil, nil, "loadsc0");
	CGame::Initialise("DATA\\GTA_VC.DAT");
}

RsEventStatus
AppEventHandler(RsEvent event, void *param)
{
	switch( event )
	{
		case rsINITIALIZE:
		{
			CGame::InitialiseOnceBeforeRW();
			return RsInitialize() ? rsEVENTPROCESSED : rsEVENTERROR;
		}

		case rsCAMERASIZE:
		{
											
			CameraSize(Scene.camera, (RwRect *)param,
				SCREEN_VIEWWINDOW, DEFAULT_ASPECT_RATIO);
			
			return rsEVENTPROCESSED;
		}

		case rsRWINITIALIZE:
		{
			return Initialise3D(param) ? rsEVENTPROCESSED : rsEVENTERROR;
		}

		case rsRWTERMINATE:
		{
			Terminate3D();

			return rsEVENTPROCESSED;
		}

		case rsTERMINATE:
		{
			CGame::FinalShutdown();

			return rsEVENTPROCESSED;
		}

		case rsPLUGINATTACH:
		{
			return PluginAttach() ? rsEVENTPROCESSED : rsEVENTERROR;
		}

		case rsINPUTDEVICEATTACH:
		{
			AttachInputDevices();

			return rsEVENTPROCESSED;
		}

		case rsIDLE:
		{
			Idle(param);

			return rsEVENTPROCESSED;
		}

		case rsFRONTENDIDLE:
		{
			FrontendIdle();

			return rsEVENTPROCESSED;
		}

		case rsACTIVATE:
		{
			param ? DMAudio.ReacquireDigitalHandle() : DMAudio.ReleaseDigitalHandle();

			return rsEVENTPROCESSED;
		}

		default:
		{
			return rsEVENTNOTPROCESSED;
		}
	}
}

#ifndef MASTER
void
TheModelViewer(void)
{
#if (defined(GTA_PS2) || defined(GTA_XBOX))
	//TODO
#else

	// This is not original. Because;
	// 1- We want 2D things to be initalized, whereas original AnimViewer doesn't use them. my additions marked with X
	// 2- VC Mobile code run it like main function(as opposed to III and LCS), so it has it's own loop inside it, but our func. already called in a loop.

	CDraw::CalculateAspectRatio(); // X
	CAnimViewer::Update();
	SetLightsWithTimeOfDayColour(Scene.world);
	CRenderer::ConstructRenderList();
	DoRWStuffStartOfFrame(CTimeCycle::GetSkyTopRed()*0.5f, CTimeCycle::GetSkyTopGreen()*0.5f, CTimeCycle::GetSkyTopBlue()*0.5f,
		CTimeCycle::GetSkyBottomRed(), CTimeCycle::GetSkyBottomGreen(), CTimeCycle::GetSkyBottomBlue(),
		255);

	CSprite2d::SetRecipNearClip(); // X
	CSprite2d::InitPerFrame(); // X
	CFont::InitPerFrame(); // X
	DefinedState();
	CVisibilityPlugins::InitAlphaEntityList();
	CAnimViewer::Render();
	Render2dStuff(); // X
	DoRWStuffEndOfFrame();
	CTimer::Update();
#endif
}
#endif


#ifdef GTA_PS2
void TheGame(void)
{
	printf("Into TheGame!!!\n");

	PUSH_MEMID(MEMID_GAME);	// NB: not popped

	CTimer::Initialise();

	CGame::Initialise("DATA\\GTA3.DAT");

	Const char *splash = GetRandomSplashScreen(); // inlined here

	LoadingScreen("Starting Game", NULL, splash);

#ifdef GTA_PS2
	// TODO(MIAMI): not checked yet
	if (   TheMemoryCard.CheckCardInserted(CARD_ONE) == CMemoryCard::NO_ERR_SUCCESS
		&& TheMemoryCard.ChangeDirectory(CARD_ONE, TheMemoryCard.Cards[CARD_ONE].dir)
		&& TheMemoryCard.FindMostRecentFileName(CARD_ONE, TheMemoryCard.MostRecentFile) == true
		&& TheMemoryCard.CheckDataNotCorrupt(TheMemoryCard.MostRecentFile))
	{
		strcpy(TheMemoryCard.LoadFileName, TheMemoryCard.MostRecentFile);
		TheMemoryCard.b_FoundRecentSavedGameWantToLoad = true;

		if (FrontEndMenuManager.m_PrefsLanguage != TheMemoryCard.GetLanguageToLoad())
		{
			FrontEndMenuManager.m_PrefsLanguage = TheMemoryCard.GetLanguageToLoad();
			TheText.Unload();
			TheText.Load();
		}

		CGame::currLevel = (eLevelName)TheMemoryCard.GetLevelToLoad();
	}
#else
	//TODO
#endif

	while (true)
	{
		if (FOUND_GAME_TO_LOAD)
		{
			Const char *splash1 = GetLevelSplashScreen(CGame::currLevel);
			LoadSplash(splash1);
		}

		WANT_TO_LOAD = false;

		CTimer::Update();

		while (!(FrontEndMenuManager.m_bWantToRestart || FOUND_GAME_TO_LOAD))
		{
			CSprite2d::InitPerFrame();
			CFont::InitPerFrame();

			PUSH_MEMID(MEMID_GAME_PROCESS);
			CPointLights::InitPerFrame();
			CGame::Process();
			POP_MEMID();

			DMAudio.Service();

			if (CGame::bDemoMode && CTimer::GetTimeInMilliseconds() > (3*60 + 30)*1000 && !CCutsceneMgr::IsCutsceneProcessing())
			{
				WANT_TO_LOAD = false;
				FrontEndMenuManager.m_bWantToRestart = true;
				break;
			}

			if (FrontEndMenuManager.m_bWantToRestart || FOUND_GAME_TO_LOAD)
				break;

			SetLightsWithTimeOfDayColour(Scene.world);

			PUSH_MEMID(MEMID_RENDER);

			CRenderer::ConstructRenderList();

			if ((!FrontEndMenuManager.m_bMenuActive || FrontEndMenuManager.m_bRenderGameInMenu == true) && TheCamera.GetScreenFadeStatus() != FADE_2 )
			{
				CRenderer::PreRender();
				// TODO(MIAMI): something ps2all specific

#ifdef FIX_BUGS
				// This has to be done BEFORE RwCameraBeginUpdate
				RwCameraSetFarClipPlane(Scene.camera, CTimeCycle::GetFarClip());
				RwCameraSetFogDistance(Scene.camera, CTimeCycle::GetFogStart());
#endif

				if (CWeather::LightningFlash && !CCullZones::CamNoRain())
					DoRWStuffStartOfFrame_Horizon(255, 255, 255, 255, 255, 255, 255);
				else
					DoRWStuffStartOfFrame_Horizon(CTimeCycle::GetSkyTopRed(), CTimeCycle::GetSkyTopGreen(), CTimeCycle::GetSkyTopBlue(), CTimeCycle::GetSkyBottomRed(), CTimeCycle::GetSkyBottomGreen(), CTimeCycle::GetSkyBottomBlue(), 255);

				DefinedState();
#ifndef FIX_BUGS
				RwCameraSetFarClipPlane(Scene.camera, CTimeCycle::GetFarClip());
				RwCameraSetFogDistance(Scene.camera, CTimeCycle::GetFogStart());
#endif

				RenderScene();
				RenderDebugShit();
				RenderEffects();

				if ((TheCamera.m_BlurType == MOTION_BLUR_NONE || TheCamera.m_BlurType == MOTION_BLUR_LIGHT_SCENE) && TheCamera.m_ScreenReductionPercentage > 0.0f)
					TheCamera.SetMotionBlurAlpha(150);
				END_TILED_SCENE();
				TheCamera.RenderMotionBlur();

				Render2dStuff();
			}
			else
			{
				CameraSize(Scene.camera, NULL, SCREEN_VIEWWINDOW, SCREEN_ASPECT_RATIO);
				CVisibilityPlugins::SetRenderWareCamera(Scene.camera);
				RwCameraClear(Scene.camera, &gColourTop, CLEARMODE);
				RsCameraBeginUpdate(Scene.camera);
			}

			RenderMenus();

			if (WANT_TO_LOAD)
			{
				POP_MEMID();	// MEMID_RENDER
				break;
			}

			DoFade();
			Render2dStuffAfterFade();
			CCredits::Render();

			DoRWStuffEndOfFrame();

			while (frameCount < 2)
				;

			frameCount = 0;

			CTimer::Update();

			POP_MEMID();	// MEMID_RENDER

			if (g_SlowMode)
				ProcessSlowMode();
		}

		CPad::ResetCheats();
		CPad::StopPadsShaking();
		DMAudio.ChangeMusicMode(MUSICMODE_DISABLE);
		CGame::ShutDownForRestart();
		CTimer::Stop();

		if (FrontEndMenuManager.m_bWantToRestart || FOUND_GAME_TO_LOAD)
		{
			if (FOUND_GAME_TO_LOAD)
			{
				FrontEndMenuManager.m_bWantToRestart = true;
				WANT_TO_LOAD = true;
			}

			CGame::InitialiseWhenRestarting();
			DMAudio.ChangeMusicMode(MUSICMODE_GAME);
			FrontEndMenuManager.m_bWantToRestart = false;

			continue;
		}

		break;
	}

	DMAudio.Terminate();
}


void SystemInit()
{
#ifdef USE_CUSTOM_ALLOCATOR
	InitMemoryMgr();
#endif
	
#ifdef GTA_PS2
	CFileMgr::InitCdSystem();
	
	char path[256];
	
	sprintf(path, "cdrom0:\\%s%s;1", "SYSTEM\\", "IOPRP241.IMG");
	
	sceSifInitRpc(0);
	
	while ( !sceSifRebootIop(path) )
		;
	while( !sceSifSyncIop() )
		;
	
	sceSifInitRpc(0);
	
	CFileMgr::InitCdSystem();
	
	sceFsReset();

	CFileMgr::InitCd();
	
	char modulepath[256];
	
	strcpy(modulepath, "cdrom0:\\");
	strcat(modulepath, "SYSTEM\\");
	strcat(modulepath, "SIO2MAN.IRX");
	LoadModule(modulepath);
	
	strcpy(modulepath, "cdrom0:\\");
	strcat(modulepath, "SYSTEM\\");
	strcat(modulepath, "PADMAN.IRX");
	LoadModule(modulepath);
	
	strcpy(modulepath, "cdrom0:\\");
	strcat(modulepath, "SYSTEM\\");
	strcat(modulepath, "LIBSD.IRX");
	LoadModule(modulepath);
	
	strcpy(modulepath, "cdrom0:\\");
	strcat(modulepath, "SYSTEM\\");
	strcat(modulepath, "SDRDRV.IRX");
	LoadModule(modulepath);
	
	strcpy(modulepath, "cdrom0:\\");
	strcat(modulepath, "SYSTEM\\");
	strcat(modulepath, "MCMAN.IRX");
	LoadModule(modulepath);
	
	strcpy(modulepath, "cdrom0:\\");
	strcat(modulepath, "SYSTEM\\");
	strcat(modulepath, "MCSERV.IRX");
	LoadModule(modulepath);

	strcpy(modulepath, "cdrom0:\\");
	strcat(modulepath, "SYSTEM\\");
	strcat(modulepath, "CDSTREAM.IRX");
	LoadModule(modulepath);

	strcpy(modulepath, "cdrom0:\\");
	strcat(modulepath, "SYSTEM\\");
	strcat(modulepath, "SAMPMAN2.IRX");
	LoadModule(modulepath);
#endif
	

#ifdef GTA_PS2
	ThreadParam param;
	
	param.entry = &IdleThread;
	param.stack = idleThreadStack;
	param.stackSize = 2048;
	param.initPriority = 127;
	param.gpReg = &_gp;
	
	int thread = CreateThread(&param);
	StartThread(thread, NULL);
#else
	//
#endif
	
#ifdef GTA_PS2_STUFF
	CPad::Initialise();
#endif
	CPad::GetPad(0)->Mode = 0;
	
	CGame::frenchGame = false;
	CGame::germanGame = false;
	CGame::nastyGame = true;
	FrontEndMenuManager.m_PrefsAllowNastyGame = true;
	
#ifdef GTA_PS2
	// TODO(MIAMI): this code probably went elsewhere?
	int32 lang = sceScfGetLanguage();
	if ( lang  == SCE_ITALIAN_LANGUAGE )
		FrontEndMenuManager.m_PrefsLanguage = LANGUAGE_ITALIAN;
	else if ( lang  == SCE_SPANISH_LANGUAGE )
		FrontEndMenuManager.m_PrefsLanguage = LANGUAGE_SPANISH;
	else if ( lang  == SCE_GERMAN_LANGUAGE )
	{
		CGame::germanGame = true;
		CGame::nastyGame = false;
		FrontEndMenuManager.m_PrefsAllowNastyGame = false;
		FrontEndMenuManager.m_PrefsLanguage = LANGUAGE_GERMAN;
	}
	else if ( lang  == SCE_FRENCH_LANGUAGE )
	{
		CGame::frenchGame = true;
		CGame::nastyGame = false;
		FrontEndMenuManager.m_PrefsAllowNastyGame = false;
		FrontEndMenuManager.m_PrefsLanguage = LANGUAGE_FRENCH;
	}
	else
		FrontEndMenuManager.m_PrefsLanguage = LANGUAGE_AMERICAN;
	
	FrontEndMenuManager.InitialiseMenuContentsAfterLoadingGame();
#else
	//
#endif
	
#ifdef GTA_PS2
	TheMemoryCard.Init();
#endif
}

int VBlankCounter(int ca)
{
	frameCount++;
	ExitHandler();
	return 0;
}

// linked against by RW!
extern "C" void WaitVBlank(void)
{
	int32 startFrame = frameCount;
	while(startFrame == frameCount);
}

void GameInit(bool onlyRW)
{
	if(onlyRW)
	{
#ifdef GTA_PS2
		Initialise3D(nil);
#else
		Initialise3D(nil);	//TODO: window parameter
#endif
		gameAlreadyInitialised = true;
	}
	else
	{
		if ( !gameAlreadyInitialised )
#ifdef GTA_PS2
			Initialise3D(nil);
#else
			Initialise3D(nil);	//TODO: window parameter
#endif
		}

#ifdef GTA_PS2
		char *files[] =
		{
			"\\ANIM\\CUTS.IMG;1",
			"\\ANIM\\CUTS.DIR;1",
			"\\ANIM\\PED.IFP;1",
			"\\MODELS\\FRONTEN1.TXD;1",
			"\\MODELS\\FRONTEN2.TXD;1",
			"\\MODELS\\FONTS.TXD;1",
			"\\MODELS\\HUD.TXD;1",
			"\\MODELS\\PARTICLE.TXD;1",
			"\\MODELS\\MISC.TXD;1",
			"\\MODELS\\GENERIC.TXD;1",
			"\\MODELS\\GTA3.DIR;1",
			// TODO: japanese?
#ifdef GTA_PAL
			"\\TEXT\\ENGLISH.GXT;1",
			"\\TEXT\\FRENCH.GXT;1",
			"\\TEXT\\GERMAN.GXT;1",
			"\\TEXT\\ITALIAN.GXT;1",
			"\\TEXT\\SPANISH.GXT;1",
#else
			"\\TEXT\\AMERICAN.GXT;1",
#endif
			"\\MODELS\\COLL\\GENERIC.COL;1",
			"\\MODELS\\COLL\\VEHICLES.COL;1",
			"\\MODELS\\COLL\\PEDS.COL;1",
			"\\MODELS\\COLL\\WEAPONS.COL;1",
			"\\MODELS\\GENERIC\\AIR_VLO.DFF;1",
			"\\MODELS\\GENERIC\\WHEELS.DFF;1",
			"\\MODELS\\GENERIC\\ARROW.DFF;1",
			"\\MODELS\\GENERIC\\ZONECYLB.DFF;1",
			"\\DATA\\HANDLING.CFG;1",
			"\\DATA\\SURFACE.DAT;1",
			"\\DATA\\PEDSTATS.DAT;1",
			"\\DATA\\TIMECYC.DAT;1",
			"\\DATA\\PARTICLE.CFG;1",
			"\\DATA\\DEFAULT.DAT;1",
			"\\DATA\\DEFAULT.IDE;1",
			"\\DATA\\GTA_VC.DAT;1",
			"\\DATA\\OBJECT.DAT;1",
			"\\DATA\\MAP.ZON;1",
			"\\DATA\\NAVIG.ZON;1",
			"\\DATA\\INFO.ZON;1",
			"\\DATA\\WATERPRO.DAT;1",
			"\\DATA\\MAIN.SCM;1",
			"\\DATA\\CARCOLS.DAT;1",
			"\\DATA\\PED.DAT;1",
			"\\DATA\\FISTFITE.DAT;1",
			"\\DATA\\WEAPON.DAT;1",
			"\\DATA\\PEDGRP.DAT;1",
			"\\DATA\\PATHS\\FLIGHT.DAT;1",
			"\\DATA\\PATHS\\FLIGHT2.DAT;1",
			"\\DATA\\PATHS\\FLIGHT3.DAT;1",
			"\\DATA\\PATHS\\SPATH0.DAT;1",
			"\\DATA\\MAPS\\LITTLEHA\\LITTLEHA.IDE;1",
			"\\DATA\\MAPS\\DOWNTOWN\\DOWNTOWN.IDE;1",
			"\\DATA\\MAPS\\DOWNTOWS\\DOWNTOWS.IDE;1",
			"\\DATA\\MAPS\\DOCKS\\DOCKS.IDE;1",
			"\\DATA\\MAPS\\WASHINTN\\WASHINTN.IDE;1",
			"\\DATA\\MAPS\\WASHINTS\\WASHINTS.IDE;1",
			"\\DATA\\MAPS\\OCEANDRV\\OCEANDRV.IDE;1",
			"\\DATA\\MAPS\\OCEANDN\\OCEANDN.IDE;1",
			"\\DATA\\MAPS\\GOLF\\GOLF.IDE;1",
			"\\DATA\\MAPS\\BRIDGE\\BRIDGE.IDE;1",
			"\\DATA\\MAPS\\STARISL\\STARISL.IDE;1",
			"\\DATA\\MAPS\\NBEACHBT\\NBEACHBT.IDE;1",
			"\\DATA\\MAPS\\NBEACHW\\NBEACHW.IDE;1",
			"\\DATA\\MAPS\\NBEACH\\NBEACH.IDE;1",
			"\\DATA\\MAPS\\BANK\\BANK.IDE;1",
			"\\DATA\\MAPS\\MALL\\MALL.IDE;1",
			"\\DATA\\MAPS\\YACHT\\YACHT.IDE;1",
			"\\DATA\\MAPS\\CISLAND\\CISLAND.IDE;1",
			"\\DATA\\MAPS\\CLUB\\CLUB.IDE;1",
			"\\DATA\\MAPS\\HOTEL\\HOTEL.IDE;1",
			"\\DATA\\MAPS\\LAWYERS\\LAWYERS.IDE;1",
			"\\DATA\\MAPS\\STRIPCLB\\STRIPCLB.IDE;1",
			"\\DATA\\MAPS\\AIRPORT\\AIRPORT.IDE;1",
			"\\DATA\\MAPS\\HAITI\\HAITI.IDE;1",
			"\\DATA\\MAPS\\HAITIN\\HAITIN.IDE;1",
			"\\DATA\\MAPS\\CONCERTH\\CONCERTH.IDE;1",
			"\\DATA\\MAPS\\MANSION\\MANSION.IDE;1",
			"\\DATA\\MAPS\\ISLANDSF\\ISLANDSF.IDE;1",
			"\\DATA\\MAPS\\LITTLEHA\\LITTLEHA.IPL;1",
			"\\DATA\\MAPS\\DOWNTOWN\\DOWNTOWN.IPL;1",
			"\\DATA\\MAPS\\DOWNTOWS\\DOWNTOWS.IPL;1",
			"\\DATA\\MAPS\\DOCKS\\DOCKS.IPL;1",
			"\\DATA\\MAPS\\WASHINTN\\WASHINTN.IPL;1",
			"\\DATA\\MAPS\\WASHINTS\\WASHINTS.IPL;1",
			"\\DATA\\MAPS\\OCEANDRV\\OCEANDRV.IPL;1",
			"\\DATA\\MAPS\\OCEANDN\\OCEANDN.IPL;1",
			"\\DATA\\MAPS\\GOLF\\GOLF.IPL;1",
			"\\DATA\\MAPS\\BRIDGE\\BRIDGE.IPL;1",
			"\\DATA\\MAPS\\STARISL\\STARISL.IPL;1",
			"\\DATA\\MAPS\\NBEACHBT\\NBEACHBT.IPL;1",
			"\\DATA\\MAPS\\NBEACH\\NBEACH.IPL;1",
			"\\DATA\\MAPS\\NBEACHW\\NBEACHW.IPL;1",
			"\\DATA\\MAPS\\CISLAND\\CISLAND.IPL;1",
			"\\DATA\\MAPS\\AIRPORT\\AIRPORT.IPL;1",
			"\\DATA\\MAPS\\HAITI\\HAITI.IPL;1",
			"\\DATA\\MAPS\\HAITIN\\HAITIN.IPL;1",
			"\\DATA\\MAPS\\ISLANDSF\\ISLANDSF.IPL;1",
			"\\DATA\\MAPS\\BANK\\BANK.IPL;1",
			"\\DATA\\MAPS\\MALL\\MALL.IPL;1",
			"\\DATA\\MAPS\\YACHT\\YACHT.IPL;1",
			"\\DATA\\MAPS\\CLUB\\CLUB.IPL;1",
			"\\DATA\\MAPS\\HOTEL\\HOTEL.IPL;1",
			"\\DATA\\MAPS\\LAWYERS\\LAWYERS.IPL;1",
			"\\DATA\\MAPS\\STRIPCLB\\STRIPCLB.IPL;1",
			"\\DATA\\MAPS\\CONCERTH\\CONCERTH.IPL;1",
			"\\DATA\\MAPS\\MANSION\\MANSION.IPL;1",
			"\\DATA\\MAPS\\GENERIC.IDE;1",
			"\\DATA\\OCCLU.IPL;1",
			"\\DATA\\MAPS\\PATHS.IPL;1",
			"\\TXD\\LOADSC0.TXD;1",
			"\\TXD\\LOADSC1.TXD;1",
			"\\TXD\\LOADSC2.TXD;1",
			"\\TXD\\LOADSC3.TXD;1",
			"\\TXD\\LOADSC4.TXD;1",
			"\\TXD\\LOADSC5.TXD;1",
			"\\TXD\\LOADSC6.TXD;1",
			"\\TXD\\LOADSC7.TXD;1",
			"\\TXD\\LOADSC8.TXD;1",
			"\\TXD\\LOADSC9.TXD;1",
			"\\TXD\\LOADSC10.TXD;1",
			"\\TXD\\LOADSC11.TXD;1",
			"\\TXD\\LOADSC12.TXD;1",
			"\\TXD\\LOADSC13.TXD;1",
			"\\TXD\\SPLASH1.TXD;1"
		};
		
		for ( int32 i = 0; i < ARRAY_SIZE(files); i++ )
			SkyRegisterFileOnCd([i]);
#endif
		
#ifdef GTA_PS2
		AddIntcHandler(INTC_VBLANK_S, VBlankCounter, 0);
#endif
		
#ifdef GTA_PS2
		sceCdCLOCK rtc;
		sceCdReadClock(&rtc);
		uint32 seed = rtc.minute + rtc.day;
		uint32 seed2 = (seed << 4)-seed;
		uint32 seed3 = (seed2 << 4)-seed2;
		srand ((seed3<<4)+rtc.second);
#else
		//TODO: mysrand();
#endif
		
		// gameAlreadyInitialised = true;	// why is this gone?
	}
}

int32 SkipAllMPEGs;
int32 gMemoryStickLoadOK;

void PlayIntroMPEGs()
{
#ifdef GTA_PS2
	if (gameAlreadyInitialised)
		RpSkySuspend();

	InitMPEGPlayer();

	float skipTime;		// wrong type, should be int
#ifdef GTA_PAL
	if(gMemoryStickLoadOK)
		skipTime = 2500000;
	else
		skipTime = 5300000;

	if(!SkipAllMPEGs)
		PlayMPEG("cdrom0:\\MOVIES\\VCPAL.PSS;1", false, unk);

	if(!SkipAllMPEGs){
		SkipAllMPEGs = true;
		PlayMPEG("cdrom0:\\MOVIES\\VICEPAL.PSS;1", true, 0);
	}
#else
	if(gMemoryStickLoadOK)
		skipTime = 2750000;
	else
		skipTime = 5500000;

	if(!SkipAllMPEGs)
		PlayMPEG("cdrom0:\\MOVIES\\VCNTSC.PSS;1", false, unk);

	if(!SkipAllMPEGs){
		SkipAllMPEGs = true;
		PlayMPEG("cdrom0:\\MOVIES\\VICE.PSS;1", true, 0);
	}
#endif

	ShutdownMPEGPlayer();

	if ( gameAlreadyInitialised )
		RpSkyResume();
#else
	//TODO
#endif
}

int
main(int argc, char *argv[])
{
#ifdef __MWERKS__
	mwInit(); // metrowerks initialisation
#endif

	SystemInit();

	if(RsEventHandler(rsINITIALIZE, nil) == rsEVENTERROR)
		return 0;

#ifdef GTA_PS2
	int32 r = TheMemoryCard.CheckCardStateAtGameStartUp(CARD_ONE);
		
	if ( r == CMemoryCard::ERR_DIRNOENTRY  || r == CMemoryCard::ERR_NOFORMAT )
	{
		GameInit(true);
		
		TheText.Unload();
		TheText.Load();
		
		CFont::Initialise();
		
		FrontEndMenuManager.DrawMemoryCardStartUpMenus();
	}else if(r == CMemoryCard::ERR_OPENNOENTRY)
		gMemoryStickLoadOK = false;
	else if(r == CMemoryCard::ERR_NONE)
		gMemoryStickLoadOK = true;
#endif

	PlayIntroMPEGs();

	GameInit(false);

	frameCount = 0;
	while(frameCount < 100);

	CGame::InitialiseOnceAfterRW();

	TheGame();

#if 0	// maybe ifndef FINAL or MASTER?
	CGame::ShutDown();
	
	RwEngineStop();
	RwEngineClose();
	RwEngineTerm();
	
#ifdef __MWERKS__
	mwExit(); // metrowerks shutdown
#endif
#endif
	return 0;
}
#endif
