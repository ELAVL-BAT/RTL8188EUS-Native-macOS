#!/bin/bash
# Build TahoeRealtekWiFi.kext (RTL8188EUS), rtwradio CLI, and the appropriate
# AirLayer kext(s) into Release/. Does not install or load anything.
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
cd "$ROOT"

usage() {
  cat <<'HELP'
Usage: ./build-all.sh [--all | --ventura | --tahoe | --help]

Modes:
  (no args)   Auto-detect Darwin kernel via uname -r:
                22.* -> build Ventura AirLayer (RTL8188AirLayerVentura.kext)
                25.* -> build Tahoe AirLayer (RTL8188AirLayer.kext)
  --all       Build both Ventura and Tahoe AirLayer kexts + TahoeRealtekWiFi + rtwradio
  --ventura   Build TahoeRealtekWiFi.kext + rtwradio + RTL8188AirLayerVentura.kext
  --tahoe     Build TahoeRealtekWiFi.kext + rtwradio + RTL8188AirLayer.kext
  --help, -h  Show this help
HELP
}

MODE="auto"
if [[ $# -gt 1 ]]; then
  usage >&2
  exit 2
elif [[ $# -eq 1 ]]; then
  case "$1" in
    --all)     MODE="all" ;;
    --ventura) MODE="ventura" ;;
    --tahoe)   MODE="tahoe" ;;
    --help|-h) usage; exit 0 ;;
    *)
      echo "[ERROR] Unknown option: $1" >&2
      usage >&2
      exit 2
      ;;
  esac
fi

BUILD_VENTURA=0
BUILD_TAHOE=0
KERNEL_REL="$(uname -r)"

case "$MODE" in
  all)
    BUILD_VENTURA=1
    BUILD_TAHOE=1
    ;;
  ventura)
    BUILD_VENTURA=1
    ;;
  tahoe)
    BUILD_TAHOE=1
    ;;
  auto)
    case "$KERNEL_REL" in
      22.*)
        echo "[AUTO] Detected Darwin $KERNEL_REL (macOS 13 Ventura) -> RTL8188AirLayerVentura.kext"
        BUILD_VENTURA=1
        ;;
      25.*)
        echo "[AUTO] Detected Darwin $KERNEL_REL (macOS 26 Tahoe) -> RTL8188AirLayer.kext"
        BUILD_TAHOE=1
        ;;
      *)
        echo "[WARN] Darwin $KERNEL_REL does not match prebuilt Ventura (22.*) or Tahoe (25.*) AirLayer targets." >&2
        echo "[WARN] Building TahoeRealtekWiFi.kext + rtwradio only. Pass --all, --ventura, or --tahoe," >&2
        echo "[WARN] or generate headers for this OS with airlayer/Tools/re/gen_io80211.py." >&2
        ;;
    esac
    ;;
esac

mkdir -p "$ROOT/Release"

echo "== [1/4] Building TahoeRealtekWiFi.kext =="
./build.command --kext

echo "== [2/4] Building rtwradio CLI (if tools/rtwradio.c exists) =="
if [[ -f "$ROOT/tools/rtwradio.c" ]]; then
  clang -O2 -Wall "$ROOT/tools/rtwradio.c" \
    -framework IOKit -framework CoreFoundation \
    -o "$ROOT/Release/rtwradio"
  echo "[OK] Built: Release/rtwradio"
else
  echo "[INFO] tools/rtwradio.c not present; skipping rtwradio."
fi

SUM_FILES=("$ROOT/Release/TahoeRealtekWiFi.kext/Contents/MacOS/TahoeRealtekWiFi")
if [[ -f "$ROOT/Release/rtwradio" ]]; then
  SUM_FILES+=("$ROOT/Release/rtwradio")
fi

if [[ "$BUILD_VENTURA" -eq 1 ]]; then
  echo "== [3/4] Building RTL8188AirLayerVentura.kext (macOS 13 Ventura) =="
  if [[ ! -x "$ROOT/airlayer-ventura/build_ventura.sh" && ! -f "$ROOT/airlayer-ventura/build_ventura.sh" ]]; then
    echo "[ERROR] Missing airlayer-ventura/build_ventura.sh" >&2
    exit 1
  fi
  (cd "$ROOT/airlayer-ventura" && bash ./build_ventura.sh)
  if [[ ! -d "$ROOT/airlayer-ventura/Build/RTL8188AirLayerVentura.kext" ]]; then
    echo "[ERROR] Expected airlayer-ventura/Build/RTL8188AirLayerVentura.kext not found" >&2
    exit 1
  fi
  rm -rf "$ROOT/Release/RTL8188AirLayerVentura.kext"
  cp -R "$ROOT/airlayer-ventura/Build/RTL8188AirLayerVentura.kext" "$ROOT/Release/"
  SUM_FILES+=("$ROOT/Release/RTL8188AirLayerVentura.kext/Contents/MacOS/RTL8188AirLayerVentura")
fi

if [[ "$BUILD_TAHOE" -eq 1 ]]; then
  echo "== [4/4] Building RTL8188AirLayer.kext (macOS 26 Tahoe) =="
  if [[ ! -f "$ROOT/airlayer/build_airlayer.sh" ]]; then
    echo "[ERROR] Missing airlayer/build_airlayer.sh" >&2
    exit 1
  fi
  (cd "$ROOT/airlayer" && bash ./build_airlayer.sh)
  if [[ -d "$ROOT/airlayer/Build/RTL8188AirLayer.kext" ]]; then
    rm -rf "$ROOT/Release/RTL8188AirLayer.kext"
    cp -R "$ROOT/airlayer/Build/RTL8188AirLayer.kext" "$ROOT/Release/"
    SUM_FILES+=("$ROOT/Release/RTL8188AirLayer.kext/Contents/MacOS/RTL8188AirLayer")
  elif [[ -d "$ROOT/airlayer/Build/RTL88AirLayer.kext" ]]; then
    rm -rf "$ROOT/Release/RTL88AirLayer.kext"
    cp -R "$ROOT/airlayer/Build/RTL88AirLayer.kext" "$ROOT/Release/"
    SUM_FILES+=("$ROOT/Release/RTL88AirLayer.kext/Contents/MacOS/RTL88AirLayer")
  else
    echo "[ERROR] Expected airlayer/Build/RTL8188AirLayer.kext not found" >&2
    exit 1
  fi
fi

if [[ -f "$ROOT/bluetooth-csr8510/CSR8510USBConfig/build_csr8510_config.sh" ]]; then
  echo "== [5/5] Building CSR8510USBConfig.kext (macOS 12+ CSR8510 USB config helper) =="
  (cd "$ROOT/bluetooth-csr8510/CSR8510USBConfig" && bash ./build_csr8510_config.sh)
  if [[ ! -d "$ROOT/bluetooth-csr8510/CSR8510USBConfig/Build/CSR8510USBConfig.kext" ]]; then
    echo "[ERROR] Expected bluetooth-csr8510/CSR8510USBConfig/Build/CSR8510USBConfig.kext not found" >&2
    exit 1
  fi
  rm -rf "$ROOT/Release/CSR8510USBConfig.kext"
  cp -R "$ROOT/bluetooth-csr8510/CSR8510USBConfig/Build/CSR8510USBConfig.kext" "$ROOT/Release/"
  SUM_FILES+=("$ROOT/Release/CSR8510USBConfig.kext/Contents/MacOS/CSR8510USBConfig")
fi

echo
if command -v shasum >/dev/null 2>&1; then
  shasum -a 256 "${SUM_FILES[@]}"
fi
echo "[OK] Build artifacts in $ROOT/Release/"
