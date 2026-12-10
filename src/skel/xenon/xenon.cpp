#ifdef _XBOX

// Xbox 360 platform layer: what skel/win/win.cpp is to Windows, without the window, the
// message pump, DirectInput and DirectShow. Pads are read by Pad.cpp itself (XINPUT), the
// renderer is librw's, and main() runs WinMain's game loop minus the movie states.

#define WITHWINDOWS
#include "common.h"
#include "crossplatform.h"
#include "skeleton.h"
#include "platform.h"

#include "main.h"
#include "FileMgr.h"
#include "Text.h"
#include "Pad.h"
#include "Camera.h"
#include "Timer.h"
#include "DMAudio.h"
#include "ControllerConfig.h"
#include "Frontend.h"
#include "Game.h"
#include "PCSave.h"
#include "Font.h"
#include "MusicManager.h"
#include "sampman.h"

// The current directory every file API resolves relative paths against (see xenon_crt.h).
static char xenonCurDir[256] = "game:\\";

const char*
xenon_resolve_path(const char *path, char *buf, int size)
{
	if(strchr(path, ':'))	// has a device already, such as game:
		_snprintf(buf, size, "%s", path);
	else if(path[0] == '\\' || path[0] == '/')	// rooted, but without a device
		_snprintf(buf, size, "game:%s", path);
	else
		_snprintf(buf, size, "%s%s", xenonCurDir, path);
	buf[size-1] = '\0';
	// The kernel takes backslashes only, and the game writes paths like "MODELS/FONTS.TXD".
	for(char *p = buf; *p; p++)
		if(*p == '/')
			*p = '\\';
	// Win32 drops trailing spaces and dots from a path, and the game relies on it: names read from
	// DEFAULT.DAT keep the line's CR as a space ("DATA\DEFAULT.IDE "). Xenia forgives that too; the
	// real kernel does not find the file, and the load stopped on the first IDE.
	for(size_t n = strlen(buf); n > 0 && (buf[n-1] == ' ' || buf[n-1] == '.'); n--)
		buf[n-1] = '\0';
	return buf;
}

void
xenon_chdir(const char *path)
{
	char buf[256];
	const char *full = xenon_resolve_path(path, buf, sizeof(buf));
	_snprintf(xenonCurDir, sizeof(xenonCurDir) - 2, "%s", full);	// the last two bytes stay free for '\\' and NUL
	xenonCurDir[sizeof(xenonCurDir) - 2] = '\0';
	size_t len = strlen(xenonCurDir);
	if(len > 0 && xenonCurDir[len-1] != '\\')
		strcat(xenonCurDir, "\\");
}

FILE*
xenon_fopen(const char *path, const char *mode)
{
	char buf[512];
#undef fopen
	return fopen(xenon_resolve_path(path, buf, sizeof(buf)), mode);
#define fopen xenon_fopen
}

// The title's log (see xenon_crt.h): what a run on the real hardware leaves behind to read.
// A Win32 file flushed to the disk: fflush only reaches the kernel's cache, and a console that
// freezes hard (even the guide stops) is switched off before the file is committed. A flushed
// write took ~30 ms on the console, though, a lost frame for every line the main thread logged.
// So lines collect in memory and a thread on a core of its own commits them once a second; the
// crash filter commits at once.
static CRITICAL_SECTION logLock, logWriteLock;
static char logBuf[1 << 16], logOut[1 << 16];
static DWORD logLen;
static HANDLE logFile = INVALID_HANDLE_VALUE;

static void
xenon_log_flush(void)
{
	EnterCriticalSection(&logWriteLock);
	EnterCriticalSection(&logLock);
	DWORD n = logLen;
	memcpy(logOut, logBuf, n);
	logLen = 0;
	LeaveCriticalSection(&logLock);
	if(n > 0){
		DWORD written;
		WriteFile(logFile, logOut, n, &written, nil);
		FlushFileBuffers(logFile);
	}
	LeaveCriticalSection(&logWriteLock);
}

static DWORD WINAPI
xenon_log_writer(LPVOID)
{
	for(;;){
		Sleep(1000);
		xenon_log_flush();
	}
}

static bool logFatal;
static DWORD xenonMainThread;	// main() records it; a worker takes a different path out of xenon_log

// The build to hand out keeps no log: debug() is empty there and nothing else is written. A fatal
// path (re3_usererror, a failed assert, the crash filter) calls this first, and from then on its
// own lines do reach game:\\reVC.log, because a black screen with no message cannot be read.
void
xenon_log_fatal(void)
{
	logFatal = true;
}

// The same flush, reachable from outside this file. The development build's WebDAV server uses
// it before it relaunches the image: the line saying so has to be on the disk by then, and the
// writer thread's own second is far too long to wait for.
void
xenon_log_commit(void)
{
	xenon_log_flush();
}

