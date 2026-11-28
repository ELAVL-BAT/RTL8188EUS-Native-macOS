#!/bin/bash
# Diagnostic & HCI trace helper for CSR8510 A10 (0A12:0001) + RTL8188EUS (2357:010C)
# AirDrop / BLE / AWDL status on macOS.
# SPDX-License-Identifier: GPL-2.0-only
set -uo pipefail

LABEL="com.rtl8188eus.csr8510-airdrop-ble"
PLIST_PATH="/Library/LaunchDaemons/${LABEL}.plist"
DOMAIN="com.apple.MobileBluetooth.debug"
ROOT_PLIST="/var/root/Library/Preferences/${DOMAIN}.plist"
SYS_PLIST="/Library/Preferences/${DOMAIN}.plist"

usage() {
  cat <<'HELP'
Usage: ./bt_airdrop_diag.sh [--hci-trace [on|off]] [--help]

Options:
  --hci-trace         Toggle HCITraces (HCIFileTraces) on/off and restart bluetoothd
  --hci-trace on      Enable HCITraces (defaults write ... HCITraces -dict HCIFileTraces -bool true)
  --hci-trace off     Disable HCITraces (defaults delete ... HCITraces)
  --help, -h          Show this help
HELP
}

section() {
  printf '\n=== %s ===\n' "$1"
}

run_root_defaults() {
  if [[ "${EUID:-$(id -u)}" -eq 0 ]]; then
    HOME=/var/root /usr/bin/defaults "$@"
  elif command -v sudo >/dev/null 2>&1; then
    sudo HOME=/var/root /usr/bin/defaults "$@"
  else
    echo "[ERROR] Root privileges (sudo) required to modify $DOMAIN." >&2
    return 1
  fi
}

toggle_hci_trace() {
  local mode="${1:-toggle}"
  local current=""
  if [[ "$mode" == "toggle" ]]; then
    if [[ "${EUID:-$(id -u)}" -eq 0 ]]; then
      current="$(HOME=/var/root /usr/bin/defaults read "$DOMAIN" HCITraces 2>/dev/null || true)"
    elif [[ -r "$ROOT_PLIST" ]]; then
      current="$(/usr/bin/defaults read "$ROOT_PLIST" HCITraces 2>/dev/null || true)"
    elif command -v sudo >/dev/null 2>&1; then
      current="$(sudo -n env HOME=/var/root /usr/bin/defaults read "$DOMAIN" HCITraces 2>/dev/null || true)"
    fi
    if printf '%s\n' "$current" | /usr/bin/grep -qE 'HCIFileTraces = 1|HCIFileTraces = true'; then
      mode="off"
    else
      mode="on"
    fi
  fi

  case "$mode" in
    on)
      echo "[HCI] Enabling HCIFileTraces in $DOMAIN..."
      run_root_defaults write "$DOMAIN" HCITraces -dict HCIFileTraces -bool true
      ;;
    off)
      echo "[HCI] Disabling HCITraces in $DOMAIN..."
      run_root_defaults delete "$DOMAIN" HCITraces 2>/dev/null || true
      ;;
    *)
      echo "[ERROR] Invalid --hci-trace mode: $mode (expected on or off)" >&2
      exit 2
      ;;
  esac

  echo "[HCI] Restarting bluetoothd..."
  if [[ "${EUID:-$(id -u)}" -eq 0 ]]; then
    /usr/bin/pkill -x bluetoothd || true
  else
    sudo /usr/bin/pkill -x bluetoothd || true
  fi
  sleep 1
  echo "[HCI] HCITraces state:"
  run_root_defaults read "$DOMAIN" HCITraces 2>/dev/null || echo "(not set)"
  echo "[HCI] Tip: inspect captured HCI logs in /var/log/Bluetooth or PacketLogger."
}

if [[ "$(uname -s)" != "Darwin" ]]; then
  echo "[ERROR] This script must be run on macOS." >&2
  exit 1
fi

while [[ $# -gt 0 ]]; do
  case "$1" in
    --help|-h)
      usage
      exit 0
      ;;
    --hci-trace)
      shift
      if [[ $# -gt 0 && ( "$1" == "on" || "$1" == "off" ) ]]; then
        toggle_hci_trace "$1"
        shift
      else
        toggle_hci_trace "toggle"
      fi
      ;;
    --hci-trace=*)
      toggle_hci_trace "${1#*=}"
      shift
      ;;
    *)
      echo "[ERROR] Unknown argument: $1" >&2
      usage >&2
      exit 2
      ;;
  esac
done

section "1. USB Hardware (CSR8510 0x0a12:0x0001 & RTL8188EUS 0x2357:0x010c)"
USB_DUMP="$(/usr/sbin/system_profiler SPUSBDataType 2>/dev/null || true)"
if printf '%s\n' "$USB_DUMP" | /usr/bin/grep -qiE '0x0a12|0x0001|CSR8510|Cambridge Silicon'; then
  printf '%s\n' "$USB_DUMP" | /usr/bin/grep -i -B 3 -A 6 -E '0x0a12|CSR8510|Cambridge Silicon' | head -n 20
