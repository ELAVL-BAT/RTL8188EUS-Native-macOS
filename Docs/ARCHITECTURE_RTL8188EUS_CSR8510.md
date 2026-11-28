# Architecture: RTL8188EUS (`2357:010C`) + CSR8510 A10 (`0A12:0001`) on macOS

This document describes the combined Wi-Fi, AWDL/AirDrop, and Bluetooth Low Energy (BLE) architecture enabling an **RTL8188EUS** 2.4 GHz USB Wi-Fi dongle (`2357:010C`) and a **CSR8510 A10** USB Bluetooth 4.0 dongle (`0A12:0001`) to function together as a native macOS AirDrop-capable wireless combo on Intel macOS 13 Ventura and macOS 26 Tahoe (and portable to macOS 14/15).

---

## 1. End-to-End Stack Diagram

```
+----------------------------------------------------------------------------------+
|                            macOS User Space & Daemons                            |
|   Wi-Fi Menu / airportd            sharingd (AirDrop)        bluetoothd / CoreBT |
+-------------+-----------------------------+--------------------------+-----------+
              | en1 (IO80211Infra)          | awdl0 (IO80211AWDL)      | HCI / BLE
              v                             v                          |
+-----------------------------------------------------+                |
|  AirLayer Kext (OS-specific IO80211 vtable ABI)     |                |
|   - macOS 13 Ventura (22.*): RTL8188AirLayerVentura |                |
|   - macOS 26 Tahoe   (25.*): RTL8188AirLayer        |                |
|   - RTLAirNub -> RTLAirController -> RTLAwdInterface|                |
+-------------------------+---------------------------+                |
                          | RTLRadioABI (ABI-2)                        |
                          | callPlatformFunction("rtlRadio*")          |
                          v                                            v
+-----------------------------------------------------+   +------------------------+
|  TahoeRealtekWiFi.kext (IOProvider: IOUSBHostIface) |   | BlueToolFixup.kext     |
|   - RTWUSBController (gate-serialized radio ops)    |   | + Lilu.kext            |
|   - RTL8188EUS backend (2.4 GHz 802.11n)            |   | + LaunchDaemon:        |
|   - net80211 / rtwn RX/TX & data-hook tap           |   |   SupportsMultiple     |
+-------------------------+---------------------------+   |   Advertising = false  |
                          |                               +------------+-----------+
                          | USB Bulk/Ctrl                              | USB HCI
                          v                                            v
           +-----------------------------+              +--------------------------+
           | RTL8188EUS (VID 2357:010C)  |              | CSR8510 A10 (0A12:0001)  |
           | 2.4 GHz 802.11n USB Wi-Fi   |              | Bluetooth 4.0 + BLE      |
           +-----------------------------+              +--------------------------+
```

---

## 2. Wi-Fi & Software AWDL Plane (`TahoeRealtekWiFi.kext` + `RTL8188AirLayer*.kext`)

### 2.1 Radio Driver (`TahoeRealtekWiFi.kext`)
`TahoeRealtekWiFi.kext` attaches to the USB interface (`IOUSBHostInterface`) of the RTL8188EUS (`2357:010C`) via `RTWUSBController`. It manages USB control/bulk transfers, firmware upload, PHY/RF calibration, and 802.11 frame TX/RX.

To decouple hardware control from Apple's private `IO80211Family` / `IOSkywalkFamily` ABI (which varies across major macOS versions), `RTWUSBController` exposes `RTLRadioABI` (ABI-2, defined in `include/rtw/RTLRadioABI.h`) over `IOService::callPlatformFunction`:

- **Control & association**: `Abi`, `Mac`, `Status`, `Channels`, `ScanStart`, `ScanCopy`, `Join`, `Leave`
- **Data path**: `DataHook` (diverting delivered Ethernet frames at `ieee80211_enqueue_data`), `Tx`, `Tx80211`
- **AWDL scheduling**: `AwdlHook`, `SetChannel`, `AwdlOffch`, `AwdlRate`, `AwdlTxStat`

When no AirLayer client attaches, these hooks remain dormant.

### 2.2 IO80211 Presentation Layer (`RTL8188AirLayerVentura.kext` / `RTL8188AirLayer.kext`)
`RTLAirNub` matches `IOProviderClass = RTWUSBController` and spawns `RTLAirController`, which subclasses Apple's private `IO80211Controller` / `IO80211InfraProtocol` / `IO80211AWDLProtocol` hierarchy:

1. **macOS 13 Ventura (Darwin `22.*`)**: Built in `airlayer-ventura/` as `RTL8188AirLayerVentura.kext`.
2. **macOS 26 Tahoe (Darwin `25.*`)**: Built in `airlayer/` as `RTL8188AirLayer.kext` against `IO80211_25_6_0.h`.
3. **macOS 14 Sonoma (`23.*`) / macOS 15 Sequoia (`24.*`)**: Because Apple changes private `IO80211` / `IOSkywalk` class sizes and vtable slot layouts in every major release, running on 14 or 15 requires dumping the target kernelcache's vtables and regenerating the slot-exact header with `airlayer/Tools/re/gen_io80211.py`, then rebuilding `airlayer/`.

At boot, `VersionGate.h` compares the running `kern.osversion` against `KnownBuilds.inc` and only activates when the build is listed or explicitly permitted via `rtlairtrust=<build>`.

