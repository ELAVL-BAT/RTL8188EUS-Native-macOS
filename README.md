# RTL8188EUS + CSR8510 A10 for macOS — Native Wi-Fi, Bluetooth & AirDrop

> **Experimental.** Combines a Realtek **RTL8188EUS** (`2357:010C`, 2.4 GHz 802.11n USB Wi-Fi) adapter with a **CSR8510 A10** (`0A12:0001`, USB Bluetooth 4.0 / BLE) dongle to provide native macOS Wi-Fi (`en1`), Bluetooth, BLE discovery/advertising, and software AWDL (`awdl0`) for AirDrop on Intel macOS.

## What's in this repository

| Component | Path | Role |
|---|---|---|
| `TahoeRealtekWiFi.kext` | `kext/`, `src/`, `include/`, `firmware/`, `vendor/` | USB Wi-Fi radio driver (`RTWUSBController`) with `RTL8188EUS` backend and `RTLRadioABI` (ABI-2) |
| `RTL8188AirLayerVentura.kext` | `airlayer-ventura/` | Native `IO80211` + `awdl0` layer for **macOS 13 Ventura** (Darwin `22.*`) |
| `RTL8188AirLayer.kext` | `airlayer/` | Native `IO80211` + `awdl0` layer for **macOS 26 Tahoe** (Darwin `25.*`; portable to 14/15 via `airlayer/Tools/re/gen_io80211.py`) |
| CSR8510 BLE AirDrop Fix | `bluetooth-csr8510/` | LaunchDaemon + scripts fixing `bluetoothd` BLE `LE_InitMultipleAdvertising` (`0x0098` / `712`) failure on CSR8510 A10, plus OpenCore snippet |
| `rtwradio` CLI | `tools/rtwradio.c` | User-space radio-ABI diagnostic tool (`status`, `channels`, `scan`, `results`, `tx`) |
| Architecture Guide | `Docs/ARCHITECTURE_RTL8188EUS_CSR8510.md` | Deep dive into `RTLRadioABI`, AirLayer, 2.4 GHz AWDL bubble, and CSR8510 BLE internals |

## Architecture

```
  macOS User Space & Frameworks (unchanged)
  ┌──────────────────────────┬─────────────────────────┬──────────────────────────┐
  │ Wi-Fi Menu / airportd    │ AirDrop / sharingd      │ Bluetooth / bluetoothd   │
  └────────────┬─────────────┴───────┬─────────────────┴────────────┬─────────────┘
               │ (en1)               │ (awdl0)         (BLE adv/scan)│
               ▼                     ▼                              │
  ┌────────────────────────────────────────────┐       ┌────────────▼─────────────┐
  │ RTL8188AirLayerVentura.kext (macOS 13)     │       │ LaunchDaemon:            │
  │   OR                                       │       │ SupportsMultiple         │
  │ RTL8188AirLayer.kext        (macOS 26/14+) │       │ Advertising = false      │
  └────────────────────┬───────────────────────┘       ├──────────────────────────┤
                       │ RTLRadioABI (ABI-2)           │ BlueToolFixup.kext       │
                       │ rtlRadio* callPlatformFunction│ (+ Lilu.kext)            │
                       ▼                               └────────────┬─────────────┘
  ┌────────────────────────────────────────────┐                    │
  │ TahoeRealtekWiFi.kext (RTWUSBController)   │                    │
  └────────────────────┬───────────────────────┘                    │
                       │ USB (Wi-Fi)                                │ USB (HCI / BLE)
                       ▼                                            ▼
             RTL8188EUS (2357:010C)                       CSR8510 A10 (0A12:0001)
             2.4 GHz 802.11n Wi-Fi                        Bluetooth 4.0 / BLE
```

## Compatibility Matrix

| macOS Version | Darwin | AirLayer Kext | Native Wi-Fi (`en1`) | Bluetooth + BLE AirDrop Fix | AWDL / AirDrop (`awdl0`) | Notes |
|---|---|---|---|---|---|---|
| **macOS 13 Ventura** | `22.*` | `RTL8188AirLayerVentura.kext` | ✅ Native | ✅ With `BlueToolFixup` + `bluetooth-csr8510` | ⚠️ 2.4 GHz Ch. 6 only | Prebuilt target via `airlayer-ventura/build_ventura.sh` |
| **macOS 26 Tahoe** | `25.*` | `RTL8188AirLayer.kext` | ✅ Native | ✅ With `BlueToolFixup` + `bluetooth-csr8510` | ⚠️ 2.4 GHz Ch. 6 only | Prebuilt target via `airlayer/build_airlayer.sh` |
| **macOS 14 Sonoma** | `23.*` | Rebuild `airlayer/` | ⚠️ Requires `gen_io80211.py` | ✅ With `BlueToolFixup` + `bluetooth-csr8510` | ⚠️ After `gen_io80211.py` | No pre-generated IO80211 header shipped; extract vtables via `airlayer/Tools/re/gen_io80211.py` |
| **macOS 15 Sequoia** | `24.*` | Rebuild `airlayer/` | ⚠️ Requires `gen_io80211.py` | ✅ With `BlueToolFixup` + `bluetooth-csr8510` | ⚠️ After `gen_io80211.py` | Same as Sonoma 14 above |

