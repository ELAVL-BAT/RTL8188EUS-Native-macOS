#!/bin/bash
# Uninstall the CSR8510 A10 AirDrop BLE LaunchDaemon and remove the
# com.apple.MobileBluetooth.debug LE override.
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail

LABEL="com.rtl8188eus.csr8510-airdrop-ble"
DEST_PLIST="/Library/LaunchDaemons/${LABEL}.plist"
DOMAIN="com.apple.MobileBluetooth.debug"

if [[ "$(uname -s)" != "Darwin" ]]; then
  echo "[ERROR] This script must be run on macOS." >&2
  exit 1
fi

if [[ "${EUID:-$(id -u)}" -ne 0 ]]; then
  echo "[ERROR] Please run with sudo: sudo $0" >&2
  exit 1
fi

echo "[1/4] Unloading LaunchDaemon (if loaded)..."
/bin/launchctl bootout "system/${LABEL}" 2>/dev/null || \
  /bin/launchctl unload -w "$DEST_PLIST" 2>/dev/null || true

echo "[2/4] Removing $DEST_PLIST..."
/bin/rm -f "$DEST_PLIST"

echo "[3/4] Deleting $DOMAIN LE override..."
HOME=/var/root /usr/bin/defaults delete "$DOMAIN" LE 2>/dev/null || true
if [[ -f "/Library/Preferences/${DOMAIN}.plist" ]]; then
  /usr/bin/defaults delete "/Library/Preferences/${DOMAIN}.plist" LE 2>/dev/null || true
fi

echo "[4/4] Restarting bluetoothd..."
/usr/bin/pkill -x bluetoothd || true

echo "[DONE] CSR8510 AirDrop BLE LaunchDaemon and preference override removed."