---

## 3. Bluetooth & BLE AirDrop Plane (`CSR8510 A10` + `BlueToolFixup` + LaunchDaemon)

AirDrop uses **two** radios in sequence:
1. **BLE (`bluetoothd` / `sharingd`)**: Advertises presence and discovers nearby Apple devices over Bluetooth Low Energy.
2. **AWDL (`awdl0` / Wi-Fi)**: Brings up the peer-to-peer Wi-Fi link to exchange mDNS/TLS/file payloads.

If BLE discovery or BLE advertising fails, `awdl0` is never triggered by `sharingd` and AirDrop stays blank.

### 3.1 Root Cause of CSR8510 A10 BLE Failure on macOS 12–26
With `Lilu.kext` + `BlueToolFixup.kext` and OpenCore NVRAM resets (`bluetoothExternalDongleFailed = <00>`, `bluetoothInternalControllerInfo = <14 zero bytes>`), macOS recognizes the CSR8510 A10 (`0A12:0001`) and enables Classic Bluetooth + basic LE transport.

However, as documented in `DrogaBox/RTL8814Native/Docs/AWDL_AIRDROP_BLE_CONTROLADOR.md` (§8), `bluetoothd` classifies USB dongles as `THIRD_PARTY_DONGLE` and defaults the internal capability `SupportsMultipleAdvertising` to `true`:

1. During BLE stack startup, `bluetoothd` calls `LE_InitMultipleAdvertising` (vendor multi-advertising command).
2. CSR8510 A10 hardware only implements a **single** standard BLE advertising instance and rejects multi-advertising initialization with error `152` (`stackDidStart status = 0x0098`, `STATUS 712 for location 3`).
3. Subsequent `LE_SetScanEnable` commands fail with `0x0C Command Disallowed`.
4. macOS still displays Bluetooth as **On**, masking the broken BLE state while AirDrop silently fails to discover or be discovered.

### 3.2 Verified Non-Invasive Fix (`bluetooth-csr8510/`)
Rather than patching the `bluetoothd` binary (which breaks code signatures and SIP/AMFI), `bluetoothd` honors the `com.apple.MobileBluetooth.debug` preference domain:

```sh
sudo defaults write com.apple.MobileBluetooth.debug LE -dict SupportsMultipleAdvertising -bool false
sudo pkill -x bluetoothd
```

With this preference set, `bluetoothd` logs:
- `Overriding Multiple Advertising support`
- `Using a single advertising instance`
- `OI_OK`

The LaunchDaemon [`bluetooth-csr8510/com.rtl8188eus.csr8510-airdrop-ble.plist`](../bluetooth-csr8510/com.rtl8188eus.csr8510-airdrop-ble.plist) ensures this override is applied automatically at boot (`RunAtLoad = true`) and restarts `bluetoothd` if it had already launched before the preference was written.

---

## 4. 2.4 GHz Channel 6 AWDL Bubble & MCC Behavior

Unlike dual-band adapters (`RTL8821CU` / `RTL8814AU`) that use 5 GHz AWDL social channel `149` or `44`, the **RTL8188EUS** is strictly **2.4 GHz-only**:

1. **Social channel selection (`rtlawdl_ch=6`)**: Forces AWDL parking/social slots onto 2.4 GHz Channel 6 (`2437 MHz`) instead of 5 GHz Channel 149.
2. **2.4 GHz bubble bypass (`rtlawdl_2g_bubble=1`)**: By default, Apple's `IO80211` AWDL router checks `isPeerRoutable` and drops peers heard only on 2.4 GHz (`"Peer discovered(on 2.4GHz only) and is outside bubble"`). `rtlawdl_2g_bubble=1` permits 2.4 GHz-only peers to remain routable.
3. **Why setting your router to Channel 6 matters**:
   - If your Mac is associated with a 2.4 GHz AP on Channel 1 or 11 while `rtlawdl_ch=6` is active, `rtlawdl_mcc=1` must repeatedly send PM null frames, hold TX queues, retune the single RF synthesizer to Channel 6 for AWDL windows, and retune back. That adds latency and causes packet loss on a single-band USB radio.
   - Configuring your home 2.4 GHz Wi-Fi AP to **Channel 6 (20 MHz)** puts both the infrastructure BSS and the AWDL social channel on the exact same frequency, avoiding off-channel retunes during AirDrop sessions.

---

## 5. Build, CI & Verification Flow

- **Local build**: `./build-all.sh` auto-detects `uname -r` (`22.*` → Ventura AirLayer, `25.*` → Tahoe AirLayer), or accepts `--all`, `--ventura`, `--tahoe`.
- **CI build**: [`.github/workflows/build-macos.yml`](../.github/workflows/build-macos.yml) builds all kexts, `rtwradio`, and `bluetooth-csr8510/` on Intel macOS (`macos-15-intel`) and packages signed `.zip` archives using `ditto -c -k --sequesterRsrc --keepParent` so kext executable permissions and ad-hoc signatures remain intact.
- **Runtime diagnostics**:
  - `bluetooth-csr8510/bt_airdrop_diag.sh` (USB IDs, loaded kexts, `com.apple.MobileBluetooth.debug` `LE` / `HCITraces`, NVRAM keys, `awdl0`, and `bluetoothd`/`sharingd` logs)
  - `Release/rtwradio status | channels | scan | results`
