#if (defined RW_GL3 || defined RW_VULKAN) && !defined LIBRW_SDL2

#ifdef _WIN32
#include <shlobj.h>
#include <basetsd.h>
#include <mmsystem.h>
#include <regstr.h>
#include <shellapi.h>
#include <windowsx.h>

DWORD _dwOperatingSystemVersion;
#include "resource.h"
#else
long _dwOperatingSystemVersion;
#ifndef __SWITCH__
#ifndef __APPLE__
#include <sys/sysinfo.h>
#else
#include <mach/mach_host.h>
#include <sys/sysctl.h>
#endif
#endif
#include <errno.h>
#include <locale.h>
#include <signal.h>
#include <stddef.h>
#endif

#ifdef RAGDOLL_JOLT
// setenv is POSIX; MSVC has _putenv_s instead. Its only user is the REVC_SCENARIO expander
// far below, which lives behind RAGDOLL_JOLT - which is why the Jolt configuration was the
// one that failed to build on Windows. _putenv_s always overwrites, so "do not clobber what
// the caller already set" is done by hand, and NULL is used rather than the project's own
// nil because common.h is still a couple of lines away.
//
// Note where this sits: AFTER the #ifdef _WIN32 / #else pair above has closed. The first
// attempt put it inside that #else arm - the NON-Windows one - so it compiled everywhere
// except the platform it was written for, and MSVC still reported revc_setenv undeclared.
#ifdef _WIN32
#include <stdlib.h>
static int revc_setenv(const char *name, const char *value, int overwrite)
{
	if (!overwrite && getenv(name) != NULL)
		return 0;
	return _putenv_s(name, value);
}
#else
#define revc_setenv setenv
#endif
#endif

#include "common.h"
#if (defined(_MSC_VER))
#include <tchar.h>
#endif /* (defined(_MSC_VER)) */
#include <stdio.h>
#include "rwcore.h"
#include "skeleton.h"
#include "platform.h"
#include "crossplatform.h"

#include "main.h"
#include "FileMgr.h"
#include "Text.h"
#include "Pad.h"
#include "Timer.h"
#include "DMAudio.h"
#include "ControllerConfig.h"
#include "Frontend.h"
#include "Game.h"
#include "Camera.h"		// TheCamera fade status - REVC_SHOTS waits for the load
#include "General.h"		// SetRandomSeed - REVC_STAGE_CAR pins the bolt-on parts
				// fade, and that hook lives outside RAGDOLL_JOLT
// RAGDOLL_JOLT *or* REVC_DEVTOOLS: the graphics and frame-rate harnesses live under the
// latter and read most of the same headers. This block used to be RAGDOLL_JOLT only, which
// compiled on every branch that builds Jolt unconditionally and broke the moment a stock
// build tried it - a guard that names one feature while the code inside serves two.
#if defined(RAGDOLL_JOLT) || defined(REVC_DEVTOOLS)
#include "GenericGameStorage.h"	// CheckSlotDataValid for the auto-load debug harness
#include "PlayerPed.h"		// CPlayerPed::SetDie for REVC_KILL_PLAYER
#include "Wanted.h"		// REVC_NO_POLICE: keep the law out of a test run
#include "Vehicle.h"		// REVC_FPSPROBE averages the speed of the traffic around the player
#include "Clock.h"		// REVC_TIME: pin the hour, so a lighting run is repeatable
#include "Weather.h"		// REVC_WEATHER: same, for rain
#include "PlayerInfo.h"		// FindPlayerPed
#include "Pools.h"		// ped pool for REVC_KILL_NPC
#include "CivilianPed.h"	// spawn a test NPC (REVC_SPAWN_KILL)
#include "Streaming.h"		// stream a civilian model in where none is about (REVC_SPAWN_KILL)
#include "ModelIndices.h"	// MI_MALE01
#include "Automobile.h"	// REVC_SPAWN_CAR: drive a car through the corpses (M5)
#include "2dEffect.h"	// REVC_2DFX_SCAN counts EFFECT_LIGHT per model
#include "Bike.h"		// REVC_KILL_DRIVER=bike: shoot a rider off a motorbike
#include "WaterLevel.h"	// probe: mark where the water is
#include "Hud.h"		// SetHelpMessage: on-screen feedback for the F11 debug save
#include "Font.h"		// AsciiToUnicode
#include "PedType.h"
#include "CarCtrl.h"	// REVC_STATIC: the traffic density knob
#include "Population.h"	// REVC_STATIC: the pedestrian density knob
#include "World.h"
#include "Explosion.h"		// REVC_SPAWN_BLAST
#include "CutsceneMgr.h"	// REVC_CUTSCENE
#ifdef CUTSCENE_HANDS
#include "CutsceneHands.h"	// only the REVC_CUTSCENE hook needs it
#endif
#include "CutsceneObject.h"
#include "AnimManager.h"	// REVC_SPAWN_RUNANIM: a test ped that dies mid-stride
#include "AnimationId.h"
#include "WeaponType.h"	// REVC_KILL_NPC=driver shoots him, it doesn't SetDie him
#include <cstdlib>		// getenv
#include <chrono>		// REVC_2DFX_SCAN times a full streaming sweep
extern CVehicle *gDriveTestCar;   // REVC_DRIVETEST: defined in Automobile.cpp, which reads it
static bool gSpawnKillFired = false;   // REVC_SPAWN_KILL has spawned its test peds
// The debug-harness blocks in main() sit BEFORE the GS_PLAYING_GAME case that renders,
// and only the render is behind the frame limiter (RsGlobal.maxFPS) — so the main loop
// runs through them roughly a million times a second. Any "wait N frames" delay in the
// harness therefore has to advance on real frames, or it collapses to microseconds: the
// test peds got shot ~0.1ms after spawning, and the screenshot series finished before
// anything had fallen. Each block ticks its own counter through this.
static bool RagdollDriver_NewFrame(uint32 &last)
{
	if (CTimer::GetFrameCounter() == last)
		return false;
	last = CTimer::GetFrameCounter();
	return true;
}
#endif
#include "PCSave.h"
#include "MemoryCard.h"
#include "Sprite2d.h"
#include "AnimViewer.h"
#include "Font.h"
#include "MemoryMgr.h"

// This is defined on project-level, via premake5 or cmake
#ifdef GET_KEYBOARD_INPUT_FROM_X11
#include <X11/Xlib.h>
#include <X11/XKBlib.h>
#define GLFW_EXPOSE_NATIVE_X11
#include <GLFW/glfw3native.h>

// The define means "this GLFW can talk X11", NOT "we are running on X11": a
// GLFW built with both backends exports the X11 entry points whatever it ends
// up on, so both keyboard paths are compiled in and the backend is only known
// once GLFW is up. On a Wayland session glfwGetX11Display() returns null and
// the X11 path dereferenced it - a startup segfault for every Wayland user.
static bool
UseX11Keyboard(void)
{
#if GLFW_VERSION_MAJOR > 3 || (GLFW_VERSION_MAJOR == 3 && GLFW_VERSION_MINOR >= 4)
	// Ask which backend it took. glfwGetX11Display() answers this too, but it
	// raises a GLFW error on every call when the platform is not X11, and this
	// sits in the input loop: it wrote 55 million lines into a 70 second log
	// before the cost was measured.
	return glfwGetPlatform() == GLFW_PLATFORM_X11;
#else
	// Older GLFW is built for exactly one backend, so the compile-time answer
	// is already the right one.
	return true;
#endif
}
#endif

#ifdef _WIN32
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#endif

#define MAX_SUBSYSTEMS		(16)

rw::EngineOpenParams openParams;

static RwBool		  ForegroundApp = TRUE;
static RwBool		  WindowIconified = FALSE;
static RwBool		  WindowFocused = TRUE;

static RwBool		  RwInitialised = FALSE;

static RwSubSystemInfo GsubSysInfo[MAX_SUBSYSTEMS];
static RwInt32		GnumSubSystems = 0;
static RwInt32		GcurSel = 0, GcurSelVM = 0;

static RwBool useDefault;

// What is that for anyway?
#ifndef IMPROVED_VIDEOMODE
static RwBool defaultFullscreenRes = TRUE;
#else
static RwBool defaultFullscreenRes = FALSE;
static RwInt32 bestWndMode = -1;
// Set when we run windowed without an exclusive mode to match: the requested size is
// then already in m_nPrefs*, and must not be overwritten from the video mode info.
static RwBool keepPrefsSize = FALSE;
#endif

static psGlobalType PsGlobal;


#define PSGLOBAL(var) (((psGlobalType *)(RsGlobal.ps))->var)

size_t _dwMemAvailPhys;
RwUInt32 gGameState;

#ifdef DETECT_JOYSTICK_MENU
char gSelectedJoystickName[128] = "";
#endif

/*
 *****************************************************************************
 */
void _psCreateFolder(const char *path)
{
#ifdef _WIN32
	HANDLE hfle = CreateFile(path, GENERIC_READ, 
									FILE_SHARE_READ,
									nil,
									OPEN_EXISTING,
									FILE_FLAG_BACKUP_SEMANTICS | FILE_ATTRIBUTE_NORMAL,
									nil);

	if ( hfle == INVALID_HANDLE_VALUE )
		CreateDirectory(path, nil);
	else
		CloseHandle(hfle);
#else
	struct stat info;
	char fullpath[PATH_MAX];
	realpath(path, fullpath);

	if (lstat(fullpath, &info) != 0) {
		if (errno == ENOENT || (errno != EACCES && !S_ISDIR(info.st_mode))) {
			mkdir(fullpath, 0755);
		}
	}
#endif
}

/*
 *****************************************************************************
 */
const char *_psGetUserFilesFolder()
{
#if defined USE_MY_DOCUMENTS && defined _WIN32
	HKEY hKey = NULL;

	static CHAR szUserFiles[256];

	if ( RegOpenKeyEx(HKEY_CURRENT_USER,
						REGSTR_PATH_SPECIAL_FOLDERS,
						REG_OPTION_RESERVED,
						KEY_READ,
						&hKey) == ERROR_SUCCESS )
	{
		DWORD KeyType;
		DWORD KeycbData = sizeof(szUserFiles);
		if ( RegQueryValueEx(hKey,
							"Personal",
							NULL,
							&KeyType,
							(LPBYTE)szUserFiles,
							&KeycbData) == ERROR_SUCCESS )
		{
			RegCloseKey(hKey);
			strcat(szUserFiles, "\\GTA Vice City User Files");
			_psCreateFolder(szUserFiles);
			return szUserFiles;
		}	

		RegCloseKey(hKey);		
	}
	
	strcpy(szUserFiles, "data");
	return szUserFiles;
#else
	static char szUserFiles[256];
	strcpy(szUserFiles, "userfiles");
	_psCreateFolder(szUserFiles);
	return szUserFiles;
#endif
}

/*
 *****************************************************************************
 */
RwBool
psCameraBeginUpdate(RwCamera *camera)
{
	if ( !RwCameraBeginUpdate(Scene.camera) )
	{
		ForegroundApp = FALSE;
		RsEventHandler(rsACTIVATE, (void *)FALSE);
		return FALSE;
	}
	
	return TRUE;
}

#ifdef REVC_DEVTOOLS
// REVC_HEADLESS: run without putting a window on the desktop, for automated test sweeps
// (a suite is a dozen launches, and each one used to grab the screen). "0" means off, so a
// test runner can default it on and still be overridden from the caller's environment.
bool RevcHeadless(void)
{
	const char *h = getenv("REVC_HEADLESS");
	return h != nil && *h != '0';
}
#endif

/*
 *****************************************************************************
 */
void
psCameraShowRaster(RwCamera *camera)
{
#ifdef REVC_DEVTOOLS
	// Headless (see psPostRWinit): never wait for a frame callback the compositor will not send
	// to a hidden surface. librw re-applies the swap interval on every flip, so the choice has
	// to be made here rather than once at startup.
	static int headless = -1;
	if (headless < 0) headless = RevcHeadless() ? 1 : 0;
	if (headless) {
		RwCameraShowRaster(camera, PSGLOBAL(window), rwRASTERFLIPDONTWAIT);
		// With REVC_FIXEDSTEP nothing throttles the frame rate, and the driver keeps every
		// frame's orphaned dynamic buffers alive until its fences retire. Measured on one
		// instance: 111 MB of VRAM at 30 fps, 4.2 GB running the same 2700 frames flat out.
		// That is what capped the suite at three instances on an 8 GB card. One sync a frame
		// hands the memory back and costs nothing here, where the GPU is the bottleneck.
		static int fixedStep = -1;
		if (fixedStep < 0) fixedStep = getenv("REVC_FIXEDSTEP") != nil ? 1 : 0;
		if (fixedStep)
#ifdef RW_OPENGL
			glFinish();
#else
			(void)0;	// the Vulkan device retires its own frames
#endif
		return;
	}
#endif
#ifdef LEGACY_MENU_OPTIONS
	if (FrontEndMenuManager.m_PrefsVsync || FrontEndMenuManager.m_bMenuActive)
#else
	if (FrontEndMenuManager.m_PrefsFrameLimiter || FrontEndMenuManager.m_bMenuActive)
#endif
		RwCameraShowRaster(camera, PSGLOBAL(window), rwRASTERFLIPWAITVSYNC);
	else
		RwCameraShowRaster(camera, PSGLOBAL(window), rwRASTERFLIPDONTWAIT);

	return;
}

/*
 *****************************************************************************
 */
RwImage *
psGrabScreen(RwCamera *pCamera)
{
#ifndef LIBRW
	RwRaster *pRaster = RwCameraGetRaster(pCamera);
	if (RwImage *pImage = RwImageCreate(pRaster->width, pRaster->height, 32)) {
		RwImageAllocatePixels(pImage);
		RwImageSetFromRaster(pImage, pRaster);
		return pImage;
	}
#else
	rw::Image *image = RwCameraGetRaster(pCamera)->toImage();
	// the check has to come first: a backend may have nothing to hand over yet,
	// and this dereferenced nil before it looked
	if(image){
		image->removeMask();
		return image;
	}
#endif
	return nil;
}

/*
 *****************************************************************************
 */
#ifdef _WIN32
#pragma comment( lib, "Winmm.lib" ) // Needed for time
RwUInt32
psTimer(void)
{
	RwUInt32 time;

	TIMECAPS TimeCaps;
	
	timeGetDevCaps(&TimeCaps, sizeof(TIMECAPS));
	
	timeBeginPeriod(TimeCaps.wPeriodMin);
	
	time = (RwUInt32) timeGetTime();

	timeEndPeriod(TimeCaps.wPeriodMin);
	
	return time;
}
#else
double
psTimer(void)
{
	struct timespec start; 
#if defined(CLOCK_MONOTONIC_RAW)
	clock_gettime(CLOCK_MONOTONIC_RAW, &start);
#elif defined(CLOCK_MONOTONIC_FAST)
	clock_gettime(CLOCK_MONOTONIC_FAST, &start);
#else
	clock_gettime(CLOCK_MONOTONIC, &start);
#endif
	return start.tv_sec * 1000.0 + start.tv_nsec/1000000.0;
}
#endif       


/*
 *****************************************************************************
 */
void
psMouseSetPos(RwV2d *pos)
{
	glfwSetCursorPos(PSGLOBAL(window), pos->x, pos->y);
	
	PSGLOBAL(lastMousePos.x) = (RwInt32)pos->x;

	PSGLOBAL(lastMousePos.y) = (RwInt32)pos->y;

	return;
}

/*
 *****************************************************************************
 */
RwMemoryFunctions*
psGetMemoryFunctions(void)
{
#ifdef USE_CUSTOM_ALLOCATOR
	return &memFuncs;
#else
	return nil;
#endif
}

/*
 *****************************************************************************
 */
RwBool
psInstallFileSystem(void)
{
	return (TRUE);
}


/*
 *****************************************************************************
 */
RwBool
psNativeTextureSupport(void)
{
	return true;
}

/*
 *****************************************************************************
 */
#ifdef UNDER_CE
#define CMDSTR	LPWSTR
#else
#define CMDSTR	LPSTR
#endif

/*
 *****************************************************************************
 */

#ifdef __SWITCH__

static HidVibrationValue SwitchVibrationValues[2];
static HidVibrationDeviceHandle SwitchVibrationDeviceHandles[2][2];
static HidVibrationDeviceHandle SwitchVibrationDeviceGC;

static PadState SwitchPad;

static Result HidInitializationResult[2];
static Result HidInitializationGCResult;

static void _psInitializeVibration()
{
	HidInitializationResult[0] = hidInitializeVibrationDevices(SwitchVibrationDeviceHandles[0], 2, HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld);
	if(R_FAILED(HidInitializationResult[0])) {
		printf("Failed to initialize VibrationDevice for Handheld Mode\n");
	}
	HidInitializationResult[1] = hidInitializeVibrationDevices(SwitchVibrationDeviceHandles[1], 2, HidNpadIdType_No1, HidNpadStyleSet_NpadFullCtrl);
	if(R_FAILED(HidInitializationResult[1])) {
		printf("Failed to initialize VibrationDevice for Detached Mode\n");
	}
	HidInitializationGCResult = hidInitializeVibrationDevices(&SwitchVibrationDeviceGC, 1, HidNpadIdType_No1, HidNpadStyleTag_NpadGc);
	if(R_FAILED(HidInitializationResult[1])) {
		printf("Failed to initialize VibrationDevice for GC Mode\n");
	}

	SwitchVibrationValues[0].freq_low  = 160.0f;
	SwitchVibrationValues[0].freq_high = 320.0f;

	padConfigureInput(1, HidNpadStyleSet_NpadFullCtrl);
	padInitializeDefault(&SwitchPad);
}

static void _psHandleVibration()
{
	padUpdate(&SwitchPad);

	uint8 target_device = padIsHandheld(&SwitchPad) ? 0 : 1;

	if(R_SUCCEEDED(HidInitializationResult[target_device])) {
		CPad* pad = CPad::GetPad(0);

		// value conversion based on SDL2 switch port
		SwitchVibrationValues[0].amp_high = SwitchVibrationValues[0].amp_low = pad->ShakeFreq == 0 ? 0.0f : 320.0f;
		SwitchVibrationValues[0].freq_low = pad->ShakeFreq == 0.0 ? 160.0f : (float)pad->ShakeFreq * 1.26f;
		SwitchVibrationValues[0].freq_high = pad->ShakeFreq == 0.0 ? 320.0f : (float)pad->ShakeFreq * 1.26f;

		if (pad->ShakeDur < CTimer::GetTimeStepInMilliseconds())
			pad->ShakeDur = 0;
		else
			pad->ShakeDur -= CTimer::GetTimeStepInMilliseconds();
		if (pad->ShakeDur == 0) pad->ShakeFreq = 0;


		if(target_device == 1 && R_SUCCEEDED(HidInitializationGCResult)) {
			// gamecube rumble
			hidSendVibrationGcErmCommand(SwitchVibrationDeviceGC, pad->ShakeFreq > 0 ? HidVibrationGcErmCommand_Start : HidVibrationGcErmCommand_Stop);
		}

		memcpy(&SwitchVibrationValues[1], &SwitchVibrationValues[0], sizeof(HidVibrationValue));
		hidSendVibrationValues(SwitchVibrationDeviceHandles[target_device], SwitchVibrationValues, 2);
	}
}
#elif defined(__linux__)

#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <linux/input.h>

// Vibration on the desktop. There was none at all before this: the implementation existed
// only under __SWITCH__ and everyone else got empty stubs — the game kept piling ShakeDur
// and ShakeFreq up in CPad::StartShake and nobody read them. Windows has its own path
// through XInputSetState in Pad.cpp, so what was dead was precisely Linux.
//
// This is native evdev: the pad advertises FF_RUMBLE, the effect is uploaded once and
// replayed at the new strength. Nothing added to the dependencies, only kernel ioctls.
static int VibrationFd = -1;
static int VibrationEffectId = -1;
static uint8 VibrationLastFreq = 0;

// Find a force-feedback device among the ones we may open. GLFW's joystick name is no help
// here: a pad's /dev/input/eventN node carries its own name and the two are under no
// obligation to match. The FF_RUMBLE bit is less ambiguous than any name.
//
// THE TRAP that cost a false diagnosis: the FF capability map is 128 bits and FF_RUMBLE is
// bit 0x50. It does not fit a 64-bit buffer, so the kernel returns zeroes — which reads
// exactly like "this pad cannot rumble".
static void _psInitializeVibration()
{
	DIR *dir = opendir("/dev/input");
	if (dir == nil)
		return;

	struct dirent *ent;
	while ((ent = readdir(dir)) != nil) {
		if (strncmp(ent->d_name, "event", 5) != 0)
			continue;

		char path[64];
		snprintf(path, sizeof(path), "/dev/input/%s", ent->d_name);
		int fd = open(path, O_RDWR | O_NONBLOCK);
		if (fd < 0)
			continue;

		uint8 bits[(FF_MAX + 7) / 8];
		memset(bits, 0, sizeof(bits));
		if (ioctl(fd, EVIOCGBIT(EV_FF, sizeof(bits)), bits) >= 0
			&& (bits[FF_RUMBLE / 8] & (1 << (FF_RUMBLE % 8)))) {
			VibrationFd = fd;
			break;
		}
		close(fd);
	}
	closedir(dir);
}

static void _psHandleVibration()
{
	CPad *pad = CPad::GetPad(0);

	// The same countdown as on the Switch: without it ShakeDur would never fall and the
	// motor would stay on forever after the first explosion.
	if (pad->ShakeDur < CTimer::GetTimeStepInMilliseconds())
		pad->ShakeDur = 0;
	else
		pad->ShakeDur -= CTimer::GetTimeStepInMilliseconds();
	if (pad->ShakeDur == 0) pad->ShakeFreq = 0;

	if (VibrationFd < 0 || pad->ShakeFreq == VibrationLastFreq)
		return;
	VibrationLastFreq = pad->ShakeFreq;

	struct input_event play;
	memset(&play, 0, sizeof(play));
	play.type = EV_FF;

	if (pad->ShakeFreq == 0) {
		if (VibrationEffectId >= 0) {
			play.code = VibrationEffectId;
			play.value = 0;
			write(VibrationFd, &play, sizeof(play));
		}
		return;
	}

	// Strength as in the XInput branch in Pad.cpp: ShakeFreq 0..255 over the motor's whole
	// range. Both motors alike — the game distinguishes only a frequency, not left and right.
	struct ff_effect effect;
	memset(&effect, 0, sizeof(effect));
	effect.type = FF_RUMBLE;
	effect.id = VibrationEffectId;          // -1 the first time, then we edit that same one
	effect.replay.length = 0;               // until stopped explicitly: ShakeDur holds the duration
	effect.u.rumble.strong_magnitude = (uint16)((float)pad->ShakeFreq / 255.0f * 65535.0f);
	effect.u.rumble.weak_magnitude = effect.u.rumble.strong_magnitude;
	if (ioctl(VibrationFd, EVIOCSFF, &effect) < 0)
		return;
	VibrationEffectId = effect.id;

	play.code = VibrationEffectId;
	play.value = 1;
	write(VibrationFd, &play, sizeof(play));
}
#else
static void _psInitializeVibration() {}
static void _psHandleVibration() {}
#endif

/*
 *****************************************************************************
 */