void
xenon_log(const char *s)
{
	OutputDebugStringA(s);
#ifdef MASTER
	if(!logFatal)
		return;
#endif
	static bool started;	// ponytail: unsynchronised first use, fine while the first line comes from the main thread
	if(!started){
		started = true;
		InitializeCriticalSection(&logLock);
		InitializeCriticalSection(&logWriteLock);
		logFile = CreateFileA("game:\\reVC.log", GENERIC_WRITE, FILE_SHARE_READ, nil, CREATE_ALWAYS,
			FILE_ATTRIBUTE_NORMAL, nil);
		if(logFile != INVALID_HANDLE_VALUE){
			HANDLE writer = CreateThread(nil, 0, xenon_log_writer, nil, CREATE_SUSPENDED, nil);
			XSetThreadProcessor(writer, 4);
			ResumeThread(writer);
		}
	}
	if(logFile == INVALID_HANDLE_VALUE)
		return;
	DWORD len = (DWORD)strlen(s);
	EnterCriticalSection(&logLock);
	// Seconds since boot at the start of each line, so a console log tells a slow step from a
	// stopped one. debug() and printf both end up here, sometimes in pieces of a line.
	static bool lineStart = true;
	char stamp[16];
	DWORD stampLen = 0;
	if(lineStart && len > 0){
		DWORD ms = GetTickCount();
		stampLen = _snprintf(stamp, sizeof(stamp), "%lu.%03lu ", ms/1000, ms%1000);
	}
	if(logLen + stampLen + len > sizeof(logBuf)){
		// A burst filled the buffer. The main thread waits for the disk (~30 ms) rather than lose
		// lines; a worker does not - a stream thread stuck here is a gap in the sound, and the
		// CdStream reader stuck here is a stalled read. The writer drains it within the second.
		if(GetCurrentThreadId() == xenonMainThread){
			LeaveCriticalSection(&logLock);
			xenon_log_flush();
			EnterCriticalSection(&logLock);
		}
	}
	if(logLen + stampLen + len <= sizeof(logBuf)){	// what still does not fit is dropped
		memcpy(logBuf + logLen, stamp, stampLen);
		memcpy(logBuf + logLen + stampLen, s, len);
		logLen += stampLen + len;
	}
	if(len > 0)
		lineStart = s[len-1] == '\n';
	LeaveCriticalSection(&logLock);
}

static int
xenon_vfprintf(FILE *f, const char *fmt, va_list args)
{
	if(f != stdout && f != stderr)
		return vfprintf(f, fmt, args);
	char buf[1024];
	int n = _vsnprintf(buf, sizeof(buf) - 1, fmt, args);	// longer lines are cut, not dropped
	buf[sizeof(buf) - 1] = '\0';
	xenon_log(buf);
	return n;
}

int
xenon_printf(const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	int n = xenon_vfprintf(stdout, fmt, args);
	va_end(args);
	return n;
}

int
xenon_fprintf(FILE *f, const char *fmt, ...)
{
	va_list args;
	va_start(args, fmt);
	int n = xenon_vfprintf(f, fmt, args);
	va_end(args);
	return n;
}

size_t _dwMemAvailPhys;
DWORD _dwOperatingSystemVersion;
RwUInt32 gGameState;
#ifdef DETECT_JOYSTICK_MENU
char gSelectedJoystickName[128] = "";
#endif

static RwBool RwInitialised = FALSE;
static RwInt32 GcurSel = 0, GcurSelVM = 0;
static RwBool useDefault = FALSE;
static RwChar **_VMList;

// What RsRwInitialize hands to RwEngineOpen. There is no window to name, but fake.cpp copies
// the struct through the pointer, so it has to point somewhere.
static rw::EngineOpenParams openParams;

// The resolution the game renders at. 360 titles draw 720p and let the hardware scaler fit
// whatever the dashboard is set to.
enum { XENON_WIDTH = 1280, XENON_HEIGHT = 720 };

const char *_psGetUserFilesFolder()
{
	// game: is the title's own directory; saves move to proper XContent storage later.
	static char szUserFiles[] = "game:\\userfiles";
	CreateDirectoryA(szUserFiles, nil);
	return szUserFiles;
}

RwBool
psCameraBeginUpdate(RwCamera *camera)
{
	return RwCameraBeginUpdate(Scene.camera) != nil;
}

void
psCameraShowRaster(RwCamera *camera)
{
	// m_PrefsVsync, never the frame limiter: Frame Sync is hidden on the 360 because the console
	// always waits for the vertical blank, and librw ignores the flag there anyway (d3ddevice.cpp).
	if (FrontEndMenuManager.m_PrefsVsync || FrontEndMenuManager.m_bMenuActive)
		RwCameraShowRaster(camera, nil, rwRASTERFLIPWAITVSYNC);
	else
		RwCameraShowRaster(camera, nil, rwRASTERFLIPDONTWAIT);
}

