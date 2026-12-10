#pragma once
// Xbox 360: the XDK has no xinput.h; XInput comes with xtl.h.
// This directory is first on reVC.vcxproj's include path, so sources need no #ifdef.
#include "windows.h"	// xtl.h without d3d9.h, see there