RwBool
psInitialize(void)
{
	PsGlobal.lastMousePos.x = PsGlobal.lastMousePos.y = 0.0f;

	RsGlobal.ps = &PsGlobal;
	
	PsGlobal.fullScreen = FALSE;
	PsGlobal.cursorIsInWindow = FALSE;
	WindowFocused = TRUE;
	WindowIconified = FALSE;
	
	PsGlobal.joy1id	= -1;
	PsGlobal.joy2id	= -1;

	CFileMgr::Initialise();
	
#ifdef PS2_MENU
	CPad::Initialise();
	CPad::GetPad(0)->Mode = 0;

	CGame::frenchGame = false;
	CGame::germanGame = false;
	CGame::nastyGame = true;
	CMenuManager::m_PrefsAllowNastyGame = true;

#ifndef _WIN32
	// Mandatory for Linux(Unix? Posix?) to set lang. to environment lang.
	setlocale(LC_ALL, "");	

	char *systemLang, *keyboardLang;

	systemLang = setlocale (LC_ALL, NULL);
	keyboardLang = setlocale (LC_CTYPE, NULL);
	
	short lang;
	lang = !strncmp(systemLang, "fr_",3) ? LANG_FRENCH :
					!strncmp(systemLang, "de_",3) ? LANG_GERMAN :
					!strncmp(systemLang, "en_",3) ? LANG_ENGLISH :
					!strncmp(systemLang, "it_",3) ? LANG_ITALIAN :
					!strncmp(systemLang, "es_",3) ? LANG_SPANISH :
					LANG_OTHER;
#else
	WORD lang	= PRIMARYLANGID(GetSystemDefaultLCID());
#endif

	if ( lang  == LANG_ITALIAN )
		CMenuManager::m_PrefsLanguage = CMenuManager::LANGUAGE_ITALIAN;
	else if ( lang  == LANG_SPANISH )
		CMenuManager::m_PrefsLanguage = CMenuManager::LANGUAGE_SPANISH;
	else if ( lang  == LANG_GERMAN )
	{
		CGame::germanGame = true;
		CGame::nastyGame = false;
		CMenuManager::m_PrefsAllowNastyGame = false;
		CMenuManager::m_PrefsLanguage = CMenuManager::LANGUAGE_GERMAN;
	}
	else if ( lang  == LANG_FRENCH )
	{
		CGame::frenchGame = true;
		CGame::nastyGame = false;
		CMenuManager::m_PrefsAllowNastyGame = false;
		CMenuManager::m_PrefsLanguage = CMenuManager::LANGUAGE_FRENCH;
	}
	else
		CMenuManager::m_PrefsLanguage = CMenuManager::LANGUAGE_AMERICAN;

	FrontEndMenuManager.InitialiseMenuContentsAfterLoadingGame();

	TheMemoryCard.Init();
#else
	C_PcSave::SetSaveDirectory(_psGetUserFilesFolder());
	
	InitialiseLanguage();

#endif

	_psInitializeVibration();
	
	gGameState = GS_START_UP;
	TRACE("gGameState = GS_START_UP");
#ifdef _WIN32
	OSVERSIONINFO verInfo;
	verInfo.dwOSVersionInfoSize = sizeof(OSVERSIONINFO);
	
	GetVersionEx(&verInfo);
	
	_dwOperatingSystemVersion = OS_WIN95;
	
	if ( verInfo.dwPlatformId == VER_PLATFORM_WIN32_NT )
	{
		if ( verInfo.dwMajorVersion == 4 )
		{
			debug("Operating System is WinNT\n");
			_dwOperatingSystemVersion = OS_WINNT;
		}
		else if ( verInfo.dwMajorVersion == 5 )
		{
			debug("Operating System is Win2000\n");
			_dwOperatingSystemVersion = OS_WIN2000;
		}
		else if ( verInfo.dwMajorVersion > 5 )
		{
			debug("Operating System is WinXP or greater\n");
			_dwOperatingSystemVersion = OS_WINXP;
		}
	}
	else if ( verInfo.dwPlatformId == VER_PLATFORM_WIN32_WINDOWS )
	{
		if ( verInfo.dwMajorVersion > 4 || verInfo.dwMajorVersion == 4 && verInfo.dwMinorVersion != 0 )
		{
			debug("Operating System is Win98\n");
			_dwOperatingSystemVersion = OS_WIN98;
		}
		else
		{
			debug("Operating System is Win95\n");
			_dwOperatingSystemVersion = OS_WIN95;
		}
	}
#else
	_dwOperatingSystemVersion = OS_WINXP; // To fool other classes
#endif

	
#ifndef PS2_MENU
	FrontEndMenuManager.LoadSettings();
#endif


#ifdef _WIN32
	MEMORYSTATUS memstats;
	GlobalMemoryStatus(&memstats);

	_dwMemAvailPhys = memstats.dwAvailPhys;

	debug("Physical memory size %u\n", memstats.dwTotalPhys);
	debug("Available physical memory %u\n", memstats.dwAvailPhys);
#elif defined (__APPLE__)
	uint64_t size = 0;
	uint64_t page_size = 0;
	size_t uint64_len = sizeof(uint64_t);
	size_t ull_len = sizeof(unsigned long long);
	sysctl((int[]){CTL_HW, HW_PAGESIZE}, 2, &page_size, &ull_len, NULL, 0);
	sysctl((int[]){CTL_HW, HW_MEMSIZE}, 2, &size, &uint64_len, NULL, 0);
	vm_statistics_data_t vm_stat;
	mach_msg_type_number_t count = HOST_VM_INFO_COUNT;
	host_statistics(mach_host_self(), HOST_VM_INFO, (host_info_t)&vm_stat, &count);
	_dwMemAvailPhys = (uint64_t)(vm_stat.free_count * page_size);
	debug("Physical memory size %llu\n", _dwMemAvailPhys);
	debug("Available physical memory %llu\n", size);
#elif defined (__SWITCH__)
	svcGetInfo(&_dwMemAvailPhys, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
	debug("Physical memory size %llu\n", _dwMemAvailPhys);
#else
#ifndef __APPLE__
 	struct sysinfo systemInfo;
	sysinfo(&systemInfo);
	_dwMemAvailPhys = systemInfo.freeram;
	debug("Physical memory size %u\n", systemInfo.totalram);
	debug("Available physical memory %u\n", systemInfo.freeram);
#else
	uint64_t size = 0;
	uint64_t page_size = 0;
	size_t uint64_len = sizeof(uint64_t);
	size_t ull_len = sizeof(unsigned long long);
	sysctl((int[]){CTL_HW, HW_PAGESIZE}, 2, &page_size, &ull_len, NULL, 0);
	sysctl((int[]){CTL_HW, HW_MEMSIZE}, 2, &size, &uint64_len, NULL, 0);
	vm_statistics_data_t vm_stat;
	mach_msg_type_number_t count = HOST_VM_INFO_COUNT;
	host_statistics(mach_host_self(), HOST_VM_INFO, (host_info_t)&vm_stat, &count);
	_dwMemAvailPhys = (uint64_t)(vm_stat.free_count * page_size);
	debug("Physical memory size %llu\n", _dwMemAvailPhys);
	debug("Available physical memory %llu\n", size);
#endif
	_dwOperatingSystemVersion = OS_WINXP; // To fool other classes
#endif
  
  TheText.Unload();

	return TRUE;
}


/*
 *****************************************************************************
 */
void
psTerminate(void)
{
	return;
}

/*
 *****************************************************************************
 */
static RwChar **_VMList;

RwInt32 _psGetNumVideModes()
{
	return RwEngineGetNumVideoModes();
}

/*
 *****************************************************************************
 */
RwBool _psFreeVideoModeList()
{
	RwInt32 numModes;
	RwInt32 i;
	
	numModes = _psGetNumVideModes();
	
	if ( _VMList == nil )
		return TRUE;
	
	for ( i = 0; i < numModes; i++ )
	{
		RwFree(_VMList[i]);
	}
	
	RwFree(_VMList);
	
	_VMList = nil;
	
	return TRUE;
}
							
/*
 *****************************************************************************
 */							
RwChar **_psGetVideoModeList()
{
	RwInt32 numModes;
	RwInt32 i;
	
	if ( _VMList != nil )
	{
		return _VMList;
	}
	
	numModes = RwEngineGetNumVideoModes();
	
	_VMList = (RwChar **)RwCalloc(numModes, sizeof(RwChar*));
	
	for ( i = 0; i < numModes; i++	)
	{
		RwVideoMode			vm;
		
		RwEngineGetVideoModeInfo(&vm, i);
		
		if ( vm.flags & rwVIDEOMODEEXCLUSIVE )
		{
			_VMList[i] = (RwChar*)RwCalloc(100, sizeof(RwChar));
			rwsprintf(_VMList[i],"%d X %d X %d", vm.width, vm.height, vm.depth);
		}
		else
			_VMList[i] = nil;
	}
	
	return _VMList;
}

/*
 *****************************************************************************
 */
void _psSelectScreenVM(RwInt32 videoMode)
{
	RwTexDictionarySetCurrent( nil );
	
	FrontEndMenuManager.UnloadTextures();
	
	if (!_psSetVideoMode(RwEngineGetCurrentSubSystem(), videoMode))
	{
		RsGlobal.quit = TRUE;

		printf("ERROR: Failed to select new screen resolution\n");
	}
	else
		FrontEndMenuManager.LoadAllTextures();
}

/*
 *****************************************************************************
 */

RwBool IsForegroundApp()
{
	return !!ForegroundApp;
}
/*
UINT GetBestRefreshRate(UINT width, UINT height, UINT depth)
{
	LPDIRECT3D8 d3d = Direct3DCreate8(D3D_SDK_VERSION);
	
	ASSERT(d3d != nil);
	
	UINT refreshRate = INT_MAX;
	D3DFORMAT format;

	if ( depth == 32 )
		format = D3DFMT_X8R8G8B8;
	else if ( depth == 24 )
		format = D3DFMT_R8G8B8;
	else
		format = D3DFMT_R5G6B5;
	
	UINT modeCount = d3d->GetAdapterModeCount(GcurSel);
	
	for ( UINT i = 0; i < modeCount; i++ )
	{
		D3DDISPLAYMODE mode;
		
		d3d->EnumAdapterModes(GcurSel, i, &mode);
		
		if ( mode.Width == width && mode.Height == height && mode.Format == format )
		{
			if ( mode.RefreshRate == 0 )
				return 0;

			if ( mode.RefreshRate < refreshRate && mode.RefreshRate >= 60 )
				refreshRate = mode.RefreshRate;
		}
	}
	
#ifdef FIX_BUGS
	d3d->Release();
#endif
	
	if ( refreshRate == -1 )
		return -1;

	return refreshRate;
}
*/
/*
 *****************************************************************************
 */
RwBool
psSelectDevice()
{
	RwVideoMode			vm;
	RwInt32				subSysNum;
	RwInt32				AutoRenderer = 0;
	

	RwBool modeFound = FALSE;
	
	if ( !useDefault )
	{
		GnumSubSystems = RwEngineGetNumSubSystems();
		if ( !GnumSubSystems )
		{
			 return FALSE;
		}
		
		/* Just to be sure ... */
		GnumSubSystems = (GnumSubSystems > MAX_SUBSYSTEMS) ? MAX_SUBSYSTEMS : GnumSubSystems;
		
		/* Get the names of all the sub systems */
		for (subSysNum = 0; subSysNum < GnumSubSystems; subSysNum++)
		{
			RwEngineGetSubSystemInfo(&GsubSysInfo[subSysNum], subSysNum);
		}
		
		/* Get the default selection */
		GcurSel = RwEngineGetCurrentSubSystem();
#ifdef IMPROVED_VIDEOMODE
		if(FrontEndMenuManager.m_nPrefsSubsystem < GnumSubSystems)
			GcurSel = FrontEndMenuManager.m_nPrefsSubsystem;
#endif
	}
	
	/* Set the driver to use the correct sub system */
	if (!RwEngineSetSubSystem(GcurSel))
	{
		return FALSE;
	}

#ifdef IMPROVED_VIDEOMODE
	FrontEndMenuManager.m_nPrefsSubsystem = GcurSel;
#endif

#ifndef IMPROVED_VIDEOMODE
	if ( !useDefault )
	{
		if ( _psGetVideoModeList()[FrontEndMenuManager.m_nDisplayVideoMode] && FrontEndMenuManager.m_nDisplayVideoMode )
		{
			FrontEndMenuManager.m_nPrefsVideoMode = FrontEndMenuManager.m_nDisplayVideoMode;
			GcurSelVM = FrontEndMenuManager.m_nDisplayVideoMode;
		}
		else
		{
#ifdef DEFAULT_NATIVE_RESOLUTION
			// get the native video mode
			HDC hDevice = GetDC(NULL);
			int w = GetDeviceCaps(hDevice, HORZRES);
			int h = GetDeviceCaps(hDevice, VERTRES);
			int d = GetDeviceCaps(hDevice, BITSPIXEL);
#else
			const int w = 640;
			const int h = 480;
			const int d = 16;
#endif
			while ( !modeFound && GcurSelVM < RwEngineGetNumVideoModes() )
			{
				RwEngineGetVideoModeInfo(&vm, GcurSelVM);
				if ( defaultFullscreenRes	&& vm.width	 != w 
											|| vm.height != h
											|| vm.depth	 != d
											|| !(vm.flags & rwVIDEOMODEEXCLUSIVE) )
					++GcurSelVM;
				else
					modeFound = TRUE;
			}
			
			if ( !modeFound )
			{
#ifdef DEFAULT_NATIVE_RESOLUTION
				GcurSelVM = 1;
#else
				printf("WARNING: Cannot find 640x480 video mode, selecting device cancelled\n");
				return FALSE;
#endif
			}
		}
	}
#else
	if ( !useDefault )
	{
		if(FrontEndMenuManager.m_nPrefsWidth == 0 ||
		   FrontEndMenuManager.m_nPrefsHeight == 0 ||
		   FrontEndMenuManager.m_nPrefsDepth == 0){
			// Defaults if nothing specified
			const GLFWvidmode *mode = glfwGetVideoMode(glfwGetPrimaryMonitor());
			FrontEndMenuManager.m_nPrefsWidth = mode->width;
			FrontEndMenuManager.m_nPrefsHeight = mode->height;
			FrontEndMenuManager.m_nPrefsDepth = 32;
			FrontEndMenuManager.m_nPrefsWindowed = 0;
		}

#ifdef REVC_DEVTOOLS
		// REVC_WINSIZE=<w>x<h>: exactly this client area, whatever the monitor offers.
		// Comparing two backends or two platforms frame to frame needs the same size,
		// and the ini's does not survive the search below - a fullscreen mode that fits
		// inside the asked-for size wins and overwrites it. The mode list is not the
		// same thing on X11, on Wayland and under wine, so the search is skipped here
		// rather than argued with: keepPrefsSize is what tells the code below to leave
		// these numbers alone.
		if(const char *ws = getenv("REVC_WINSIZE")){
			int w = 0, h = 0;
			if(sscanf(ws, "%dx%d", &w, &h) == 2 && w > 0 && h > 0){
				FrontEndMenuManager.m_nPrefsWidth = w;
				FrontEndMenuManager.m_nPrefsHeight = h;
				FrontEndMenuManager.m_nPrefsDepth = 32;
				FrontEndMenuManager.m_nPrefsWindowed = 1;
				keepPrefsSize = TRUE;
				printf("[WinSize] forced %dx%d windowed\n", w, h);
				fflush(stdout);
			}
		}
#endif

		// Find the videomode that best fits what we got from the settings file
		RwInt32 bestFsMode = -1;
		RwInt32 smallestFsMode = -1;   // fallback for the menu, see bestFsMode < 0 below
		RwInt32 smallestFsWidth = 0;
		RwInt32 bestWidth = -1;
		RwInt32 bestHeight = -1;
		RwInt32 bestDepth = -1;
		for(GcurSelVM = 0; GcurSelVM < RwEngineGetNumVideoModes(); GcurSelVM++){
			RwEngineGetVideoModeInfo(&vm, GcurSelVM);

			if (!(vm.flags & rwVIDEOMODEEXCLUSIVE)){
				bestWndMode = GcurSelVM;
			} else {
				if(smallestFsMode < 0 || vm.width < smallestFsWidth){
					smallestFsMode = GcurSelVM;
					smallestFsWidth = vm.width;
				}
				// try the largest one that isn't larger than what we wanted
				if(vm.width >= bestWidth && vm.width <= FrontEndMenuManager.m_nPrefsWidth &&
				   vm.height >= bestHeight && vm.height <= FrontEndMenuManager.m_nPrefsHeight &&
				   vm.depth >= bestDepth && vm.depth <= FrontEndMenuManager.m_nPrefsDepth){
					bestWidth = vm.width;
					bestHeight = vm.height;
					bestDepth = vm.depth;
					bestFsMode = GcurSelVM;
				}
			}
		}

		if(bestFsMode < 0){
			// Wayland (through XWayland) advertises only the monitor's native mode, so
			// no exclusive mode is ever <= a smaller requested size and every windowed
			// resolution below native used to fail here before a window even opened.
			// Windowed doesn't need an exclusive mode at all — the size comes from the
			// settings, not from a fullscreen mode.
			if(FrontEndMenuManager.m_nPrefsWindowed && smallestFsMode >= 0 && bestWndMode >= 0){
				keepPrefsSize = TRUE;
				// GcurSelVM has to stay a valid EXCLUSIVE mode index here: the loop above
				// leaves it one past the end, and it feeds m_nDisplayVideoMode, which the
				// graphics menu indexes into its (fullscreen-only) mode list — so both an
				// out-of-range value and a windowed index crash on entering that menu.
				// The window itself is sized from the prefs, not from this mode.
				GcurSelVM = smallestFsMode;
			}else{
				printf("WARNING: Cannot find desired video mode, selecting device cancelled\n");
				return FALSE;
			}
		}else
			GcurSelVM = bestFsMode;

		FrontEndMenuManager.m_nDisplayVideoMode = GcurSelVM;
		FrontEndMenuManager.m_nPrefsVideoMode = FrontEndMenuManager.m_nDisplayVideoMode;

		FrontEndMenuManager.m_nSelectedScreenMode = FrontEndMenuManager.m_nPrefsWindowed;
	}
#endif

	RwEngineGetVideoModeInfo(&vm, GcurSelVM);

#ifdef IMPROVED_VIDEOMODE
	if (FrontEndMenuManager.m_nPrefsWindowed)
		GcurSelVM = bestWndMode;

	// Now GcurSelVM is 0 but vm has sizes(and fullscreen flag) of the video mode we want, that's why we changed the rwVIDEOMODEEXCLUSIVE conditions below
	if (!keepPrefsSize) {
		FrontEndMenuManager.m_nPrefsWidth = vm.width;
		FrontEndMenuManager.m_nPrefsHeight = vm.height;
		FrontEndMenuManager.m_nPrefsDepth = vm.depth;
	}
#endif

#ifndef PS2_MENU
	FrontEndMenuManager.m_nCurrOption = 0;
#endif
	
	/* Set up the video mode and set the apps window
	* dimensions to match */
	if (!RwEngineSetVideoMode(GcurSelVM))
	{
		return FALSE;
	}
	/*
	TODO
	if (vm.flags & rwVIDEOMODEEXCLUSIVE)
	{
		debug("%dx%dx%d", vm.width, vm.height, vm.depth);
		
		UINT refresh = GetBestRefreshRate(vm.width, vm.height, vm.depth);
		
		if ( refresh != (UINT)-1 )
		{
			debug("refresh %d", refresh);
			RwD3D8EngineSetRefreshRate((RwUInt32)refresh);
		}
	}
	*/
#ifndef IMPROVED_VIDEOMODE
	if (vm.flags & rwVIDEOMODEEXCLUSIVE)
	{
		RsGlobal.maximumWidth = vm.width;
		RsGlobal.maximumHeight = vm.height;
		RsGlobal.width = vm.width;
		RsGlobal.height = vm.height;
		
		PSGLOBAL(fullScreen) = TRUE;
	}
#else
		RsGlobal.maximumWidth = FrontEndMenuManager.m_nPrefsWidth;
		RsGlobal.maximumHeight = FrontEndMenuManager.m_nPrefsHeight;
		RsGlobal.width = FrontEndMenuManager.m_nPrefsWidth;
		RsGlobal.height = FrontEndMenuManager.m_nPrefsHeight;
		
		PSGLOBAL(fullScreen) = !FrontEndMenuManager.m_nPrefsWindowed;
#endif

#ifdef MULTISAMPLING
	RwD3D8EngineSetMultiSamplingLevels(1 << FrontEndMenuManager.m_nPrefsMSAALevel);
#endif
	return TRUE;
}

void keypressCB(GLFWwindow* window, int key, int scancode, int action, int mods);
void resizeCB(GLFWwindow* window, int width, int height);
void scrollCB(GLFWwindow* window, double xoffset, double yoffset);
void cursorCB(GLFWwindow* window, double xpos, double ypos);
void cursorEnterCB(GLFWwindow* window, int entered);
void windowFocusCB(GLFWwindow* window, int focused);
void windowIconifyCB(GLFWwindow* window, int iconified);
void joysChangeCB(int jid, int event);

bool IsThisJoystickBlacklisted(int i)
{
#ifndef DETECT_JOYSTICK_MENU
	return false;
#else
	if (glfwJoystickIsGamepad(i))
		return false;

	const char* joyname = glfwGetJoystickName(i);

	if (gSelectedJoystickName[0] != '\0' &&
		strncmp(joyname, gSelectedJoystickName, strlen(gSelectedJoystickName)) == 0)
		return false;

	return true;
#endif
}

// glfw matches a pad to its mapping by the WHOLE GUID, and the GUID carries the
// device's firmware version - so a controller can go unrecognised even though the
// database describes that exact model. Measured on an Xbox Series pad over
// Bluetooth: it reports version 0523 while gamecontrollerdb.txt carries 0105 and
// 0505 for 045e:0b13. With no mapping the pad falls through to the raw button
// order, where the kernel's phantom BTN_C and BTN_Z shift everything by two and A
// arrives as Circle, X as Triangle. SDL dropped the version from its GUIDs for
// exactly this reason; glfw did not, so re-register the model's own mapping under
// the GUID the device actually reports. Bus, vendor and product still have to
// match to the character - only the version may differ.
static void
AliasGamepadMappingsByVersion(const char *db)
{
	for (int i = 0; i <= GLFW_JOYSTICK_LAST; i++) {
		if (!glfwJoystickPresent(i) || glfwJoystickIsGamepad(i))
			continue;

		const char *guid = glfwGetJoystickGUID(i);
		if (guid == nil || strlen(guid) != 32)
			continue;

		for (const char *line = db; line != nil && *line; ) {
			// Keep going past a match that glfw rejects - the database holds a
			// line per platform, and only the Linux one will be accepted here.
			if (strncmp(line, guid, 24) == 0 && line[32] == ',') {
				const char *end = strchr(line, '\n');
				size_t len = end ? (size_t)(end - line) : strlen(line);
				char alias[512];
				if (len < sizeof(alias) - 1) {
					memcpy(alias, line, len);
					alias[len] = '\0';
					memcpy(alias, guid, 32);	// same model, this firmware
					glfwUpdateGamepadMappings(alias);
					if (glfwJoystickIsGamepad(i)) {
						printf("Gamepad %s had no mapping for its firmware version; "
							"reused the one written for %.32s\n", guid, line);
						break;
					}
				}
			}
			line = strchr(line, '\n');
			if (line != nil)
				line++;
		}
	}
}

void _InputInitialiseJoys()
{
	PSGLOBAL(joy1id) = -1;
	PSGLOBAL(joy2id) = -1;

	// Load our gamepad mappings.
#define SDL_GAMEPAD_DB_PATH "gamecontrollerdb.txt"
	FILE *f = fopen(SDL_GAMEPAD_DB_PATH, "rb");
	if (f) {
		fseek(f, 0, SEEK_END);
		size_t fsize = ftell(f);
		fseek(f, 0, SEEK_SET);

		char *db = (char*)malloc(fsize + 1);
		if (fread(db, 1, fsize, f) == fsize) {
			db[fsize] = '\0';

			if (glfwUpdateGamepadMappings(db) == GLFW_FALSE)
				Error("glfwUpdateGamepadMappings didn't succeed, check " SDL_GAMEPAD_DB_PATH ".\n");
			else
				AliasGamepadMappingsByVersion(db);
		} else
			Error("fread on " SDL_GAMEPAD_DB_PATH " wasn't successful.\n");

		free(db);
		fclose(f);
	} else
		printf("You don't seem to have copied " SDL_GAMEPAD_DB_PATH " file from reVC/gamefiles to GTA: Vice City directory. Some gamepads may not be recognized.\n");

#undef SDL_GAMEPAD_DB_PATH

	// But always overwrite it with the one in SDL_GAMECONTROLLERCONFIG.
	char const* EnvControlConfig = getenv("SDL_GAMECONTROLLERCONFIG");
	if (EnvControlConfig != nil) {
		glfwUpdateGamepadMappings(EnvControlConfig);
	}

	for (int i = 0; i <= GLFW_JOYSTICK_LAST; i++) {
		if (glfwJoystickPresent(i) && !IsThisJoystickBlacklisted(i)) {
			if (PSGLOBAL(joy1id) == -1)
				PSGLOBAL(joy1id) = i;
			else if (PSGLOBAL(joy2id) == -1)
				PSGLOBAL(joy2id) = i;
			else
				break;
		}
	}

	if (PSGLOBAL(joy1id) != -1) {
		int count;
		glfwGetJoystickButtons(PSGLOBAL(joy1id), &count);
#ifdef DETECT_JOYSTICK_MENU
		strcpy(gSelectedJoystickName, glfwGetJoystickName(PSGLOBAL(joy1id)));
#endif
		ControlsManager.InitDefaultControlConfigJoyPad(count);
	}
}

int lastCursorMode = GLFW_CURSOR_HIDDEN;
long _InputInitialiseMouse(bool exclusive)
{
	// Disabled = keep cursor centered and hide
	lastCursorMode = exclusive ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_HIDDEN;
	glfwSetInputMode(PSGLOBAL(window), GLFW_CURSOR, lastCursorMode);
	return 0;
}

void _InputShutdownMouse()
{
	// Not needed
}

// Not "needs exclusive" on GLFW, but more like "needs to change mode"
bool _InputMouseNeedsExclusive()
{
	// That was the cause of infamous mouse bug on Win.
	
	RwVideoMode vm;
	RwEngineGetVideoModeInfo(&vm, GcurSelVM);

	// If windowed, free the cursor on menu(where this func. is called and DISABLED-HIDDEN transition is done accordingly)
	// If it's fullscreen, be sure that it didn't stuck on HIDDEN.
	return !(vm.flags & rwVIDEOMODEEXCLUSIVE) || lastCursorMode == GLFW_CURSOR_HIDDEN;
}

void psPostRWinit(void)
{
	RwVideoMode vm;
	RwEngineGetVideoModeInfo(&vm, GcurSelVM);

	glfwSetFramebufferSizeCallback(PSGLOBAL(window), resizeCB);
#ifndef IGNORE_MOUSE_KEYBOARD
#ifdef GET_KEYBOARD_INPUT_FROM_X11
	if (!UseX11Keyboard())
#endif
		glfwSetKeyCallback(PSGLOBAL(window), keypressCB);
	glfwSetScrollCallback(PSGLOBAL(window), scrollCB);
	glfwSetCursorPosCallback(PSGLOBAL(window), cursorCB);
	glfwSetCursorEnterCallback(PSGLOBAL(window), cursorEnterCB);
#endif
	glfwSetWindowIconifyCallback(PSGLOBAL(window), windowIconifyCB);
	glfwSetWindowFocusCallback(PSGLOBAL(window), windowFocusCB);
	glfwSetJoystickCallback(joysChangeCB);

	_InputInitialiseJoys();
	_InputInitialiseMouse(false);

	if(!(vm.flags & rwVIDEOMODEEXCLUSIVE))
		glfwSetWindowSize(PSGLOBAL(window), RsGlobal.maximumWidth, RsGlobal.maximumHeight);

	// Make sure all keys are released
	CPad::GetPad(0)->Clear(true);
	CPad::GetPad(1)->Clear(true);

#ifdef REVC_DEVTOOLS
	// REVC_HEADLESS: keep the window off the desktop for automated runs. The GL context and
	// its framebuffer are unaffected, so the game renders as usual and REVC_DEBUGSHOT still
	// captures frames — an automated sweep just stops stealing the screen. Vsync goes with it:
	// a hidden surface gets no frame callbacks on Wayland, and waiting for them would idle the
	// run at a crawl (or stall it outright).
	if (RevcHeadless()) {
		// glfwHideWindow DOES NOTHING to a full screen window - that is documented GLFW
		// behaviour, not a compositor quirk - so leave full screen first. reVC.ini ships
		// Windowed=0, which is why this went unnoticed for weeks: headless worked while the
		// ini said windowed and silently stopped the day it did not, with the log still
		// reporting the window hidden. The size is kept, so the raster the camera was built
		// against is unchanged.
		if (glfwGetWindowMonitor(PSGLOBAL(window)) != nil) {
			int w, h;
			glfwGetWindowSize(PSGLOBAL(window), &w, &h);
			glfwSetWindowMonitor(PSGLOBAL(window), nil, 0, 0, w, h, GLFW_DONT_CARE);
		}
		glfwHideWindow(PSGLOBAL(window));
		glfwSwapInterval(0);
		// Report what GLFW thinks AFTERWARDS rather than just that we asked. The line used to
		// say "hidden" unconditionally, which is worth nothing when a window turns up on the
		// desktop anyway - it cannot tell a hide that GLFW refused from one the compositor
		// ignored, and those need different fixes. visible=1 here means the run is on screen.
		printf("[Headless] window hidden (REVC_HEADLESS), glfw visible=%d\n",
		       glfwGetWindowAttrib(PSGLOBAL(window), GLFW_VISIBLE));
		fflush(stdout);
	}
#endif
}

/*
 *****************************************************************************
 */
RwBool _psSetVideoMode(RwInt32 subSystem, RwInt32 videoMode)
{
	RwInitialised = FALSE;
	
	RsEventHandler(rsRWTERMINATE, nil);
	
	GcurSel = subSystem;
	GcurSelVM = videoMode;
	
	useDefault = TRUE;
	
	if ( RsEventHandler(rsRWINITIALIZE, &openParams) == rsEVENTERROR )
		return FALSE;

	RwInitialised = TRUE;
	useDefault = FALSE;
	
	RwRect r;
	
	r.x = 0;
	r.y = 0;
	r.w = RsGlobal.maximumWidth;
	r.h = RsGlobal.maximumHeight;

	RsEventHandler(rsCAMERASIZE, &r);
	
	psPostRWinit();
	
	return TRUE;
}
 
 
/*
 *****************************************************************************
 */
static RwChar **
CommandLineToArgv(RwChar *cmdLine, RwInt32 *argCount)
{
	RwInt32 numArgs = 0;
	RwBool inArg, inString;
	RwInt32 i, len;
	RwChar *res, *str, **aptr;

	len = strlen(cmdLine);

	/* 
	 * Count the number of arguments...
	 */
	inString = FALSE;
	inArg = FALSE;

	for(i=0; i<=len; i++)
	{
		if( cmdLine[i] == '"' )
		{
			inString = !inString;
		}

		if( (cmdLine[i] <= ' ' && !inString) || i == len )
		{
			if( inArg ) 
			{
				inArg = FALSE;
				
				numArgs++;
			}
		} 
		else if( !inArg )
		{
			inArg = TRUE;
		}
	}

	/* 
	 * Allocate memory for result...
	 */
	res = (RwChar *)malloc(sizeof(RwChar *) * numArgs + len + 1);
	str = res + sizeof(RwChar *) * numArgs;
	aptr = (RwChar **)res;

	strcpy(str, cmdLine);

	/*
	 * Walk through cmdLine again this time setting pointer to each arg...
	 */
	inArg = FALSE;
	inString = FALSE;

	for(i=0; i<=len; i++)
	{
		if( cmdLine[i] == '"' )
		{
			inString = !inString;
		}

		if( (cmdLine[i] <= ' ' && !inString) || i == len )
		{
			if( inArg ) 
			{
				if( str[i-1] == '"' )
				{
					str[i-1] = '\0';
				}
				else
				{
					str[i] = '\0';
				}
				
				inArg = FALSE;
			}
		} 
		else if( !inArg && cmdLine[i] != '"' )
		{
			inArg = TRUE; 
			
			*aptr++ = &str[i];
		}
	}

	*argCount = numArgs;

	return (RwChar **)res;
}

/*
 *****************************************************************************
 */
void InitialiseLanguage()
{
#ifndef _WIN32
	// Mandatory for Linux(Unix? Posix?) to set lang. to environment lang.
	setlocale(LC_ALL, "");	

	char *systemLang, *keyboardLang;

	systemLang = setlocale (LC_ALL, NULL);
	keyboardLang = setlocale (LC_CTYPE, NULL);
	
	short primUserLCID, primSystemLCID;
	primUserLCID = primSystemLCID = !strncmp(systemLang, "fr_",3) ? LANG_FRENCH :
					!strncmp(systemLang, "de_",3) ? LANG_GERMAN :
					!strncmp(systemLang, "en_",3) ? LANG_ENGLISH :
					!strncmp(systemLang, "it_",3) ? LANG_ITALIAN :
					!strncmp(systemLang, "es_",3) ? LANG_SPANISH :
					LANG_OTHER;

	short primLayout = !strncmp(keyboardLang, "fr_",3) ? LANG_FRENCH : (!strncmp(keyboardLang, "de_",3) ? LANG_GERMAN : LANG_ENGLISH);

	short subUserLCID, subSystemLCID;
	subUserLCID = subSystemLCID = !strncmp(systemLang, "en_AU",5) ? SUBLANG_ENGLISH_AUS : SUBLANG_OTHER;
	short subLayout = !strncmp(keyboardLang, "en_AU",5) ? SUBLANG_ENGLISH_AUS : SUBLANG_OTHER;

#else
	WORD primUserLCID	= PRIMARYLANGID(GetSystemDefaultLCID());
	WORD primSystemLCID = PRIMARYLANGID(GetUserDefaultLCID());
	// Through DWORD_PTR: HKL is a pointer, and on 64-bit gcc rejects the narrowing cast
	// outright where cl.exe only warns. The layout id lives in the low word either way.
	WORD primLayout		= PRIMARYLANGID((DWORD)(DWORD_PTR)GetKeyboardLayout(0));
	
	WORD subUserLCID	= SUBLANGID(GetSystemDefaultLCID());
	WORD subSystemLCID	= SUBLANGID(GetUserDefaultLCID());
	WORD subLayout		= SUBLANGID((DWORD)(DWORD_PTR)GetKeyboardLayout(0));
#endif
	if (   primUserLCID	  == LANG_GERMAN
		|| primSystemLCID == LANG_GERMAN
		|| primLayout	  == LANG_GERMAN )
	{
		CGame::nastyGame = false;
		FrontEndMenuManager.m_PrefsAllowNastyGame = false;
		CGame::germanGame = true;
	}
	
	if (   primUserLCID	  == LANG_FRENCH
		|| primSystemLCID == LANG_FRENCH
		|| primLayout	  == LANG_FRENCH )
	{
		CGame::nastyGame = false;
		FrontEndMenuManager.m_PrefsAllowNastyGame = false;
		CGame::frenchGame = true;
	}
	
	if (   subUserLCID	 == SUBLANG_ENGLISH_AUS
		|| subSystemLCID == SUBLANG_ENGLISH_AUS
		|| subLayout	 == SUBLANG_ENGLISH_AUS )
		CGame::noProstitutes = true;

#ifdef NASTY_GAME
	CGame::nastyGame = true;
	FrontEndMenuManager.m_PrefsAllowNastyGame = true;
	CGame::noProstitutes = false;
#endif
	
	int32 lang;
	
	switch ( primSystemLCID )
	{
		case LANG_GERMAN:
		{
			lang = LANG_GERMAN;
			break;
		}
		case LANG_FRENCH:
		{
			lang = LANG_FRENCH;
			break;
		}
		case LANG_SPANISH:
		{
			lang = LANG_SPANISH;
			break;
		}
		case LANG_ITALIAN:
		{
			lang = LANG_ITALIAN;
			break;
		}
		default:
		{
			lang = ( subSystemLCID == SUBLANG_ENGLISH_AUS ) ? -99 : LANG_ENGLISH;
			break;
		}
	}
	
	FrontEndMenuManager.OS_Language = primUserLCID;

	switch ( lang )
	{
		case LANG_GERMAN:
		{
			FrontEndMenuManager.m_PrefsLanguage = CMenuManager::LANGUAGE_GERMAN;
			break;
		}
		case LANG_SPANISH:
		{
			FrontEndMenuManager.m_PrefsLanguage = CMenuManager::LANGUAGE_SPANISH;
			break;
		}
		case LANG_FRENCH:
		{
			FrontEndMenuManager.m_PrefsLanguage = CMenuManager::LANGUAGE_FRENCH;
			break;
		}
		case LANG_ITALIAN:
		{
			FrontEndMenuManager.m_PrefsLanguage = CMenuManager::LANGUAGE_ITALIAN;
			break;
		}
		default:
		{
			FrontEndMenuManager.m_PrefsLanguage = CMenuManager::LANGUAGE_AMERICAN;
			break;
		}
	}

#ifndef _WIN32
	// TODO this is needed for strcasecmp to work correctly across all languages, but can these cause other problems??
	setlocale(LC_CTYPE, "C");
	setlocale(LC_COLLATE, "C");
	setlocale(LC_NUMERIC, "C");
#endif

	TheText.Unload();
	TheText.Load();
}

/*
 *****************************************************************************
 */

void HandleExit()
{
#ifdef _WIN32
	MSG message;
	while ( PeekMessage(&message, nil, 0U, 0U, PM_REMOVE|PM_NOYIELD) )
	{
		if( message.message == WM_QUIT )
		{
			RsGlobal.quit = TRUE;
		}
		else
		{
			TranslateMessage(&message);
			DispatchMessage(&message);
		}
	}
#else
	// We now handle terminate message always, why handle on some cases?
	return;
#endif
}

#ifndef _WIN32
void terminateHandler(int sig, siginfo_t *info, void *ucontext) {
	RsGlobal.quit = TRUE;
}

#ifdef FLUSHABLE_STREAMING
void dummyHandler(int sig){
	// Don't kill the app pls
}
#endif
#endif

void resizeCB(GLFWwindow* window, int width, int height) {
	/*
	* Handle event to ensure window contents are displayed during re-size
	* as this can be disabled by the user, then if there is not enough
	* memory things don't work.
	*/
	/* redraw window */

	if (RwInitialised && gGameState == GS_PLAYING_GAME)
	{
		RsEventHandler(rsIDLE, (void *)TRUE);
	}

	if (RwInitialised && height > 0 && width > 0) {
		RwRect r;

		// TODO fix artifacts of resizing with mouse
		RsGlobal.maximumHeight = height;
		RsGlobal.maximumWidth = width;

		r.x = 0;
		r.y = 0;
		r.w = width;
		r.h = height;

		RsEventHandler(rsCAMERASIZE, &r);
	}
//	glfwSetWindowPos(window, 0, 0);
}

void scrollCB(GLFWwindow* window, double xoffset, double yoffset) {
	PSGLOBAL(mouseWheel) = yoffset;
}

bool lshiftStatus = false;
bool rshiftStatus = false;

int keymap[GLFW_KEY_LAST + 1];

static void
initkeymap(void)
{
	int i;
	for (i = 0; i < GLFW_KEY_LAST + 1; i++)
		keymap[i] = rsNULL;

	keymap[GLFW_KEY_SPACE] = ' ';
	keymap[GLFW_KEY_APOSTROPHE] = '\'';
	keymap[GLFW_KEY_COMMA] = ',';
	keymap[GLFW_KEY_MINUS] = '-';
	keymap[GLFW_KEY_PERIOD] = '.';
	keymap[GLFW_KEY_SLASH] = '/';
	keymap[GLFW_KEY_0] = '0';
	keymap[GLFW_KEY_1] = '1';
	keymap[GLFW_KEY_2] = '2';
	keymap[GLFW_KEY_3] = '3';
	keymap[GLFW_KEY_4] = '4';
	keymap[GLFW_KEY_5] = '5';
	keymap[GLFW_KEY_6] = '6';
	keymap[GLFW_KEY_7] = '7';
	keymap[GLFW_KEY_8] = '8';
	keymap[GLFW_KEY_9] = '9';
	keymap[GLFW_KEY_SEMICOLON] = ';';
	keymap[GLFW_KEY_EQUAL] = '=';
	keymap[GLFW_KEY_A] = 'A';
	keymap[GLFW_KEY_B] = 'B';
	keymap[GLFW_KEY_C] = 'C';
	keymap[GLFW_KEY_D] = 'D';
	keymap[GLFW_KEY_E] = 'E';
	keymap[GLFW_KEY_F] = 'F';
	keymap[GLFW_KEY_G] = 'G';
	keymap[GLFW_KEY_H] = 'H';
	keymap[GLFW_KEY_I] = 'I';
	keymap[GLFW_KEY_J] = 'J';
	keymap[GLFW_KEY_K] = 'K';
	keymap[GLFW_KEY_L] = 'L';
	keymap[GLFW_KEY_M] = 'M';
	keymap[GLFW_KEY_N] = 'N';
	keymap[GLFW_KEY_O] = 'O';
	keymap[GLFW_KEY_P] = 'P';
	keymap[GLFW_KEY_Q] = 'Q';
	keymap[GLFW_KEY_R] = 'R';
	keymap[GLFW_KEY_S] = 'S';
	keymap[GLFW_KEY_T] = 'T';
	keymap[GLFW_KEY_U] = 'U';
	keymap[GLFW_KEY_V] = 'V';
	keymap[GLFW_KEY_W] = 'W';
	keymap[GLFW_KEY_X] = 'X';
	keymap[GLFW_KEY_Y] = 'Y';
	keymap[GLFW_KEY_Z] = 'Z';
	keymap[GLFW_KEY_LEFT_BRACKET] = '[';
	keymap[GLFW_KEY_BACKSLASH] = '\\';
	keymap[GLFW_KEY_RIGHT_BRACKET] = ']';
	keymap[GLFW_KEY_GRAVE_ACCENT] = '`';
	keymap[GLFW_KEY_ESCAPE] = rsESC;
	keymap[GLFW_KEY_ENTER] = rsENTER;
	keymap[GLFW_KEY_TAB] = rsTAB;
	keymap[GLFW_KEY_BACKSPACE] = rsBACKSP;
	keymap[GLFW_KEY_INSERT] = rsINS;
	keymap[GLFW_KEY_DELETE] = rsDEL;
	keymap[GLFW_KEY_RIGHT] = rsRIGHT;
	keymap[GLFW_KEY_LEFT] = rsLEFT;
	keymap[GLFW_KEY_DOWN] = rsDOWN;
	keymap[GLFW_KEY_UP] = rsUP;
	keymap[GLFW_KEY_PAGE_UP] = rsPGUP;
	keymap[GLFW_KEY_PAGE_DOWN] = rsPGDN;
	keymap[GLFW_KEY_HOME] = rsHOME;
	keymap[GLFW_KEY_END] = rsEND;
	keymap[GLFW_KEY_CAPS_LOCK] = rsCAPSLK;
	keymap[GLFW_KEY_SCROLL_LOCK] = rsSCROLL;
	keymap[GLFW_KEY_NUM_LOCK] = rsNUMLOCK;
	keymap[GLFW_KEY_PRINT_SCREEN] = rsNULL;
	keymap[GLFW_KEY_PAUSE] = rsPAUSE;

	keymap[GLFW_KEY_F1] = rsF1;
	keymap[GLFW_KEY_F2] = rsF2;
	keymap[GLFW_KEY_F3] = rsF3;
	keymap[GLFW_KEY_F4] = rsF4;
	keymap[GLFW_KEY_F5] = rsF5;
	keymap[GLFW_KEY_F6] = rsF6;
	keymap[GLFW_KEY_F7] = rsF7;
	keymap[GLFW_KEY_F8] = rsF8;
	keymap[GLFW_KEY_F9] = rsF9;
	keymap[GLFW_KEY_F10] = rsF10;
	keymap[GLFW_KEY_F11] = rsF11;
	keymap[GLFW_KEY_F12] = rsF12;
	keymap[GLFW_KEY_F13] = rsNULL;
	keymap[GLFW_KEY_F14] = rsNULL;
	keymap[GLFW_KEY_F15] = rsNULL;
	keymap[GLFW_KEY_F16] = rsNULL;
	keymap[GLFW_KEY_F17] = rsNULL;
	keymap[GLFW_KEY_F18] = rsNULL;
	keymap[GLFW_KEY_F19] = rsNULL;
	keymap[GLFW_KEY_F20] = rsNULL;
	keymap[GLFW_KEY_F21] = rsNULL;
	keymap[GLFW_KEY_F22] = rsNULL;
	keymap[GLFW_KEY_F23] = rsNULL;
	keymap[GLFW_KEY_F24] = rsNULL;
	keymap[GLFW_KEY_F25] = rsNULL;
	keymap[GLFW_KEY_KP_0] = rsPADINS;
	keymap[GLFW_KEY_KP_1] = rsPADEND;
	keymap[GLFW_KEY_KP_2] = rsPADDOWN;
	keymap[GLFW_KEY_KP_3] = rsPADPGDN;
	keymap[GLFW_KEY_KP_4] = rsPADLEFT;
	keymap[GLFW_KEY_KP_5] = rsPAD5;
	keymap[GLFW_KEY_KP_6] = rsPADRIGHT;
	keymap[GLFW_KEY_KP_7] = rsPADHOME;
	keymap[GLFW_KEY_KP_8] = rsPADUP;
	keymap[GLFW_KEY_KP_9] = rsPADPGUP;
	keymap[GLFW_KEY_KP_DECIMAL] = rsPADDEL;
	keymap[GLFW_KEY_KP_DIVIDE] = rsDIVIDE;
	keymap[GLFW_KEY_KP_MULTIPLY] = rsTIMES;
	keymap[GLFW_KEY_KP_SUBTRACT] = rsMINUS;
	keymap[GLFW_KEY_KP_ADD] = rsPLUS;
	keymap[GLFW_KEY_KP_ENTER] = rsPADENTER;
	keymap[GLFW_KEY_KP_EQUAL] = rsNULL;
	keymap[GLFW_KEY_LEFT_SHIFT] = rsLSHIFT;
	keymap[GLFW_KEY_LEFT_CONTROL] = rsLCTRL;
	keymap[GLFW_KEY_LEFT_ALT] = rsLALT;
	keymap[GLFW_KEY_LEFT_SUPER] = rsLWIN;
	keymap[GLFW_KEY_RIGHT_SHIFT] = rsRSHIFT;
	keymap[GLFW_KEY_RIGHT_CONTROL] = rsRCTRL;
	keymap[GLFW_KEY_RIGHT_ALT] = rsRALT;
	keymap[GLFW_KEY_RIGHT_SUPER] = rsRWIN;
	keymap[GLFW_KEY_MENU] = rsNULL;
}

void
keypressCB(GLFWwindow* window, int key, int scancode, int action, int mods)
{
	if (key >= 0 && key <= GLFW_KEY_LAST && action != GLFW_REPEAT) {
		RsKeyCodes ks = (RsKeyCodes)keymap[key];

		if (key == GLFW_KEY_LEFT_SHIFT)
			lshiftStatus = action != GLFW_RELEASE;

		if (key == GLFW_KEY_RIGHT_SHIFT)
			rshiftStatus = action != GLFW_RELEASE;

		if (action == GLFW_RELEASE) RsKeyboardEventHandler(rsKEYUP, &ks);
		else if (action == GLFW_PRESS) RsKeyboardEventHandler(rsKEYDOWN, &ks);
	}
}

#ifdef GET_KEYBOARD_INPUT_FROM_X11
// Namespaced rather than renamed: this path has its own keymap/initkeymap and
// now compiles alongside the portable one, and the enclosing scope keeps the
// hundred-odd keymap[XK_...] lines below untouched.
namespace x11 {

uint32 keymap[512]; // 256 ascii + 256 KeySyms between 0xff00 - 0xffff
bool keyStates[512];
uint32 keyCodeToKeymapIndex[256]; // cache for physical keys

#define KEY_MAP_OFFSET (0xff00 - 256)
static void
initkeymap(void)
{
	Display *display = glfwGetX11Display();
	int i;

	for (i = 0; i < ARRAY_SIZE(keymap); i++)
		keymap[i] = rsNULL;

	// You can add new ASCII mappings to here freely (but beware that if right hand side of assignment isn't supported on CFont, it'll be blank/won't work on binding screen)
	// Right hand side of assigments should always be uppercase counterpart of character
	keymap[XK_space] = ' ';
	keymap[XK_apostrophe] = '\'';
	keymap[XK_ampersand] = '&';
	keymap[XK_percent] = '%';
	keymap[XK_dollar] = '$';
	keymap[XK_comma] = ',';
	keymap[XK_minus] = '-';
	keymap[XK_period] = '.';
	keymap[XK_slash] = '/';
	keymap[XK_question] = '?';
	keymap[XK_exclam] = '!';
	keymap[XK_quotedbl] = '"';
	keymap[XK_colon] = ':';
	keymap[XK_semicolon] = ';';
	keymap[XK_equal] = '=';
	keymap[XK_bracketleft] = '[';
	keymap[XK_backslash] = '\\';
	keymap[XK_bracketright] = ']';
	keymap[XK_grave] = '`';
	keymap[XK_0] = '0';
	keymap[XK_1] = '1';
	keymap[XK_2] = '2';
	keymap[XK_3] = '3';
	keymap[XK_4] = '4';
	keymap[XK_5] = '5';
	keymap[XK_6] = '6';
	keymap[XK_7] = '7';
	keymap[XK_8] = '8';
	keymap[XK_9] = '9';
	keymap[XK_a] = 'A';
	keymap[XK_b] = 'B';
	keymap[XK_c] = 'C';
	keymap[XK_d] = 'D';
	keymap[XK_e] = 'E';
	keymap[XK_f] = 'F';
	keymap[XK_g] = 'G';
	keymap[XK_h] = 'H';
	keymap[XK_i] = 'I';
	keymap[XK_I] = 'I'; // Turkish I problem
	keymap[XK_j] = 'J';
	keymap[XK_k] = 'K';
	keymap[XK_l] = 'L';
	keymap[XK_m] = 'M';
	keymap[XK_n] = 'N';
	keymap[XK_o] = 'O';
	keymap[XK_p] = 'P';
	keymap[XK_q] = 'Q';
	keymap[XK_r] = 'R';
	keymap[XK_s] = 'S';
	keymap[XK_t] = 'T';
	keymap[XK_u] = 'U';
	keymap[XK_v] = 'V';
	keymap[XK_w] = 'W';
	keymap[XK_x] = 'X';
	keymap[XK_y] = 'Y';
	keymap[XK_z] = 'Z';

	// Some of regional but ASCII characters that GTA supports
	keymap[XK_agrave] = 0x00c0;
	keymap[XK_aacute] = 0x00c1;
	keymap[XK_acircumflex] = 0x00c2;
	keymap[XK_adiaeresis] = 0x00c4;

	keymap[XK_ae] = 0x00c6;

	keymap[XK_egrave] = 0x00c8;
	keymap[XK_eacute] = 0x00c9;
	keymap[XK_ecircumflex] = 0x00ca;
	keymap[XK_ediaeresis] = 0x00cb;

	keymap[XK_igrave] = 0x00cc;
	keymap[XK_iacute] = 0x00cd;
	keymap[XK_icircumflex] = 0x00ce;
	keymap[XK_idiaeresis] = 0x00cf;

	keymap[XK_ccedilla] = 0x00c7;
	keymap[XK_odiaeresis] = 0x00d6;
	keymap[XK_udiaeresis] = 0x00dc;

	// These are 0xff00 - 0xffff range of KeySym's, and subtracting KEY_MAP_OFFSET is needed
	keymap[XK_Escape - KEY_MAP_OFFSET] = rsESC;
	keymap[XK_Return - KEY_MAP_OFFSET] = rsENTER;
	keymap[XK_Tab - KEY_MAP_OFFSET] = rsTAB;
	keymap[XK_BackSpace - KEY_MAP_OFFSET] = rsBACKSP;
	keymap[XK_Insert - KEY_MAP_OFFSET] = rsINS;
	keymap[XK_Delete - KEY_MAP_OFFSET] = rsDEL;
	keymap[XK_Right - KEY_MAP_OFFSET] = rsRIGHT;
	keymap[XK_Left - KEY_MAP_OFFSET] = rsLEFT;
	keymap[XK_Down - KEY_MAP_OFFSET] = rsDOWN;
	keymap[XK_Up - KEY_MAP_OFFSET] = rsUP;
	keymap[XK_Page_Up - KEY_MAP_OFFSET] = rsPGUP;
	keymap[XK_Page_Down - KEY_MAP_OFFSET] = rsPGDN;
	keymap[XK_Home - KEY_MAP_OFFSET] = rsHOME;
	keymap[XK_End - KEY_MAP_OFFSET] = rsEND;
	keymap[XK_Caps_Lock - KEY_MAP_OFFSET] = rsCAPSLK;
	keymap[XK_Scroll_Lock - KEY_MAP_OFFSET] = rsSCROLL;
	keymap[XK_Num_Lock - KEY_MAP_OFFSET] = rsNUMLOCK;
	keymap[XK_Pause - KEY_MAP_OFFSET] = rsPAUSE;

	keymap[XK_F1 - KEY_MAP_OFFSET] = rsF1;
	keymap[XK_F2 - KEY_MAP_OFFSET] = rsF2;
	keymap[XK_F3 - KEY_MAP_OFFSET] = rsF3;
	keymap[XK_F4 - KEY_MAP_OFFSET] = rsF4;
	keymap[XK_F5 - KEY_MAP_OFFSET] = rsF5;
	keymap[XK_F6 - KEY_MAP_OFFSET] = rsF6;
	keymap[XK_F7 - KEY_MAP_OFFSET] = rsF7;
	keymap[XK_F8 - KEY_MAP_OFFSET] = rsF8;
	keymap[XK_F9 - KEY_MAP_OFFSET] = rsF9;
	keymap[XK_F10 - KEY_MAP_OFFSET] = rsF10;
	keymap[XK_F11 - KEY_MAP_OFFSET] = rsF11;
	keymap[XK_F12 - KEY_MAP_OFFSET] = rsF12;
	keymap[XK_F13 - KEY_MAP_OFFSET] = rsNULL;
	keymap[XK_F14 - KEY_MAP_OFFSET] = rsNULL;
	keymap[XK_F15 - KEY_MAP_OFFSET] = rsNULL;
	keymap[XK_F16 - KEY_MAP_OFFSET] = rsNULL;
	keymap[XK_F17 - KEY_MAP_OFFSET] = rsNULL;
	keymap[XK_F18 - KEY_MAP_OFFSET] = rsNULL;
	keymap[XK_F19 - KEY_MAP_OFFSET] = rsNULL;
	keymap[XK_F20 - KEY_MAP_OFFSET] = rsNULL;
	keymap[XK_F21 - KEY_MAP_OFFSET] = rsNULL;
	keymap[XK_F22 - KEY_MAP_OFFSET] = rsNULL;
	keymap[XK_F23 - KEY_MAP_OFFSET] = rsNULL;
	keymap[XK_F24 - KEY_MAP_OFFSET] = rsNULL;
	keymap[XK_F25 - KEY_MAP_OFFSET] = rsNULL;

	keymap[XK_KP_0 - KEY_MAP_OFFSET] = rsPADINS;
	keymap[XK_KP_1 - KEY_MAP_OFFSET] = rsPADEND;
	keymap[XK_KP_2 - KEY_MAP_OFFSET] = rsPADDOWN;
	keymap[XK_KP_3 - KEY_MAP_OFFSET] = rsPADPGDN;
	keymap[XK_KP_4 - KEY_MAP_OFFSET] = rsPADLEFT;
	keymap[XK_KP_5 - KEY_MAP_OFFSET] = rsPAD5;
	keymap[XK_KP_6 - KEY_MAP_OFFSET] = rsPADRIGHT;
	keymap[XK_KP_7 - KEY_MAP_OFFSET] = rsPADHOME;
	keymap[XK_KP_8 - KEY_MAP_OFFSET] = rsPADUP;
	keymap[XK_KP_9 - KEY_MAP_OFFSET] = rsPADPGUP;
	keymap[XK_KP_Insert - KEY_MAP_OFFSET] = rsPADINS;
	keymap[XK_KP_End - KEY_MAP_OFFSET] = rsPADEND;
	keymap[XK_KP_Down - KEY_MAP_OFFSET] = rsPADDOWN;
	keymap[XK_KP_Page_Down - KEY_MAP_OFFSET] = rsPADPGDN;
	keymap[XK_KP_Left - KEY_MAP_OFFSET] = rsPADLEFT;
	keymap[XK_KP_Begin - KEY_MAP_OFFSET] = rsPAD5;
	keymap[XK_KP_Right - KEY_MAP_OFFSET] = rsPADRIGHT;
	keymap[XK_KP_Home - KEY_MAP_OFFSET] = rsPADHOME;
	keymap[XK_KP_Up - KEY_MAP_OFFSET] = rsPADUP;
	keymap[XK_KP_Page_Up - KEY_MAP_OFFSET] = rsPADPGUP;

	keymap[XK_KP_Decimal - KEY_MAP_OFFSET] = rsPADDEL;
	keymap[XK_KP_Divide - KEY_MAP_OFFSET] = rsDIVIDE;
	keymap[XK_KP_Multiply - KEY_MAP_OFFSET] = rsTIMES;
	keymap[XK_KP_Subtract - KEY_MAP_OFFSET] = rsMINUS;
	keymap[XK_KP_Add - KEY_MAP_OFFSET] = rsPLUS;
	keymap[XK_KP_Enter - KEY_MAP_OFFSET] = rsPADENTER;
	keymap[XK_KP_Equal - KEY_MAP_OFFSET] = rsNULL;
	keymap[XK_Shift_L - KEY_MAP_OFFSET] = rsLSHIFT;
	keymap[XK_Control_L - KEY_MAP_OFFSET] = rsLCTRL;
	keymap[XK_Alt_L - KEY_MAP_OFFSET] = rsLALT;
	keymap[XK_Super_L - KEY_MAP_OFFSET] = rsLWIN;
	keymap[XK_Shift_R - KEY_MAP_OFFSET] = rsRSHIFT;
	keymap[XK_Control_R - KEY_MAP_OFFSET] = rsRCTRL;
	keymap[XK_Alt_R - KEY_MAP_OFFSET] = rsRALT;
	keymap[XK_Super_R - KEY_MAP_OFFSET] = rsRWIN;
	keymap[XK_Menu - KEY_MAP_OFFSET] = rsNULL;

	// Cache the key codes' key symbol equivelants, otherwise we will have to do it on each frame
	// KeyCode is always in [0,255], and represents a physical key

	int min_keycode, max_keycode, keysyms_per_keycode;
	KeySym *keymap, *origkeymap;

	char *keyboardLang = setlocale (LC_CTYPE, NULL);
	setlocale(LC_CTYPE, "");

	XDisplayKeycodes(display, &min_keycode, &max_keycode);
	origkeymap = XGetKeyboardMapping(display, min_keycode, (max_keycode - min_keycode + 1), &keysyms_per_keycode);
	keymap = origkeymap;
	for (int i = min_keycode; i <= max_keycode; i++) {
		int  j, lastKeysym;

		lastKeysym = keysyms_per_keycode - 1;
		while ((lastKeysym >= 0) && (keymap[lastKeysym] == NoSymbol))
			lastKeysym--;

		for (j = 0; j <= lastKeysym; j++) {
			KeySym ks = keymap[j];

			if (ks == NoSymbol)
				continue;

			if (ks < 256) {
				keyCodeToKeymapIndex[i] = ks;
				break;
			} else if (ks >= 0xff00 && ks < 0xffff) {
				keyCodeToKeymapIndex[i] = ks - KEY_MAP_OFFSET;
				break;
			}
		}
		keymap += keysyms_per_keycode;
	}
	XFree(origkeymap);

	setlocale(LC_CTYPE, keyboardLang);
}
#undef KEY_MAP_OFFSET

void checkKeyPresses()
{
	Display *display = glfwGetX11Display();
	char keys[32];
	XQueryKeymap(display, keys);
	for (int i = 0; i < sizeof(keys); i++) {
		for (int j = 0; j < 8; j++) {
			KeyCode keycode = 8 * i + j;
			uint32 keymapIndex = keyCodeToKeymapIndex[keycode];
			if (keymapIndex != 0) {
				int rsCode = keymap[keymapIndex];
				if (rsCode == rsNULL)
					continue;

				bool pressed = WindowFocused && !!(keys[i] & (1 << j));

				// idk why R* does that
				if (rsCode == rsLSHIFT)
					lshiftStatus = pressed;
				else if (rsCode == rsRSHIFT)
					rshiftStatus = pressed;

				if (keyStates[keymapIndex] != pressed) {
					if (pressed) {
						RsKeyboardEventHandler(rsKEYDOWN, &rsCode);
					} else {
						RsKeyboardEventHandler(rsKEYUP, &rsCode);
					}
				}

				keyStates[keymapIndex] = pressed;
			}
		}
	}

}

} // namespace x11
#endif

// R* calls that in ControllerConfig, idk why
void
_InputTranslateShiftKeyUpDown(RsKeyCodes *rs) {
	RsKeyboardEventHandler(lshiftStatus ? rsKEYDOWN : rsKEYUP, &(*rs = rsLSHIFT));
	RsKeyboardEventHandler(rshiftStatus ? rsKEYDOWN : rsKEYUP, &(*rs = rsRSHIFT));
}

// TODO this only works in frontend(and luckily only frontend use this). Fun fact: if I get pos manually in game, glfw reports that it's > 32000
void
cursorCB(GLFWwindow* window, double xpos, double ypos) {
	if (!FrontEndMenuManager.m_bMenuActive)
		return;
	
	int winw, winh;
	glfwGetWindowSize(PSGLOBAL(window), &winw, &winh);
	FrontEndMenuManager.m_nMouseTempPosX = xpos * (RsGlobal.maximumWidth / winw);
	FrontEndMenuManager.m_nMouseTempPosY = ypos * (RsGlobal.maximumHeight / winh);
}

void
cursorEnterCB(GLFWwindow* window, int entered) {
	PSGLOBAL(cursorIsInWindow) = !!entered;
}

void
windowFocusCB(GLFWwindow* window, int focused) {
	WindowFocused = !!focused;
}

void
windowIconifyCB(GLFWwindow* window, int iconified) {
	WindowIconified = !!iconified;
}

/*
 *****************************************************************************
 */
#ifdef _WIN32
int PASCAL
WinMain(HINSTANCE instance,
	HINSTANCE prevInstance	__RWUNUSED__,
	CMDSTR cmdLine,
	int cmdShow)
{

	RwInt32 argc;
	RwChar** argv;
	SystemParametersInfo(SPI_SETFOREGROUNDLOCKTIMEOUT, 0, nil, SPIF_SENDCHANGE);

#ifndef MASTER
	if (strstr(cmdLine, "-console"))
	{
		AllocConsole();
		freopen("CONIN$", "r", stdin);
		freopen("CONOUT$", "w", stdout);
		freopen("CONOUT$", "w", stderr);
	}
#endif

#else
int
main(int argc, char *argv[])
{
#endif
	RwV2d pos;
	RwInt32 i;

#ifdef USE_CUSTOM_ALLOCATOR
	InitMemoryMgr();
#endif

#if !defined(_WIN32) && !defined(__SWITCH__)
	struct sigaction act;
	act.sa_sigaction = terminateHandler;
	act.sa_flags = SA_SIGINFO;
	sigaction(SIGTERM, &act, NULL);
#ifdef FLUSHABLE_STREAMING
	struct sigaction sa;
	sigemptyset(&sa.sa_mask);
	sa.sa_handler = dummyHandler;
	sa.sa_flags = 0;
	sigaction(SIGUSR1, &sa, NULL);
#endif
#endif

	/* 
	 * Initialize the platform independent data.
	 * This will in turn initialize the platform specific data...
	 */
	if( RsEventHandler(rsINITIALIZE, nil) == rsEVENTERROR )
	{
		return FALSE;
	}

#ifdef _WIN32
	/*
	 * Get proper command line params, cmdLine passed to us does not
	 * work properly under all circumstances...
	 */
	cmdLine = GetCommandLine();

	/*
	 * Parse command line into standard (argv, argc) parameters...
	 */
	argv = CommandLineToArgv(cmdLine, &argc);


	/* 
	 * Parse command line parameters (except program name) one at 
	 * a time BEFORE RenderWare initialization...
	 */
#endif
	for(i=1; i<argc; i++)
	{
		RsEventHandler(rsPREINITCOMMANDLINE, argv[i]);
	}

	/*
	 * Parameters to be used in RwEngineOpen / rsRWINITIALISE event
	 */

#ifdef IMPROVED_VIDEOMODE
	// The window is created from RsGlobal, and on Vulkan the frame IS that window's
	// surface: the resize psSelectDevice does later never reaches a surface the
	// compositor is not showing, so a headless run drew 640x480 whatever the
	// settings said. GL3 has no such trouble - its frame is the default
	// framebuffer, which follows the window - which is why this only ever showed up
	// as one backend disagreeing with the other. The prefs are already loaded here
	// (LoadSettings, near the top of psInitialize), so open at the right size to
	// begin with rather than opening small and correcting afterwards.
	if(FrontEndMenuManager.m_nPrefsWidth > 0 && FrontEndMenuManager.m_nPrefsHeight > 0){
		RsGlobal.maximumWidth = FrontEndMenuManager.m_nPrefsWidth;
		RsGlobal.maximumHeight = FrontEndMenuManager.m_nPrefsHeight;
		RsGlobal.width = FrontEndMenuManager.m_nPrefsWidth;
		RsGlobal.height = FrontEndMenuManager.m_nPrefsHeight;
	}
#endif

#ifdef REVC_DEVTOOLS
	// REVC_WINSIZE has to be in RsGlobal BEFORE the engine opens, not only in the
	// prefs: on Vulkan the frame IS the window's surface, and the game's own resize
	// after initialisation (psPostRWinit) does nothing to a hidden Wayland surface -
	// the run then quietly measures a 640x480 frame. psSelectDevice applies the same
	// value again, so the prefs, the aspect ratio and the surface all agree.
	if(const char *ws = getenv("REVC_WINSIZE")){
		int w = 0, h = 0;
		if(sscanf(ws, "%dx%d", &w, &h) == 2 && w > 0 && h > 0){
			RsGlobal.maximumWidth = w;
			RsGlobal.maximumHeight = h;
			RsGlobal.width = w;
			RsGlobal.height = h;
		}
	}
#endif

	openParams.width = RsGlobal.maximumWidth;
	openParams.height = RsGlobal.maximumHeight;
	openParams.windowtitle = RsGlobal.appName;
	openParams.window = &PSGLOBAL(window);
	
	ControlsManager.MakeControllerActionsBlank();
	ControlsManager.InitDefaultControlConfiguration();

	/* 
	 * Initialize the 3D (RenderWare) components of the app...
	 */
	if( rsEVENTERROR == RsEventHandler(rsRWINITIALIZE, &openParams) )
	{
		RsEventHandler(rsTERMINATE, nil);

		return 0;
	}

#ifdef _WIN32
	HWND wnd = glfwGetWin32Window(PSGLOBAL(window));

	HICON icon = LoadIcon(instance, MAKEINTRESOURCE(IDI_MAIN_ICON));

	SendMessage(wnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
	SendMessage(wnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);
#endif

	psPostRWinit();

	ControlsManager.InitDefaultControlConfigMouse(MousePointerStateHelper.GetMouseSetUp());

//	glfwSetWindowPos(PSGLOBAL(window), 0, 0);

	/* 
	 * Parse command line parameters (except program name) one at 
	 * a time AFTER RenderWare initialization...
	 */
	for(i=1; i<argc; i++)
	{
		RsEventHandler(rsCOMMANDLINE, argv[i]);
	}

	/* 
	 * Force a camera resize event...
	 */
	{
		RwRect r;

		r.x = 0;
		r.y = 0;
		r.w = RsGlobal.maximumWidth;
		r.h = RsGlobal.maximumHeight;

		RsEventHandler(rsCAMERASIZE, &r);
	}
#ifdef _WIN32
	SystemParametersInfo(SPI_SETPOWEROFFACTIVE, FALSE, nil, SPIF_SENDCHANGE);
	SystemParametersInfo(SPI_SETLOWPOWERACTIVE, FALSE, nil, SPIF_SENDCHANGE);
	

	STICKYKEYS SavedStickyKeys;
	SavedStickyKeys.cbSize = sizeof(STICKYKEYS);
	
	SystemParametersInfo(SPI_GETSTICKYKEYS, sizeof(STICKYKEYS), &SavedStickyKeys, SPIF_SENDCHANGE);
	
	STICKYKEYS NewStickyKeys;
	NewStickyKeys.cbSize = sizeof(STICKYKEYS);
	NewStickyKeys.dwFlags = SKF_TWOKEYSOFF;
	
	SystemParametersInfo(SPI_SETSTICKYKEYS, sizeof(STICKYKEYS), &NewStickyKeys, SPIF_SENDCHANGE);
#endif

	{
		CFileMgr::SetDirMyDocuments();
		
#ifdef LOAD_INI_SETTINGS
		// At this point InitDefaultControlConfigJoyPad must have set all bindings to default and ms_padButtonsInited to number of detected buttons.
		// We will load stored bindings below, but let's cache ms_padButtonsInited before LoadINIControllerSettings and LoadSettings clears it,
		// so we can add new joy bindings **on top of** stored bindings.
		int connectedPadButtons = ControlsManager.ms_padButtonsInited;
#endif

		int32 gta3set = CFileMgr::OpenFile("gta_vc.set", "r");
		
		if ( gta3set )
		{
			ControlsManager.LoadSettings(gta3set);
			CFileMgr::CloseFile(gta3set);
		}
		
		CFileMgr::SetDir("");

#ifdef LOAD_INI_SETTINGS
		LoadINIControllerSettings();
		if (connectedPadButtons != 0)
			ControlsManager.InitDefaultControlConfigJoyPad(connectedPadButtons); // add (connected-saved) amount of new button assignments on top of ours

		// these have 2 purposes: creating .ini at the start, and adding newly introduced settings to old .ini at the start
		SaveINISettings();
		SaveINIControllerSettings();
#endif
	}
	
#ifdef _WIN32
	SetErrorMode(SEM_FAILCRITICALERRORS);
#endif

#ifdef PS2_MENU
	int32 r = TheMemoryCard.CheckCardStateAtGameStartUp(CARD_ONE);
	if (   r == CMemoryCard::ERR_DIRNOENTRY  || r == CMemoryCard::ERR_NOFORMAT
		&& r != CMemoryCard::ERR_OPENNOENTRY && r != CMemoryCard::ERR_NONE )
	{
		LoadingScreen(nil, nil, "loadsc0");
		
		TheText.Unload();
		TheText.Load();
		
		CFont::Initialise();
		
		FrontEndMenuManager.DrawMemoryCardStartUpMenus();
	}
#endif
	
#ifdef GET_KEYBOARD_INPUT_FROM_X11
	if (UseX11Keyboard())
		x11::initkeymap();
	else
#endif
		initkeymap();

	while ( TRUE )
	{
		RwInitialised = TRUE;
		
		/* 
		* Set the initial mouse position...
		*/
		pos.x = RsGlobal.maximumWidth * 0.5f;
		pos.y = RsGlobal.maximumHeight * 0.5f;

		RsMouseSetPos(&pos);
		
		/*
		* Enter the message processing loop...
		*/

#ifndef MASTER
		if (gbModelViewer) {
			// This is TheModelViewer in LCS
			LoadingScreen("Loading the ModelViewer", NULL, GetRandomSplashScreen());
			CAnimViewer::Initialise();
			CTimer::Update();
#ifndef PS2_MENU
			FrontEndMenuManager.m_bGameNotLoaded = false;
#endif
		}
#endif

#ifdef PS2_MENU
		if (TheMemoryCard.m_bWantToLoad)
			LoadSplash(GetLevelSplashScreen(CGame::currLevel));
		
		TheMemoryCard.m_bWantToLoad = false;
		
		CTimer::Update();
		
		while( !RsGlobal.quit && !(FrontEndMenuManager.m_bWantToRestart || TheMemoryCard.b_FoundRecentSavedGameWantToLoad) && !glfwWindowShouldClose(PSGLOBAL(window)) )
#else
		while( !RsGlobal.quit && !FrontEndMenuManager.m_bWantToRestart && !glfwWindowShouldClose(PSGLOBAL(window)))
#endif
		{
			glfwPollEvents();
#ifdef REVC_DEVTOOLS
			// REVC_QUIT_AFTER=<frames>: leave the loop the way the menu's Quit does, so a
			// run ends through the real shutdown instead of being killed by `timeout`.
			// Without it nothing automated ever reaches CGame::ShutDown or DMAudio::Terminate,
			// and a crash on the way out - which is exactly what a playtest hit - cannot be
			// reproduced by any test.

			// REVC_FPSREPORT=<window>: what a frame costs on THIS backend, on the wall
			// clock, in windows of <window> game frames (300 by default). Printed as it
			// goes rather than at quit, because a harness run ends by `timeout` and a
			// report written on the way out would never be read.
			//
			// It measures the whole loop, not the render call, which is the honest
			// comparison: pair it with REVC_FIXEDSTEP + REVC_STATIC so both backends
			// simulate the identical scene and only the drawing differs. Vsync must be
			// off (REVC_HEADLESS does that) or this measures the monitor.
			if (const char *fr = getenv("REVC_FPSREPORT")) {
				static uint32 window = 0, n = 0, lastFrame = 0xFFFFFFFF;
				static double t0 = 0.0, prev = 0.0, worst = 0.0;
				if (window == 0)
					window = Max(1, atoi(fr));
				if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
				    && CTimer::GetFrameCounter() != lastFrame) {
					lastFrame = CTimer::GetFrameCounter();
					double now = glfwGetTime();
					if (prev != 0.0) {
						double dt = now - prev;
						if (dt > worst) worst = dt;
						n++;
					} else
						t0 = now;
					prev = now;
					if (n >= window) {
						double secs = now - t0;
						printf("[FrameCost] frames=%u secs=%.2f avg=%.3fms worst=%.3fms fps=%.1f\n",
							n, secs, 1000.0*secs/n, 1000.0*worst, n/secs);
						fflush(stdout);
						n = 0; worst = 0.0; t0 = now;
					}
				}
			}

			// REVC_MODESWITCH=<frames>: after that many frames, change the video mode
			// to the one already in use - which is the whole of what the graphics menu
			// does, RenderWare down and back up again. Nothing else in a test run ever
			// takes that path: every device object is destroyed and rebuilt, and
			// anything the game kept a handle to had better have been rebuilt with it.
			//
			// Fired from the FRONTEND this is what a player does when they change the
			// resolution. Fired while a game is loaded it is not: the menu refuses the
			// option then (MENUACTION_SCREENRES only moves under m_bGameNotLoaded), and
			// for good reason - the game keeps every world raster and every instanced
			// geometry across the restart, and both backends die on it, GL3 included.
			if (const char *msw = getenv("REVC_MODESWITCH")) {
				static uint32 mf = 0, mfFrame = 0xFFFFFFFF;
				static bool switched = false;
				if (!switched && CTimer::GetFrameCounter() != mfFrame) {
					mfFrame = CTimer::GetFrameCounter();
					if (++mf >= (uint32)atoi(msw)) {
						switched = true;
						printf("[ModeSwitch] %u frames, restarting the device on mode %d\n",
						       mf, (int)GcurSelVM);
						fflush(stdout);
						_psSelectScreenVM(GcurSelVM);
						printf("[ModeSwitch] back\n");
						fflush(stdout);
					}
				}
			}
			if (const char *qa = getenv("REVC_QUIT_AFTER")) {
				static uint32 qf = 0, qfFrame = 0xFFFFFFFF;
				if (CTimer::GetFrameCounter() != qfFrame) {
					qfFrame = CTimer::GetFrameCounter();
					if (++qf >= (uint32)atoi(qa)) {
						printf("[QuitAfter] %u frames, quitting\n", qf);
						fflush(stdout);
						RsGlobal.quit = TRUE;
					}
				}
			}
#endif
#ifdef RAGDOLL_JOLT
			// REVC_SCENARIO=<name> expands one env var into a whole known test setup —
			// teleport, spawn spot/spread, autoload, framed camera, shots, report. Saves
			// juggling eight env vars per run. setenv(...,0) never overwrites, so any
			// explicit REVC_* the caller set still wins. Scenarios:
			//   flat-sand  open beach, tight spread (all on screen, all ragdoll clean)
			//   lobby      hotel interior, props to rest on (REVC_TELEPORT_Z reaches it)
			//   traffic    a road with cars + pedestrians
			//   water      corpses dropped over open sea (buoyancy)
			//   crowd      20 corpses in one spot (eviction + the [RagStep] cost curve)
			{
				static bool scenarioDone = false;
				const char *sc = getenv("REVC_SCENARIO");
				if (sc && !scenarioDone) {
					scenarioDone = true;
					revc_setenv("REVC_AUTOLOAD", "1", 0);
					revc_setenv("REVC_SPAWN_KILL", "1", 0);
					revc_setenv("REVC_RAGREPORT", "1", 0);
					revc_setenv("REVC_DEBUGCAM", "1", 0);
					revc_setenv("REVC_DEBUGSHOT", "1", 0);
					if (!strcmp(sc, "flat-sand")) {
						revc_setenv("REVC_TELEPORT", "772,570", 0);
						revc_setenv("REVC_SPAWN_AT", "772,573", 0);
						revc_setenv("REVC_SPAWN_SPREAD", "0.4", 0);
					} else if (!strcmp(sc, "lobby")) {
						revc_setenv("REVC_TELEPORT", "225,-1279", 0);
						revc_setenv("REVC_TELEPORT_Z", "12", 0);
						revc_setenv("REVC_SPAWN_AT", "228,-1275", 0);
						revc_setenv("REVC_SPAWN_SPREAD", "1.0", 0);
					} else if (!strcmp(sc, "traffic")) {
						revc_setenv("REVC_TELEPORT", "190,-1050", 0);
						revc_setenv("REVC_SPAWN_AT", "190,-1046", 0);
						revc_setenv("REVC_SPAWN_SPREAD", "1.0", 0);
					} else if (!strcmp(sc, "water")) {
						revc_setenv("REVC_TELEPORT", "912,511", 0);
						revc_setenv("REVC_SPAWN_AT", "924,511", 0);
						revc_setenv("REVC_SPAWN_HEADING", "90", 0);
					} else if (!strcmp(sc, "crowd")) {
						revc_setenv("REVC_TELEPORT", "772,566", 0);
						revc_setenv("REVC_SPAWN_AT", "772,574", 0);
						revc_setenv("REVC_SPAWN_SPREAD", "0.5", 0);
						revc_setenv("REVC_SPAWN_COUNT", "20", 0);
					}
					printf("[Scenario] '%s' applied\n", sc);
					fflush(stdout);
				}
			}
			// Self-driving debug harness (env-gated) so ragdoll iteration needs no
			// manual menu clicking. REVC_AUTOLOAD: at the menu, load save slot 0 the
			// way the load-confirm menu action does. REVC_DEBUGSHOT: once in-game and
			// the world has streamed, grab the framebuffer to <gameroot>/debugshot.png.
			if (getenv("REVC_AUTOLOAD")) {
				static bool loadKicked = false;
				if (!loadKicked && gGameState == GS_FRONTEND) {
					loadKicked = true;
					FrontEndMenuManager.m_nCurrSaveSlot = 0;
					if (CheckSlotDataValid(0)) {	// validates + sets LoadFileName
						FrontEndMenuManager.DoSettingsBeforeStartingAGame();
						FrontEndMenuManager.m_bWantToLoad = true;
						FrontEndMenuManager.m_bWantToRestart = true;
					}
				}
			}
			// F11: save to slot 0 wherever you're standing — the slot REVC_AUTOLOAD
			// loads, so a save made outdoors (where real civilian models are streamed,
			// unlike the lobby) becomes the harness's start point.
			if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
				&& CPad::GetPad(0)->GetFJustDown(10)) {
				FrontEndMenuManager.m_nCurrSaveSlot = 0;
				int8 err = PcSaveHelper.SaveSlot(0);   // 0 = saved
				PcSaveHelper.PopulateSlotInfo();
				printf("[DebugSave] slot 0 %s\n", err ? "FAILED" : "saved");
				fflush(stdout);
				// reVC's wchar is uint16, so L"..." (4-byte on Linux) can't be cast to it.
				wchar msg[32];
				AsciiToUnicode(err ? "SAVE FAILED" : "SAVED TO SLOT 1", msg);
				CHud::SetHelpMessage(msg, false);
			}
			// F10: a screenshot wherever you're standing, for the playtest
			// feedback loop - the user shoots, the shots get studied later.
			// screen_NNN.png rather than shot_N.png, which the test harness
			// claims and deletes; the counter starts past whatever is already
			// on disk so a new session never overwrites an old session's finds.
			if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
				&& !FrontEndMenuManager.GetIsMenuActive()
				&& CPad::GetPad(0)->GetFJustDown(9)) {
				extern bool RwGrabScreen(RwCamera *camera, RwChar *filename);
				static int scr = -1;
				char name[32];
				if (scr < 0)
					for (scr = 0; scr < 1000; scr++) {
						sprintf(name, "screen_%03d.png", scr);
						FILE *f = fopen(name, "rb");
						if (!f) break;
						fclose(f);
					}
				sprintf(name, "screen_%03d.png", scr);
				bool ok = RwGrabScreen(Scene.camera, (RwChar*)name);
				printf("[Screen] %s %s\n", name, ok ? "saved" : "FAILED");
				fflush(stdout);
				wchar msg[32];
				char text[32];
				sprintf(text, ok ? "SCREEN %03d" : "SCREEN FAILED", scr);
				AsciiToUnicode(text, msg);
				CHud::SetHelpMessage(msg, false);
				if (ok) scr++;
			}
			if (getenv("REVC_KILL_PLAYER")) {
				// Test the REAL death path: kill the player via SetDie a bit after the
				// game is up, so RagdollDriver_Start fires through CPed::SetDie itself.
				static int kf = 0;
				static uint32 kfFrame = 0xFFFFFFFF;
				if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
					&& TheCamera.GetScreenFadeStatus() == FADE_0
					&& RagdollDriver_NewFrame(kfFrame) && ++kf == 90) {
					CPlayerPed *pp = FindPlayerPed();
					if (pp) { pp->m_bCanBeDamaged = true; pp->SetDie(ANIM_STD_NUM, 4.0f, 0.0f); }
				}
			}
			if (getenv("REVC_KILL_NPC")) {
				// Kill the nearest NPC to the player so its ragdoll is in the orbit
				// cam's view — to reproduce the gameplay "mush" on real ped deaths.
				static int nf = 0;
				static uint32 nfFrame = 0xFFFFFFFF;
				if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
					&& TheCamera.GetScreenFadeStatus() == FADE_0
					&& RagdollDriver_NewFrame(nfFrame) && ++nf == 90) {
					// REVC_KILL_NPC=driver targets the nearest ped seated as a driver
					// instead of the nearest ped at all — to test the in-vehicle guard
					// and the shot-driver ejection path against real traffic.
					bool wantDriver = false;
					if (const char *w = getenv("REVC_KILL_NPC"))
						wantDriver = (strcmp(w, "driver") == 0);
					CPed *pp = (CPed*)FindPlayerPed();
					CPed *best = nil; float bestd = 1e18f;
					if (pp) {
						int n = CPools::GetPedPool()->GetSize();
						for (int i = 0; i < n; i++) {
							CPed *p = CPools::GetPedPool()->GetSlot(i);
							if (!p || p == pp || p->DyingOrDead()) continue;
							if (wantDriver && !(p->m_pMyVehicle && p->m_pMyVehicle->IsDriver(p)))
								continue;
							float d = (p->GetPosition() - pp->GetPosition()).MagnitudeSqr();
							if (d < bestd) { bestd = d; best = p; }
						}
					}
					if (best) {
						// A driver is SHOT, not SetDie()'d. VC does not kill a driver where he
						// sits: InflictDamage hands him OBJECTIVE_LEAVE_CAR_AND_DIE and the exit
						// animation ends in SetDie, which is the path this test exists to exercise
						// — calling SetDie directly skips it and measures something else entirely.
						if (wantDriver)
							best->InflictDamage(pp, WEAPONTYPE_M4, 1000.0f, PEDPIECE_HEAD, 0);
						else
							best->SetDie();
						printf("[KillNPC] killed %s mi %d at %.1f %.1f %.1f\n",
						       wantDriver ? "driver" : "ped", best->GetModelIndex(),
						       best->GetPosition().x, best->GetPosition().y, best->GetPosition().z);
						fflush(stdout);
					} else if (wantDriver)
						printf("[KillNPC] no seated driver near the player\n"), fflush(stdout);
				}
			}
			// REVC_STAGE_CAR=<model id>[,<model id>...]: park those exact vehicles in
			// front of the player and point REVC_DEBUGCAM=car at them. KILL_DRIVER
			// stages a car too, but it takes whatever model traffic happens to be
			// driving, so two runs of a bodywork comparison photograph two different
			// cars - which is no comparison at all. No driver here: nothing about
			// paintwork needs one, and SetUpDriver is the part that can crash on a
			// model streamed by hand.
			//
			// A LIST parks a rank of them, side by side and all facing the same way,
			// which is what a bodywork sweep wants: one launch per backend covers a
			// whole batch of models instead of one, and every car in the shot met the
			// same light at the same moment. REVC_STAGE_GAP sets the spacing.
			// gRagTestVehicle is the MIDDLE one, so the orbit camera frames the rank
			// rather than its left end.
			static CVehicle *sStaged[24];
			static int sNumStaged = 0;
			if (const char *sc = getenv("REVC_STAGE_CAR")) {
				static int sf = 0;
				static uint32 sfFrame = 0xFFFFFFFF;
				int ids[24];
				int n = 0;
				for (const char *s = sc; *s && n < 24; ) {
					ids[n++] = atoi(s);
					while (*s && *s != ',') s++;
					if (*s == ',') s++;
				}
				// No per-frame re-request here. Re-requesting a model that is already
				// loaded pushes it back through the streamer's queue, and the streamer
				// then takes its RwObject away while the vehicle keeps standing there -
				// a car reduced to its blob shadow, which is the very symptom this was
				// added to cure. It made it worse: with the hold in, even a single
				// staged car stopped drawing.
				if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
					&& TheCamera.GetScreenFadeStatus() == FADE_0
					&& RagdollDriver_NewFrame(sfFrame) && ++sf == 90) {
					const char *gs = getenv("REVC_STAGE_GAP");
					float gap = gs ? (float)atof(gs) : 5.0f;
					const char *pc = getenv("REVC_STAGE_COLOUR");
					uint8 col = pc ? (uint8)atoi(pc) : 0;
					// Every model asked for FIRST, then one load, then the vehicles. Asking
					// and loading one at a time inside the loop parked a rank of six and
					// drew only the first three: the rest ended up in the world, casting
					// their blob shadows, with no bodywork - which reads exactly like a
					// renderer dropping half the batch, and is not that at all.
					for (int i = 0; i < n; i++)
						CStreaming::RequestModel(ids[i], STREAMFLAGS_DONT_REMOVE);
					CStreaming::LoadAllRequestedModels(false);
					CPed *pp = (CPed*)FindPlayerPed();
					for (int i = 0; i < n && pp; i++) {
						int cmi = ids[i];
						if (!CStreaming::HasModelLoaded(cmi)) {
							printf("[StageCar] model %d didn't stream\n", cmi);
							continue;
						}
						// The list is model IDs, and a name in it reads as 0 through
						// atoi - which is a PED model, and building a CAutomobile from
						// one walks off the end of the vehicle model store and dies in
						// GetWheelPosn. That cost an afternoon once; say what is wrong
						// instead of taking the game down with it.
						CBaseModelInfo *smi = CModelInfo::GetModelInfo(cmi);
						if (smi == nil || smi->GetModelType() != MITYPE_VEHICLE) {
							printf("[StageCar] id %d is not a vehicle model - "
							       "REVC_STAGE_CAR takes IDs, not names\n", cmi);
							continue;
						}
						// WORLD axes, not the player's forward. The heading a teleported
						// player ends up with is not the same in two runs, so a rank built
						// along his line of sight is laid out differently on each backend -
						// and the camera then photographs two different scenes, which is
						// how a 23% "difference between the backends" turned out to be a
						// difference in where everything was standing.
						//
						// The rank runs along +X AND the cars face +X, so a camera looking
						// down +Y sees a row of them broadside - the view a bodywork
						// question actually needs, where the whole flank catches the light.
						// Facing across the rank instead showed every car end on.
						//
						// The basis stays right handed: right x forward = up. Handing the
						// vectors over in the wrong order mirrors the matrix, and the
						// physics answers by flipping every car onto its roof and setting
						// it on fire - a striking way to be told a determinant is negative.
						CVector fwd(1.0f, 0.0f, 0.0f);
						CVector right(0.0f, -1.0f, 0.0f);
						// REVC_STAGE_OFFSET moves the whole rank sideways. Straight in front
						// of the player is the one place a car cannot be photographed: he
						// stands between it and a camera aimed over his shoulder, and at
						// four metres he covers a car twelve metres away completely. A
						// single staged car landed exactly there and read as "the renderer
						// dropped it".
						const char *os_ = getenv("REVC_STAGE_OFFSET");
						float off = os_ ? (float)atof(os_) : 0.0f;
						CVector pos = pp->GetPosition() + CVector(0.0f, 8.0f, 0.0f)
							+ fwd * (off + (i - (n - 1)*0.5f) * gap);
						// Same dice for every run. A vehicle picks its bolt-on parts as it is
						// built - the flatbed's load, a hotring's livery - and two runs
						// rolled different ones: the flatbed carried pipes on one backend
						// and crates on the other, and the pair measured 3.2% apart. That
						// is the fixture's randomness, not the renderer's, and it is the
						// same trap the pinned paint colour was already there to avoid.
						if (!getenv("REVC_STAGE_NOSEED")) CGeneral::SetRandomSeed(1000 + i);
						// A bike is a CBike. Building a CAutomobile from a bike model puts a
						// vehicle in the world that never draws, and the camera then orbits
						// an empty patch of road - which reads exactly like "the renderer
						// dropped it".
						CVehicle *car = CModelInfo::IsBikeModel(cmi)
							? (CVehicle*)new CBike(cmi, RANDOM_VEHICLE)
							: (CVehicle*)new CAutomobile(cmi, RANDOM_VEHICLE);
						// Same paint every run: the constructor rolls a random colour, and a
						// bodywork measurement that changes with it is measuring the dice.
						// REVC_STAGE_COLOUR picks WHICH paint, because index 0 is nearly
						// black on most models and a black car hides everything a bodywork
						// question is about - a pale one is where blown-out shading shows.
						car->m_currentColour1 = car->m_currentColour2 = col;
						bool gf = false;
						float gz = CWorld::FindGroundZFor3DCoord(pos.x, pos.y, pos.z + 2.0f, &gf);
						if (gf) pos.z = gz + car->GetHeightAboveRoad();
						car->GetForward() = fwd;
						car->GetRight() = right;
						car->GetUp() = CVector(0.0f, 0.0f, 1.0f);
						car->SetPosition(pos);
						car->SetStatus(STATUS_ABANDONED);
						car->bIsStatic = false;
						car->AutoPilot.m_nCarMission = MISSION_NONE;
						car->AutoPilot.m_nCruiseSpeed = 0;
						CWorld::Add(car);
						if (i == n/2) { extern CEntity *gRagTestVehicle; gRagTestVehicle = car; }
						sStaged[i] = car;
						sNumStaged = n;
						printf("[StageCar] mi %d at %.1f %.1f %.1f\n", cmi, pos.x, pos.y, pos.z);
					}
					fflush(stdout);
				}
				// A staged car that shows only its blob shadow can be three different
				// things - the entity gone, the model unloaded, or the entity there with
				// no RwObject - and they are indistinguishable in a screenshot. This
				// says which, every second, so the answer comes from the game rather
				// than from staring at sand.
				if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
					&& sNumStaged > 0) {
					static uint32 rpFrame = 0xFFFFFFFF;
					static int rp = 0;
					if (RagdollDriver_NewFrame(rpFrame) && ++rp % 60 == 0)
						for (int i = 0; i < sNumStaged; i++) {
							CVehicle *v = sStaged[i];
							CVector vp = v ? v->GetPosition() : CVector(0.0f, 0.0f, 0.0f);
							printf("[StageProbe] %d entity=%p model=%d loaded=%d rwobj=%p vis=%d pos %.1f %.1f %.2f\n",
								i, (void*)v, v ? v->GetModelIndex() : -1,
								v ? (int)CStreaming::HasModelLoaded(v->GetModelIndex()) : -1,
								v ? (void*)v->m_rwObject : nil,
								v ? (int)v->bIsVisible : -1, vp.x, vp.y, vp.z);
							fflush(stdout);
						}
				}
			}
			if (getenv("REVC_KILL_DRIVER")) {
				// The dead-driver case, framed and repeatable: park a car broadside in front
				// of the player, driver's door to the camera, and shoot the driver in the
				// head. REVC_KILL_NPC=driver exercises the same path against real traffic,
				// but it takes whatever car is nearest — usually one doing 40 km/h that is
				// out of shot by the time the body comes out, so nothing can be judged by eye.
				// REVC_KILL_DRIVER=bike does the same to a bike rider, whose death leaves
				// InflictDamage by a completely different route (CBike::KnockOffRider).
				static int df = 0;
				static uint32 dfFrame = 0xFFFFFFFF;
				static CVehicle *dcar = nil;
				bool wantBike = false, bikeMoving = false;
				static bool gBikeShake = getenv("REVC_BIKE_SHAKE") != nil;
				int shotDir = 0;
				if (const char *w = getenv("REVC_KILL_DRIVER")) {
					// ...:N picks the hit DIRECTION (0-3). KnockOffRider throws the rider a
					// different way for each — back off the tail, or spun off either side —
					// so one direction proves nothing about where the body ends up.
					if (const char *c = strchr(w, ':'))
						shotDir = atoi(c + 1) & 3;
					wantBike = strncmp(w, "bike", 4) == 0;
					// =bike-moving shoves it off a moment before the shot: KnockOffRider takes
					// a different branch once the bike is doing more than 0.3, and a bike
					// standing perfectly upright and still has no torque to topple it either.
					bikeMoving = strncmp(w, "bike-moving", 11) == 0;
				}
				if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
					&& TheCamera.GetScreenFadeStatus() == FADE_0
					&& RagdollDriver_NewFrame(dfFrame)) {
					df++;
					CPed *pp = (CPed*)FindPlayerPed();
					if (df == 90 && pp) {
						int cmi = -1;
						if (wantBike) {
							// Bikes are thin on the ground in traffic — stream one in rather
							// than wait for one to drive past. REVC_BIKE_MODEL=<mi> picks
							// which one: the six bikes ride on four different anim groups
							// (bikes, bikev, bikeh, biked), and the rider's pose at the
							// moment of the throw is what the ragdoll starts from — so the
							// model is a variable of this case, not a detail of the staging.
							cmi = MI_PCJ600;
							if (const char *bm = getenv("REVC_BIKE_MODEL"))
								cmi = atoi(bm);
							if (!CStreaming::HasModelLoaded(cmi)) {
								CStreaming::RequestModel(cmi, STREAMFLAGS_DONT_REMOVE);
								CStreaming::LoadAllRequestedModels(false);
							}
						} else {
							int nv = CPools::GetVehiclePool()->GetSize();
							for (int i = 0; i < nv && cmi < 0; i++) {
								CVehicle *v = CPools::GetVehiclePool()->GetSlot(i);
								// A car that is being DRIVEN, not merely one whose model is
								// streamed. CPopulation::AddPedInCar picks the occupant from the
								// car's MODEL and, for a special vehicle (ambulance, firetruck,
								// police, taxi, gang car), assumes that ped model is loaded — the
								// streamer normally guarantees it, the two arrive together.
								// Spawning such a model ourselves broke that: SetUpDriver built a
								// CEmergencyPed with no clump and CPed::SetModelIndex dereferenced
								// nil — a crash near the hospital, where traffic is ambulances. A
								// car that already carries a driver has proven its ped model.
								if (v && v->IsCar() && v->pDriver)
									cmi = v->GetModelIndex();
							}
						}
						if (cmi >= 0) {
							CVector fwd = pp->GetForward();
							CVector pos = pp->GetPosition() + fwd * 6.0f;
							CVehicle *car = wantBike ? (CVehicle*)new CBike(cmi, RANDOM_VEHICLE)
							                         : (CVehicle*)new CAutomobile(cmi, RANDOM_VEHICLE);
							bool gf = false;
							float gz = CWorld::FindGroundZFor3DCoord(pos.x, pos.y, pos.z + 2.0f, &gf);
							if (gf) pos.z = gz + car->GetHeightAboveRoad();
							// Turned so the car's LEFT (the driver's door) faces the player.
							car->GetForward() = CVector(-fwd.y, fwd.x, 0.0f);
							car->GetRight() = CVector(fwd.x, fwd.y, 0.0f);
							car->GetUp() = CVector(0.0f, 0.0f, 1.0f);
							car->SetPosition(pos);
							car->SetStatus(STATUS_PHYSICS);
							car->bIsStatic = false;
							car->AutoPilot.m_nCarMission = MISSION_NONE;
							car->AutoPilot.m_nCruiseSpeed = 0;
							CWorld::Add(car);
							car->SetUpDriver();
							// REVC_DRIVER_PED=<mi> pins WHO is riding. SetUpDriver picks the
							// occupant from the vehicle's model and the zone's ped group, so the
							// rider changes with traffic and with anything that perturbs the
							// random draw - a heavier render path is enough. Two runs then judge
							// two different bodies: mi 82 (JMOTO) ragdolls at spread 0.48 where
							// mi 29 (BMODK) reaches 0.83, and this case's verdict is a geometric
							// threshold on exactly that. Load it first: the streamer normally
							// guarantees an occupant model arrives with its vehicle, and setting
							// one by hand is precisely the case where it has not.
							if (const char *pm = getenv("REVC_DRIVER_PED")) {
								int pmi = atoi(pm);
								// Validate BEFORE requesting. Model ids are not a dense range -
								// 8, 107 and 108 do not exist in VC at all - and asking the
								// streamer for one of those takes the process down before any
								// later check can speak. The sweep lost 42 of 630 runs to this
								// and it read as an intermittent physics crash.
								CBaseModelInfo *pmInfo = pmi > 0 && pmi < MODELINFOSIZE
								        ? CModelInfo::GetModelInfo(pmi) : nil;
								if (pmInfo == nil || pmInfo->GetModelType() != MITYPE_PED) {
									printf("[KillDriver] ped model %d is not a ped - keeping the"
									       " game's own rider\n", pmi), fflush(stdout);
									pmi = -1;
								}
								if (pmi > 0 && !CStreaming::HasModelLoaded(pmi)) {
									CStreaming::RequestModel(pmi, STREAMFLAGS_DONT_REMOVE);
									CStreaming::LoadAllRequestedModels(false);
								}
								// HasModelLoaded is not enough, and the sweep proved it: 42 of 630 runs
								// died in CPed::SetModelIndex on a null clump, one in nine, looking
								// for all the world like an intermittent physics crash. The id has
								// to BE a ped and its RW object has to exist - a number in the
								// civilian range is neither guaranteed. Say so and keep whoever the
								// game seated, rather than taking the process down.
								// A ped id with no RW object after the load is a SPECIAL character
								// (the story cast, loaded by RequestSpecialModel); pinning one
								// crashes in CPed::SetModelIndex on a null clump.
								bool usable = pmi > 0 && CStreaming::HasModelLoaded(pmi)
								           && pmInfo->GetRwObject() != nil;
								if (car->pDriver && usable)
									car->pDriver->SetModelIndex(pmi);
								else if (pmi > 0)
									printf("[KillDriver] ped model %d has no model to wear"
									       " (special character?) - keeping the game's own"
									       " rider\n", pmi), fflush(stdout);
							}
							dcar = car;
							{ extern CEntity *gRagTestVehicle; gRagTestVehicle = car; }
							printf("[KillDriver] car mi %d at %.1f %.1f %.1f, driver %s mi %d\n",
							       cmi, pos.x, pos.y, pos.z, car->pDriver ? "seated" : "MISSING",
							       car->pDriver ? car->pDriver->GetModelIndex() : -1);
							fflush(stdout);
						} else {
							printf("[KillDriver] no streamed car model — nothing spawned\n");
							fflush(stdout);
						}
					}
					if (df > 90 && df <= 150 && (df % 10) == 0) {
						// The spawned rider does not always survive to the shot (a bike that
						// topples throws him off, which is its own code path); say so instead
						// of silently measuring nothing.
						CPed *d = dcar ? dcar->pDriver : nil;
						printf("[KillDriver] f%d veh %p driver %p%s\n", df, (void*)dcar, (void*)d,
						       d ? "" : " — GONE");
						if (d)
							printf("[KillDriver]   state %d health %.0f pos %.1f %.1f %.1f\n",
							       d->m_nPedState, d->m_fHealth,
							       d->GetPosition().x, d->GetPosition().y, d->GetPosition().z);
						fflush(stdout);
					}
					// Does the machine topple once its rider is gone? bBalancedByRider says it
					// should - the balance is the RIDER's - but the ragdoll owns the corpse and
					// no longer leans on it, so this reports the tilt as a number instead of
					// leaving it to the eye. up.z: 1 upright, 0 on its side, -1 upside down.
					if (dcar && df > 150 && (df % 30) == 0)
						printf("[KillDriver] f%d bike up.z %.2f speed %.2f turn %.4f static %d status %d\n",
						       df, dcar->GetUp().z, dcar->m_vecMoveSpeed.Magnitude() * 50.0f,
						       dcar->m_vecTurnSpeed.Magnitude(), (int)dcar->bIsStatic,
						       dcar->GetStatus()), fflush(stdout);
					// REVC_BIKE_SHAKE: once the corpse has settled, rock the machine and see
					// whether the body answers. The user's criterion, 2026-08-05, and a good
					// one: a corpse LYING on a bike slides off when it is shaken, a corpse
					// WEDGED in one does not, and the two look identical while nothing moves.
					//
					// A TURN ON THE SPOT rather than a slide, the user's refinement: a body
					// resting across the machine is carried sideways by the sweep, which no
					// amount of "it slid along with it" explains away, and a wedged one comes
					// round with the frame and reports zero. 180 degrees over 60 frames = 3
					// deg a frame; at the length of a bike that is about 1.5 m/s at the ends,
					// enough to shift a corpse and nowhere near Rag_MoveKinematic's 90 m/s
					// teleport guard, which would hand over no momentum at all.
					//
					// The matrix is TURNED, not rebuilt: SetRotateZ would flatten a machine
					// that has toppled, and a bike on its side is exactly a case worth testing.
					if (dcar && gBikeShake && df >= 330 && df < 390) {
						if (df == 330)
							printf("[KillDriver] shaking the bike\n"), fflush(stdout);
						CVector keep = dcar->GetPosition();
						dcar->GetMatrix().RotateZ(DEGTORAD(3.0f));
						dcar->GetMatrix().GetPosition() = keep;
						dcar->GetMatrix().UpdateRW();
						dcar->UpdateRwFrame();
					}
					if (df == 140 && bikeMoving && dcar) {
						dcar->m_vecMoveSpeed = dcar->GetForward() * 0.2f;   // ~10 m/s
						dcar->bIsStatic = false;
						printf("[KillDriver] bike rolling at %.1f m/s\n",
						       dcar->m_vecMoveSpeed.Magnitude() * 50.0f);
						fflush(stdout);
					}
					if (df == 150 && dcar && dcar->pDriver) {
						// Hold the ped: a fatal hit on a BIKE rider knocks him off inside
						// InflictDamage (CBike::KnockOffRider), so pDriver is nil on return.
						CPed *victim = dcar->pDriver;
						victim->InflictDamage(pp, WEAPONTYPE_M4, 1000.0f, PEDPIECE_HEAD, (uint8)shotDir);
						printf("[KillDriver] shot the driver, mi %d dir %d — seat now %s\n",
						       victim->GetModelIndex(), shotDir, dcar->pDriver ? "still taken" : "empty");
						fflush(stdout);
						// Frame the burst on the SHOT. REVC_DEBUGSHOT starts counting from the
						// first dead ped anywhere, which in traffic is somebody else entirely
						// and runs out before this driver leaves the car.
						{ extern int gRagShotBurst; gRagShotBurst = 150; }   // 5s, enough to see the bike topple or not
					}
				}
			}
			if (const char *tod = getenv("REVC_TIME")) {
				// Pin the game clock, e.g. REVC_TIME=13 or REVC_TIME=18:30. Graphics work
				// lives or dies on the sun's angle, and letting the clock run means two runs
				// of the same scene are never comparable. Re-applied every frame, since
				// CClock::Update advances it again.
				if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded) {
					int h = 12, m = 0;
					sscanf(tod, "%d:%d", &h, &m);
					CClock::SetGameClock((uint8)h, (uint8)m);
				}
			}
			if (const char *wx = getenv("REVC_WEATHER")) {
				// Pin the weather, e.g. REVC_WEATHER=2 for rain (0 sunny, 1 cloudy,
				// 2 rainy, 3 foggy). Same reason as REVC_TIME: a lighting run has to
				// be repeatable, and rain is otherwise something you wait for.
				// Clamped: a stray value would index the [NUMWEATHERS] timecycle
				// tables out of bounds every frame.
				int16 w = (int16)atoi(wx);
				if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
					&& w >= WEATHER_SUNNY && w < WEATHER_TOTAL)
					CWeather::ForceWeatherNow(w);
			}
			if (getenv("REVC_STATIC")) {
				// Empty the streets and keep them empty. Two backends never load in the
				// same number of frames, so their traffic and pedestrians have diverged
				// before the first frame is drawn - and a comparison of two crowds
				// measures the crowd, not the renderer. What is left is what the A/B is
				// actually about: the world, the player, the HUD.
				if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded) {
					CCarCtrl::CarDensityMultiplier = 0.0f;
					CPopulation::PedDensityMultiplier = 0.0f;
					// The sweep runs every frame, so it also deletes whatever the fixture
					// itself parked: the staged vehicles vanished the frame after they
					// appeared, and REVC_DEBUGCAM=car then orbited a dangling target over
					// empty ground - which reads exactly like "the renderer dropped them",
					// and cost most of a session to tell apart. The densities above are
					// what keep the streets empty; this only clears what was already there.
					if (!getenv("REVC_STAGE_CAR") && !getenv("REVC_KILL_DRIVER"))
						CWorld::ClearExcitingStuffFromArea(FindPlayerCoors(), 1000.0f, true);
				}
			}
			// REVC_TOUR=x,y,z;x,y,z;... moves the player to the next stop every
			// REVC_TOUR_EVERY seconds (default 60). A soak that stands in one place
			// sees a dozen vehicle models and a single district; the streamer only
			// churns when the player travels, and it was streaming churn that filled
			// the descriptor table and turned chrome white. The stops come from the
			// median object position of each map file, so every one of them is inside
			// the district it names rather than guessed off a screenshot.
			if (const char *tour = getenv("REVC_TOUR")) {
				static uint32 nextAt = 0;
				static int stop = 0;
				static uint32 tFrame = 0xFFFFFFFF;
				int every = getenv("REVC_TOUR_EVERY") ? atoi(getenv("REVC_TOUR_EVERY")) : 60;
				if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
					&& TheCamera.GetScreenFadeStatus() == FADE_0
					&& RagdollDriver_NewFrame(tFrame)
					&& CTimer::GetTimeInMilliseconds() >= nextAt) {
					nextAt = CTimer::GetTimeInMilliseconds() + (uint32)Max(every, 1)*1000;
					const char *sp = tour;
					for (int i = 0; i < stop && sp; i++) {
						sp = strchr(sp, ';');
						if (sp) sp++;
					}
					if (sp == nil || *sp == '\0') { stop = 0; sp = tour; }
					float tx, ty, tz;
					int got = sscanf(sp, "%f,%f,%f", &tx, &ty, &tz);
					CPed *tp = FindPlayerPed();
					if (got >= 2 && tp) {
						CVector v(tx, ty, 0.0f);
						CStreaming::LoadScene(v);
						CStreaming::LoadSceneCollision(v);
						v.z = (got >= 3 ? tz : CWorld::FindGroundZForCoord(tx, ty))
							+ tp->GetDistanceFromCentreOfMassToBaseOfModel();
						tp->Teleport(v);
						printf("[Tour] stop %d at %.0f %.0f %.1f\n", stop, v.x, v.y, v.z);
						fflush(stdout);
					}
					stop++;
				}
			}
			if (getenv("REVC_NO_POLICE")) {
				// Keep the law out of a test run. A wanted level turns a ragdoll session into a
				// firefight: cop corpses, cop cars ramming the bodies, and the player dying —
				// none of which is what the run is measuring. Re-applied every frame because a
				// fresh crime raises the level again (Garages.cpp uses the same flag).
				static uint32 npFrame = 0xFFFFFFFF;
				if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
					&& RagdollDriver_NewFrame(npFrame)) {
					CPlayerPed *pp = FindPlayerPed();
					if (pp && pp->m_pWanted) {
						pp->m_pWanted->m_bIgnoredByCops = true;
						if (pp->m_pWanted->GetWantedLevel() > 0) {
							pp->m_pWanted->SetWantedLevel(0);
							pp->m_pWanted->ClearQdCrimes();
						}
					}
				}
			}
			if (getenv("REVC_PROBE_BONES")) {
				// Audit every ped model in the pool: which of the ragdoll's bone tags does
				// its skeleton actually have? A missing one tears the mesh at that bone.
				static int af = 0;
				if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
					&& TheCamera.GetScreenFadeStatus() == FADE_0 && (af++ % 60) == 0) {
					extern void RagdollDriver_AuditBones(CPed *ped);
					int n = CPools::GetPedPool()->GetSize();
					for (int i = 0; i < n; i++) {
						CPed *p = CPools::GetPedPool()->GetSlot(i);
						if (p) RagdollDriver_AuditBones(p);
					}
				}
			}
			if (getenv("REVC_PROBE_GROUND")) {
				// Print the ground height on a grid around the player: a kerb/step shows
				// up as a z jump between neighbouring cells, which is how you find one to
				// aim REVC_SPAWN_AT at.
				//
				// It waits longer than REVC_TELEPORT does on purpose. Collision is streamed,
				// so this only sees what is loaded AROUND THE PLAYER - firing it before the
				// teleport probed the save spot instead, and firing it anywhere far away
				// answers -99 for every cell. Both read as a perfectly plausible map, which
				// is how a whole afternoon of water sites came back as fiction.
				static bool probed = false;
				static uint32 pf = 0, pfFrame = 0xFFFFFFFF;
				if (!probed && gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
					&& TheCamera.GetScreenFadeStatus() == FADE_0
					&& RagdollDriver_NewFrame(pfFrame) && ++pf > 90) {
					probed = true;
					CVector p = FindPlayerCoors();
					if (const char *at = getenv("REVC_PROBE_AT")) {
						float ax = 0, ay = 0;
						if (sscanf(at, "%f,%f", &ax, &ay) == 2) { p.x = ax; p.y = ay; }
					}
					printf("[Probe] centre %.1f %.1f %.1f\n", p.x, p.y, p.z);
					float st = (float)atof(getenv("REVC_PROBE_GROUND"));
					if (st <= 0.0f) st = 1.0f;
					for (int iy = -12; iy <= 12; iy++) {
						printf("[Probe] y%+06.1f:", iy * st);
						for (int ix = -12; ix <= 12; ix++) {
							bool f = false;
							float g = CWorld::FindGroundZFor3DCoord(p.x + ix * st, p.y + iy * st, p.z + 20.0f, &f);
							float wz;
							bool water = CWaterLevel::GetWaterLevelNoWaves(p.x + ix * st, p.y + iy * st, p.z, &wz);
							// "~" marks water, else the ground height. A cell only counts as
							// water where the surface is ABOVE the ground: the game reports a
							// water level across a whole rectangle regardless of terrain, so
							// showing it in preference to the ground painted dry beach as
							// water and sent the buoyancy scenarios onto sand.
							if (water && (!f || wz > g)) printf(" ~%4.1f", wz);
							else printf(" %5.2f", f ? g : -99.0f);
						}
						printf("\n");
					}
					fflush(stdout);
				}
			}
			// REVC_TELEPORT=x,y moves the PLAYER there (streaming the area in
			// first) before anything spawns, so a scenario can run anywhere
			// without a save made on the spot. Standalone block: it used to live
			// inside REVC_SPAWN_KILL's, where it silently did nothing for any
			// run that wasn't a spawn-kill one - the water-reflection probe
			// measured Ocean Beach for exactly that reason. Moving only the
			// spawn ring with REVC_SPAWN_AT is not enough: peds placed far from
			// the player are never instanced, so m_rwObject stays null and the
			// first death segfaults in CPed::SetDie -> ClearAll ->
			// ClearPointGunAt -> CEntity::GetClump.