// The halt's screen (XenonHalt in core/re3.cpp). A stopped title that never presents looks like a
// frozen console, and the guide cannot open over it. So the main thread keeps presenting a plain
// dark red frame: it says "stopped" and leaves the guide usable. The message is in reVC.log.
// Another thread that halts just stops; the main thread goes on drawing the game.

void
xenon_halt_present(void)
{
	static RwRGBA halted = { 96, 0, 0, 255 };
	for(;;){
		if(GetCurrentThreadId() == xenonMainThread && Scene.camera){
			RwCameraClear(Scene.camera, &halted, rwCAMERACLEARIMAGE);
			RwCameraShowRaster(Scene.camera, nil, rwRASTERFLIPWAITVSYNC);
		}
		Sleep(100);
	}
}

RwImage *
psGrabScreen(RwCamera *pCamera)
{
	rw::Image *image = RwCameraGetRaster(pCamera)->toImage();
	if(image){
		image->removeMask();
		return image;
	}
	return nil;
}

RwUInt32
psTimer(void)
{
	return GetTickCount();
}

void
psMouseSetPos(RwV2d *pos)
{
	// No mouse on the console.
}

RwMemoryFunctions*
psGetMemoryFunctions(void)
{
	return nil;
}

RwBool
psInstallFileSystem(void)
{
	return TRUE;
}

RwBool
psNativeTextureSupport(void)
{
	return TRUE;
}

// Free physical memory, for the vitals line in core/main.cpp (shared code, which has no xtl.h).
unsigned
xenon_free_memory_kb(void)
{
	MEMORYSTATUS memstats;
	GlobalMemoryStatus(&memstats);
	return (unsigned)(memstats.dwAvailPhys / 1024);
}

RwBool
psInitialize(void)
{
	CFileMgr::Initialise();
	C_PcSave::SetSaveDirectory(_psGetUserFilesFolder());
	InitialiseLanguage();

	gGameState = GS_START_UP;
	TRACE("gGameState = GS_START_UP");

	// The PC code only ever compares this against old Windows versions.
	_dwOperatingSystemVersion = OS_WINXP;

	MEMORYSTATUS memstats;
	GlobalMemoryStatus(&memstats);
	_dwMemAvailPhys = memstats.dwAvailPhys;
	debug("Physical memory size %lu\n", (unsigned long)memstats.dwTotalPhys);
	debug("Available physical memory %lu\n", (unsigned long)_dwMemAvailPhys);

	FrontEndMenuManager.LoadSettings();
	TheText.Unload();

	return TRUE;
}

#ifndef MASTER
// FrameVitals asks for this to split the frame between the CPU and the GPU; it cannot include
// librw's headers itself (they pull in the whole D3D surface), and this file already has them.
void
rwXboxBlockUntilIdle(void)
{
	rw::d3d::blockUntilIdle();
}
#endif


void
psTerminate(void)
{
}

RwInt32 _psGetNumVideModes()
{
	return RwEngineGetNumVideoModes();
}

RwBool _psFreeVideoModeList()
{
	if ( _VMList == nil )
		return TRUE;

	for ( RwInt32 i = 0; i < _psGetNumVideModes(); i++ )
		RwFree(_VMList[i]);
	RwFree(_VMList);
	_VMList = nil;
	return TRUE;
}

RwChar **_psGetVideoModeList()
{
	if ( _VMList != nil )
		return _VMList;

	RwInt32 numModes = RwEngineGetNumVideoModes();
	_VMList = (RwChar **)RwCalloc(numModes, sizeof(RwChar*));
	for ( RwInt32 i = 0; i < numModes; i++ )
	{
		RwVideoMode vm;
		memset(&vm, 0, sizeof(vm));
		RwEngineGetVideoModeInfo(&vm, i);
		_VMList[i] = (RwChar*)RwCalloc(100, sizeof(RwChar));
		rwsprintf(_VMList[i], "%lu X %lu X %lu", vm.width, vm.height, vm.depth);
	}
	return _VMList;
}

RwBool
psSelectDevice()
{
	// A console has one output, so there is nothing to choose: the first subsystem and video
	// mode the engine offers, if it offers any at all (the null renderer reports none), and
	// the fixed render size above.
	if ( !useDefault )
	{
		GcurSel = RwEngineGetNumSubSystems() > 0 ? RwEngineGetCurrentSubSystem() : 0;
		GcurSelVM = 0;
	}

	if ( !RwEngineSetSubSystem(GcurSel) )
	{
		debug("psSelectDevice: RwEngineSetSubSystem(%d) failed\n", GcurSel);
		return FALSE;
	}
	if ( !RwEngineSetVideoMode(GcurSelVM) )
	{
		debug("psSelectDevice: RwEngineSetVideoMode(%d) failed\n", GcurSelVM);
		return FALSE;
	}

	RsGlobal.maximumWidth = RsGlobal.width = XENON_WIDTH;
	RsGlobal.maximumHeight = RsGlobal.height = XENON_HEIGHT;

#ifdef IMPROVED_VIDEOMODE
	FrontEndMenuManager.m_nPrefsSubsystem = GcurSel;
	FrontEndMenuManager.m_nPrefsWidth = XENON_WIDTH;
	FrontEndMenuManager.m_nPrefsHeight = XENON_HEIGHT;
	FrontEndMenuManager.m_nPrefsDepth = 32;
	FrontEndMenuManager.m_nPrefsWindowed = 0;
#endif
	FrontEndMenuManager.m_nDisplayVideoMode = GcurSelVM;
	FrontEndMenuManager.m_nPrefsVideoMode = GcurSelVM;
	FrontEndMenuManager.m_nCurrOption = 0;
#ifdef MULTISAMPLING
	// The saved level, before the engine starts: librw keeps it and makes the EDRAM tiles it needs
	// when the device comes up.
	RwD3D8EngineSetMultiSamplingLevels(1 << FrontEndMenuManager.m_nPrefsMSAALevel);
#endif
	return TRUE;
}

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

	return TRUE;
}

