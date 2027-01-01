#!/bin/bash
# builds AnathemaUSBTrackpad.kext (x86_64) against the SDK's Kernel.framework headers
set -e
cd "$(dirname "$0")"
SDK=$(xcrun --sdk macosx --show-sdk-path); H=$SDK/System/Library/Frameworks/Kernel.framework/Headers
F="-arch x86_64 -mkernel -fno-builtin -nostdinc -I$H -Istub -DKERNEL -DKERNEL_PRIVATE -DAPPLE -DNeXT -mmacosx-version-min=12.0 -O2 -Wall"
nice -n 39 clang++ $F -fapple-kext -std=gnu++17 -fno-rtti -fno-exceptions -Wno-unused-parameter -Wno-deprecated-declarations -Wno-inconsistent-missing-override -c AnathemaUSBTrackpad.cpp -o d.o
nice -n 39 clang $F -c info.c -o i.o
nice -n 39 clang $F -c kmod_glue.c -o k.o
nice -n 39 clang++ -arch x86_64 -mmacosx-version-min=12.0 -nostdlib -Xlinker -kext -Xlinker -export_dynamic d.o i.o k.o -o AnathemaUSBTrackpad
rm -rf AnathemaUSBTrackpad.kext && mkdir -p AnathemaUSBTrackpad.kext/Contents/MacOS
cp Info.plist AnathemaUSBTrackpad.kext/Contents/ && cp AnathemaUSBTrackpad AnathemaUSBTrackpad.kext/Contents/MacOS/
rm -f d.o i.o k.o AnathemaUSBTrackpad