#if defined(CUTSCENE_HANDS) && defined(REVC_DEVTOOLS)
			// REVC_CUTSCENE=<name>: play a cutscene with its actors the way the
			// script would (load special models, LoadCutsceneData, create the
			// objects, set each one's anim, start) - the only way to look at the
			// cutscene hands without playing a mission. The cast comes from
			// cutscenehands.xml, which lists exactly who is in each cutscene.
			if (const char *csName = getenv("REVC_CUTSCENE")) {
				static bool started = false;
				static uint32 cf = 0, cfFrame = 0xFFFFFFFF;
				if (!started && gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
					&& TheCamera.GetScreenFadeStatus() == FADE_0
					&& RagdollDriver_NewFrame(cfFrame) && ++cf > 90) {
					started = true;
					CCutsceneHands::BeginCutscene(csName);	// for the cast list
					int32 n = Min(CCutsceneHands::GetNumCharacters(), MI_SPECIAL21 - MI_SPECIAL01 + 1);
					for (int32 i = 0; i < n; i++)
						CStreaming::RequestSpecialModel(MI_SPECIAL01 + i,
							CCutsceneHands::GetCharacterName(i),
							STREAMFLAGS_DEPENDENCY | STREAMFLAGS_SCRIPTOWNED);
					CStreaming::LoadAllRequestedModels(false);
					// Without this the actors materialise at the world origin, which is
					// out at sea - the camera framed water and the cast was never in a
					// shot. The script does this per cutscene; here the player's own
					// spot is as good as any, and it is where the camera already looks.
					CVector csAt = FindPlayerCoors();
					csAt.x += 4.0f;		// beside the player, not inside him
					CCutsceneMgr::SetCutsceneOffset(csAt);
					printf("[Cutscene] cast at %.2f %.2f %.2f\n", csAt.x, csAt.y, csAt.z);
					CCutsceneMgr::LoadCutsceneData(csName);
					for (int32 i = 0; i < n; i++) {
						const char *who = CCutsceneHands::GetCharacterName(i);
						if (CModelInfo::GetModelInfo(MI_SPECIAL01 + i)->GetRwObject() == nil) {
							printf("[Cutscene] %s didn't load\n", who);
							continue;
						}
						CCutsceneObject *obj = CCutsceneMgr::CreateCutsceneObject(MI_SPECIAL01 + i);
						CCutsceneMgr::SetCutsceneAnim(who, obj);
					}
					// The actors are only entities once this has run: it is what does
					// CWorld::Add and sets ms_running. Without it they were created,
					// given anims, and never drawn - the fixture reported five actors
					// and photographed an empty field. WITH it the staged cutscene
					// segfaults, because the script normally sets up more than this
					// hook does (the camera spline, the attachments), so it is opt-in
					// rather than on: a fixture that crashes is worse than one that
					// only traces.
					if(getenv("REVC_CUTSCENE_START"))
						CCutsceneMgr::SetupCutsceneToStart();
					CCutsceneMgr::ms_cutsceneLoadStatus = 1;
					printf("[Cutscene] started '%s' with %d actors\n", csName, n);
					fflush(stdout);
				}
			}
