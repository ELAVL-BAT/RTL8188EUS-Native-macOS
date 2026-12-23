# RTL8188EUS + Budget CSR8510 Clone for macOS — Native Wi-Fi & Bluetooth Audio

Native macOS Wi-Fi and classic Bluetooth audio stack for a **TP-Link RTL8188EUS** (`2357:010C`, 2.4 GHz 802.11n USB Wi-Fi) paired with a budget **CSR8510 clone** (`0A12:0001`, `bcdDevice = 0x0134`, BlueCore4-ROM Bluetooth 2.0 + EDR) on Intel Hackintosh systems. I put this together because I had a TP-Link dongle and a 50 cent Bluetooth adapter laying around and wanted to see if I could get them working natively on macOS.

![macOS 26 Tahoe native Wi-Fi (RTL8188EUS) and Bluetooth audio (CSR8510 clone) working](Docs/poc-wifi-bt.png)

## What Works & Known Limitations

| Feature | Status | Notes |
|---|---|---|
| **Native Wi-Fi (2.4 GHz)** | ✅ Working | Verified on **macOS 26 Tahoe (`25G450`)** using `TahoeRealtekWiFi.kext` + `RTL8188AirLayer.kext` (`en*`, native Wi-Fi menu, DHCP/DNS/TCP/UDP over 802.11n HT20). |
| **Bluetooth Audio** | ✅ Working | Verified on **macOS 26 Tahoe (`25G450`)** using `CSR8510USBConfig.kext` (`v0.3.3`) + `BlueToolFixup.kext` + `Lilu.kext`. Intended for **wireless headphones and speakers** (A2DP / AVRCP). |
| **AirDrop / Continuity / Handoff** | ❌ **Not supported (no BLE)** | **Hard hardware limitation:** the 50-cent `0A12:0001` (`bcdDevice = 0x0134`) clone is **Bluetooth 2.0 + EDR** and has **no Bluetooth Low Energy (BLE) radio** in silicon. Modern AirDrop requires BLE (Bluetooth 4.0+) to discover devices and wake up `awdl0`. No kext or config patch can add BLE to BT 2.0 hardware. |
| **5 GHz Wi-Fi** | ❌ Not supported | RTL8188EUS is strictly single-band **2.4 GHz** (1T1R 802.11n). |
| **Software AWDL (`rtlawdl=1`)** | ⚠️ Keep **disabled** | Do **not** add `rtlawdl=1` on RTL8188EUS + BT 2.0 clones. It cannot enable AirDrop without BLE, and early `awdl0` initialization can stall RTL8188EUS RX (resulting in "No Networks" / failed joins). Use `rtlair=2 rtlairtrust=<build>` only. |