else
  echo "[WARN] CSR8510 (0x0a12:0x0001) not found in SPUSBDataType."
fi
echo "---"
if printf '%s\n' "$USB_DUMP" | /usr/bin/grep -qiE '0x2357|0x010c|802\.11n|RTL8188'; then
  printf '%s\n' "$USB_DUMP" | /usr/bin/grep -i -B 3 -A 6 -E '0x2357|0x010c|RTL8188' | head -n 20
else
  echo "[INFO] RTL8188EUS (0x2357:0x010c) not matched by quick filter in SPUSBDataType."
fi

section "2. Loaded Kexts (BlueToolFixup / Lilu / TahoeRealtekWiFi / AirLayer)"
if command -v kmutil >/dev/null 2>&1; then
  KEXT_LIST="$(/usr/bin/kmutil showloaded 2>/dev/null || /usr/sbin/kextstat 2>/dev/null || true)"
else
  KEXT_LIST="$(/usr/sbin/kextstat 2>/dev/null || true)"
fi
printf '%s\n' "$KEXT_LIST" | /usr/bin/grep -iE 'Lilu|BlueToolFixup|TahoeRealtekWiFi|RTL8188AirLayer|RTL88AirLayer' || \
  echo "[WARN] None of the expected kexts appeared in loaded kext list."

section "3. LaunchDaemon & bluetoothd Preferences ($DOMAIN)"
if [[ -f "$PLIST_PATH" ]]; then
  echo "[OK] Installed: $PLIST_PATH"
else
  echo "[WARN] Not installed: $PLIST_PATH"
fi
/bin/launchctl print "system/${LABEL}" 2>/dev/null | /usr/bin/grep -E 'state =|last exit code =' || true

echo "-- Root domain ($ROOT_PLIST):"
if [[ "${EUID:-$(id -u)}" -eq 0 ]]; then
  HOME=/var/root /usr/bin/defaults read "$DOMAIN" LE 2>/dev/null || echo "(LE not set in root domain)"
  HOME=/var/root /usr/bin/defaults read "$DOMAIN" HCITraces 2>/dev/null || echo "(HCITraces not set in root domain)"
elif [[ -r "$ROOT_PLIST" ]]; then
  /usr/bin/defaults read "$ROOT_PLIST" LE 2>/dev/null || echo "(LE not set in $ROOT_PLIST)"
  /usr/bin/defaults read "$ROOT_PLIST" HCITraces 2>/dev/null || echo "(HCITraces not set in $ROOT_PLIST)"
elif command -v sudo >/dev/null 2>&1 && sudo -n true 2>/dev/null; then
  sudo -n env HOME=/var/root /usr/bin/defaults read "$DOMAIN" LE 2>/dev/null || echo "(LE not set in root domain)"
  sudo -n env HOME=/var/root /usr/bin/defaults read "$DOMAIN" HCITraces 2>/dev/null || echo "(HCITraces not set in root domain)"
else
  echo "(Cannot read /var/root plist without sudo; run with sudo for authoritative root domain check)"
fi

echo "-- System domain ($SYS_PLIST):"
if [[ -r "$SYS_PLIST" ]]; then
  /usr/bin/defaults read "$SYS_PLIST" LE 2>/dev/null || echo "(LE not set in $SYS_PLIST)"
else
  echo "(not present)"
fi

echo "-- Current user domain ($DOMAIN):"
/usr/bin/defaults read "$DOMAIN" LE 2>/dev/null || echo "(LE not set in current user domain)"

section "4. OpenCore NVRAM Keys"
for key in boot-args bluetoothExternalDongleFailed bluetoothInternalControllerInfo; do
  /usr/sbin/nvram "7C436110-AB2A-4BBB-A880-FE41995C9F82:${key}" 2>/dev/null || \
    echo "${key}: (not set in NVRAM)"
done

section "5. AWDL & Wi-Fi Interfaces"
/sbin/ifconfig awdl0 2>/dev/null || echo "[WARN] awdl0 interface does not exist."
/sbin/ifconfig en1 2>/dev/null | head -n 12 || true

section "6. Recent bluetoothd & sharingd AirDrop BLE Logs (last 2m)"
/usr/bin/log show --last 2m --style compact \
  --predicate '(process == "bluetoothd" OR process == "sharingd")' 2>/dev/null | \
  /usr/bin/grep -iE 'Multiple Advertising|single advertising|OI_OK|STATUS 712|0x0098|LE_InitMultipleAdvertising|LE_SetScanEnable|Command Disallowed|AirDrop|AWDL|outside bubble' | \
  tail -n 40 || echo "(no matching log lines in last 2m)"