#endif
			if (getenv("REVC_TELEPORT")) {
				static bool teleported = false;
				static uint32 tf = 0, tfFrame = 0xFFFFFFFF;
				if (!teleported && gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
					&& TheCamera.GetScreenFadeStatus() == FADE_0
					&& RagdollDriver_NewFrame(tfFrame) && ++tf > 60) {
					teleported = true;
					const char *tp = getenv("REVC_TELEPORT");
					CPed *tpp = (CPed*)FindPlayerPed();
					float tx = 0.0f, ty = 0.0f, tnz = 0.0f;
					bool named = false;
					// A NAME instead of x,y is looked up in the console's own
					// neo/TeleportLocations.txt - Rockstar's debug table, "name x / y / z",
					// blanks and slashes ignored by its own parser and by this one. Nothing
					// is copied into the repo: the file comes with the disc data, and
					// without it only numbers work. Better test sites than coordinates
					// guessed off path nodes, which have put the camera inside a hedge and
					// a staged car in the sea.
					if (tp && sscanf(tp, "%f,%f", &tx, &ty) != 2) {
						FILE *f = fopen("neo/TeleportLocations.txt", "r");
						char line[128];
						while (f && fgets(line, sizeof(line), f)) {
							if (line[0] == '#')
								continue;
							char nm[64];
							float lx, ly, lz;
							for (char *c = line; *c; c++)
								if (*c == '/') *c = ' ';
							if (sscanf(line, "%63s %f %f %f", nm, &lx, &ly, &lz) == 4
								&& strcasecmp(nm, tp) == 0) {
								tx = lx; ty = ly; tnz = lz; named = true;
								break;
							}
						}
						if (f) fclose(f);
						printf("[Teleport] '%s' %s\n", tp,
						       named ? "found in neo/TeleportLocations.txt" : "is not a coordinate and was not found");
						fflush(stdout);
					}
					if (tp && tpp && (named || sscanf(tp, "%f,%f", &tx, &ty) == 2)) {
						CVector v(tx, ty, 0.0f);
						CStreaming::LoadScene(v);
						CStreaming::LoadSceneCollision(v);
						// REVC_TELEPORT_Z pins the height instead of snapping to the
						// ground — FindGroundZForCoord returns the *highest* surface, so
						// on a multi-level spot (a hotel with a roof over its lobby) the
						// auto height lands on the roof. Give an explicit z to reach an
						// interior or a specific floor.
						if (const char *tz = getenv("REVC_TELEPORT_Z"))
							v.z = (float)atof(tz);
						else if (named)
							v.z = tnz + tpp->GetDistanceFromCentreOfMassToBaseOfModel();
						else
							v.z = CWorld::FindGroundZForCoord(tx, ty)
								+ tpp->GetDistanceFromCentreOfMassToBaseOfModel();
						tpp->Teleport(v);
						// Face the player toward the spawn point, and snap the follow
						// camera behind him. The ped render is culled by the GAME
						// camera's frustum (SetupEntityVisibility -> GetIsOnScreen),
						// not the debug camera's — so a spawn ring that ends up behind
						// the save's heading is never rendered, never gets a bone pose,
						// and never ragdolls. The water scenario measured ZERO ragdolls
						// for exactly this: its sea spawn sat east, the save faced west.
						if (const char *at = getenv("REVC_SPAWN_AT")) {
							float ax, ay;
							if (sscanf(at, "%f,%f", &ax, &ay) == 2) {
								float heading = Atan2(-(ax - v.x), ay - v.y);
								tpp->m_fRotationCur = tpp->m_fRotationDest = heading;
								tpp->SetOrientation(0.0f, 0.0f, heading);
								TheCamera.SetCameraDirectlyBehindForFollowPed_CamOnAString();
							}
						}
						printf("[SpawnKill] teleported player to %.1f %.1f %.1f\n",
						       v.x, v.y, v.z);
						fflush(stdout);
						// REVC_GIVE_WEAPON=<eWeaponType> arms the player - the
						// weapon-shadow check needs a ped holding something.
						// The model must be streamed first or GiveWeapon arms
						// an invisible hand (26 = M4, a long silhouette).
						if (const char *w = getenv("REVC_GIVE_WEAPON")) {
							eWeaponType wt = (eWeaponType)atoi(w);
							int mi = CWeaponInfo::GetWeaponInfo(wt)->m_nModelId;
							if (mi > 0) {
								CStreaming::RequestModel(mi, STREAMFLAGS_DONT_REMOVE);
								CStreaming::LoadAllRequestedModels(false);
							}
							tpp->GiveWeapon(wt, 500);
							tpp->SetCurrentWeapon(wt);
						}
					}
				}
			}
			if (getenv("REVC_SPAWN_KILL")) {
				// Spawn a ring of test NPCs around the player and kill them, so one run
				// shows the ragdoll settling from several headings at once. Model comes
				// from a civilian already walking around (guaranteed streamed, and never
				// the player's mi=0, which makes the game reload when killed).
				// Array cap; REVC_SPAWN_COUNT (default 4) picks how many actually spawn —
				// up to this max, e.g. 20 to exceed the ragdoll limit and watch eviction.
				enum { kNumTest = 96 };   // up to the 1:1 ragdoll cap for max-density perf tests
				int nTest = 4;
				if (const char *nc = getenv("REVC_SPAWN_COUNT")) {
					nTest = atoi(nc);
					if (nTest < 1) nTest = 1;
					if (nTest > kNumTest) nTest = kNumTest;
				}
				static CVehicle *testCar = nil;
					static CVector testCarVel(0.0f, 0.0f, 0.0f);
				static int sf = 0, spawnedAt = -1;
				static uint32 sfFrame = 0xFFFFFFFF;
				static CPed *npc[kNumTest] = { nil };
				if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
					&& TheCamera.GetScreenFadeStatus() == FADE_0
					&& RagdollDriver_NewFrame(sfFrame)) {
					sf++;
					// The teleport (REVC_TELEPORT) has its own block above; its
					// 60-frame delay still runs before this block's 120-frame one.
					// Keep looking until a civilian model turns up: how long the
					// population takes to stream in varies per run, so a one-shot check
					// on a fixed frame misses it and the run spawns nothing.
					if (spawnedAt < 0 && sf > 120) {
						CPed *pp = (CPed*)FindPlayerPed();
						int mi = -1;
						int n = CPools::GetPedPool()->GetSize();
						for (int i = 0; i < n && mi < 0; i++) {
							CPed *p = CPools::GetPedPool()->GetSlot(i);
							if (p && p != pp && p->GetModelIndex() != 0 && !p->DyingOrDead()
								&& (p->m_nPedType == PEDTYPE_CIVMALE || p->m_nPedType == PEDTYPE_CIVFEMALE))
								mi = p->GetModelIndex();
						}
						// Nobody about to borrow a model from. An empty stretch of beach is
						// a better ragdoll site than a busy street — open ground, and water
						// for the buoyancy path — so don't depend on the ambient population:
						// stream the game's own default civilian, the one CPopulation::AddPed
						// falls back to.
						if (mi < 0) {
							static bool requested = false;
							if (!requested) {
								CStreaming::RequestModel(MI_MALE01, STREAMFLAGS_DONT_REMOVE);
								CStreaming::LoadAllRequestedModels(true);
								requested = true;
								printf("[SpawnKill] no civilian nearby — streaming MI_MALE01 (%d)\n", MI_MALE01);
								fflush(stdout);
							}
							if (CStreaming::HasModelLoaded(MI_MALE01))
								mi = MI_MALE01;
						}
						// REVC_SPAWN_AT=x,y drops the ring there instead of in front of
						// the player — for aiming a run at a specific bit of geometry
						// (the kerb) without having to walk the save there.
						CVector base = pp ? pp->GetPosition() + pp->GetForward() * 4.0f : CVector(0,0,0);
						CVector side = pp ? pp->GetRight() : CVector(1,0,0);
						// With a fixed heading the peds all run the same way, so spread
						// them along their own right (CMatrix::SetRotateZOnly: right =
						// (cos,sin,0), forward = (-sin,cos,0)) — i.e. abreast, so they
						// all reach a wall ahead at the same time.
						if (const char *hd = getenv("REVC_SPAWN_HEADING")) {
							float a = DEGTORAD((float)atof(hd));
							side = CVector(Cos(a), Sin(a), 0.0f);
						}
						if (const char *at = getenv("REVC_SPAWN_AT")) {
							float ax = 0, ay = 0;
							if (sscanf(at, "%f,%f", &ax, &ay) == 2) { base.x = ax; base.y = ay; }
						}
						if (pp && mi >= 0) {
							for (int i = 0; i < nTest; i++) {
								// In an arc IN FRONT of the player, spread sideways: the
								// normal game camera has to see them (overriding the RW
								// camera doesn't render peds — the render list is built
								// for the real one), so a full ring would put half behind.
								float ang = (i - 1.5f) * DEGTORAD(40.0f);   // also their heading: each falls a different way
								if (const char *hd = getenv("REVC_SPAWN_HEADING"))
									ang = DEGTORAD((float)atof(hd));   // all face the same way (into a wall)
								float centre = (nTest - 1) * 0.5f;   // spread the row about its middle, any count
								// 1.3m apart put them within each other's reach: a body
								// travels 2-4m between being shot and settling, so two
								// of the four reliably ended up in the same spot, one
								// lying across the other. REVC_SPAWN_SPREAD overrides.
								float spread = 4.0f;
								if (const char *sp = getenv("REVC_SPAWN_SPREAD"))
									spread = (float)atof(sp);
								CVector pos;
								if (getenv("REVC_SPAWN_GRID")) {
									// REVC_SPAWN_GRID: a compact square grid in front of the player
									// (extends forward + sideways) instead of a wide row, so a large
									// count stays inside the game camera's frustum and actually renders
									// (only rendered peds ragdoll). For max-density perf measurement.
									int cols = 1;
									while (cols * cols < nTest) cols++;   // ceil(sqrt(nTest))
									int col = i % cols, row = i / cols;
									CVector fwd = pp->GetForward();
									pos = base + side * ((col - (cols - 1) * 0.5f) * spread) + fwd * (row * spread);
								} else {
									pos = base + side * ((i - centre) * spread);
								}
								bool found = false;
								float gz = CWorld::FindGroundZFor3DCoord(pos.x, pos.y, pos.z + 1.0f, &found);
								if (found) pos.z = gz + 1.0f;
								npc[i] = new CCivilianPed(PEDTYPE_CIVMALE, mi);
								npc[i]->SetPosition(pos.x, pos.y, pos.z);
								npc[i]->SetOrientation(0.0f, 0.0f, ang);   // each faces a different way
								CWorld::Add(npc[i]);
							}
							spawnedAt = sf;
							printf("[SpawnKill] spawned %d peds, model %d at frame %d; player at %.1f %.1f %.1f\n",
							       nTest, mi, sf, pp->GetPosition().x, pp->GetPosition().y, pp->GetPosition().z);
							for (int i = 0; i < nTest; i++)
								printf("[SpawnKill]   ped %d at %.1f %.1f %.1f\n", i,
								       npc[i]->GetPosition().x, npc[i]->GetPosition().y, npc[i]->GetPosition().z);
							fflush(stdout);
						} else if (sf == 600) {
							printf("[SpawnKill] no streamed civilian model after 600 frames — nothing spawned\n");
							fflush(stdout);
						}
					}
					// REVC_SPAWN_CAR=<speed>: drive a car through the corpses, to test the
					// M5 kinematic vehicle proxies. Spawned behind the peds, aimed along
					// their heading, and shoved — VC's own physics drives it from there.
					if (spawnedAt > 0 && sf == spawnedAt + 100) {
						if (const char *cs = getenv("REVC_SPAWN_CAR")) {
							int cmi = -1;
							int nv = CPools::GetVehiclePool()->GetSize();
							for (int i = 0; i < nv && cmi < 0; i++) {
								CVehicle *v = CPools::GetVehiclePool()->GetSlot(i);
								if (v && v->IsCar())
									cmi = v->GetModelIndex();   // a model that's streamed for sure
							}
							// (No driver here, so this one may take any streamed car — unlike
							// KILL_DRIVER above, which needs the model's OCCUPANT to be loaded too.)
							CPed *pp0 = (CPed*)FindPlayerPed();
							if (cmi >= 0 && pp0) {
								// Direction the car TRAVELS. Default: straight back at the
								// player, so it ploughs through the ring (which is in front
								// of him) first — spawning it behind him would run him over
								// on the way in.
								CVector fwd = pp0->GetForward() * -1.0f;
								if (const char *hd = getenv("REVC_SPAWN_HEADING")) {
									float a = DEGTORAD((float)atof(hd));
									fwd = CVector(-Sin(a), Cos(a), 0.0f);
								}
								fwd.z = 0.0f;
								fwd.Normalise();
								CVector base2 = pp0->GetPosition() + pp0->GetForward() * 4.0f;
								if (const char *at = getenv("REVC_SPAWN_AT")) {
									float ax = 0, ay = 0;
									if (sscanf(at, "%f,%f", &ax, &ay) == 2) { base2.x = ax; base2.y = ay; }
								}
								CVector pos = base2 - fwd * 14.0f;
								CVehicle *car = new CAutomobile(cmi, RANDOM_VEHICLE);
								bool gf = false;
								float gz = CWorld::FindGroundZFor3DCoord(pos.x, pos.y, pos.z + 2.0f, &gf);
								if (gf) pos.z = gz + car->GetHeightAboveRoad();
								car->GetForward() = fwd;
								car->GetRight() = CVector(fwd.y, -fwd.x, 0.0f);
								car->GetUp() = CVector(0.0f, 0.0f, 1.0f);
								car->SetPosition(pos);
								car->SetStatus(STATUS_PHYSICS);
								// Without this VC skips the car in physics entirely and
								// wipes the velocity on the spot (CCarGenerator does the
								// same when it spawns one).
								car->bIsStatic = false;
								car->bEngineOn = true;
								CWorld::Add(car);
								car->m_vecMoveSpeed = fwd * (float)atof(cs);
								testCarVel = fwd * (float)atof(cs);
								printf("[SpawnKill] car mi %d at %.1f %.1f %.1f -> %s\n",
								       cmi, pos.x, pos.y, pos.z, cs);
								fflush(stdout);
								testCar = car;
							} else {
								printf("[SpawnKill] no streamed car model — no car spawned\n");
								fflush(stdout);
							}
						}
					}
					// REVC_SPAWN_RUNANIM: play the run animation on the test peds a second before
					// they are killed, so their BONES are genuinely moving when the ragdoll spawns.
					// A freshly spawned ped just stands in its idle anim, where the per-bone limb
					// velocity measures ~0.05 m/s — enough to prove the path runs, not enough to
					// prove it carries anything. REVC_SPAWN_PUSH fakes the body's translation but
					// cannot fake the limbs; only a real anim can. This is the harness's only way
					// to make a ped die mid-stride.
					//
					// Started only 8 frames before the kill, and blended in fast, because the run
					// anim also MOVES the ped: given a second of it the whole group sprints 6m and
					// dies outside the debug camera, where nothing ragdolls at all (the off-screen
					// trap). 8 frames is ~1m of travel and still 3-4 measured frames of stride.
					if (spawnedAt > 0 && sf == spawnedAt + 82 && getenv("REVC_SPAWN_RUNANIM")) {
						for (int i = 0; i < kNumTest; i++)
							if (npc[i] && npc[i]->GetClump())
								CAnimManager::BlendAnimation(npc[i]->GetClump(), ASSOCGRP_STD, ANIM_STD_RUN, 8.0f);
						printf("[SpawnKill] run anim blended on the test peds\n");
						fflush(stdout);
					}
					if (spawnedAt > 0 && sf == spawnedAt + 90) {   // by now the models have streamed in
						// REVC_SPAWN_FALL: knock the peds down ALIVE (SetFall) instead of killing
						// them (SetDie), to exercise M10 — a living-ped ragdoll that must hand the
						// body back to the get-up animation on the game's own m_getUpTimer. With
						// REVC_RAGREPORT the live count rises on the knockdown and drops again as
						// each one stands up; a ped left ragdolling forever means the release broke.
						bool fall = getenv("REVC_SPAWN_FALL") != nullptr;
						for (int i = 0; i < kNumTest; i++)
							if (npc[i]) {
								// Half the peds die running: a corpse dropping from a dead
								// standstill is the rarest real death and the least
								// informative — it just buckles straight down.
								const char *push = getenv("REVC_SPAWN_PUSH");
								if (push)
									npc[i]->m_vecMoveSpeed = npc[i]->GetForward() * (float)atof(push);
								else if (i & 1)
									npc[i]->m_vecMoveSpeed = npc[i]->GetForward() * 0.12f;   // ~6 m/s
								if (fall)
									npc[i]->SetFall(1000, ANIM_STD_HIGHIMPACT_BACK, true);
								else
									npc[i]->SetDie();
							}
						gSpawnKillFired = true;   // start the shot sequence on the fall itself
					}
					if (testCar) {
						// VC brakes a driverless car to a stop within a few frames (0.30 ->
						// 0.02, 0.4m travelled), so it never reaches the bodies. Hold its
						// speed until it has ploughed through them.
						if (sf < spawnedAt + 250) {
							testCar->m_vecMoveSpeed.x = testCarVel.x;
							testCar->m_vecMoveSpeed.y = testCarVel.y;
						}
					}
					if (testCar && sf % 15 == 0) {
						printf("[SpawnCar] t+%d pos %.1f %.1f %.1f speed %.3f %.3f %.3f static %d status %d\n",
						       sf - spawnedAt, testCar->GetPosition().x, testCar->GetPosition().y,
						       testCar->GetPosition().z, testCar->m_vecMoveSpeed.x, testCar->m_vecMoveSpeed.y,
						       testCar->m_vecMoveSpeed.z, (int)testCar->bIsStatic, testCar->GetStatus());
						fflush(stdout);
					}
					// REVC_SPAWN_REVIVE: bring the corpses back the way a paramedic does
					// (EmergencyPed.cpp's CPR), to check the ragdoll lets go of them.
					if (getenv("REVC_SPAWN_REVIVE") && spawnedAt > 0 && sf == spawnedAt + 240) {
						for (int i = 0; i < kNumTest; i++) {
							if (!npc[i] || !npc[i]->DyingOrDead()) continue;
							npc[i]->m_fHealth = 100.0f;
							npc[i]->SetPedState(PED_NONE);
							npc[i]->m_nLastPedState = PED_WANDER_PATH;
							npc[i]->SetGetUp();
							npc[i]->bUsesCollision = true;
							npc[i]->SetMoveState(PEDMOVE_WALK);
							npc[i]->RestartNonPartialAnims();
							npc[i]->bIsPedDieAnimPlaying = false;
							printf("[Revive] ped %d revived, state %d\n", i, npc[i]->m_nPedState);
						}
						fflush(stdout);
					}
					// REVC_RAGDOLL_KICK: once the corpses have settled, shove each one
					// straight up + sideways, to test the impulse path (M9) without a
					// weapon. The position log then shows them jump.
					if (getenv("REVC_RAGDOLL_KICK") && spawnedAt > 0 && sf == spawnedAt + 300) {
						extern void RagdollDriver_Impulse(CPed*, const CVector&, const CVector&, float, int);
						float kf = (float)atof(getenv("REVC_RAGDOLL_KICK"));
						if (kf <= 0.0f) kf = 60.0f;   // strong + mostly sideways so the rest spot shifts
						for (int i = 0; i < kNumTest; i++) {
							if (!npc[i] || !npc[i]->DyingOrDead()) continue;
							CVector at = npc[i]->GetPosition();
							RagdollDriver_Impulse(npc[i], at, CVector(1.0f, 0.0f, 0.3f), kf, 0);
						}
					}
					// REVC_SPAWN_BLAST: once the corpses have SETTLED (asleep — the bug
					// condition), fire a real grenade explosion at the group centre. Routes
					// through CWorld::TriggerExplosion -> RagdollDriver_Blast, i.e. the true
					// game path. A working blast wakes the sleeping bodies and flails them;
					// the old uniform-velocity bug slid them off rigidly in the lying pose.
					if (getenv("REVC_SPAWN_BLAST") && spawnedAt > 0 && sf == spawnedAt + 150) {
						CVector c(0, 0, 0);
						int nAlive = 0;
						for (int i = 0; i < kNumTest; i++)
							if (npc[i] && npc[i]->DyingOrDead()) { c += npc[i]->GetPosition(); nAlive++; }
						if (nAlive > 0) {
							c /= (float)nAlive;
							printf("[SpawnBlast] grenade at %.1f %.1f %.1f over %d corpses\n", c.x, c.y, c.z, nAlive);
							fflush(stdout);
							CExplosion::AddExplosion(nil, nil, EXPLOSION_GRENADE, c, 0);
						}
					}
					// The game eventually removes a corpse, and the ped pool then hands
					// that slot to the next civilian it spawns — so npc[i] silently comes
					// to point at a live stranger walking past. Reading it is a
					// use-after-free, and it reads plausibly: a settled corpse appears to
					// stand up and stroll 40m away. A ped that was dead and is suddenly
					// not is always the slot being recycled, never a revival, so drop it.
					// --- M10 living-ragdoll stress hooks (only meaningful with REVC_SPAWN_FALL) ---
					// FALL_KILL: kill the peds MID-fall (still ragdolling alive) to check the
					// living->dead ragdoll transition is seamless: a car knocks a ped down, then it
					// is shot/run over. The existing ragdoll must continue as the death ragdoll
					// (SetDie's RagdollDriver_Start finds the state and no-ops) and it must STAY down.
					if (getenv("REVC_SPAWN_FALL_KILL") && spawnedAt > 0 && sf == spawnedAt + 140) {
						for (int i = 0; i < kNumTest; i++)
							if (npc[i] && !npc[i]->DyingOrDead()) {
								printf("[FallKill] ped %d killed mid-fall, state %d\n", i, npc[i]->m_nPedState);
								npc[i]->SetDie();
							}
						fflush(stdout);
					}
					// FALL_KICK: shove the peds MID-fall, while a LIVING ragdoll, to prove M9's
					// impulse path reaches a living knockdown (weapon reactions on the living
					// "fall out of M10 + M9"). RagdollDriver_Impulse no-ops without a ragdoll.
					if (getenv("REVC_SPAWN_FALL_KICK") && spawnedAt > 0 && sf == spawnedAt + 120) {
						extern void RagdollDriver_Impulse(CPed*, const CVector&, const CVector&, float, int);
						float kf = (float)atof(getenv("REVC_SPAWN_FALL_KICK"));
						if (kf <= 0.0f) kf = 50.0f;
						for (int i = 0; i < kNumTest; i++)
							if (npc[i]) {
								printf("[FallKick] ped %d shove mid-fall, state %d\n", i, npc[i]->m_nPedState);
								RagdollDriver_Impulse(npc[i], npc[i]->GetPosition(), CVector(1.0f, 0.0f, 0.3f), kf, 0);
							}
						fflush(stdout);
					}
					// FALL_REPEAT: knock the peds down AGAIN once up, to check a second ragdoll
					// cycle spawns cleanly (state fully released the first time round).
					if (getenv("REVC_SPAWN_FALL_REPEAT") && spawnedAt > 0 && sf == spawnedAt + 400) {
						for (int i = 0; i < kNumTest; i++)
							if (npc[i] && !npc[i]->DyingOrDead() && npc[i]->m_nPedState != PED_FALL) {
								printf("[FallRepeat] ped %d knocked down again, state %d\n", i, npc[i]->m_nPedState);
								npc[i]->SetFall(1000, ANIM_STD_HIGHIMPACT_BACK, true);
							}
						fflush(stdout);
					}
					static bool wasDead[kNumTest] = { false };
					if (spawnedAt > 0 && sf > spawnedAt && (sf - spawnedAt) % 30 == 0)
						for (int i = 0; i < kNumTest; i++)
							if (npc[i]) {
								bool dead = npc[i]->DyingOrDead();
								if (wasDead[i] && !dead) {
									printf("[SpawnKill] t+%d ped %d: pool slot recycled, dropped\n",
									       sf - spawnedAt, i);
									npc[i] = nil;
									continue;
								}
								if (dead) wasDead[i] = true;
								printf("[SpawnKill] t+%d ped %d pos %.1f %.1f %.1f dead=%d state=%d vis=%d onscr=%d\n",
								       sf - spawnedAt, i, npc[i]->GetPosition().x, npc[i]->GetPosition().y,
								       npc[i]->GetPosition().z, dead, npc[i]->m_nPedState,
								       (int)npc[i]->bIsVisible, (int)npc[i]->GetIsOnScreen());
							}
				}
			}
			if (getenv("REVC_SHOTBURST")) {
				// A shot armed gRagShotBurst (RagdollDriver_Impulse). Grab ONE screenshot per frame
				// while it counts down, so shot_0.. cover the ped's reaction densely (unlike
				// DEBUGSHOT's 12-frame cadence). Capped at 150 (5s) so a spray can't fill the disk.
				extern int gRagShotBurst;
				static int k = 0;
				if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
					&& TheCamera.GetScreenFadeStatus() == FADE_0 && gRagShotBurst > 0 && k < 150) {
					extern bool RwGrabScreen(RwCamera *camera, RwChar *filename);
					char name[32];
					sprintf(name, "shot_%d.png", k++);
					RwGrabScreen(Scene.camera, (RwChar*)name);
					gRagShotBurst--;
				}
			}
			// REVC_SHOTEVERY=<seconds>: keep overwriting shot_last.png with the
			// newest frame. Backend-agnostic on purpose - it goes through
			// RwGrabScreen, so the same command gives a comparable frame on GL3 and
			// on Vulkan, which is what a parity check needs.
			if (const char *every = getenv("REVC_SHOTEVERY")) {
				static time_t lastShot;
				time_t now = time(nil);
				if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
					&& now - lastShot >= atoi(every)) {
					lastShot = now;
					extern bool RwGrabScreen(RwCamera *camera, RwChar *filename);
					RwGrabScreen(Scene.camera, (RwChar*)"shot_last.png");
				}
			}
			// REVC_SHOTAT=<n>: one shot on the n-th gameplay frame after the fade,
			// into shot_at.png. REVC_SHOTEVERY goes by the wall clock, so two runs
			// land on different frames and comparing them measures the traffic; with
			// this and REVC_FIXEDSTEP both runs step the world the same way and the
			// same n is the same scene, which is what a backend A/B needs.
			if (const char *at = getenv("REVC_SHOTAT")) {
				static uint32 atFrame = 0xFFFFFFFF;
				static int32 an = 0;
				static bool atDone = false;
				if (!atDone && gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
					&& TheCamera.GetScreenFadeStatus() == FADE_0
					&& RagdollDriver_NewFrame(atFrame) && ++an >= atoi(at)) {
					atDone = true;
					extern bool RwGrabScreen(RwCamera *camera, RwChar *filename);
					RwGrabScreen(Scene.camera, (RwChar*)"shot_at.png");
					printf("[ShotAt] gameplay frame %d -> shot_at.png\n", an);
					fflush(stdout);
				}
			}
			if (getenv("REVC_DEBUGSHOT")) {
				// shot_0..shot_11, every 12 frames from the moment a ragdoll first
				// exists, so the sequence covers the fall itself. (Free-running frame
				// counters get this wrong: the shots are then timed against the fade,
				// not against the death, and the run can end before anything dies.)
				static int shot = 0, f = 0;
				static uint32 shotFrame = 0xFFFFFFFF;
				static bool started = false;
				if (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
					&& TheCamera.GetScreenFadeStatus() == FADE_0 && shot < 12
					&& RagdollDriver_NewFrame(shotFrame)) {
					if (!started) {
						if (getenv("REVC_RAGDOLL_NOW"))
							started = ++f > 90;   // player is force-ragdolled, never "dead"
						else if (getenv("REVC_SPAWN_KILL"))
							// Wait for OUR test peds. Any dead ped won't do: the world
							// kills its own (traffic, near the hospital), and the whole
							// sequence then fires before the test peds even spawn.
							started = gSpawnKillFired;
						else {
							extern CVector RagdollDriver_NearestDeadPed(const CVector &from, bool &found);
							bool found = false;
							RagdollDriver_NearestDeadPed(FindPlayerCoors(), found);
							started = found;
						}
					}
					// REVC_DEBUGSHOT_STRIDE widens the cadence: 12 frames x 12 shots covers the
					// fall but ends ~5 s in, so a body that is still creeping (or hanging where
					// it should not) settles long after the last frame was grabbed.
					static int stride = 0;
					if (stride == 0) {
						const char *s = getenv("REVC_DEBUGSHOT_STRIDE");
						stride = s ? atoi(s) : 12;
						if (stride < 1) stride = 12;
					}
					if (started && (f++ % stride) == 0) {
						extern bool RwGrabScreen(RwCamera *camera, RwChar *filename);
						char name[32];
						sprintf(name, "shot_%d.png", shot++);
						RwGrabScreen(Scene.camera, (RwChar*)name);
						RwGrabScreen(Scene.camera, (RwChar*)"debugshot.png");   // keep single latest too
					}
				}
			}
