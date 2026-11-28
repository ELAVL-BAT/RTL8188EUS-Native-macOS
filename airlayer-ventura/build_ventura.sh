#!/bin/bash
#
# Builds Build/RTL8188AirLayerVentura.kext for macOS 13 Ventura (Darwin 22)
# classic IO80211Family (IO80211Controller + IO80211Interface), driving
# RTWUSBController via ../include/rtw/RTLRadioABI.h (ABI-2).
#
# Usage:
#   ./build_ventura.sh               # uses MacKernelSDK (reuses ../MacKernelSDK if present)
#   ./build_ventura.sh --standalone  # forces standalone IO80211Ventura.h fallback
#   RTW_OFFLINE=1 ./build_ventura.sh # forbids downloading MacKernelSDK
#
set -euo pipefail
cd "$(dirname "$0")"

ARCH="${ARCH:-x86_64}"
BUILD="Build"
OBJ="$BUILD/obj_ventura"
KEXT="$BUILD/RTL8188AirLayerVentura.kext"
BUNDLE_ID="io.github.rtl8188eus.RTL8188AirLayerVentura"
BUNDLE_VER="0.1.0"
SDK_REV="3f750085caa17ec3a7880f11c11bf4f48cd6a164"

STANDALONE=0
for arg in "$@"; do
    case "$arg" in
        --standalone) STANDALONE=1 ;;
        -h|--help)
            echo "Usage: $0 [--standalone]"
            exit 0
            ;;
        *)
            echo "[ERROR] Unknown argument: $arg" >&2
            exit 2
            ;;
    esac
done

if [[ "$(uname -s)" != "Darwin" ]]; then
    echo "[ERROR] RTL8188AirLayerVentura.kext must be built on macOS with Xcode tools." >&2
    exit 1
fi

SDK="$(xcrun --sdk macosx --show-sdk-path)"
SDK_VER="$(xcrun --sdk macosx --show-sdk-platform-version)"
KERN="$SDK/System/Library/Frameworks/Kernel.framework/Headers"

# Reuse ../MacKernelSDK if present and complete; otherwise use/fetch airlayer-ventura/MacKernelSDK.
MAC_KERNEL_SDK=""
if [[ -f "../MacKernelSDK/Headers/IOKit/80211/IO80211Controller.h" && \
      -f "../MacKernelSDK/Library/x86_64/libkmod.a" ]]; then
    MAC_KERNEL_SDK="$(cd ../MacKernelSDK && pwd)"
    echo "[SDK] Reusing ../MacKernelSDK: $MAC_KERNEL_SDK"
elif [[ -f "MacKernelSDK/Headers/IOKit/80211/IO80211Controller.h" && \
        -f "MacKernelSDK/Library/x86_64/libkmod.a" ]]; then
    MAC_KERNEL_SDK="$(pwd)/MacKernelSDK"
    echo "[SDK] Reusing local MacKernelSDK: $MAC_KERNEL_SDK"
elif [[ "${RTW_OFFLINE:-0}" == "1" ]]; then
    if [[ "$STANDALONE" -eq 0 ]]; then
        echo "[ERROR] MacKernelSDK missing and RTW_OFFLINE=1 (pass --standalone or provide MacKernelSDK)." >&2
        exit 1
    fi
