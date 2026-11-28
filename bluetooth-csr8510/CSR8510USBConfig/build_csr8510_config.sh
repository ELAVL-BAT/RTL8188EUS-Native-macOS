#!/bin/bash
# Builds Build/CSR8510USBConfig.kext for macOS 12+ CSR8510 A10 (0A12:0001)
set -euo pipefail
cd "$(dirname "$0")"

ARCH="${ARCH:-x86_64}"
BUILD="Build"
OBJ="$BUILD/obj"
KEXT="$BUILD/CSR8510USBConfig.kext"
BUNDLE_ID="io.github.rtl8188eus.CSR8510USBConfig"
BUNDLE_VER="0.2.0"
LILU_TAG="${LILU_TAG:-1.7.2}"

if [[ "$(uname -s)" != "Darwin" ]]; then
    echo "[ERROR] CSR8510USBConfig.kext must be built on macOS with Xcode tools." >&2
    exit 1
fi

LILU_SDK="LiluSDK"
if [[ ! -f "$LILU_SDK/Lilu/Headers/plugin_start.hpp" ]]; then
    echo "[SDK] Fetching Acidanthera Lilu ($LILU_TAG) into $LILU_SDK..."
    rm -rf "$LILU_SDK"
    git clone --depth 1 --branch "$LILU_TAG" https://github.com/acidanthera/Lilu.git "$LILU_SDK"
fi
LILU_INC="$(cd "$LILU_SDK/Lilu" && pwd)"

SDK="$(xcrun --sdk macosx --show-sdk-path)"
SDK_VER="$(xcrun --sdk macosx --show-sdk-platform-version)"
KERN="$SDK/System/Library/Frameworks/Kernel.framework/Headers"

EXTRA_INC=""
KMOD_LIB_FLAG="-L$SDK/usr/lib -lkmod"
if [[ -f "../../MacKernelSDK/Headers/IOKit/usb/IOUSBHostDevice.h" ]]; then
    EXTRA_INC="-I$(cd ../../MacKernelSDK && pwd)/Headers"
    if [[ -f "../../MacKernelSDK/Library/$ARCH/libkmod.a" ]]; then
        KMOD_LIB_FLAG="$(cd ../../MacKernelSDK && pwd)/Library/$ARCH/libkmod.a"
    fi
elif [[ -f "../../airlayer-ventura/MacKernelSDK/Headers/IOKit/usb/IOUSBHostDevice.h" && \
        -f "../../airlayer-ventura/MacKernelSDK/Library/$ARCH/libkmod.a" ]]; then
    EXTRA_INC="-I$(cd ../../airlayer-ventura/MacKernelSDK && pwd)/Headers"
    KMOD_LIB_FLAG="$(cd ../../airlayer-ventura/MacKernelSDK && pwd)/Library/$ARCH/libkmod.a"
fi

KCOMMON="-mkernel -arch $ARCH -isysroot $SDK -DKERNEL -DKERNEL_PRIVATE -DDRIVER_PRIVATE \
 -DLILU_CUSTOM_IOKIT_INIT=1 -DPRODUCT_NAME=CSR8510USBConfig -DMODULE_VERSION=0.2.0 \
 -I$LILU_INC $EXTRA_INC -I$KERN \
 -fno-stack-protector -fno-builtin -Wno-deprecated-declarations -Wno-inconsistent-missing-override"
CFLAGS="-x c -std=gnu11 $KCOMMON"
CXXFLAGS="-x c++ -std=c++17 -fapple-kext -fno-rtti -fno-exceptions -fno-use-cxa-atexit $KCOMMON"

rm -rf "$OBJ" "$KEXT"
mkdir -p "$OBJ" "$KEXT/Contents/MacOS"

echo "== CSR8510USBConfig build (arch $ARCH, Lilu $LILU_TAG) =="
clang++ $CXXFLAGS -c CSR8510USBConfig.cpp -o "$OBJ/CSR8510USBConfig.o"
clang++ $CXXFLAGS -c "$LILU_INC/Library/plugin_start.cpp" -o "$OBJ/plugin_start.o"

cat << KMOD_EOF > "$OBJ/info.c"
#include <mach/mach_types.h>
#include <mach/kmod.h>

extern kern_return_t _start(kmod_info_t *ki, void *data);
extern kern_return_t _stop(kmod_info_t *ki, void *data);
extern kern_return_t CSR8510USBConfig_kern_start(kmod_info_t *ki, void *data);
extern kern_return_t CSR8510USBConfig_kern_stop(kmod_info_t *ki, void *data);

__attribute__((visibility("default")))
KMOD_EXPLICIT_DECL($BUNDLE_ID, "$BUNDLE_VER", _start, _stop)

__private_extern__ kmod_start_func_t *_realmain = CSR8510USBConfig_kern_start;
__private_extern__ kmod_stop_func_t *_antimain = CSR8510USBConfig_kern_stop;
__private_extern__ int _kext_apple_cc = __APPLE_CC__;
KMOD_EOF
clang $CFLAGS -c "$OBJ/info.c" -o "$OBJ/info.o"

CLANG_RT="$(clang -print-resource-dir)/lib/darwin"
if [[ -f "$CLANG_RT/libclang_rt.cc_kext.a" ]]; then
    KEXT_LIB="-L$CLANG_RT -lclang_rt.cc_kext"
else
    KEXT_LIB="-lcc_kext"
fi

ld -kext -arch "$ARCH" \
    -platform_version macos 12.0 "$SDK_VER" \
    -o "$KEXT/Contents/MacOS/CSR8510USBConfig" \
    "$OBJ/info.o" "$OBJ/CSR8510USBConfig.o" "$OBJ/plugin_start.o" \
    $KMOD_LIB_FLAG $KEXT_LIB

cp Info.plist "$KEXT/Contents/Info.plist"
plutil -lint "$KEXT/Contents/Info.plist"

if /usr/bin/codesign --force --sign - --timestamp=none "$KEXT"; then
    /usr/bin/codesign --verify --strict --verbose=2 "$KEXT"
else
    echo "[WARN] Ad-hoc codesign skipped or failed." >&2
fi

echo "[OK] Built: $KEXT"
