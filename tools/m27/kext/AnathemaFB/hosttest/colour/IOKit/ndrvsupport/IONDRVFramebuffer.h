// SPDX-License-Identifier: MIT
// Only the calls boot_screen.cpp makes on its parent. The parent supplies the
// picture and the longer aperture separately, as on a firmware display.
#pragma once
#include "../../colour_kit.h"
#include <functional>
#include <utility>

using SInt32 = int32_t;
using IOPixelAperture = UInt32;
using IODisplayModeID = UInt32;
using IOIndex = UInt32;
struct IOPixelInformation {
	UInt32 bitsPerPixel, bitsPerComponent, activeWidth, activeHeight, bytesPerRow;
};
static const IOPixelAperture kIOFBSystemAperture = 0;
static const bool kOSBooleanFalse = false;
#define kIOFBGammaWidthKey "IOFBGammaWidth"
#define kIOFBGammaCountKey "IOFBGammaCount"

struct IONDRVFramebuffer : IOService {
	struct Meta { unsigned bytes; unsigned getClassSize() const { return bytes; } };
	inline static Meta meta{};
	inline static Meta *metaClass = &meta;
	IOPixelInformation pixel{32, 8, 3, 2, 16};
	IOReturn enabled = 0, modeResult = 0, infoResult = 0;
	IODeviceMemory *aperture = nullptr, *video = nullptr;
	bool sleep = true, canStart = true;
	std::function<void()> onStop;
	int gammaWidth = -1, gammaCount = -1, gammaHeader = -1;
	virtual IOService *probe(IOService *, SInt32 *score) { ++*score; return this; }
	virtual bool start(IOService *) { return canStart; }
	virtual void stop(IOService *) { if (onStop) onStop(); }
	virtual IOReturn enableController() { return enabled; }
	// The caller supplies one reference for each get.
	virtual IODeviceMemory *getApertureRange(IOPixelAperture) { return std::exchange(aperture, nullptr); }
	virtual IODeviceMemory *getVRAMRange() { return std::exchange(video, nullptr); }
	virtual IOReturn setGammaTable(UInt32, UInt32, UInt32, void *) { return kIOReturnUnsupported; }
	virtual IOReturn setGammaTable(UInt32, UInt32, UInt32, void *, bool sync) { return sync ? kIOReturnError : kIOReturnUnsupported; }
	IOReturn getCurrentDisplayMode(IODisplayModeID *mode, IOIndex *depth) { *mode = 7; *depth = 2; return modeResult; }
	IOReturn getPixelInformation(IODisplayModeID mode, IOIndex depth, IOPixelAperture, IOPixelInformation *p)
	{
		if (mode != 7 || depth != 2) kit::broke("wrong display mode or depth");
		*p = pixel;
		return infoResult;
	}
	void setProperty(const char *key, bool value) { if (!strcmp(key, "AnathemaSystemSleep")) sleep = value; }
	void setProperty(const char *key, uint64_t value, unsigned bits)
	{
		if (bits != 32) kit::broke("wrong property size");
		if (!strcmp(key, kIOFBGammaWidthKey)) gammaWidth = (int)value;
		if (!strcmp(key, kIOFBGammaCountKey)) gammaCount = (int)value;
		if (!strcmp(key, "IOFBGammaHeaderSize")) gammaHeader = (int)value;
	}
};
