#pragma once
// Xbox 360: the XDK has no intsafe.h. crossplatform.h only wants the Win32 integer types from it.
// Repeating a typedef xtl.h also makes is fine in C++.
typedef unsigned long DWORD;