void _psSelectScreenVM(RwInt32 videoMode)
{
	RwTexDictionarySetCurrent( nil );

	FrontEndMenuManager.UnloadTextures();

	if ( !_psSetVideoMode(RwEngineGetCurrentSubSystem(), videoMode) )
	{
		debug("_psSelectScreenVM: could not switch to video mode %d, quitting\n", videoMode);
		RsGlobal.quit = TRUE;
	}
	else
		FrontEndMenuManager.LoadAllTextures();
}

void InitialiseLanguage()
{
#ifdef NASTY_GAME
	CGame::nastyGame = true;
	FrontEndMenuManager.m_PrefsAllowNastyGame = true;
	CGame::noProstitutes = false;
#endif

	// germanGame and frenchGame follow the system's language, as win.cpp sets them from Windows'.
	// LoadSettings only redoes them when the saved language differs from this one.
	switch ( XGetLanguage() )
	{
	case XC_LANGUAGE_GERMAN:  FrontEndMenuManager.m_PrefsLanguage = CMenuManager::LANGUAGE_GERMAN;   CGame::germanGame = true; break;
	case XC_LANGUAGE_FRENCH:  FrontEndMenuManager.m_PrefsLanguage = CMenuManager::LANGUAGE_FRENCH;   CGame::frenchGame = true; break;
	case XC_LANGUAGE_SPANISH: FrontEndMenuManager.m_PrefsLanguage = CMenuManager::LANGUAGE_SPANISH;  break;
	case XC_LANGUAGE_ITALIAN: FrontEndMenuManager.m_PrefsLanguage = CMenuManager::LANGUAGE_ITALIAN;  break;
	default:                  FrontEndMenuManager.m_PrefsLanguage = CMenuManager::LANGUAGE_AMERICAN; break;
	}
#ifdef RUSSIAN_VOICE
	// The build for the GamesVoice Russian speech (XGAME=reVC-rus): its text starts in Russian too (owner).
	// The Cyrillic font and russianGame as well: InitialiseChangedLanguageSettings sets them only when
	// LoadSettings finds another language saved, so a saved Russian drew Russian text in the Latin font.
	FrontEndMenuManager.m_PrefsLanguage = CMenuManager::LANGUAGE_RUSSIAN;
	CGame::russianGame = true;
	CFont::ReloadFonts(FONT_LANGSET_RUSSIAN);	// no font loaded yet: this picks the set CFont::Initialise loads
#endif
}

// The Guide blade, and a pad coming out of its socket. The console opens its own UI over a running
// title and expects the title to stop playing underneath it; the same goes for the pad the player
// is holding being unplugged. Vanilla already has the pause the player would press Start for, so
// ask for that one rather than inventing a second kind of paused.
static HANDLE gSystemNotify;

static bool gbSystemPaused;	// the world is frozen and the message below is on screen
static bool gbGuideUp;		// the blade is open
static bool gbPadGone;		// the pad the game reads is not in its socket
static uint8 gSystemPausedMusicMode;	// the music mode the pause interrupted

static void
PauseForSystem(const char *why)
{
	if ( gbSystemPaused || gGameState != GS_PLAYING_GAME || FrontEndMenuManager.m_bMenuActive )
		return;	// the menu is a pause of its own; a menu already up needs nothing
	debug("system: pausing, %s, fade %d\n", why, TheCamera.GetScreenFadeStatus());
	gbSystemPaused = true;
	CPad::StopPadsShaking();	// as the menu does: the time step stops, so a shake would last as long as the pause
	CTimer::StartUserPause();
	// The user pause stops the sound effects by itself (cAudioManager::ServiceSoundEffects cuts every
	// channel on the pause's first frame) but not the streams: DMAudio.Service runs outside the pause
	// and MusicManager stays in MUSICMODE_GAME, so the radio played on over a frozen screen. The menu
	// is quiet because it asks for MUSICMODE_FRONTEND, which MusicManager turns into MUSICMODE_DISABLED
	// while the game is paused. Ask for the same thing - but only for the radio, which is all the menu
	// ever has to deal with. Unlike the menu this pause can land in the middle of a cutscene, and a mode
	// change stops the stream it is talking over for good, so a cutscene keeps its mode and its stream
	// holds still with the frozen scene instead of running ahead of it.
	gSystemPausedMusicMode = MusicManager.GetMusicMode();
	if ( gSystemPausedMusicMode == MUSICMODE_GAME )
		DMAudio.ChangeMusicMode(MUSICMODE_FRONTEND);
	else if ( gSystemPausedMusicMode == MUSICMODE_CUTSCENE )
		SampleManager.PauseStream(TRUE);
}

