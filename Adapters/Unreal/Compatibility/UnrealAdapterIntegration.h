// Defines the explicit build boundary for canonical Unreal adapter sources.
#pragma once

#if defined(MINIMAPLIB_UNREAL_ADAPTER_EXTERNAL) == defined(MINIMAPLIB_UNREAL_ADAPTER_NATIVE_UBT)
#error Define exactly one MiniMapLib Unreal adapter integration mode.
#endif
