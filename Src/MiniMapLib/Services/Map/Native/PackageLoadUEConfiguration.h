// Supplies Windows declarations for native package-load binding translation units.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOGDI
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <Windows.h>
#include <strsafe.h>
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#undef Yield