static int gPadsAtLoss;	// ports that held a pad when the game's pad went; none of them is it coming back

static void
PadGone(const char *why)
{
	if ( gbPadGone )
		return;	// already looking: a pad switched on meanwhile must still count as the one coming back
	XINPUT_STATE state;
	gbPadGone = true;
	gPadsAtLoss = 0;
	for ( int i = 0; i < 4; i++ )
		if ( i != CPad::XInputJoy1 && XInputGetState(i, &state) == ERROR_SUCCESS )
			gPadsAtLoss |= 1 << i;
	PauseForSystem(why);
}

// Once a loop, from main's loop: lets the game go once whatever stopped it is out of the way. Not from
// the drawing, which Idle skips while the screen is faded to black - a pause that began in the hold
// after a load, a mission's fade-out or the respawn's could never have ended (review, 2026-09-14).
// No button to press: the console took the screen away and gave it back, and asking for a press on
// top of that is one more thing to explain.
static void
UpdateSystemPause(void)
{
	if ( gbPadGone && CPad::XInputJoy1 >= 0 )
	{
		// The console gives a pad the first free port, which need not be the one the game found it in
		// at boot (another pad was on then, or the ini named its port), so the pad that comes back is
		// the first one to connect after the loss, in any port.
		XINPUT_STATE state;
		int back = -1;
		for ( int i = 3; i >= 0; i-- )
		{
			if ( XInputGetState(i, &state) != ERROR_SUCCESS )
				gPadsAtLoss &= ~(1 << i);	// gone since, so it counts if it returns
			else if ( !(gPadsAtLoss & (1 << i)) )
				back = i;
		}
		if ( back >= 0 )
		{
			if ( back != CPad::XInputJoy1 )
			{
				debug("system: the pad came back in port %d, not %d\n", back, CPad::XInputJoy1);
				if ( CPad::XInputJoy2 == back )
					CPad::XInputJoy2 = CPad::XInputJoy1;
				CPad::XInputJoy1 = back;
			}
			gbPadGone = false;
		}
		else
			PauseForSystem("the pad is gone");	// it came out with the menu up, which has closed since
	}
	CPad::bDisplayNoControllerMessage = gbPadGone;

	if ( gbSystemPaused && !gbGuideUp && !gbPadGone )
	{
		gbSystemPaused = false;
		// A menu that opened in the frame the pause began (a save point, a retry, Start) paused the game
		// itself and ends that pause when it closes; ending it here ran the world behind the menu.
		bool menu = FrontEndMenuManager.m_bMenuActive;
		if ( !menu )
			CTimer::EndUserPause();
		if ( gSystemPausedMusicMode == MUSICMODE_GAME )
		{
			if ( !menu )
				DMAudio.ChangeMusicMode(MUSICMODE_GAME);	// the menu brings the radio back as it closes
		}
		else if ( gSystemPausedMusicMode == MUSICMODE_CUTSCENE )
			SampleManager.PauseStream(FALSE);
		debug("system: resumed\n");
	}
}

// Drawn once a frame from Render2dStuffAfterFade (main.cpp), over the fade: a pause can begin with the
// screen faded to black. The world is already frozen by the user pause; this says why it stopped.
//
// The words are the console versions' own. A pad out of its socket gets the PS2's message: its
// NOCONT line in the box CPad::PrintErrorMessage draws, which Render2dStuff already calls every frame it runs
// and only needed the flag the PS2 pad code used to set. The guide gets the frontend's "Pause" -
// the PS2 had no guide, and no GXT carries a word for a paused game other than that one.
void
xenon_system_pause_draw(void)
{
	if ( !gbSystemPaused )
		return;

	if ( !gbGuideUp )
	{
		// The PS2's box says it all. Render2dStuff draws it, but not under a full fade, which skips that pass.
		if ( TheCamera.GetScreenFadeStatus() == FADE_2 )
			CPad::PrintErrorMessage();
		return;
	}

	CFont::SetBackgroundOff();
	CFont::SetScale(SCREEN_SCALE_X(1.2f), SCREEN_SCALE_Y(1.6f));
	CFont::SetPropOn();
	CFont::SetCentreOn();
	CFont::SetCentreSize(SCREEN_SCALE_X(DEFAULT_SCREEN_WIDTH));
	CFont::SetJustifyOff();
	CFont::SetBackGroundOnlyTextOff();
	CFont::SetWrapx(SCREEN_STRETCH_X(DEFAULT_SCREEN_WIDTH));
	CFont::SetFontStyle(FONT_HEADING);
	CFont::SetDropShadowPosition(2);
	CFont::SetDropColor(CRGBA(0, 0, 0, 255));
	CFont::SetColor(CRGBA(255, 255, 255, 255));
	CFont::PrintString(SCREEN_WIDTH/2.0f, SCREEN_SCALE_Y(180.0f), TheText.Get("FEC_PAU"));
	CFont::SetDropShadowPosition(0);
}

