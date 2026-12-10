#ifndef __GTA_TIMER_H__
#define __GTA_TIMER_H__

class CTimer
{

	static uint32 m_snTimeInMilliseconds;
	static uint32 m_snTimeInMillisecondsPauseMode;
	static uint32 m_snTimeInMillisecondsNonClipped;
	static uint32 m_snPreviousTimeInMilliseconds;
	static uint32 m_FrameCounter;
	static float ms_fTimeScale;
	static float ms_fTimeStep;
	static float ms_fTimeStepNonClipped;
#ifdef FIX_BUGS
	static uint32 m_LogicalFrameCounter;
	static uint32 m_LogicalFramesPassed;
#endif
public:
	static bool  m_UserPause;
	static bool  m_CodePause;

	static const float &GetTimeStep(void) { return ms_fTimeStep; }
	static void SetTimeStep(float ts) { ms_fTimeStep = ts; }
	static float GetTimeStepInSeconds() { return ms_fTimeStep / 50.0f; }
	static uint32 GetTimeStepInMilliseconds() { return ms_fTimeStep / 50.0f * 1000.0f; }
	static const float &GetTimeStepNonClipped(void) { return ms_fTimeStepNonClipped; }
	static float GetTimeStepNonClippedInSeconds(void) { return ms_fTimeStepNonClipped / 50.0f; }
	static float GetTimeStepNonClippedInMilliseconds(void) { return ms_fTimeStepNonClipped / 50.0f * 1000.0f; }
	static void SetTimeStepNonClipped(float ts) { ms_fTimeStepNonClipped = ts; }
	static const uint32 &GetFrameCounter(void) { return m_FrameCounter; }
	static void SetFrameCounter(uint32 fc) { m_FrameCounter = fc; }
	static const uint32 &GetTimeInMilliseconds(void) { return m_snTimeInMilliseconds; }
	static void SetTimeInMilliseconds(uint32 t) { m_snTimeInMilliseconds = t; }
	static uint32 GetTimeInMillisecondsNonClipped(void) { return m_snTimeInMillisecondsNonClipped; }
	static void SetTimeInMillisecondsNonClipped(uint32 t) { m_snTimeInMillisecondsNonClipped = t; }
	static uint32 GetTimeInMillisecondsPauseMode(void) { return m_snTimeInMillisecondsPauseMode; }
	static void SetTimeInMillisecondsPauseMode(uint32 t) { m_snTimeInMillisecondsPauseMode = t; }
	static uint32 GetPreviousTimeInMilliseconds(void) { return m_snPreviousTimeInMilliseconds; }
	static void SetPreviousTimeInMilliseconds(uint32 t) { m_snPreviousTimeInMilliseconds = t; }
	static const float &GetTimeScale(void) { return ms_fTimeScale; }
	static void SetTimeScale(float ts) { ms_fTimeScale = ts; }
	static uint32 GetCyclesPerFrame();

	static bool GetIsPaused() { return m_UserPause || m_CodePause; }
	static bool GetIsUserPaused() { return m_UserPause; }
	static bool GetIsCodePaused() { return m_CodePause; }
	static void SetCodePause(bool pause) { m_CodePause = pause; }
	
	static void Initialise(void);
	static void Shutdown(void);
	static void Update(void);
	static void Suspend(void);
	static void Resume(void);
	static uint32 GetCyclesPerMillisecond(void);
	static uint32 GetCurrentTimeInCycles(void);
	static bool GetIsSlowMotionActive(void);
	static void Stop(void);
	static void StartUserPause(void);
	static void EndUserPause(void);

	friend bool GenericLoad(void);
	friend bool GenericSave(int file);
	friend class CMemoryCard;

	static float GetDefaultTimeStep(void) { return 50.0f / 30.0f; }
	// How long this frame was, in units of a 30 fps frame: 1.0 at a locked 30, a fifth of
	// that at 144. The multiplier for anything the game steps by a CONSTANT per frame -
	// a rotation, a ramp - which would otherwise run at the frame rate. Out of the
	// FIX_BUGS block for the same reason LogicalFrameTick is, and 1.0 without it, so a
	// call site needs no guard and a stock build keeps stock arithmetic.
	static float GetTimeStepFix(void)
	{
#ifdef FIX_BUGS
		return GetTimeStep() / GetDefaultTimeStep();
#else
		return 1.0f;
#endif
	}
#ifdef FIX_BUGS
	static uint32 GetLogicalFrameCounter(void) { return m_LogicalFrameCounter; }
	static uint32 GetLogicalFramesPassed(void) { return m_LogicalFramesPassed; }
#endif

	// For the game's own "every Nth frame" cadences. Written as
	// (GetFrameCounter() & mask) == val they keep their frame COUNT and so fire faster
	// the faster the machine is; written with this they keep their RATE.
	//
	// Swapping in the logical counter ALONE would be worse than doing nothing: it stands
	// still across the several rendered frames that make up one logical frame, so the
	// condition would hold for all of them and the cadence would fire in bursts. The
	// passed-count test is what makes it fire exactly once.
	//
	// Deliberately outside the FIX_BUGS block above, with the original expression as its
	// other half: the call sites then need no guard of their own, and a build without
	// FIX_BUGS keeps the stock behaviour instead of failing to compile. Ten guards at the
	// call sites is ten chances to get one wrong - see the Windows legs that have been
	// broken exactly that way before.
	// True once per logical frame, and the counter to test against - the two halves of
	// the above, for the cadences that are not a plain equality (a lopsided mask, a
	// range). Same FIX_BUGS arrangement, so those call sites need no guard either.
	static bool LogicalFrameTicked(void)
	{
#ifdef FIX_BUGS
		return m_LogicalFramesPassed > 0;
#else
		return true;
#endif
	}
	static uint32 LogicalFrameNumber(void)
	{
#ifdef FIX_BUGS
		return m_LogicalFrameCounter;
#else
		return m_FrameCounter;
#endif
	}
	static bool LogicalFrameTick(uint32 mask, uint32 val)
	{
		return LogicalFrameTicked() && (LogicalFrameNumber() & mask) == val;
	}
};

#endif // __GTA_TIMER_H__
