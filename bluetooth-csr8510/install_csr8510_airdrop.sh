#!/bin/bash
# Install the CSR8510 A10 (0A12:0001) AirDrop BLE LaunchDaemon and apply the
# SupportsMultipleAdvertising=false override for bluetoothd.
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail

LABEL="com.rtl8188eus.csr8510-airdrop-ble"
PLIST_NAME="${LABEL}.plist"
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
SRC_PLIST="${SCRIPT_DIR}/${PLIST_NAME}"
DEST_PLIST="/Library/LaunchDaemons/${PLIST_NAME}"
DOMAIN="com.apple.MobileBluetooth.debug"

if [[ "$(uname -s)" != "Darwin" ]]; then
  echo "[ERROR] This script must be run on macOS." >&2
  exit 1
fi

if [[ "${EUID:-$(id -u)}" -ne 0 ]]; then
  echo "[ERROR] Please run with sudo: sudo $0" >&2
  exit 1
fi

if [[ ! -f "$SRC_PLIST" ]]; then
  echo "[ERROR] Missing LaunchDaemon plist: $SRC_PLIST" >&2
  exit 1
fi

echo "[1/5] Validating and installing LaunchDaemon to $DEST_PLIST..."
/usr/bin/plutil -lint "$SRC_PLIST"
/bin/cp "$SRC_PLIST" "$DEST_PLIST"
/usr/sbin/chown root:wheel "$DEST_PLIST"
/bin/chmod 644 "$DEST_PLIST"

echo "[2/5] Applying bluetoothd BLE override (SupportsMultipleAdvertising = false)..."
HOME=/var/root /usr/bin/defaults write "$DOMAIN" LE -dict SupportsMultipleAdvertising -bool false
echo "Current $DOMAIN LE value:"
HOME=/var/root /usr/bin/defaults read "$DOMAIN" LE || true

echo "[3/5] Loading LaunchDaemon..."
/bin/launchctl bootout "system/${LABEL}" 2>/dev/null || \
  /bin/launchctl unload -w "$DEST_PLIST" 2>/dev/null || true
if ! /bin/launchctl bootstrap system "$DEST_PLIST" 2>/dev/null; then
  /bin/launchctl load -w "$DEST_PLIST"
fi

echo "[4/5] Restarting bluetoothd and waiting 2s..."
/usr/bin/pkill -x bluetoothd || true
sleep 2

echo "[5/5] Checking recent bluetoothd logs (last 30s)..."
LOGS="$(/usr/bin/log show --last 30s --style compact --predicate 'process == "bluetoothd"' 2>/dev/null || true)"

MATCHED=0
for pattern in \
  "Overriding Multiple Advertising support" \
  "Using a single advertising instance" \
  "OI_OK"; do
  if printf '%s\n' "$LOGS" | /usr/bin/grep -qi -- "$pattern"; then
    echo "  [OK] Found log: $pattern"
    printf '%s\n' "$LOGS" | /usr/bin/grep -i -- "$pattern" | tail -n 3 | sed 's/^/       /'
    MATCHED=1
  fi
done

if printf '%s\n' "$LOGS" | /usr/bin/grep -qE 'STATUS 712|0x0098|status = 0x0098|LE_InitMultipleAdvertising'; then
  echo "  [WARN] Detected multi-advertising failure marker (712 / 0x0098) in last 30s:"
  printf '%s\n' "$LOGS" | /usr/bin/grep -E 'STATUS 712|0x0098|status = 0x0098|LE_InitMultipleAdvertising' | tail -n 5 | sed 's/^/       /'
  echo "         Note: entries prior to bluetoothd restart may still appear in the 30s window."
fi

if [[ "$MATCHED" -eq 0 ]]; then
  echo "  [INFO] No matching bluetoothd startup lines captured yet in the 2s window."
  echo "         Toggle Bluetooth Off/On or run ./bt_airdrop_diag.sh after a few seconds."
fi

echo
echo "[DONE] CSR8510 AirDrop BLE fix installed."
echo "       Verify OpenCore NVRAM also sets bluetoothExternalDongleFailed=<00> and"
echo "       bluetoothInternalControllerInfo=<14 zero bytes>, and BlueToolFixup.kext is loaded."
