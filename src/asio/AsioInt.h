#pragma once
// The integer type of the ASIO interface: `long` up to SDK 2.3.4, `ASIOInt32` (int32_t) from 2.3.5.
// Both are 32 bits on Windows, but C++ treats them as different types, so overrides and callbacks
// must use the SDK's own. Taking it from an SDK struct makes the same source build with either.

#include <windows.h>

#include "iasiodrv.h"

using AsioInt = decltype(ASIOChannelInfo::channel);
static_assert(sizeof(AsioInt) == 4);
