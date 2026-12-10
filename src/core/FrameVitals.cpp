// See FrameVitals.h for why this exists. Nothing here is compiled into a MASTER build.

#ifdef _XBOX
// LARGE_INTEGER and QueryPerformanceCounter, the same clock CTimer reads.
#define WITHWINDOWS
#endif
#include "common.h"

#ifndef MASTER

#include "FrameVitals.h"
#include "Timer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _XBOX
#include <chrono>
#endif

// A development switch: the environment, then the ini's [Dev] section. The console has no
// environment at all, so without the ini half none of these could be set there.
extern const char *ReadIniSwitch(const char *key);

#ifdef _XBOX
namespace rw { namespace d3d {
	extern uint32 numDrawCalls, numStateChanges;	// what the submit stage handed to the device
	extern uint32 renderCBTicks, drawCallTicks;
} }
#endif

static const char *
vitalsSwitch(const char *name)
{
	const char *fromEnv = getenv(name);
	return fromEnv != nil ? fromEnv : ReadIniSwitch(name);
}

static double
vitalsNowMs(void)
{
#ifdef _XBOX
	static LARGE_INTEGER frequency;
	static bool haveFrequency = false;
	if(!haveFrequency){
		QueryPerformanceFrequency(&frequency);
		haveFrequency = true;
	}
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	return frequency.QuadPart ? 1000.0 * (double)now.QuadPart / (double)frequency.QuadPart : 0.0;
#else
	return std::chrono::duration<double, std::milli>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}

// The window a batch is reported over, and the window p99 is taken from. 240 frames is four
// seconds at 60 fps: long enough for a p99 to mean something, short enough that a bad patch of
// street is still visible as one.
enum { kWindow = 240 };

static bool  gEnabled;
static int   gEvery = 120;        // frames between batch reports
static float gHitchFactor = 2.0f; // a frame this many times the window's average is a hitch
static int   gStarted;
static bool  gGpuSplit;           // wait for the GPU before the swap: see the switch below

static double gFrameStart, gLogicStart, gPresentStart;
static double gLogic, gSubmit, gPresent;
// DoRWStuffEndOfFrame is also called from the loading screens, outside Idle, where none of the
// stages ran. Those swaps are not frames and must not become samples.
static bool gInFrame;

static float gFrames[kWindow];
static float gLogicMs[kWindow];
static float gSubmitMs[kWindow];
static float gPresentMs[kWindow];
static int   gCount;              // how many of the window are filled
static int   gAt;                 // where the next sample goes
static int   gSinceReport;
static int   gHitches;

// The names are printed, so they live next to the enum they follow (FrameVitals.h).
static const char *kPartNames[VITALS_PART_COUNT] = {
	"stream", "script", "world", "population", "camera", "audio",
	"dff", "txd", "discwait", "collision", "anim", "evict", "delfar", "scan", "bigbuild", "zonestream", "loadreq", "purge",
	"renderlist", "prerender", "renderscene", "roads", "barroads", "water", "clouds",
	"effects", "2d"
};

static double gPartStart[VITALS_PART_COUNT];
static double gPart[VITALS_PART_COUNT];
static float  gPartMs[VITALS_PART_COUNT][kWindow];
static float  gPartWorst[VITALS_PART_COUNT];

void
FrameVitals_BeginPart(int part)
{
	if(gEnabled && gInFrame)
		gPartStart[part] = vitalsNowMs();
}

void
FrameVitals_EndPart(int part)
{
	// Accumulated, not assigned: CStreaming::Update is called more than once in some frames.
	if(gEnabled && gInFrame)
		gPart[part] += vitalsNowMs() - gPartStart[part];
}

static void
vitalsInit(void)
{
	if(gStarted)
		return;
	gStarted = true;

	// On by default in a development build on the console: a measurement run there needs the
	// owner in front of the machine, and one that reports nothing wastes the trip. Set
	// REVC_VITALS=0 in the ini's [Dev] section to silence it.
	const char *on = vitalsSwitch("REVC_VITALS");
#ifdef _XBOX
	gEnabled = on == nil || on[0] != '0';
#else
	gEnabled = on != nil && on[0] != '0';
#endif

	// REVC_VITALS_GPUSPLIT=1: wait for the GPU before the swap, so the present number stops being
	// the useless 0.04 ms it is on the 360 (Present does not block there) and becomes what the
	// GPU still had to do after the CPU was done. It serialises the two, so the frame rate falls -
	// this is for finding out where a frame goes, not for playing.
	const char *gpusplit = vitalsSwitch("REVC_VITALS_GPUSPLIT");
	gGpuSplit = gpusplit != nil && gpusplit[0] != '0';

	const char *every = vitalsSwitch("REVC_VITALS_EVERY");
	if(every != nil){
		gEvery = atoi(every);
		if(gEvery < 1)
			gEvery = 120;
	}
	const char *hitch = vitalsSwitch("REVC_VITALS_HITCH");
	if(hitch != nil){
		gHitchFactor = (float)atof(hitch);
		if(gHitchFactor < 1.1f)
			gHitchFactor = 2.0f;
	}
}