> **Need file sharing with an iPhone without new hardware?** Use **[LocalSend](https://localsend.org/)** on both macOS and iPhone — it works over normal Wi-Fi or Ethernet with no BLE or AWDL required. If you specifically want **native AirDrop**, swap the BT 2.0 clone for a genuine **Bluetooth 4.0+ (BLE)** dongle (for example a real CSR8510 A10 with `bcdDevice = 0x8891` or Broadcom BCM20702A0), and ideally pair it with a dual-band 5 GHz USB Wi-Fi adapter (`RTL8821CU` / `RTL8814AU`).

## What's in this repository

| Component | Path | Role |
|---|---|---|
| `TahoeRealtekWiFi.kext` | `kext/`, `src/`, `include/`, `firmware/`, `vendor/` | USB Wi-Fi radio driver (`RTWUSBController`) with `RTL8188EUS` backend and `RTLRadioABI` (ABI-2) |
| `RTL8188AirLayer.kext` | `airlayer/` | Native `IO80211` / Skywalk layer for **macOS 26 Tahoe** (Darwin `25.*`; portable to 14/15 via `airlayer/Tools/re/gen_io80211.py`) |
| `RTL8188AirLayerVentura.kext` | `airlayer-ventura/` | Native `IO80211` layer for **macOS 13 Ventura** (Darwin `22.*`) |
| `CSR8510USBConfig.kext` | `bluetooth-csr8510/CSR8510USBConfig/` | `v0.3.3` Lilu plugin enabling `0A12:0001` (`bcdDevice = 0x0134`) BlueCore4-ROM BT 2.0 + EDR clones on macOS 12+ for classic Bluetooth audio |
| Optional genuine-CSR8510 BLE scripts | `bluetooth-csr8510/` | LaunchDaemon + diagnostic scripts (`SupportsMultipleAdvertising = false`) **only** for genuine BT 4.0 BLE CSR8510 A10 (`bcdDevice = 0x8891`) dongles, plus OpenCore snippet |
| `rtwradio` CLI | `tools/rtwradio.c` | User-space radio-ABI diagnostic tool (`status`, `channels`, `scan`, `results`, `tx`) |
| Architecture Guide | `Docs/ARCHITECTURE_RTL8188EUS_CSR8510.md` | Technical overview of the stack, verified Tahoe fixes, and why AirDrop/BLE is out of scope on BT 2.0 clones |

## Architecture

```text
  macOS User Space & Frameworks (unchanged)
  ┌──────────────────────────┬──────────────────────────┐
  │ Wi-Fi Menu / airportd    │ Bluetooth / bluetoothd   │
  │ (no AirDrop: no BLE)     │ (audio: headphones/spk)  │
  └────────────┬─────────────┴────────────┬─────────────┘
               │ (native en*)             │ (classic BT / A2DP / AVRCP)
               ▼                          │
  ┌────────────────────────────────────┐  │  ┌──────────────────────────┐
  │ RTL8188AirLayer.kext (macOS 26)    │  │  │ CSR8510USBConfig.kext    │
  │   OR                               │  │  │ (v0.3.3 Lilu plugin)     │
  │ RTL8188AirLayerVentura (macOS 13)  │  │  │ + BlueToolFixup + Lilu   │
  └────────────┬───────────────────────┘  │  └────────────┬─────────────┘
               │ RTLRadioABI (ABI-2)      │               │
               ▼                          ▼               │
  ┌────────────────────────────────────┐  USB HCI         │
  │ TahoeRealtekWiFi.kext              │  (BT 2.0 + EDR)  │
  │ (RTWUSBController)                 │                  │
  └────────────┬───────────────────────┘                  │
               │ USB (Wi-Fi)                              │
               ▼                                          ▼
     RTL8188EUS (2357:010C)                   CSR8510 Clone (0A12:0001)
     TP-Link 2.4 GHz 802.11n                  bcdDevice 0x0134 (no BLE)
                                              Wireless headphones & speakers
```

## Compatibility Matrix

| macOS Version | Darwin | AirLayer Kext | Native Wi-Fi (2.4 GHz) | Bluetooth Audio (BT 2.0 Clone) | AirDrop | Notes |
|---|---|---|---|---|---|---|
| **macOS 26 Tahoe** | `25.*` | `RTL8188AirLayer.kext` | ✅ Verified (`25G450`) | ✅ Verified (`25G450`) | ❌ No BLE | Daily-driver config: `rtlair=2 rtlairtrust=25G450` |
| **macOS 13 Ventura** | `22.*` | `RTL8188AirLayerVentura.kext` | ⚠️ Prebuilt (not re-verified here) | ⚠️ Prebuilt | ❌ No BLE | Use `airlayer-ventura/build_ventura.sh` |
| **macOS 14 Sonoma** | `23.*` | Rebuild `airlayer/` | ⚠️ Requires `gen_io80211.py` | ⚠️ Needs Tahoe/target offset check | ❌ No BLE | No pre-generated IO80211 header shipped |
| **macOS 15 Sequoia** | `24.*` | Rebuild `airlayer/` | ⚠️ Requires `gen_io80211.py` | ⚠️ Needs Tahoe/target offset check | ❌ No BLE | Same as Sonoma 14 above |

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

Prebuilt `.zip` artifacts are produced by GitHub Actions ([`.github/workflows/build-macos.yml`](.github/workflows/build-macos.yml)).

## OpenCore Installation

Keep a known-good backup EFI on a USB drive before testing kernel extensions.

1. **Download Acidanthera dependencies** (not bundled in this repo):
   - [`Lilu.kext`](https://github.com/acidanthera/Lilu/releases)
   - [`BlueToolFixup.kext`](https://github.com/acidanthera/BrcmPatchRAM/releases) (from BrcmPatchRAM)

2. **Copy kexts to `EFI/OC/Kexts/`** and add to `config.plist` → `Kernel` → `Add` in this exact order (see [`bluetooth-csr8510/opencore-combo-snippet.plist`](bluetooth-csr8510/opencore-combo-snippet.plist)):

   | Order | Kext | MinKernel | MaxKernel | Notes |
   |---|---|---|---|---|
   | 1 | `Lilu.kext` | *(empty)* | *(empty)* | Required by `BlueToolFixup.kext` and `CSR8510USBConfig.kext` |
   | 2 | `BlueToolFixup.kext` | `21.0.0` | *(empty)* | Enables third-party USB BT on macOS 12+ |
   | 3 | `CSR8510USBConfig.kext` | `21.0.0` | *(empty)* | Fixes USB/HCI init on `0A12:0001` (`bcdDevice = 0x0134`) BT 2.0 clones |
   | 4 | `TahoeRealtekWiFi.kext` | `22.0.0` | *(empty)* | Must load **before** AirLayer |
   | 5 | `RTL8188AirLayerVentura.kext` | `22.0.0` | `22.99.99` | Enable on macOS 13 Ventura; disable on 14–26 |
   | 6 | `RTL8188AirLayer.kext` | `25.0.0` | *(empty)* | Enable on macOS 26 Tahoe (or 14/15 with rebuilt header) |

   **Do not** load `IO80211FamilyLegacy`, `IOSkywalkFamily`, `AirPortBrcmNIC`, or Broadcom Bluetooth firmware kexts (`BrcmPatchRAM3`, `BrcmFirmwareRepo`).

3. **Configure `NVRAM` → `Add` & `Delete`** under `7C436110-AB2A-4BBB-A880-FE41995C9F82`:
   - `bluetoothExternalDongleFailed` = `<00>` (Data: `AA==`)
   - `bluetoothInternalControllerInfo` = `<0000000000000000000000000000>` (Data, 14 zero bytes: `AAAAAAAAAAAAAAAAAAA=`)
   - Add `boot-args`, `bluetoothExternalDongleFailed`, and `bluetoothInternalControllerInfo` to `NVRAM` → `Delete` → `7C436110-AB2A-4BBB-A880-FE41995C9F82` so stale values reset cleanly across boots.
   - Set `boot-args` (replace `<build>` with `sw_vers -buildVersion`, e.g. `25G450` on Tahoe 26.7.5 or `22G120` on Ventura):

     ```text
     rtlair=2 rtlairtrust=<build>
     ```

   | Boot-arg | Purpose |
   |---|---|
   | `rtlair=2` | Enable AirLayer native Wi-Fi control + data plane |
   | `rtlairtrust=<build>` | Allow AirLayer VersionGate to start on your macOS build string |

   Do **not** add `rtlawdl=1` / `rtlawdl_tx=1` / `rtlawdl_mcc=1` on this RTL8188EUS + BT 2.0 clone combo — AirDrop requires BLE hardware, and enabling `rtlawdl=1` can stall RTL8188EUS RX during initialization.

## Bluetooth Setup & Troubleshooting

### Budget `0A12:0001` (`bcdDevice = 0x0134`) BT 2.0 + EDR Clone
This is the adapter this project was built around — strictly for **wireless headphones and speakers (classic Bluetooth audio: A2DP / AVRCP)**, not AirDrop or BLE accessories.

`CSR8510USBConfig.kext` (`v0.3.3`) applies three fixes required on macOS 12–26 so `bluetoothd` brings the dongle up instead of stalling:
1. Configures the USB device and caps Isochronous alt setting selection so `bcdDevice = 0x0134` clones (which only expose alt settings `0..2`) initialize cleanly.
2. Treats `HCI_Read_Local_Extended_Features` failures (`0x01 Unknown HCI Command` on BT 2.0 + EDR BlueCore4-ROM clones) as non-fatal so `bluetoothd` finishes startup.
3. Flips `OI_HciIfc_SendCommand_USB` `bmRequestType` from `0x21` to `0x20` so vendor/HCI control commands do not stall endpoint 0 with `0xe00002d6` timeouts.

**Sleep/wake workaround:** After repeated sleep/wake cycles that power-cycle the USB port, `bluetoothd` can get stuck blinking "Searching..." with `status=1205`. Restarting the daemon restores audio immediately:

```sh
sudo killall bluetoothd
```

### Optional: Genuine CSR8510 A10 (`bcdDevice = 0x8891`) with BLE
If you replace the 50-cent BT 2.0 clone with a **genuine Bluetooth 4.0+ BLE CSR8510 A10** (`bcdDevice = 0x8891`), `bluetoothd` defaults `SupportsMultipleAdvertising` to `true` and fails `LE_InitMultipleAdvertising` with `0x0098` (`712`). Only in that case, install the optional LaunchDaemon override:

```sh
cd bluetooth-csr8510
chmod +x install_csr8510_airdrop.sh uninstall_csr8510_airdrop.sh bt_airdrop_diag.sh
sudo ./install_csr8510_airdrop.sh
```

To diagnose Bluetooth/HCI state (or toggle HCI file tracing):

```sh
./bt_airdrop_diag.sh
sudo ./bt_airdrop_diag.sh --hci-trace
```

To remove the optional LaunchDaemon:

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

- **DrogaBox** ([`DrogaBox/RTL8814Native`](https://github.com/DrogaBox/RTL8814Native)): AirLayer architecture, `RTLRadioABI` design, `IO80211` reverse engineering, and the genuine CSR8510 A10 `SupportsMultipleAdvertising` analysis.
- **schorpy** ([`schorpy/RTL8821CU`](https://github.com/schorpy/RTL8821CU) / [`schorpy/TahoeRealtekWiFi`](https://github.com/schorpy/TahoeRealtekWiFi)): `unified-airlayer` integration and `RTL88AirLayer` port.
- **MaLd0n / DNMTechLabs** ([`danielnmaldonado/TahoeRealtekWiFi`](https://github.com/danielnmaldonado/TahoeRealtekWiFi)): Upstream macOS USB Realtek Wi-Fi driver.
- **OpenBSD** (`net80211`, `rtwn`) & **FreeBSD** (`rtwn`).
- **Linux kernel** (`rtlwifi`, `rtw88`, `rtl8xxxu`), `linux-firmware`, and `wireless-regdb`.
- **Acidanthera**: `Lilu`, `BlueToolFixup` (`BrcmPatchRAM`), and `MacKernelSDK`.

Full third-party provenance and notices: [CREDITS.md](CREDITS.md).

Licensed under **GPL-2.0**; see [LICENSE-GPL-2.0.txt](LICENSE-GPL-2.0.txt) and [airlayer/LICENSE](airlayer/LICENSE). Firmware and BSD/ISC vendor components retain their respective licenses under `firmware/` and `vendor/`.