#endif
#ifdef REVC_DEVTOOLS
			if (const char *sh = getenv("REVC_SHOTS")) {
				// Plain screenshot burst: REVC_SHOTS=n grabs n frames, REVC_SHOT_EVERY
				// apart, from the moment the load fade clears. REVC_DEBUGSHOT can't do
				// this job - it waits for a corpse to exist, and a lighting test never
				// produces one.
				// REVC_SHOTS_MENU=1 shoots the frontend instead: the menu never reaches
				// GS_PLAYING_GAME, and it is the surface a translation shows up on.
				static int shot = 0;
				static uint32 lastFrame = 0xFFFFFFFF;
				int every = getenv("REVC_SHOT_EVERY") ? atoi(getenv("REVC_SHOT_EVERY")) : 30;
				bool ready = getenv("REVC_SHOTS_MENU")
					? FrontEndMenuManager.GetIsMenuActive()
					: (gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
						&& TheCamera.GetScreenFadeStatus() == FADE_0);
				if (ready && shot < atoi(sh)
					&& CTimer::GetFrameCounter() != lastFrame) {
					static int f = 0;
					lastFrame = CTimer::GetFrameCounter();
					if ((f++ % Max(every, 1)) == 0) {
						extern bool RwGrabScreen(RwCamera *camera, RwChar *filename);
						char name[32];
						sprintf(name, "shot_%d.png", shot++);
						RwGrabScreen(Scene.camera, (RwChar*)name);
					}
				}
			}

			// REVC_WALKTEST: one civilian, told to walk on a fixed heading, measured by
			// how far it actually gets per second of GAME time. The traffic and the crowd
			// answer the wrong question - which peds exist, and how many of them happen to
			// be standing still, both move with the frame rate, so a mean over them is a
			// population statistic. One ped under one order has neither problem, and needs
			// no pathfinding: the heading is fixed, so nothing routes it differently
			// between two runs.
			if (getenv("REVC_WALKTEST")) {
				static CPed *walker = nil;
				static uint32 startT = 0, wFrame = 0xFFFFFFFF;
				static CVector lastPos, target;
				static float path = 0.0f;
				CPed *pl = (CPed*)FindPlayerPed();
				if (pl && gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
				    && TheCamera.GetScreenFadeStatus() == FADE_0
				    && CTimer::GetFrameCounter() != wFrame) {
					wFrame = CTimer::GetFrameCounter();
					if (startT == 0)
						startT = CTimer::GetTimeInMilliseconds();
					uint32 age = CTimer::GetTimeInMilliseconds() - startT;
					// Waits on GAME time, not on a frame count: the teleport ahead of this
					// one waits 60 frames, which is two seconds at 30 fps and under half a
					// second at 144, and a fixture that starts at a different point in the
					// world at each rate measures the world, not the rate.
					if (walker == nil && age > 8000) {
						if (!CStreaming::HasModelLoaded(MI_MALE01)) {
							CStreaming::RequestModel(MI_MALE01, STREAMFLAGS_DONT_REMOVE);
							CStreaming::LoadAllRequestedModels(true);
						} else {
							CVector at = pl->GetPosition() + pl->GetForward() * 3.0f;
							bool found = false;
							float gz = CWorld::FindGroundZFor3DCoord(at.x, at.y, at.z + 1.0f, &found);
							if (found) at.z = gz + 1.0f;
							walker = new CCivilianPed(PEDTYPE_CIVMALE, MI_MALE01);
							walker->SetPosition(at.x, at.y, at.z);
							walker->SetOrientation(0.0f, 0.0f, pl->m_fRotationCur);
							// MISSION so the population manager cannot delete the thing
							// being measured out from under the measurement.
							walker->CharCreatedBy = MISSION_CHAR;
							CWorld::Add(walker);
							target = at + pl->GetForward() * 60.0f;
							walker->SetObjective(OBJECTIVE_GOTO_AREA_ON_FOOT, target);
							lastPos = at;
							startT = CTimer::GetTimeInMilliseconds();
							printf("[WalkTest] walker at %.2f %.2f %.2f -> %.2f %.2f\n",
							       at.x, at.y, at.z, target.x, target.y);
							fflush(stdout);
						}
					} else if (walker != nil) {
						// Re-issued because arriving clears it, and a ped standing at the
						// far end would report a speed of zero for the rest of the run.
						if (walker->bObjectiveCompleted || walker->m_objective != OBJECTIVE_GOTO_AREA_ON_FOOT) {
							walker->m_prevObjective = OBJECTIVE_NONE;
							walker->SetObjective(OBJECTIVE_GOTO_AREA_ON_FOOT, target);
						}
						CVector p = walker->GetPosition();
						path += (p - lastPos).Magnitude2D();
						lastPos = p;
						printf("[WalkTest] t=%u path=%.4f x=%.3f y=%.3f\n",
						       CTimer::GetTimeInMilliseconds() - startT, path, p.x, p.y);
						fflush(stdout);
					}
				}
			}

			// REVC_DRIVETEST: one car on open ground with the throttle held down, measured
			// by the speed it reaches against GAME time. The throttle is held from inside
			// CAutomobile::ProcessControl (gDriveTestCar) because it cannot be held from
			// here - the status switch there zeroes m_fGasPedal every frame for a car with
			// nobody in it. Two earlier designs failed differently and are worth not
			// repeating: a car shoved once and left to coast stops inside a second, since
			// VC bleeds a driverless car's speed off; and one given a driver and a cruise
			// mission got no driver at all (AddPedInCar needs the occupant model streamed)
			// and went wherever the road led, so two runs shared no route.
			//
			// Holding the throttle forces an INPUT, not an outcome: the speed that comes
			// back is the physics doing its own arithmetic. Run it at 772,570 - open
			// beach, no traffic to collide with and nothing to steer around.
			if (getenv("REVC_DRIVETEST")) {
				static uint32 dStartT = 0, dFrame = 0xFFFFFFFF;
				static CVector dLast;
				static float dPath = 0.0f;
				CPed *pl = (CPed*)FindPlayerPed();
				if (pl && gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
				    && TheCamera.GetScreenFadeStatus() == FADE_0
				    && CTimer::GetFrameCounter() != dFrame) {
					dFrame = CTimer::GetFrameCounter();
					if (dStartT == 0)
						dStartT = CTimer::GetTimeInMilliseconds();
					// Waits on GAME time, not frames - see REVC_WALKTEST.
					if (gDriveTestCar == nil && CTimer::GetTimeInMilliseconds() - dStartT > 8000) {
						if (!CStreaming::HasModelLoaded(MI_LANDSTAL)) {
							CStreaming::RequestModel(MI_LANDSTAL, STREAMFLAGS_DONT_REMOVE);
							CStreaming::LoadAllRequestedModels(true);
						} else {
							CVector fwd = pl->GetForward();
							fwd.z = 0.0f;
							fwd.Normalise();
							CVector pos = pl->GetPosition() + fwd * 8.0f;
							CVehicle *car = new CAutomobile(MI_LANDSTAL, RANDOM_VEHICLE);
							bool gf = false;
							float gz = CWorld::FindGroundZFor3DCoord(pos.x, pos.y, pos.z + 2.0f, &gf);
							if (gf) pos.z = gz + car->GetHeightAboveRoad();
							car->GetForward() = fwd;
							car->GetRight() = CVector(fwd.y, -fwd.x, 0.0f);
							car->GetUp() = CVector(0.0f, 0.0f, 1.0f);
							car->SetPosition(pos);
							car->SetStatus(STATUS_PHYSICS);
							// Without this VC skips the car in physics entirely.
							car->bIsStatic = false;
							car->bEngineOn = true;
							CWorld::Add(car);
							dLast = pos;
							dStartT = CTimer::GetTimeInMilliseconds();
							gDriveTestCar = car;
							printf("[DriveTest] landstalker at %.2f %.2f %.2f\n", pos.x, pos.y, pos.z);
							fflush(stdout);
						}
					} else if (gDriveTestCar != nil) {
						CVector p = gDriveTestCar->GetPosition();
						dPath += (p - dLast).Magnitude2D();
						dLast = p;
						printf("[DriveTest] t=%u path=%.4f v=%.4f\n",
						       CTimer::GetTimeInMilliseconds() - dStartT, dPath,
						       gDriveTestCar->m_vecMoveSpeed.Magnitude() * 50.0f);
						fflush(stdout);
					}
				}
			}

			// REVC_2DFX_SCAN: walk every model index, stream it in, count its 2dfx lights,
			// release it. Two questions in one pass, and both decide whether the LOD-corona
			// half of project2dfx can be built without shipping a data file: how many
			// DISTINCT models carry a light at all, and what a full streaming sweep costs.
			// 2dfx live in the DFF, so the count is only knowable with the model loaded -
			// which is the whole reason project2dfx ships VCLodLights.dat instead.
			if (getenv("REVC_2DFX_SCAN")) {
				static bool scanned = false;
				static uint32 sStartT = 0, sFrame = 0xFFFFFFFF;
				if (!scanned && gGameState == GS_PLAYING_GAME && !FrontEndMenuManager.m_bGameNotLoaded
				    && TheCamera.GetScreenFadeStatus() == FADE_0
				    && CTimer::GetFrameCounter() != sFrame) {
					sFrame = CTimer::GetFrameCounter();
					if (sStartT == 0)
						sStartT = CTimer::GetTimeInMilliseconds();
					if (CTimer::GetTimeInMilliseconds() - sStartT > 5000) {
						scanned = true;
						std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
						int withLights = 0, totalLights = 0, examined = 0, alreadyLoaded = 0, survived = 0;
						static uint8 lightsPerModel[MODELINFOSIZE];
						for (int mi = 0; mi < MODELINFOSIZE; mi++) {
							CBaseModelInfo *info = CModelInfo::GetModelInfo(mi);
							if (info == nil || info->GetModelType() != MITYPE_SIMPLE)
								continue;
							examined++;
							bool wasLoaded = CStreaming::HasModelLoaded(mi);
							if (!wasLoaded) {
								CStreaming::RequestModel(mi, 0);
								CStreaming::LoadAllRequestedModels(false);
							} else
								alreadyLoaded++;
							int n = info->GetNum2dEffects();
							int lights = 0;
							for (int e = 0; e < n; e++)
								if (info->Get2dEffect(e)->type == EFFECT_LIGHT)
									lights++;
							lightsPerModel[mi] = (uint8)Min(lights, 255);
							if (lights > 0) {
								withLights++;
								totalLights += lights;
							}
							// Put it back the way it was found, or the sweep itself would
							// fill the streaming budget and evict the world around us.
							if (!wasLoaded && CStreaming::CanRemoveModel(mi)) {
								CStreaming::RemoveModel(mi);
								// Decisive for the whole design: if the 2dfx survive the
								// model being streamed out, distant lights need no table at
								// all - the effects can just be read where they stand.
								if (lights > 0 && info->GetNum2dEffects() > 0)
									survived++;
							}
						}
						// Wall clock, not the game clock: the whole sweep happens inside one
						// frame, and CTimer only advances between frames - the first version
						// of this printed 0 ms and meant nothing.
						double ms = std::chrono::duration<double, std::milli>(
							std::chrono::steady_clock::now() - t0).count();
						printf("[2dfxScan] simple models %d (of %d slots), %d already loaded\n",
						       examined, MODELINFOSIZE, alreadyLoaded);
						printf("[2dfxScan] models with EFFECT_LIGHT: %d, lights total: %d\n",
						       withLights, totalLights);
						printf("[2dfxScan] full sweep took %.0f ms of wall clock\n", ms);
						printf("[2dfxScan] models still reporting 2dfx after RemoveModel: %d of %d\n",
						       survived, withLights);

						// Second half of the census: how many light-bearing models are
						// actually PLACED, and how many world-space lights that comes to.
						// That is the size of any table we would keep, and it cannot be
						// guessed from the model count - one lamppost model stands in a
						// thousand places. Buildings live in the sector lists from the IPL
						// whether or not their model is streamed, which is what makes this
						// countable at all.
						int instances = 0, worldLights = 0;
						for (int sy = 0; sy < NUMSECTORS_Y; sy++)
						for (int sx = 0; sx < NUMSECTORS_X; sx++) {
							CSector *sect = CWorld::GetSector(sx, sy);
							// All of them, and the OVERLAP halves too. Counting only
							// BUILDINGS and OBJECTS gave 208 instances for the whole city,
							// which is not a number Vice City's streetlights could produce -
							// lampposts are DUMMIES here (see the comment in
							// CPopulation::ManagePopulation about converting them), and an
							// entity that straddles a sector boundary sits in the overlap
							// list rather than the main one.
							static const int kLists[6] = {
								ENTITYLIST_BUILDINGS, ENTITYLIST_BUILDINGS_OVERLAP,
								ENTITYLIST_OBJECTS, ENTITYLIST_OBJECTS_OVERLAP,
								ENTITYLIST_DUMMIES, ENTITYLIST_DUMMIES_OVERLAP,
							};
							for (int li = 0; li < 6; li++) {
								CPtrList &list = sect->m_lists[kLists[li]];
								for (CPtrNode *node = list.first; node; node = node->next) {
									CEntity *e = (CEntity*)node->item;
									if (e == nil)
										continue;
									int lights = lightsPerModel[e->GetModelIndex()];
									if (lights > 0) {
										instances++;
										worldLights += lights;
									}
								}
							}
						}
						printf("[2dfxScan] placed instances of those models: %d, world lights: %d\n",
						       instances, worldLights);
						fflush(stdout);
					}
				}
			}

			// REVC_FPSPROBE=<n>: n frames of the player's vertical motion, in GAME time.
			// The unit of the high-FPS hunt - a quantity the game integrates every frame,
			// logged against the clock it is supposed to follow rather than against frames.
			// Run it twice under REVC_FIXEDSTEP=30 and =144 and diff: anything that is
			// genuinely framerate-independent traces the same curve against t, and anything
			// that is not says so in the first metre of a fall. Paired with REVC_TELEPORT_Z
			// well above the ground, that is a gravity measurement with no hands on the keys.
			if (const char *fp = getenv("REVC_FPSPROBE")) {
				static int left = -1;
				static uint32 lastProbeFrame = 0xFFFFFFFF;
				static float lastZ = 0.0f;
				static bool haveLast = false;
				if (left < 0) left = atoi(fp);
				CPed *pl = (CPed*)FindPlayerPed();
				if (left > 0 && pl && gGameState == GS_PLAYING_GAME
				    && !FrontEndMenuManager.m_bGameNotLoaded
				    && CTimer::GetFrameCounter() != lastProbeFrame) {
					lastProbeFrame = CTimer::GetFrameCounter();
					float z = pl->GetPosition().z;
					// dz per frame is not comparable across rates; dz per second of game
					// time is exactly what has to match, so report the rate, not the delta.
					float vz = haveLast && CTimer::GetTimeStepInSeconds() > 0.0f
						? (z - lastZ) / CTimer::GetTimeStepInSeconds() : 0.0f;
					// The two things that MOVE without anyone touching the controls, and so
					// are the only gameplay speeds a headless run can put a number on:
					// traffic driving itself and pedestrians walking. Averaged over everyone
					// in range because which cars and peds exist is not repeatable between
					// runs, while their mean speed is. Move speed is per 1/50 s, hence x50
					// for m/s.
					CVector plp = pl->GetPosition();
					float vsum = 0.0f, psum = 0.0f;
					int nveh = 0, nped = 0;
					CVehiclePool *vp = CPools::GetVehiclePool();
					for (int vi = 0; vi < vp->GetSize(); vi++) {
						CVehicle *v = vp->GetSlot(vi);
						if (v == nil || v->pDriver == nil || v->pDriver->IsPlayer())
							continue;
						if ((v->GetPosition() - plp).Magnitude() > 120.0f)
							continue;
						vsum += v->m_vecMoveSpeed.Magnitude() * 50.0f;
						nveh++;
					}
					CPedPool *pp = CPools::GetPedPool();
					for (int pi = 0; pi < pp->GetSize(); pi++) {
						CPed *pd = pp->GetSlot(pi);
						if (pd == nil || pd->IsPlayer() || pd->bInVehicle || pd->DyingOrDead())
							continue;
						if ((pd->GetPosition() - plp).Magnitude() > 60.0f)
							continue;
						// Only peds that are actually WALKING.
						// A mean over everyone measures how many are standing still, which
						// is a population statistic, not a speed.
						float ps = pd->m_vecMoveSpeed.Magnitude() * 50.0f;
						if (ps < 0.3f)
							continue;
						psum += ps;
						nped++;
					}
					printf("[FpsProbe] f=%u t=%u dt=%.5f z=%.4f vz=%.4f mvz=%.4f"
					       " nveh=%d vveh=%.4f nped=%d vped=%.4f\n",
					       CTimer::GetFrameCounter(), CTimer::GetTimeInMilliseconds(),
					       CTimer::GetTimeStepInSeconds(), z, vz, pl->m_vecMoveSpeed.z,
					       nveh, nveh ? vsum / nveh : 0.0f, nped, nped ? psum / nped : 0.0f);
					fflush(stdout);
					lastZ = z; haveLast = true; left--;
				}
			}
