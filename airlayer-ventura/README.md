# AirLayer Ventura (`RTL8188AirLayerVentura.kext`)

Native classic `IO80211Family` layer for **macOS 13 Ventura (`Darwin 22`)**, driving `RTWUSBController` (`TahoeRealtekWiFi.kext`) exclusively via `../include/rtw/RTLRadioABI.h` (ABI-2, `callPlatformFunction`).

## Why this kext exists

- **macOS 14 Sonoma / 15 Sequoia / 26 Tahoe** use Skywalk (`IO80211InfraProtocol` / `IOSkywalkFamily`), served by `../airlayer/` (`RTL88AirLayer.kext`).
- **macOS 13.7 Ventura (`Darwin 22`)** still uses classic `IO80211Controller` + `IO80211Interface` from `com.apple.iokit.IO80211Family`.

This kext attaches to `IOProviderClass: RTWUSBController` and activates **only** when:
1. `version_major == 22` (macOS 13 Ventura).
2. Boot-arg `rtlair >= 2` is present (for example `rtlair=2`).
3. The `RTWUSBController` provider answers `rtlRadioAbi == 2` (`RTL_RADIO_ABI`).

> **Note on `RTWUSBController` ABI-2 admission:** In `../kext/RTWUSBController.cpp`, `radioABIAdmits()` currently returns `profile_ != nullptr` (dual-band RTW88/8812AU/8814AU station backends). If you adapt `RTWUSBController` for additional chipsets, ensure `rtlRadioAbi` returns `2` (`RTL_RADIO_ABI`).

## Files

- `Source/IO80211Ventura.h` — Classic `IO80211Controller` / `IO80211Interface` / `apple80211_*` declarations (uses Acidanthera `MacKernelSDK` `<IOKit/80211/...>` when available, with a self-contained standalone fallback).
- `Source/RTL8188VenturaController.hpp` / `.cpp` — `RTL8188VenturaController` implementation:
  - `RTLRadioABI.h` ABI-2 `callPlatformFunction` bridge (`rtlRadioAbi`, `rtlRadioMac`, `rtlRadioSetMac`, `rtlRadioChannels`, `rtlRadioScanStart`, `rtlRadioScanCopy`, `rtlRadioJoin`, `rtlRadioLeave`, `rtlRadioStatus`, `rtlRadioDataHook`, `rtlRadioTx`, `rtlRadioAwdlHook`, `rtlRadioTx80211`, `rtlRadioAwdlPort`, `rtlRadioAwdlOffch`).
  - Native Ventura Wi-Fi menu ioctls (`apple80211Request`: power, scan/scan-multiple, scan results, WPA2-PSK/Open associate with PBKDF2-SHA1 PMK derivation, disassociate, SSID, BSSID, channel, state, op_mode, auth_type, phy_mode, supported_channels, 2.4 GHz HT card_capabilities, country_code, rssi, noise, rate, rate_set, mcs, ht_capability, txpower, driver/hw version, cipher_key, link_changed_event_data).
  - Full RX/TX Ethernet mbuf bridge (`IO80211Interface::inputPacket` / `outputPacket`).
  - Experimental AWDL Channel-6 monitor/diagnostic hook (`rtlawdl=1`) publishing `RTLAwdlVenturaDiag` in IORegistry.
- `Info.plist` — `io.github.rtl8188eus.RTL8188AirLayerVentura`, linking `com.apple.iokit.IO80211Family: 1.0`, `com.apple.iokit.IONetworkingFamily: 1.5.0`, KPI `22.0.0`.
- `build_ventura.sh` — Builds `Build/RTL8188AirLayerVentura.kext` (`clang++`, `ld -kext`, `MacKernelSDK`, ad-hoc `codesign`).

## Build

On macOS with Xcode / Command Line Tools installed:

```sh
cd airlayer-ventura
./build_ventura.sh
# Output: Build/RTL8188AirLayerVentura.kext
```

Options:
- `./build_ventura.sh --standalone` — compile using the self-contained fallback declarations in `Source/IO80211Ventura.h` instead of `MacKernelSDK/Headers/IOKit/80211/`.
- `RTW_OFFLINE=1 ./build_ventura.sh` — disallow downloading `MacKernelSDK` (reuses `../MacKernelSDK` or `airlayer-ventura/MacKernelSDK` if present).

## Boot-args

| Boot-arg | Effect |
|---|---|
| `rtlair=2` | Activates `RTL8188AirLayerVentura.kext` on macOS 13 (`Darwin 22`) |
| `rtlawdl=1` | Enables experimental AWDL Channel-6 passive RX monitor (`RTLAwdlVenturaDiag` in IORegistry) |

## OpenCore / Kext Order

Load `TahoeRealtekWiFi.kext` before `RTL8188AirLayerVentura.kext` (`MinKernel: 22.0.0`, `MaxKernel: 22.99.99`). Disable `RTL88AirLayer.kext` (`airlayer/`) on Ventura, as `RTL88AirLayer.kext` targets macOS 26 Skywalk.

## AWDL Caveats

- With `rtlawdl=1`, this kext attaches `rtlRadioAwdlHook`, probes `rtlRadioTx80211` / `rtlRadioAwdlPort` / `rtlRadioAwdlOffch`, and publishes Channel-6 AWDL frame statistics under `RTLAwdlVenturaDiag` in IORegistry.
- **Full software AWDL (`awdl0`) on macOS 13 Ventura requires `IO80211P2PInterface` vtable matching**, which is not implemented here. On macOS 14 / 15 / 26, Skywalk `RTL88AirLayer.kext` provides full `awdl0`.

## Vtable Verification on Real macOS 13.7 Hardware

Before relying on a build on a live macOS 13.7 Hackintosh:

1. Check `RTLAirVenturaFingerprint` and `RTLAirVenturaLog` in IORegistry:
   ```sh
   ioreg -r -c RTWUSBController -d 2
   ```
   Verify `IO80211Controller` and `IO80211Interface` class sizes and superclasses are non-zero and match `MacKernelSDK`.
2. Inspect `IO80211Family.kext` symbols on the target macOS 13.7 machine to verify `IO80211Controller` and `IO80211Interface` vtable order (`apple80211Request`, `createWorkLoop`, `getWorkLoop`, `createInterface`, `configureInterface`, `IO80211Interface::postMessage`).
3. Always keep a working EFI backup on USB before loading a new kernel extension.