### 2.4 GHz Channel 6 AirDrop Limitations & Tip

- **Single-band 2.4 GHz radio**: The RTL8188EUS only supports **2.4 GHz** (no 5 GHz band, so it cannot tune to AWDL social channels 44 or 149).
- **2.4 GHz bubble gating**: macOS `IO80211` normally treats peers discovered only on 2.4 GHz as unroutable (`"Peer discovered(on 2.4GHz only) and is outside bubble"`). You **must** pass `rtlawdl_ch=6 rtlawdl_2g_bubble=1` in `boot-args`.
- **Router-on-Channel-6 tip**: When your Mac is connected to a 2.4 GHz Wi-Fi network on Channel 1 or 11, the single-radio RTL8188EUS must time-slice (`rtlawdl_mcc=1`) between your router's channel and AWDL Channel 6, causing off-channel retune overhead and dropped frames. **Set your 2.4 GHz Wi-Fi router to Channel 6 (20 MHz)** so your Wi-Fi BSS and AWDL share the same channel with zero off-channel switching.
- Keep expectations realistic: 2.4 GHz AirDrop works best at short range with a clear line of sight (a short USB extension cable away from PC case USB 3.0 interference helps significantly), and iPhone-to-Mac or Mac-to-iPhone with **Everyone for 10 Minutes** enabled.

## Build

Requires an Intel Mac with full Xcode (`x86_64` target). On first run, `build.command` fetches the pinned `Acidanthera/MacKernelSDK` commit into `MacKernelSDK/`.

```sh
# Auto-detect running OS (Darwin 22.* -> Ventura, Darwin 25.* -> Tahoe)
./build-all.sh

# Or select explicitly:
./build-all.sh --ventura   # TahoeRealtekWiFi.kext + rtwradio + RTL8188AirLayerVentura.kext
./build-all.sh --tahoe     # TahoeRealtekWiFi.kext + rtwradio + RTL8188AirLayer.kext
./build-all.sh --all       # Build everything into Release/
```

Individual build commands:

```sh
./build.command --kext                                          # -> Release/TahoeRealtekWiFi.kext
(cd airlayer-ventura && ./build_ventura.sh)                     # -> airlayer-ventura/Build/RTL8188AirLayerVentura.kext
(cd airlayer && ./build_airlayer.sh)                            # -> airlayer/Build/RTL8188AirLayer.kext
clang -O2 -Wall tools/rtwradio.c -framework IOKit -framework CoreFoundation -o Release/rtwradio
```

Prebuilt `.zip` artifacts are also produced by GitHub Actions ([`.github/workflows/build-macos.yml`](.github/workflows/build-macos.yml)).

## OpenCore Installation

Keep a known-good backup EFI on a USB drive before testing kernel extensions.