else
    echo "[SDK] Fetching pinned MacKernelSDK ($SDK_REV) into airlayer-ventura/MacKernelSDK..."
    TMP_SDK="$(mktemp -d ".MacKernelSDK-download.XXXXXXXX")"
    if ! (git -C "$TMP_SDK" init -q && \
          git -C "$TMP_SDK" remote add origin https://github.com/acidanthera/MacKernelSDK.git && \
          git -C "$TMP_SDK" -c advice.detachedHead=false fetch --depth 1 origin "$SDK_REV" && \
          git -C "$TMP_SDK" -c advice.detachedHead=false checkout -q --detach FETCH_HEAD); then
        rm -rf "$TMP_SDK"
        echo "[ERROR] Failed to fetch MacKernelSDK." >&2
        exit 1
    fi
    if [[ -f "../scripts/check-mackernelsdk.py" && -f "../scripts/MacKernelSDK-SHA256.json" ]]; then
        if ! /usr/bin/python3 ../scripts/check-mackernelsdk.py "$TMP_SDK" \
                ../scripts/MacKernelSDK-SHA256.json "$SDK_REV"; then
            rm -rf "$TMP_SDK"
            echo "[ERROR] MacKernelSDK verification failed." >&2
            exit 1
        fi
    fi
    mv "$TMP_SDK" "MacKernelSDK"
    MAC_KERNEL_SDK="$(pwd)/MacKernelSDK"
fi

EXTRA_INC=""
EXTRA_DEFINES=""
KMOD_LIB_FLAG="-L$SDK/usr/lib -lkmod"

if [[ -n "$MAC_KERNEL_SDK" ]]; then
    EXTRA_INC="-I$MAC_KERNEL_SDK/Headers"
    if [[ -f "$MAC_KERNEL_SDK/Library/$ARCH/libkmod.a" ]]; then
        KMOD_LIB_FLAG="$MAC_KERNEL_SDK/Library/$ARCH/libkmod.a"
    fi
fi

if [[ "$STANDALONE" -eq 1 ]]; then
    EXTRA_DEFINES="-DRTL_VENTURA_STANDALONE_HEADERS=1"
fi

KCOMMON="-mkernel -arch $ARCH -isysroot $SDK -DKERNEL -DKERNEL_PRIVATE -DDRIVER_PRIVATE -D__PRIVATE_SPI__=1 -D__IO80211_TARGET=130000 $EXTRA_INC -I$KERN \
 -ISource -I../include/rtw $EXTRA_DEFINES \
 -fno-stack-protector -fno-builtin \
 -Wno-deprecated-declarations -Wno-inconsistent-missing-override"
CFLAGS="-x c -std=gnu11 $KCOMMON"
CXXFLAGS="-x c++ -std=c++17 -fapple-kext -fno-rtti -fno-exceptions -fno-use-cxa-atexit $KCOMMON"

rm -rf "$OBJ" "$KEXT"
mkdir -p "$OBJ" "$KEXT/Contents/MacOS"

echo "== RTL8188AirLayerVentura build (arch $ARCH, standalone=$STANDALONE) =="
clang++ $CXXFLAGS -c Source/RTL8188VenturaController.cpp -o "$OBJ/RTL8188VenturaController.o"

cat << KMOD_EOF > "$OBJ/info.c"
#include <mach/mach_types.h>
#include <mach/kmod.h>

extern kern_return_t _start(kmod_info_t *ki, void *data);
extern kern_return_t _stop(kmod_info_t *ki, void *data);

__attribute__((visibility("default")))
KMOD_EXPLICIT_DECL($BUNDLE_ID, "$BUNDLE_VER", _start, _stop)

__private_extern__ kmod_start_func_t *_realmain = 0;
__private_extern__ kmod_stop_func_t *_antimain = 0;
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
    -platform_version macos 13.0 "$SDK_VER" \
    -o "$KEXT/Contents/MacOS/RTL8188AirLayerVentura" \
    "$OBJ/info.o" "$OBJ/RTL8188VenturaController.o" \
    $KMOD_LIB_FLAG $KEXT_LIB

cp Info.plist "$KEXT/Contents/Info.plist"
plutil -lint "$KEXT/Contents/Info.plist"

if /usr/bin/codesign --force --sign - --timestamp=none "$KEXT"; then
    /usr/bin/codesign --verify --strict --verbose=2 "$KEXT"
else
    echo "[WARN] Ad-hoc codesign skipped or failed." >&2
fi

echo "[OK] Built: $KEXT"