// The syspause dev switch (main.cpp): the pause as the guide or a pulled pad would bring it up.
void
xenon_system_pause_test(bool guide)
{
	if ( guide )
		gbGuideUp = true;
	else
		PadGone("the syspause switch");
	PauseForSystem("the syspause switch");
}

static void
CheckSystemNotifications(void)
{
	if ( gSystemNotify == nil )
		return;

	DWORD id;
	ULONG_PTR param;
	while ( XNotifyGetNext(gSystemNotify, 0, &id, &param) )
	{
		switch ( id )
		{
		case XN_SYS_UI:
			// param is TRUE when the blade opens and FALSE when it closes.
			gbGuideUp = param != 0;
			if ( gbGuideUp )
				PauseForSystem("the guide is open");
			break;

		case XN_SYS_INPUTDEVICESCHANGED:
			{
				// Says only that SOMETHING changed, so ask about the pad the game reads. A pad
				// that was never found (no port at startup) has nothing to lose.
				XINPUT_STATE state;
				if ( CPad::XInputJoy1 >= 0 && XInputGetState(CPad::XInputJoy1, &state) != ERROR_SUCCESS )
					PadGone("the pad is gone");
			}
			break;
		}
	}
}

bool XenonMovieOpen(const char *path);	// xenon_movie.cpp
bool XenonMovieUpdate(void);
void XenonMoviePause(bool pause);
void XenonMovieClose(void);

// No message pump on the console: nothing to drain while the game waits in a loop.
void HandleExit()
{
}

// No mouse and no keyboard. The pad is XInput, which Pad.cpp polls on its own.
long _InputInitialiseMouse(bool exclusive) { return 0; }
void _InputShutdownMouse() {}
bool _InputMouseNeedsExclusive() { return false; }
void _InputInitialiseJoys() {}
void _InputTranslateShiftKeyUpDown(RsKeyCodes *rs) {}

int strcasecmp(const char *str1, const char *str2)
{
	return _stricmp(str1, str2);
}

int strncasecmp(const char *str1, const char *str2, size_t len)
{
	return _strnicmp(str1, str2, len);
}

// The CRT's answer to a nil FILE* or a bad handle is to stop the title without a word, which
// looks exactly like a hang. Make it say so. The release CRT passes no details; the call
// stack is in the Xenia log.
static void
XenonInvalidParameter(const wchar_t *expr, const wchar_t *func, const wchar_t *file, unsigned int line, uintptr_t reserved)
{
	USERERROR("CRT invalid parameter (a nil FILE*, a bad handle or the like)");
}

#ifndef EXCEPTION_EXECUTE_HANDLER
#define EXCEPTION_EXECUTE_HANDLER 1
#endif
#ifndef EXCEPTION_CONTINUE_SEARCH
#define EXCEPTION_CONTINUE_SEARCH 0
#endif