1. **Download Acidanthera dependencies** (not bundled in this repo):
   - [`Lilu.kext`](https://github.com/acidanthera/Lilu/releases)
   - [`BlueToolFixup.kext`](https://github.com/acidanthera/BrcmPatchRAM/releases) (from BrcmPatchRAM)

2. **Copy kexts to `EFI/OC/Kexts/`** and add to `config.plist` → `Kernel` → `Add` in this exact order (see [`bluetooth-csr8510/opencore-combo-snippet.plist`](bluetooth-csr8510/opencore-combo-snippet.plist)):

   | Order | Kext | MinKernel | MaxKernel | Notes |
   |---|---|---|---|---|
   | 1 | `Lilu.kext` | *(empty)* | *(empty)* | Required by `BlueToolFixup.kext` |
   | 2 | `BlueToolFixup.kext` | `21.0.0` | *(empty)* | Enables third-party USB BT on macOS 12+ |
   | 3 | `TahoeRealtekWiFi.kext` | `22.0.0` | *(empty)* | Must load **before** AirLayer |
   | 4 | `RTL8188AirLayerVentura.kext` | `22.0.0` | `22.99.99` | Enable on macOS 13 Ventura; disable on 14–26 |
   | 5 | `RTL8188AirLayer.kext` | `25.0.0` | *(empty)* | Enable on macOS 26 Tahoe (or 14/15 with rebuilt header) |

   **Do not** load `IO80211FamilyLegacy`, `IOSkywalkFamily`, `AirPortBrcmNIC`, or Broadcom Bluetooth firmware kexts (`BrcmPatchRAM3`, `BrcmFirmwareRepo`).

3. **Configure `NVRAM` → `Add` & `Delete`** under `7C436110-AB2A-4BBB-A880-FE41995C9F82`:
   - `bluetoothExternalDongleFailed` = `<00>` (Data: `AA==`)
   - `bluetoothInternalControllerInfo` = `<0000000000000000000000000000>` (Data, 14 zero bytes: `AAAAAAAAAAAAAAAAAAA=`)
   - Add `boot-args`, `bluetoothExternalDongleFailed`, and `bluetoothInternalControllerInfo` to `NVRAM` → `Delete` → `7C436110-AB2A-4BBB-A880-FE41995C9F82` so stale values reset cleanly across boots.
   - Set `boot-args` (replace `<build>` with `sw_vers -buildVersion`, e.g. `22G120` on Ventura or `25G342` on Tahoe):

     ```text
     rtlair=2 rtlawdl=1 rtlawdl_tx=1 rtlawdl_mcc=1 rtlawdl_ch=6 rtlawdl_2g_bubble=1 rtlairtrust=<build>
     ```

   | Boot-arg | Purpose |
   |---|---|
   | `rtlair=2` | Enable AirLayer native Wi-Fi control + data plane (`en1`) |
   | `rtlawdl=1` | Create `awdl0` virtual AWDL interface |
   | `rtlawdl_tx=1` | Enable AWDL frame transmission (required for AirDrop) |
   | `rtlawdl_mcc=1` | Enable Multi-Channel Concurrency time-slicing between BSS and AWDL |
   | `rtlawdl_ch=6` | Park AWDL social channel on 2.4 GHz Channel 6 (RTL8188EUS has no 5 GHz radio) |
   | `rtlawdl_2g_bubble=1` | Allow 2.4 GHz-only AWDL peers inside the AirDrop routing bubble |
   | `rtlairtrust=<build>` | Allow AirLayer VersionGate to start on your macOS build string |

## CSR8510 A10 (`0A12:0001`) BLE AirDrop Setup

On macOS 12–26, `BlueToolFixup.kext` allows the CSR8510 A10 to initialize, so Bluetooth shows **On** in System Settings—but `bluetoothd` defaults `SupportsMultipleAdvertising` to `true` for `THIRD_PARTY_DONGLE`. Because the CSR8510 A10 only supports a single BLE advertising instance, `LE_InitMultipleAdvertising` fails with status `152` (`0x0098`, `STATUS 712 for location 3`) and `LE_SetScanEnable` fails with `0x0C Command Disallowed`, silently breaking AirDrop BLE discovery and advertising.

Install the persistent LaunchDaemon fix (no `bluetoothd` binary patching required):

```sh
cd bluetooth-csr8510
chmod +x install_csr8510_airdrop.sh uninstall_csr8510_airdrop.sh bt_airdrop_diag.sh
sudo ./install_csr8510_airdrop.sh
```

What `install_csr8510_airdrop.sh` does:
1. Installs [`com.rtl8188eus.csr8510-airdrop-ble.plist`](bluetooth-csr8510/com.rtl8188eus.csr8510-airdrop-ble.plist) to `/Library/LaunchDaemons/` (`root:wheel`, `644`).
2. Writes `com.apple.MobileBluetooth.debug` → `LE` → `SupportsMultipleAdvertising = false`.
3. Restarts `bluetoothd` and checks the last 30s of `bluetoothd` logs for `Overriding Multiple Advertising support`, `Using a single advertising instance`, and `OI_OK`.

To diagnose Bluetooth / BLE / AWDL state (or toggle HCI file tracing):

```sh
./bt_airdrop_diag.sh
sudo ./bt_airdrop_diag.sh --hci-trace
```

To remove the LaunchDaemon and preference override:

```sh
sudo ./uninstall_csr8510_airdrop.sh
```

## Diagnostics (`rtwradio`)

```sh
sudo Release/rtwradio status
sudo Release/rtwradio channels
sudo Release/rtwradio scan
sudo Release/rtwradio results
```

## Credits & License

- **DrogaBox** ([`DrogaBox/RTL8814Native`](https://github.com/DrogaBox/RTL8814Native)): AirLayer architecture, `RTLRadioABI` design, `IO80211`/AWDL reverse engineering, and the CSR8510 `SupportsMultipleAdvertising` root-cause analysis (`AWDL_AIRDROP_BLE_CONTROLADOR.md` §8).
- **schorpy** ([`schorpy/RTL8821CU`](https://github.com/schorpy/RTL8821CU) / [`schorpy/TahoeRealtekWiFi`](https://github.com/schorpy/TahoeRealtekWiFi)): `unified-airlayer` integration and `RTL88AirLayer` port.
- **MaLd0n / DNMTechLabs** ([`danielnmaldonado/TahoeRealtekWiFi`](https://github.com/danielnmaldonado/TahoeRealtekWiFi)): Upstream macOS USB Realtek Wi-Fi driver.
- **OpenBSD** (`net80211`, `rtwn`) & **FreeBSD** (`rtwn`).
- **Linux kernel** (`rtlwifi`, `rtw88`, `rtl8xxxu`), `linux-firmware`, and `wireless-regdb`.
- **Acidanthera**: `Lilu`, `BlueToolFixup` (`BrcmPatchRAM`), and `MacKernelSDK`.

Full third-party provenance and notices: [CREDITS.md](CREDITS.md).

Licensed under **GPL-2.0**; see [LICENSE-GPL-2.0.txt](LICENSE-GPL-2.0.txt) and [airlayer/LICENSE](airlayer/LICENSE). Firmware and BSD/ISC vendor components retain their respective licenses under `firmware/` and `vendor/`.
