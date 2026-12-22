# Architecture: RTL8188EUS (`2357:010C`) + Budget CSR8510 Clone (`0A12:0001`) on macOS

This document describes the native macOS **Wi-Fi** and **classic Bluetooth audio** stack combining a **TP-Link RTL8188EUS** 2.4 GHz USB Wi-Fi adapter (`2357:010C`) and a budget **CSR8510 clone** (`0A12:0001`, `bcdDevice = 0x0134`, BlueCore4-ROM Bluetooth 2.0 + EDR) on Intel macOS 26 Tahoe (with a Ventura `22.*` layer kept in-tree).

**AirDrop is not supported on this hardware combo** because the budget `bcdDevice = 0x0134` clone has **no Bluetooth Low Energy (BLE)** radio. Bluetooth in this project is intentionally targeted at **wireless headphones and speakers** (classic Bluetooth audio: A2DP / AVRCP).

---

## 1. End-to-End Stack Diagram

```text
+----------------------------------------------------------------------------------+
|                            macOS User Space & Daemons                            |
|       Wi-Fi Menu / airportd                        bluetoothd / CoreAudio BT     |
|     (no AirDrop: no BLE hardware)                (wireless headphones/speakers)  |
+------------------+---------------------------------------------+-----------------+
                   | native en* (IO80211Infra)                   | Classic BT HCI
                   v                                             | (A2DP / AVRCP)
+-----------------------------------------------------+          |
|  AirLayer Kext (OS-specific IO80211 vtable ABI)     |          |
|   - macOS 26 Tahoe   (25.*): RTL8188AirLayer        |          |
|   - macOS 13 Ventura (22.*): RTL8188AirLayerVentura |          |
|   - RTLAirNub -> RTLAirController                   |          |
+-------------------------+---------------------------+          |
                          | RTLRadioABI (ABI-2)                  |
                          | callPlatformFunction("rtlRadio*")    |
                          v                                      v
+-----------------------------------------------------+   +------------------------+
|  TahoeRealtekWiFi.kext (IOProvider: IOUSBHostIface) |   | CSR8510USBConfig.kext  |
|   - RTWUSBController (gate-serialized radio ops)    |   | (v0.3.3 Lilu plugin)   |
|   - RTL8188EUS backend (2.4 GHz 802.11n HT20)       |   | + BlueToolFixup.kext   |
|   - net80211 / rtwn RX/TX & data-hook tap           |   | + Lilu.kext            |
+-------------------------+---------------------------+   +------------+-----------+
                          |                                            |
                          | USB Bulk/Ctrl                              | USB HCI
                          v                                            v
           +-----------------------------+              +--------------------------+
           | RTL8188EUS (VID 2357:010C)  |              | CSR8510 Clone (0A12:0001)|
           | TP-Link 2.4 GHz 802.11n     |              | bcdDevice 0x0134         |
           | (no 5 GHz radio)            |              | BT 2.0 + EDR (no BLE)    |
           +-----------------------------+              +--------------------------+
```

---

## 2. Wi-Fi Plane (`TahoeRealtekWiFi.kext` + `RTL8188AirLayer*.kext`)

### 2.1 Radio Driver (`TahoeRealtekWiFi.kext`)
`TahoeRealtekWiFi.kext` attaches to the USB interface (`IOUSBHostInterface`) of the RTL8188EUS (`2357:010C`) via `RTWUSBController`. It manages USB control/bulk transfers, firmware upload, PHY/RF calibration, and 802.11 frame TX/RX.

To decouple hardware control from Apple's private `IO80211Family` / `IOSkywalkFamily` ABI (which varies across major macOS versions), `RTWUSBController` exposes `RTLRadioABI` (ABI-2, defined in `include/rtw/RTLRadioABI.h`) over `IOService::callPlatformFunction`:

- **Control & association**: `Abi`, `Mac`, `Status`, `Channels`, `ScanStart`, `ScanCopy`, `Join`, `Leave`
- **Data path**: `DataHook` (diverting delivered Ethernet frames at `ieee80211_enqueue_data`), `Tx`, `Tx80211`
- **Optional experimental AWDL hooks**: `AwdlHook`, `SetChannel`, `AwdlOffch`, `AwdlRate`, `AwdlTxStat` (unused unless `rtlawdl=1` is passed; keep disabled on RTL8188EUS + BT 2.0 clones)