#endif	// REVC_DEVTOOLS
#ifdef GET_KEYBOARD_INPUT_FROM_X11
			if (UseX11Keyboard())
				x11::checkKeyPresses();
#endif
#ifndef MASTER
			if (gbModelViewer) {
				// This is TheModelViewerCore in LCS
				TheModelViewer();
			} else
#endif
			if ( ForegroundApp )
			{
				switch ( gGameState )
				{
					case GS_START_UP:
					{
#ifdef NO_MOVIES
						gGameState = GS_INIT_ONCE;
#else
						gGameState = GS_INIT_LOGO_MPEG;
#endif
						TRACE("gGameState = GS_INIT_ONCE");
						break;
					}

				    case GS_INIT_LOGO_MPEG:
					{
					    //if (!startupDeactivate)
						//    PlayMovieInWindow(cmdShow, "movies\\Logo.mpg");
					    gGameState = GS_LOGO_MPEG;
					    TRACE("gGameState = GS_LOGO_MPEG;");
					    break;
				    }

				    case GS_LOGO_MPEG:
					{
//					    CPad::UpdatePads();

//					    if (startupDeactivate || ControlsManager.GetJoyButtonJustDown() != 0)
						    ++gGameState;
//					    else if (CPad::GetPad(0)->GetLeftMouseJustDown())
//						    ++gGameState;
//					    else if (CPad::GetPad(0)->GetEnterJustDown())
//						    ++gGameState;
//					    else if (CPad::GetPad(0)->GetCharJustDown(' '))
//						    ++gGameState;
//					    else if (CPad::GetPad(0)->GetAltJustDown())
//						    ++gGameState;
//					    else if (CPad::GetPad(0)->GetTabJustDown())
//						    ++gGameState;

					    break;
				    }

				    case GS_INIT_INTRO_MPEG:
					{
//#ifndef NO_MOVIES
//					    CloseClip();
//					    CoUninitialize();
//#endif
//
//					    if (CMenuManager::OS_Language == LANG_FRENCH || CMenuManager::OS_Language == LANG_GERMAN)
//						    PlayMovieInWindow(cmdShow, "movies\\GTAtitlesGER.mpg");
//					    else
//						    PlayMovieInWindow(cmdShow, "movies\\GTAtitles.mpg");

					    gGameState = GS_INTRO_MPEG;
					    TRACE("gGameState = GS_INTRO_MPEG;");
					    break;
				    }

				    case GS_INTRO_MPEG:
					{
//					    CPad::UpdatePads();
//
//					    if (startupDeactivate || ControlsManager.GetJoyButtonJustDown() != 0)
						    ++gGameState;
//					    else if (CPad::GetPad(0)->GetLeftMouseJustDown())
//						    ++gGameState;
//					    else if (CPad::GetPad(0)->GetEnterJustDown())
//						    ++gGameState;
//					    else if (CPad::GetPad(0)->GetCharJustDown(' '))
//						    ++gGameState;
//					    else if (CPad::GetPad(0)->GetAltJustDown())
//						    ++gGameState;
//					    else if (CPad::GetPad(0)->GetTabJustDown())
//						    ++gGameState;

					    break;
				    }

					case GS_INIT_ONCE:
					{
						//CoUninitialize();
						
#ifdef PS2_MENU
						extern char version_name[64];
						if ( CGame::frenchGame || CGame::germanGame )
							LoadingScreen(NULL, version_name, "loadsc24");
						else
							LoadingScreen(NULL, version_name, "loadsc0");
						
						printf("Into TheGame!!!\n");
#else				
						LoadingScreen(nil, nil, "loadsc0");
						// LoadingScreen(nil, nil, "loadsc0"); // duplicate
#endif
						if ( !CGame::InitialiseOnceAfterRW() )
							RsGlobal.quit = TRUE;
						
#ifdef PS2_MENU
						gGameState = GS_INIT_PLAYING_GAME;
#else
						gGameState = GS_INIT_FRONTEND;
						TRACE("gGameState = GS_INIT_FRONTEND;");
#endif
						break;
					}
#ifndef PS2_MENU
					case GS_INIT_FRONTEND:
					{
						LoadingScreen(nil, nil, "loadsc0");
						// LoadingScreen(nil, nil, "loadsc0"); // duplicate
						
						FrontEndMenuManager.m_bGameNotLoaded = true;
						
						FrontEndMenuManager.m_bStartUpFrontEndRequested = true;
						
						if ( defaultFullscreenRes )
						{
							defaultFullscreenRes = FALSE;
							FrontEndMenuManager.m_nPrefsVideoMode = GcurSelVM;
							FrontEndMenuManager.m_nDisplayVideoMode = GcurSelVM;
						}
						
						gGameState = GS_FRONTEND;
						TRACE("gGameState = GS_FRONTEND;");
						break;
					}
					
					case GS_FRONTEND:
					{
						if(!WindowIconified)
							RsEventHandler(rsFRONTENDIDLE, nil);

#ifdef PS2_MENU
						if ( !FrontEndMenuManager.m_bMenuActive || TheMemoryCard.m_bWantToLoad )
#else
						if ( !FrontEndMenuManager.m_bMenuActive || FrontEndMenuManager.m_bWantToLoad )
#endif
						{
							gGameState = GS_INIT_PLAYING_GAME;
							TRACE("gGameState = GS_INIT_PLAYING_GAME;");
						}

#ifdef PS2_MENU
						if (TheMemoryCard.m_bWantToLoad )
#else
						if ( FrontEndMenuManager.m_bWantToLoad )
#endif
						{
							InitialiseGame();
							FrontEndMenuManager.m_bGameNotLoaded = false;
							gGameState = GS_PLAYING_GAME;
							TRACE("gGameState = GS_PLAYING_GAME;");
						}
						break;
					}
#endif
					
					case GS_INIT_PLAYING_GAME:
					{
#ifdef PS2_MENU
						CGame::Initialise("DATA\\GTA3.DAT");
						
						//LoadingScreen("Starting Game", NULL, GetRandomSplashScreen());
					
						if (   TheMemoryCard.CheckCardInserted(CARD_ONE) == CMemoryCard::NO_ERR_SUCCESS
							&& TheMemoryCard.ChangeDirectory(CARD_ONE, TheMemoryCard.Cards[CARD_ONE].dir)
							&& TheMemoryCard.FindMostRecentFileName(CARD_ONE, TheMemoryCard.MostRecentFile) == true
							&& TheMemoryCard.CheckDataNotCorrupt(TheMemoryCard.MostRecentFile))
						{
							strcpy(TheMemoryCard.LoadFileName, TheMemoryCard.MostRecentFile);
							TheMemoryCard.b_FoundRecentSavedGameWantToLoad = true;
					
							if (CMenuManager::m_PrefsLanguage != TheMemoryCard.GetLanguageToLoad())
							{
								CMenuManager::m_PrefsLanguage = TheMemoryCard.GetLanguageToLoad();
								TheText.Unload();
								TheText.Load();
							}
					
							CGame::currLevel = (eLevelName)TheMemoryCard.GetLevelToLoad();
						}
#else
						InitialiseGame();

						FrontEndMenuManager.m_bGameNotLoaded = false;
#endif
						gGameState = GS_PLAYING_GAME;
						TRACE("gGameState = GS_PLAYING_GAME;");
						break;
					}
					
					case GS_PLAYING_GAME:
					{
						float ms = (float)CTimer::GetCurrentTimeInCycles() / (float)CTimer::GetCyclesPerMillisecond();
						if ( RwInitialised )
						{
							// REVC_FIXEDSTEP wants every frame it can get - see CTimer::Update.
							// Tested here rather than by clearing m_PrefsFrameLimiter: that is a
							// SAVED preference, and the game writes its ini on the way out, so a
							// single accelerated run left the limiter off for every run after it.
							//
							// Under the harness guard, like the half in CTimer::Update that
							// makes the step fixed. Without it a release build read the
							// variable here and not there, so a machine that happened to have
							// it set ran with no frame limiter and normal timing - half of a
							// debugging tool, in the shipped game.
#ifdef REVC_DEVTOOLS
							static int fixedStep = -1;
							if (fixedStep < 0) fixedStep = getenv("REVC_FIXEDSTEP") != nil ? 1 : 0;
#else
							const int fixedStep = 0;
#endif
							if (fixedStep || !FrontEndMenuManager.m_PrefsFrameLimiter
							    || (1000.0f / (float)RsGlobal.maxFPS) < ms)
								RsEventHandler(rsIDLE, (void *)TRUE);
						}
						break;
					}
				}
			}
			else
			{
				if ( RwCameraBeginUpdate(Scene.camera) )
				{
					RwCameraEndUpdate(Scene.camera);
					ForegroundApp = TRUE;
					RsEventHandler(rsACTIVATE, (void *)TRUE);
				}
				
			}
		}

		
		/* 
		* About to shut down - block resize events again...
		*/
		RwInitialised = FALSE;
		
		FrontEndMenuManager.UnloadTextures();