void
FrameVitals_BeginFrame(void)
{
	vitalsInit();
	if(!gEnabled)
		return;
	gFrameStart = vitalsNowMs();
	gLogicStart = gFrameStart;
	gLogic = gSubmit = gPresent = 0.0;
	for(int i = 0; i < VITALS_PART_COUNT; i++)
		gPart[i] = 0.0;
	gInFrame = true;
}

void
FrameVitals_BeginLogic(void)
{
	if(gEnabled)
		gLogicStart = vitalsNowMs();
}

void
FrameVitals_EndLogic(void)
{
	if(gEnabled)
		gLogic = vitalsNowMs() - gLogicStart;
}

void
FrameVitals_BeginPresent(void)
{
	if(!gEnabled || !gInFrame)
		return;
	double now = vitalsNowMs();
	// Everything between the end of the logic and here was building and submitting the frame.
	gSubmit = now - (gLogicStart + gLogic);
	gPresentStart = now;
#ifdef _XBOX
	if(gGpuSplit){
		extern void rwXboxBlockUntilIdle(void);	// skel/xenon/xenon.cpp, which can see librw
		rwXboxBlockUntilIdle();
	}
#endif
}

// Insertion into a sorted copy, for the percentile. The window is 240 floats and this runs once
// every gEvery frames, so a sort is cheaper than keeping a second structure in order.
static float
percentile(const float *inSamples, int inCount, float inFraction)
{
	float sorted[kWindow];
	memcpy(sorted, inSamples, sizeof(float) * inCount);
	for(int i = 1; i < inCount; i++){
		float v = sorted[i];
		int j = i - 1;
		while(j >= 0 && sorted[j] > v){
			sorted[j + 1] = sorted[j];
			j--;
		}
		sorted[j + 1] = v;
	}
	int index = (int)(inFraction * (float)(inCount - 1) + 0.5f);
	if(index < 0)
		index = 0;
	if(index >= inCount)
		index = inCount - 1;
	return sorted[index];
}