// A crash on the console ends on Dashlaunch's "Fatal Crash Intercepted" screen, with no address.
// Say where first - the exception, IAR, LR, the fault address, the registers and the saved link
// registers up the guest stack - in the log, committed to the disk before the filter returns;
// `tools/xcrash.py PDB 0x...` names the addresses. Then the platform's handler runs as before.
static LONG WINAPI
XenonCrashFilter(EXCEPTION_POINTERS *ep)
{
	static char line[256];
	xenon_log_fatal();	// the dump below is worth nothing if MASTER drops it
	EXCEPTION_RECORD *er = ep->ExceptionRecord;
	CONTEXT *c = ep->ContextRecord;
	_snprintf(line, sizeof(line), "\nreVC CRASH: exception %08lX in thread %08lX at IAR %08lX, LR %08lX, CTR %08lX\n",
		er->ExceptionCode, GetCurrentThreadId(), c->Iar, c->Lr, (DWORD)c->Ctr);
	xenon_log(line);
	if(er->ExceptionCode == STATUS_ACCESS_VIOLATION && er->NumberParameters >= 2){
		_snprintf(line, sizeof(line), "\t%s address %08lX\n", er->ExceptionInformation[0] ? "writing" : "reading",
			(DWORD)er->ExceptionInformation[1]);
		xenon_log(line);
	}
	ULONGLONG *gpr = &c->Gpr0;	// Gpr0..Gpr31 are consecutive
	for(int i = 0; i < 32; i += 4){
		_snprintf(line, sizeof(line), "\tr%-2d %08lX  r%-2d %08lX  r%-2d %08lX  r%-2d %08lX\n",
			i, (DWORD)gpr[i], i+1, (DWORD)gpr[i+1], i+2, (DWORD)gpr[i+2], i+3, (DWORD)gpr[i+3]);
		xenon_log(line);
	}
	xenon_log("\tsaved LRs up the stack:");
	DWORD sp = (DWORD)c->Gpr1;
	for(int depth = 0; depth < 32; depth++){
		DWORD next = 0, lr = 0;
		__try{
			next = *(DWORD*)sp;	// the back chain
			if(next > sp && next - sp < 0x100000)
				lr = *(DWORD*)(next - 8);
		}__except(EXCEPTION_EXECUTE_HANDLER){
			next = 0;
		}
		if(next <= sp || next - sp >= 0x100000)
			break;
		_snprintf(line, sizeof(line), " %08lX", lr);
		xenon_log(line);
		sp = next;
	}
	xenon_log("\n");
	if(logFile != INVALID_HANDLE_VALUE)
		xenon_log_flush();
	return EXCEPTION_CONTINUE_SEARCH;
}