#ifdef PS2_MENU	
		if ( !(FrontEndMenuManager.m_bWantToRestart || TheMemoryCard.b_FoundRecentSavedGameWantToLoad))
			break;
#else
		if ( !FrontEndMenuManager.m_bWantToRestart )
			break;
#endif
		
		CPad::ResetCheats();
		CPad::StopPadsShaking();
		
		DMAudio.ChangeMusicMode(MUSICMODE_DISABLE);
		
#ifdef PS2_MENU
		CGame::ShutDownForRestart();
#endif
		
		CTimer::Stop();
		
#ifdef PS2_MENU
		if (FrontEndMenuManager.m_bWantToRestart || TheMemoryCard.b_FoundRecentSavedGameWantToLoad)
		{
			if (TheMemoryCard.b_FoundRecentSavedGameWantToLoad)
			{
				FrontEndMenuManager.m_bWantToRestart = true;
				TheMemoryCard.m_bWantToLoad = true;
			}

			CGame::InitialiseWhenRestarting();
			DMAudio.ChangeMusicMode(MUSICMODE_GAME);
			FrontEndMenuManager.m_bWantToRestart = false;
			
			continue;
		}
		
		CGame::ShutDown();	
		CTimer::Stop();
		
		break;
#else
		if ( FrontEndMenuManager.m_bWantToLoad )
		{
			CGame::ShutDownForRestart();
			CGame::InitialiseWhenRestarting();
			DMAudio.ChangeMusicMode(MUSICMODE_GAME);
			LoadSplash(GetLevelSplashScreen(CGame::currLevel));
			FrontEndMenuManager.m_bWantToLoad = false;
		}
		else
		{
#ifndef MASTER
			if ( gbModelViewer )
				CAnimViewer::Shutdown();
			else
#endif
			if ( gGameState == GS_PLAYING_GAME )
				CGame::ShutDown();
			
			CTimer::Stop();
			
			if ( FrontEndMenuManager.m_bFirstTime == true )
			{
				gGameState = GS_INIT_FRONTEND;
				TRACE("gGameState = GS_INIT_FRONTEND;");
			}
			else
			{
				gGameState = GS_INIT_PLAYING_GAME;
				TRACE("gGameState = GS_INIT_PLAYING_GAME;");
			}
		}
		
		FrontEndMenuManager.m_bFirstTime = false;
		FrontEndMenuManager.m_bWantToRestart = false;