### 2.2 IO80211 Presentation Layer (`RTL8188AirLayer.kext` / `RTL8188AirLayerVentura.kext`)
`RTLAirNub` matches `IOProviderClass = RTWUSBController` and spawns `RTLAirController`, which subclasses Apple's private `IO80211Controller` / `IO80211InfraProtocol` hierarchy:

1. **macOS 26 Tahoe (Darwin `25.*`)**: Built in `airlayer/` as `RTL8188AirLayer.kext` against `IO80211_25_6_0.h`. Verified live on `26.7.5 (25G450)`.
2. **macOS 13 Ventura (Darwin `22.*`)**: Built in `airlayer-ventura/` as `RTL8188AirLayerVentura.kext`.
3. **macOS 14 Sonoma (`23.*`) / macOS 15 Sequoia (`24.*`)**: Requires dumping the target kernelcache's vtables and regenerating the slot-exact header with `airlayer/Tools/re/gen_io80211.py`, then rebuilding `airlayer/`.

At boot, `VersionGate.h` compares the running `kern.osversion` against `KnownBuilds.inc` and only activates when the build is listed or explicitly permitted via `rtlairtrust=<build>`.

### 2.3 Verified macOS 26 Tahoe (`25G450`) Wi-Fi Fixes
- **HT RX rate double-offset (`TahoeRealtekWiFi.kext`, `kext/RTWFamilyDataPath.inc`)**: On RTL8188EU hardware, `RXDW3[5:0]` (`rxmcs`) already uses the unified hardware rate index (`0..11` CCK/OFDM when `rxht=0`, `12..19` for HT MCS0..MCS7 when `rxht=1`). Guarded the `+12U` normalization with `old.packet.rate_index < 12U` so 802.11n HT RX frames are no longer shifted to `24..31` and dropped by `acceptsLegacyReceiveRate()` on 1T1R hardware (which caused "connects cleanly, no internet").
- **Skywalk TX checksum offload (`RTL8188AirLayer.kext 0.33.0`)**: Overrode `IO80211InfraInterface::getHardwareAssists()` to return `0` so Skywalk software-finalizes TCP/UDP checksums in-place via `_pkt_copy_from_mbuf` before `txAction`.
- **Fast RF-only off-channel hop & `radioOffchState_` cleanup (`TahoeRealtekWiFi.kext` build `70`)**: Switched normal `radio88EAwdlOffch` hops from full `rtwn_set_chan()` (`~44.5 ms`) to `rtwn_rf_write(R92C_RF_CHNLBW)` and cleared `radioOffchState_` on disconnect, warm `radioJoin`/`radioLeave`, and `offch(0)` when not linked.

---

## 3. Bluetooth Audio Plane (`CSR8510USBConfig.kext` + `BlueToolFixup` + `Lilu`)

This project uses a budget `0A12:0001` (`bcdDevice = 0x0134`, Firmware `v3164`) **BlueCore4-ROM Bluetooth 2.0 + EDR** dongle specifically for **wireless headphones and speakers** (classic Bluetooth A2DP / AVRCP audio).

### 3.1 Verified `CSR8510USBConfig.kext` (`v0.3.3`) Patches for `bcdDevice = 0x0134`
1. **USB configuration & Isoch alt limit**: Configures the USB device and avoids selecting unsupported Isochronous alt settings (these clones only expose alt settings `0..2`).
2. **Non-fatal `HCI_Read_Local_Extended_Features`**: Patches `initCmdReadLocalExtendedFeaturesCB()` in `bluetoothd` so `0x01 Unknown HCI Command` errors on BT 2.0 + EDR controllers are treated as non-fatal (`status = 0`), allowing initialization to finish instead of crash-looping.
3. **HCI control `bmRequestType` fix (`0x21 -> 0x20`)**: Patches `OI_HciIfc_SendCommand_USB` so control endpoint 0 does not stall with `0xe00002d6` 5-second timeouts.

