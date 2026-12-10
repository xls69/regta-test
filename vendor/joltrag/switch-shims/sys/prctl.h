// A stand-in for the header devkitA64's newlib does not have.
//
// Jolt reaches for <sys/prctl.h> in exactly one place - JobSystemThreadPool.cpp calls
// prctl(PR_SET_NAME, ...) to give its worker threads readable names - and it only does so
// because we tell it JPH_PLATFORM_LINUX, which is the closest of the platforms it knows.
// Thread names are a debugging nicety; the Switch has no equivalent and losing them costs
// nothing at all.
//
// On the include path only when NINTENDO_SWITCH is set, and only for the Jolt targets -
// see the CMakeLists next to this directory. Nothing else in the tree sees it.
#ifndef REVC_SWITCH_SHIM_SYS_PRCTL_H
#define REVC_SWITCH_SHIM_SYS_PRCTL_H

#define PR_SET_NAME 15

static inline int prctl(int, ...) { return 0; }

#endif