#endif
	}
	
#ifndef MASTER
	if ( gbModelViewer )
		CAnimViewer::Shutdown();
	else
#endif
	if ( gGameState == GS_PLAYING_GAME )
		CGame::ShutDown();

	DMAudio.Terminate();
	
	_psFreeVideoModeList();


	/*
	 * Tidy up the 3D (RenderWare) components of the application...
	 */
	RsEventHandler(rsRWTERMINATE, nil);

	/*
	 * Free the platform dependent data...
	 */
	RsEventHandler(rsTERMINATE, nil);

#ifdef _WIN32
	/* 
	 * Free the argv strings...
	 */
	free(argv);
	
	SystemParametersInfo(SPI_SETSTICKYKEYS, sizeof(STICKYKEYS), &SavedStickyKeys, SPIF_SENDCHANGE);
	SystemParametersInfo(SPI_SETPOWEROFFACTIVE, TRUE, nil, SPIF_SENDCHANGE);
	SystemParametersInfo(SPI_SETLOWPOWERACTIVE, TRUE, nil, SPIF_SENDCHANGE);
	SetErrorMode(0);
#endif

	return 0;
}

/*
 *****************************************************************************
 */

RwV2d leftStickPos;
RwV2d rightStickPos;

void CapturePad(RwInt32 padID)
{
	int8 glfwPad = -1;

	if( padID == 0 )
		glfwPad = PSGLOBAL(joy1id);
	else if( padID == 1)
		glfwPad = PSGLOBAL(joy2id);
	else
		assert("invalid padID");
	
	if ( glfwPad == -1 )
		return;
	
	int numButtons, numAxes;
	const uint8 *buttons = glfwGetJoystickButtons(glfwPad, &numButtons);
	const float *axes = glfwGetJoystickAxes(glfwPad, &numAxes);
	GLFWgamepadstate gamepadState;

	if (ControlsManager.m_bFirstCapture == false) {
		memcpy(&ControlsManager.m_OldState, &ControlsManager.m_NewState, sizeof(ControlsManager.m_NewState));
	} else {
		// In case connected gamepad doesn't have L-R trigger axes.
		ControlsManager.m_NewState.mappedButtons[15] = ControlsManager.m_NewState.mappedButtons[16] = 0;
	}

	memcpy(ControlsManager.m_NewState.buttons, buttons, sizeof(ControlsManager.m_NewState.buttons));
	ControlsManager.m_NewState.numButtons = numButtons;
	ControlsManager.m_NewState.id = glfwPad;
	ControlsManager.m_NewState.isGamepad = glfwGetGamepadState(glfwPad, &gamepadState);
	if (ControlsManager.m_NewState.isGamepad) {
		memcpy(&ControlsManager.m_NewState.mappedButtons, gamepadState.buttons, sizeof(gamepadState.buttons));
		float lt = gamepadState.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER], rt = gamepadState.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER];

		// glfw returns 0.0 for non-existent axises(which is bullocks) so we treat it as deadzone, and keep value of previous frame.
		// otherwise if this axis is present, -1 = released, 1 = pressed
		if (lt != 0.0f)
			ControlsManager.m_NewState.mappedButtons[15] = lt > -0.8f;

		if (rt != 0.0f)
			ControlsManager.m_NewState.mappedButtons[16] = rt > -0.8f;
	}
	// TODO? L2-R2 axes(not buttons-that's fine) on joysticks that don't have SDL gamepad mapping AREN'T handled, and I think it's impossible to do without mapping.

	if (ControlsManager.m_bFirstCapture == true) {
		memcpy(&ControlsManager.m_OldState, &ControlsManager.m_NewState, sizeof(ControlsManager.m_NewState));
		
		ControlsManager.m_bFirstCapture = false;
	}

	RsPadButtonStatus bs;
	bs.padID = padID;

	RsPadEventHandler(rsPADBUTTONUP, (void *)&bs);
	
	// Gamepad axes are guaranteed to return 0.0f if that particular gamepad doesn't have that axis.
	// And that's really good for sticks, because gamepads return 0.0 for them when sticks are in released state.
	if ( glfwPad != -1 ) {
		leftStickPos.x = ControlsManager.m_NewState.isGamepad ? gamepadState.axes[GLFW_GAMEPAD_AXIS_LEFT_X] : numAxes >= 1 ? axes[0] : 0.0f;
		leftStickPos.y = ControlsManager.m_NewState.isGamepad ? gamepadState.axes[GLFW_GAMEPAD_AXIS_LEFT_Y] : numAxes >= 2 ? axes[1] : 0.0f;

		rightStickPos.x = ControlsManager.m_NewState.isGamepad ? gamepadState.axes[GLFW_GAMEPAD_AXIS_RIGHT_X] : numAxes >= 3 ? axes[2] : 0.0f;
		rightStickPos.y = ControlsManager.m_NewState.isGamepad ? gamepadState.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y] : numAxes >= 4 ? axes[3] : 0.0f;
	}
	
	{
		if (CPad::m_bMapPadOneToPadTwo)
			bs.padID = 1;
		
		RsPadEventHandler(rsPADBUTTONUP,   (void *)&bs);
		RsPadEventHandler(rsPADBUTTONDOWN, (void *)&bs);
	}
	
	{
		if (CPad::m_bMapPadOneToPadTwo)
			bs.padID = 1;
		
		CPad *pad = CPad::GetPad(bs.padID);

		if ( Abs(leftStickPos.x)  > 0.3f )
			pad->PCTempJoyState.LeftStickX	= (int32)(leftStickPos.x  * 128.0f);
		
		if ( Abs(leftStickPos.y)  > 0.3f )
			pad->PCTempJoyState.LeftStickY	= (int32)(leftStickPos.y  * 128.0f);
		
		if ( Abs(rightStickPos.x) > 0.3f )
			pad->PCTempJoyState.RightStickX = (int32)(rightStickPos.x * 128.0f);

		if ( Abs(rightStickPos.y) > 0.3f )
			pad->PCTempJoyState.RightStickY = (int32)(rightStickPos.y * 128.0f);
	}

	_psHandleVibration();

	return;
}

void joysChangeCB(int jid, int event)
{
	if (event == GLFW_CONNECTED && !IsThisJoystickBlacklisted(jid)) {
		if (PSGLOBAL(joy1id) == -1) {
			PSGLOBAL(joy1id) = jid;
#ifdef DETECT_JOYSTICK_MENU
			strcpy(gSelectedJoystickName, glfwGetJoystickName(jid));
#endif
			// This is behind LOAD_INI_SETTINGS, because otherwise the Init call below will destroy/overwrite your bindings.
#ifdef LOAD_INI_SETTINGS
			int count;
			glfwGetJoystickButtons(PSGLOBAL(joy1id), &count);
			ControlsManager.InitDefaultControlConfigJoyPad(count);
#endif
		} else if (PSGLOBAL(joy2id) == -1)
			PSGLOBAL(joy2id) = jid;

	} else if (event == GLFW_DISCONNECTED) {
		if (PSGLOBAL(joy1id) == jid) {
			PSGLOBAL(joy1id) = -1;
		} else if (PSGLOBAL(joy2id) == jid)
			PSGLOBAL(joy2id) = -1;
	}
}

#if (defined(_MSC_VER))
int strcasecmp(const char* str1, const char* str2)
{
	return _strcmpi(str1, str2);
}
int strncasecmp(const char *str1, const char *str2, size_t len)
{
	return _strnicmp(str1, str2, len);
}
#endif
#endif
