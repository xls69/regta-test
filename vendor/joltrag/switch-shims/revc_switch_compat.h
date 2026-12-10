// The POSIX pieces devkitA64's newlib does not provide, written over what it does.
//
// Jolt takes its Linux branch here because that is the closest of the platforms it knows -
// see the CMakeLists next to this file - and that branch expects a glibc-shaped libc.
// Force-included into the Jolt targets only, under NINTENDO_SWITCH.
#ifndef REVC_SWITCH_COMPAT_H
#define REVC_SWITCH_COMPAT_H

// With GNU extensions on (see the CMakeLists) newlib declares alloca and posix_memalign
// itself, so nothing here has to. What is left is the include for prctl's stand-in, which
// this directory also provides - newlib has no such header at all.
#include <malloc.h>
#endif