void __cdecl
main()
{
	RwV2d pos;

	_set_invalid_parameter_handler(XenonInvalidParameter);
	SetUnhandledExceptionFilter(XenonCrashFilter);
	xenonMainThread = GetCurrentThreadId();

#ifndef MASTER
	// The development build serves its own directory over WebDAV on port 80, so a build can be
	// replaced and the log read while the game runs. Aurora's FTP answers only BETWEEN games, so
	// without this every round trip needed the owner to quit the game and launch it again.
	// Started here, before anything can fail: a boot that dies in rsINITIALIZE is exactly the
	// one whose log has to be readable. Nothing of it exists in a MASTER build.
	{ extern void revc_webdav_start(void); revc_webdav_start(); }
#endif

#ifndef MASTER
	// novsync, a file in the game directory, creates the device without the scan-out wait. The
	// other development switches are read from Idle, which is far too late for this one: the
	// device is made during rsRWINITIALIZE below.
	{
		FILE *f = fopen("game:\\novsync", "rb");
		if(f){
			fclose(f);
			rw::d3d::noVSync = 1;
		}
	}
#endif

	if( RsEventHandler(rsINITIALIZE, nil) == rsEVENTERROR )
	{
		debug("main: rsINITIALIZE failed\n");
		if(logFile != INVALID_HANDLE_VALUE)
			xenon_log_flush();	// the title ends before the writer's next second, which a failed boot most needs
		return;
	}

	ControlsManager.MakeControllerActionsBlank();
	ControlsManager.InitDefaultControlConfiguration();
	_InputInitialiseJoys();
	ControlsManager.InitDefaultControlConfigMouse(MousePointerStateHelper.GetMouseSetUp());

	if( RsEventHandler(rsRWINITIALIZE, &openParams) == rsEVENTERROR )
	{
		debug("main: rsRWINITIALIZE failed\n");
		RsEventHandler(rsTERMINATE, nil);
		if(logFile != INVALID_HANDLE_VALUE)
			xenon_log_flush();
		return;
	}

	{
		RwRect r;
		r.x = 0;
		r.y = 0;
		r.w = RsGlobal.maximumWidth;
		r.h = RsGlobal.maximumHeight;
		RsEventHandler(rsCAMERASIZE, &r);
	}

	{
		CFileMgr::SetDirMyDocuments();
		int32 gta3set = CFileMgr::OpenFile("gta_vc.set", "r");
		if ( gta3set )
		{
			ControlsManager.LoadSettings(gta3set);
			CFileMgr::CloseFile(gta3set);
		}
		CFileMgr::SetDir("");

#ifdef LOAD_INI_SETTINGS
		// As the desktop skeletons do. LoadSettings reads the pad's port out of the ini only when the
		// ini is there, and on a first boot it is not: the scan for a pad in any port never ran, and
		// neither did anything write the file until a menu row changed.
		LoadINIControllerSettings();
		SaveINISettings();
		SaveINIControllerSettings();
#endif
	}

	gSystemNotify = XNotifyCreateListener(XNOTIFY_SYSTEM);
	if ( gSystemNotify == nil )
		debug("system: XNotifyCreateListener failed, the guide will not pause the game\n");

	while ( TRUE )
	{
		RwInitialised = TRUE;

		pos.x = RsGlobal.maximumWidth * 0.5f;
		pos.y = RsGlobal.maximumHeight * 0.5f;
		RsMouseSetPos(&pos);

		while( !RsGlobal.quit && !FrontEndMenuManager.m_bWantToRestart )
		{
			CheckSystemNotifications();
			UpdateSystemPause();

			switch ( gGameState )
			{
				case GS_START_UP:
				{
#ifdef NO_MOVIES
					gGameState = gbNoMovies ? GS_INIT_ONCE : GS_INIT_LOGO_MPEG;
#else
					gGameState = GS_INIT_LOGO_MPEG;
#endif
					TRACE("gGameState = GS_INIT_LOGO_MPEG");
					break;
				}

				// The logo and title movies, as win.cpp plays them (xenon_movie.cpp): each runs to its end
				// or until a button is pressed.
				case GS_INIT_LOGO_MPEG:
				{
					XenonMovieOpen("movies\\Logo.mpg");
					gGameState = GS_LOGO_MPEG;
					TRACE("gGameState = GS_LOGO_MPEG;");
					break;
				}

				case GS_LOGO_MPEG:
				case GS_INTRO_MPEG:
				{
					// PauseForSystem only works from GS_PLAYING_GAME, so the movies hold themselves:
					// without this the blade opened over a running title with its sound playing.
					XenonMoviePause(gbGuideUp || gbPadGone);
					if ( gbGuideUp || gbPadGone )
						break;
					if ( !XenonMovieUpdate() )
						++gGameState;
					break;
				}

				case GS_INIT_INTRO_MPEG:
				{
					// win.cpp's French and German titles, where the data has them (III's GTAtitlesGER.mpg)
					if ( !(CGame::frenchGame || CGame::germanGame) || !XenonMovieOpen("movies\\GTAtitlesGER.mpg") )
						XenonMovieOpen("movies\\GTAtitles.mpg");
					gGameState = GS_INTRO_MPEG;
					TRACE("gGameState = GS_INTRO_MPEG;");
					break;
				}

				case GS_INIT_ONCE:
				{
					XenonMovieClose();

					// draw one frame because otherwise we'll end up looking at black screen for a while if vsync is on
					RsCameraShowRaster(Scene.camera);

					LoadingScreen(nil, nil, "loadsc0");
					if ( !CGame::InitialiseOnceAfterRW() )
						RsGlobal.quit = TRUE;

					gGameState = GS_INIT_FRONTEND;
					TRACE("gGameState = GS_INIT_FRONTEND;");
					break;
				}

				case GS_INIT_FRONTEND:
				{
					LoadingScreen(nil, nil, "loadsc0");

					FrontEndMenuManager.m_bGameNotLoaded = true;
					FrontEndMenuManager.m_bStartUpFrontEndRequested = true;

					gGameState = GS_FRONTEND;
					TRACE("gGameState = GS_FRONTEND;");
					break;
				}

				case GS_FRONTEND:
				{
					RsEventHandler(rsFRONTENDIDLE, nil);

					if ( !FrontEndMenuManager.m_bMenuActive || FrontEndMenuManager.m_bWantToLoad )
					{
						gGameState = GS_INIT_PLAYING_GAME;
						TRACE("gGameState = GS_INIT_PLAYING_GAME;");
					}

					if ( FrontEndMenuManager.m_bWantToLoad )
					{
						InitialiseGame();
						FrontEndMenuManager.m_bGameNotLoaded = false;
						gGameState = GS_PLAYING_GAME;
						TRACE("gGameState = GS_PLAYING_GAME;");
					}
					break;
				}

				case GS_INIT_PLAYING_GAME:
				{
					InitialiseGame();
					FrontEndMenuManager.m_bGameNotLoaded = false;
					gGameState = GS_PLAYING_GAME;
					TRACE("gGameState = GS_PLAYING_GAME;");
					break;
				}

				case GS_PLAYING_GAME:
				{
					float ms =(float)CTimer::GetCurrentTimeInCycles() / (float)CTimer::GetCyclesPerMillisecond();
					if ( RwInitialised )
					{
						if (!FrontEndMenuManager.m_PrefsFrameLimiter || (1000.0f / (float)RsGlobal.maxFPS) < ms)
							RsEventHandler(rsIDLE, (void *)TRUE);
					}
					break;
				}
			}
		}

		RwInitialised = FALSE;

		FrontEndMenuManager.UnloadTextures();
		if ( !FrontEndMenuManager.m_bWantToRestart )
			break;

		CPad::ResetCheats();
		CPad::StopPadsShaking();

		DMAudio.ChangeMusicMode(MUSICMODE_DISABLE);

		CTimer::Stop();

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
	}

	if ( gGameState == GS_PLAYING_GAME )
		CGame::ShutDown();

	DMAudio.Terminate();

	_psFreeVideoModeList();

	RsEventHandler(rsRWTERMINATE, nil);
	RsEventHandler(rsTERMINATE, nil);

	// The writer thread commits once a second and dies with the title: without this a quit from the
	// menu lost its last second of lines, and the log read as if the console had stopped mid-shutdown.
	if(logFile != INVALID_HANDLE_VALUE)
		xenon_log_flush();
}

#endif