void
FrameVitals_EndPresentAndReport(void)
{
	if(!gEnabled || !gInFrame)
		return;
	gInFrame = false;

	double now = vitalsNowMs();
	gPresent = now - gPresentStart;
	double frame = now - gFrameStart;

	gFrames[gAt] = (float)frame;
	gLogicMs[gAt] = (float)gLogic;
	gSubmitMs[gAt] = (float)gSubmit;
	gPresentMs[gAt] = (float)gPresent;
	for(int i = 0; i < VITALS_PART_COUNT; i++)
		gPartMs[i][gAt] = (float)gPart[i];
	gAt = (gAt + 1) % kWindow;
	if(gCount < kWindow)
		gCount++;

	// A long frame is reported the moment it happens, with the part that was long named. The
	// average it is compared against is the window's, so a slow patch of street raises the bar
	// rather than printing a line for every frame of it.
	double sum = 0.0;
	for(int i = 0; i < gCount; i++)
		sum += gFrames[i];
	double average = gCount > 0 ? sum / (double)gCount : frame;
	if(gCount >= 30 && frame > average * gHitchFactor){
		gHitches++;
		const char *worst = "other";
		double worstMs = frame - (gLogic + gSubmit + gPresent);
		if(gLogic >= gSubmit && gLogic >= gPresent && gLogic >= worstMs){
			worst = "logic";
			worstMs = gLogic;
		}else if(gSubmit >= gPresent && gSubmit >= worstMs){
			worst = "submit";
			worstMs = gSubmit;
		}else if(gPresent >= worstMs){
			worst = "present";
			worstMs = gPresent;
		}
		// Everything inside the logic stage that took a millisecond or more, so a long
		// frame names the work and not just the stage it happened in.
		char parts[320];
		parts[0] = '\0';
		for(int i = 0; i < VITALS_PART_COUNT; i++){
			if(gPart[i] < 1.0)
				continue;
			char one[40];
			sprintf(one, " %s %.2f", kPartNames[i], gPart[i]);
			if(strlen(parts) + strlen(one) < sizeof(parts))
				strcat(parts, one);
		}
		printf("[Vitals] HITCH frame %u: %.2f ms (avg %.2f) - %s %.2f | logic %.2f submit %.2f present %.2f other %.2f |%s\n",
		       CTimer::GetFrameCounter(), frame, average, worst, worstMs,
		       gLogic, gSubmit, gPresent, frame - (gLogic + gSubmit + gPresent),
		       parts[0] != '\0' ? parts : " no part over 1 ms");
	}

	if(++gSinceReport < gEvery)
		return;
	gSinceReport = 0;

	float best = gFrames[0], worst = gFrames[0];
	double logicSum = 0.0, submitSum = 0.0, presentSum = 0.0;
	for(int i = 0; i < gCount; i++){
		if(gFrames[i] < best)
			best = gFrames[i];
		if(gFrames[i] > worst)
			worst = gFrames[i];
		logicSum += gLogicMs[i];
		submitSum += gSubmitMs[i];
		presentSum += gPresentMs[i];
	}
	float p99 = percentile(gFrames, gCount, 0.99f);
	double n = (double)gCount;
	double logicAvg = logicSum / n, submitAvg = submitSum / n, presentAvg = presentSum / n;

	// `present` is the number this whole file exists for: it is the time the CPU spent blocked
	// in the buffer swap, which is what a GPU that cannot keep up looks like from in here.
	char draws[128] = "";
#ifdef _XBOX
	// Per frame over the window, which is what the submit stage is made of.
	{
		LARGE_INTEGER freq;
		QueryPerformanceFrequency(&freq);
		double perMs = freq.QuadPart ? (double)freq.QuadPart/1000.0 : 1.0;
		// Per frame since the last report, not over the window: librw's counters are cleared
		// below, every gEvery frames, while gCount fills to kWindow - so from the second report
		// on, dividing by gCount halved every number here.
		int n = gEvery > 0 ? gEvery : 1;
		sprintf(draws, " | %u draws, %u states, rendercb %.2f ms, draws %.2f ms",
			rw::d3d::numDrawCalls/n, rw::d3d::numStateChanges/n,
			rw::d3d::renderCBTicks/perMs/n, rw::d3d::drawCallTicks/perMs/n);
	}
	rw::d3d::numDrawCalls = rw::d3d::numStateChanges = 0;
	rw::d3d::renderCBTicks = rw::d3d::drawCallTicks = 0;
#endif
	printf("[Vitals] %d frames: frame min %.2f avg %.2f p99 %.2f max %.2f ms (%.1f fps avg) | "
	       "logic %.2f submit %.2f present %.2f other %.2f ms | %d hitches%s\n",
	       gCount, best, average, p99, worst, average > 0.0 ? 1000.0 / average : 0.0,
	       logicAvg, submitAvg, presentAvg, average - (logicAvg + submitAvg + presentAvg),
	       gHitches, draws);	// gHitches is per report, like the counters above
	// The same breakdown over the window: the average says what the logic stage is made of
	// in a normal frame, the worst says which part is the one that spikes.
	// Twenty-six parts at about eighteen characters each, and three-digit milliseconds during a
	// loading spike take it to 559 - which is the moment the line exists for. The loop drops a
	// part that does not fit and keeps appending the later ones, so the loss is silent and in the
	// middle: 256 did it when there were seventeen parts, 512 when five more were added.
	char line[768];
	int at = 0;
	for(int i = 0; i < VITALS_PART_COUNT; i++){
		double sum = 0.0;
		float high = 0.0f;
		for(int j = 0; j < gCount; j++){
			sum += gPartMs[i][j];
			if(gPartMs[i][j] > high)
				high = gPartMs[i][j];
		}
		gPartWorst[i] = high;
		char one[48];
		sprintf(one, " %s %.2f/%.2f", kPartNames[i], sum / n, high);
		if(at + (int)strlen(one) < (int)sizeof(line) - 1){
			strcpy(line + at, one);
			at += (int)strlen(one);
		}
	}
	printf("[Vitals] logic parts (avg/max ms):%s\n", line);
	fflush(stdout);
	gHitches = 0;
}

#endif // MASTER