### 3.2 Sleep / Wake Recovery
After multiple sleep/wake cycles that power-cycle the USB port, `bluetoothd` can get stuck blinking "Searching..." with `OI_HCIIfc_SendHciCommand failed (status=1205)`. Running `sudo killall bluetoothd` immediately restores Bluetooth audio.

---

## 4. Why AirDrop Does Not Work Here (and Optional Genuine BT 4.0 Notes)

AirDrop requires **two** radios in sequence:
1. **BLE (Bluetooth 4.0+ Low Energy)**: `bluetoothd` / `sharingd` broadcast and scan Apple Continuity advertisements to discover nearby devices and trigger `awdl0`.
2. **AWDL (`awdl0` / Wi-Fi)**: Brings up a direct peer-to-peer Wi-Fi link for mDNS, TLS, and file payloads (preferring 5 GHz channels `149` or `44`).

On the hardware this repo targets:
- **No BLE in silicon**: The `0A12:0001` (`bcdDevice = 0x0134`) clone is **Bluetooth 2.0 + EDR** only. It cannot send or receive BLE advertisements at all, so modern AirDrop discovery never triggers regardless of proximity or software patches.
- **2.4 GHz-only Wi-Fi**: RTL8188EUS has no 5 GHz radio, and enabling `rtlawdl=1` on Tahoe `25G450` stalled RTL8188EUS RX during early `awdl0` setup (`RTWDiagRXAggregates` froze after initial port/channel setup, leading to `RTWDiagScanBeaconFrames = 0` and "No Networks").
- **Recommended daily-driver boot-args**: `rtlair=2 rtlairtrust=<build>` (keep `rtlawdl=1` off).
- **Recommended AirDrop alternative without new hardware**: **[LocalSend](https://localsend.org/)** over normal Wi-Fi or Ethernet.

### Optional Notes for Genuine CSR8510 A10 (`bcdDevice = 0x8891`, BT 4.0 BLE)
Only if you replace the BT 2.0 clone with a **genuine BT 4.0+ BLE CSR8510 A10 (`bcdDevice = 0x8891`)**:
- `bluetoothd` defaults `SupportsMultipleAdvertising` to `true` for `THIRD_PARTY_DONGLE`. Genuine CSR8510 A10 hardware only exposes a single BLE advertising instance and rejects `LE_InitMultipleAdvertising` with `0x0098` (`712`), causing `LE_SetScanEnable` to fail with `0x0C Command Disallowed`.
- `bluetooth-csr8510/install_csr8510_airdrop.sh` installs the non-invasive LaunchDaemon [`bluetooth-csr8510/com.rtl8188eus.csr8510-airdrop-ble.plist`](../bluetooth-csr8510/com.rtl8188eus.csr8510-airdrop-ble.plist), which writes `com.apple.MobileBluetooth.debug` → `LE` → `SupportsMultipleAdvertising = false` at boot.
- For reliable native AirDrop, pair a real BLE dongle with a dual-band 5 GHz USB Wi-Fi adapter supported by this driver stack (`RTL8821CU` / `RTL8814AU`).

---

## 5. Build, CI & Verification Flow

- **Local build**: `./build-all.sh` auto-detects `uname -r` (`22.*` → Ventura AirLayer, `25.*` → Tahoe AirLayer), or accepts `--all`, `--ventura`, `--tahoe`.
- **CI build**: [`.github/workflows/build-macos.yml`](../.github/workflows/build-macos.yml) builds all kexts, `rtwradio`, and `bluetooth-csr8510/` on Intel macOS (`macos-15-intel`) and packages signed `.zip` archives using `ditto -c -k --sequesterRsrc --keepParent` so kext executable permissions and ad-hoc signatures remain intact.
- **Runtime diagnostics**:
  - `bluetooth-csr8510/bt_airdrop_diag.sh` (USB IDs, loaded kexts, `com.apple.MobileBluetooth.debug` `LE` / `HCITraces`, NVRAM keys, and `bluetoothd` logs)
  - `Release/rtwradio status | channels | scan | results`
