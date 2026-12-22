# AirLayer (`RTL8188AirLayer.kext`) for TahoeRealtekWiFi / RTL8188EUS

This folder holds the native `IO80211Family` / Skywalk layer that lets macOS use
supported Realtek USB Wi-Fi radios (both single-band 2.4 GHz radios like
**RTL8188EUS** `2357:010C` and dual-band radios) as a native Wi-Fi card: the
macOS Wi-Fi menu on `en1`, and `awdl0` for AirDrop. The layer does not touch
hardware directly; it drives the radio through the radio ABI (`rtlRadio*` calls
via `IOService::callPlatformFunction`), defined in
`../include/rtw/RTLRadioABI.h` and implemented by `RTWUSBController`.

## Origin and license

The layer is the work of DrogaBox, from
[DrogaBox/RTL8814Native](https://github.com/DrogaBox/RTL8814Native)
(`Source/AirLayer`, `Source/IO80211`, the radio ABI header and the gate
tool), at upstream commit `86b00f7` (2026-11-24). It is licensed under the
GPL-2.0; see `LICENSE` in this folder.

Changes made here:

- Renamed from `RTL8814AirLayer.kext` / `RTL88AirLayer.kext` to
  `RTL8188AirLayer.kext` (bundle ID `io.github.rtl8188eus.RTL8188AirLayer`).
- `Source/AirLayer/Info-Tahoe.plist`: personality attaching `RTLAirNub` to
  `RTWUSBController` (default in `build_airlayer.sh`).
- Fixes in `RTLAirLayer.cpp` and `VersionGate.h` (WPA2 passphrase to PMK,
  SAE handling, MAC address, OS version gate).
- Single-band 2.4 GHz support: probes `rtlRadioChannels` at attach to set
  `_has5GHz`, omits dual-band capability bit 29 (`p[7] & 0x20 == 0`) when
  2.4 GHz-only, returns `kIOReturnUnsupported` from `getVHT_CAPABILITY`,
  exposes 20 MHz 1T1R HT MCS0–MCS7, parks AWDL on Channel 6 by default,
  forces `_mccCross = 0`, caps `_rateMax <= 4`, and filters out 5 GHz
  channel slots (`ch > 14`) so `rtlRadioAwdlOffch` only receives `0` or
  `1..13`.
- `rtlawdl_2g_bubble=1` boot-arg for testing 2.4 GHz-only AWDL peer routing.

## Build

```sh
cd airlayer
./build_airlayer.sh          # -> Build/RTL8188AirLayer.kext
```

## 2.4 GHz Single-Band Mode (RTL8188EUS)

When `rtlRadioChannels` reports no 5 GHz channels (`!_has5GHz`):

- `getCARD_CAPABILITIES` keeps dual-band capability bit 29 clear so
  `IO80211AWDLPeerManager` schedules Channel 6 (`[6 0 0 0 0 0 0 0 6 0 0 0 0 0 0 0]`)
  instead of nonexistent 5 GHz channels.
- `getVHT_CAPABILITY` returns `kIOReturnUnsupported` and `getHT_CAPABILITY`
  advertises 20 MHz 1T1R MCS0–MCS7.
- AWDL parks on Channel `6` by default (instead of `149`), keeps `_mccCross = 0`,
  caps the AWDL data rate ladder at `_rateMax <= 4`, and drops 5 GHz slots.
- **Router tip (Channel 6):** If you associate to a 2.4 GHz Wi-Fi router,
  configuring the router on **Channel 6** keeps both infrastructure Wi-Fi and
  the 2.4 GHz AWDL social channel on the same channel, avoiding MCC
  off-channel switching overhead.
- **`rtlawdl_2g_bubble=1` (opt-in AirDrop bubble test):** Apple's
  `IO80211AWDLPeerManager::isPeerRoutable` normally rejects 2.4 GHz-only peers
  with `"Peer discovered(on 2.4GHz only) and is outside bubble"` unless RSSI
  meets the close-range threshold. With `rtlawdl_2g_bubble=1` on a 2.4 GHz-only
  radio, received 2.4 GHz AWDL Action frames with valid RSSI weaker than
  `-48 dBm` and `>= -85 dBm` report `-48 dBm` in `actionFrameReport` metadata
  (while logging the real RSSI in `RTLAwdlLog` / `RTLAirLayerLog`).

## Regenerating `IO80211_*.h` for Sonoma 14 / Sequoia 15 / Tahoe 26

The current build targets macOS 26.x / Darwin 25.x using
`Source/IO80211/IO80211_25_6_0.h`. At boot, `VersionGate.h` checks the running
kernel's Darwin major version, class sizes, superclasses, and build number
against `Source/AirLayer/KnownBuilds.inc` (generated from `Tools/airlayer_builds.txt`).

To target another macOS release (**Sonoma 14 / Darwin 23**, **Sequoia 15 / Darwin 24**,
or a new **Tahoe 26 / Darwin 25** point release where `IO80211Family` / `IOSkywalkFamily`
vtable slots or class sizes changed):

1. Dump the kernel collection vtables for the target macOS build (`vt_<Class>.txt`
   for `IOService`, `IOEthernetController`, `IOSkywalkInterface`,
   `IOSkywalkNetworkInterface`, `IOSkywalkEthernetInterface`,
   `IO80211SkywalkInterface`, `IO80211InfraInterface`, `IO80211InfraProtocol`,
   `IO80211Controller`, `AppleBCMWLANSkywalkInterface`, `AppleBCMWLANCore`).
2. Regenerate the header and `.inc` files using `Tools/re/gen_io80211.py`:
   ```sh
   python3 Tools/re/gen_io80211.py <dump_dir> Source/IO80211/IO80211_<ver>.h
   ```
   Also check `SIZES` in `Tools/re/gen_io80211.py`, the `IO80211VirtualInterface` /
   `IO80211AWDLProtocol` layouts in `Source/AirLayer/AWDLInterface.h`, and the
   non-virtual `__asm` symbols in `RTLAirLayer.cpp` / `AWDLInterface.cpp` if
   classes changed between Darwin versions.
3. Update `Source/AirLayer/RTLAirLayer.hpp` and `Tools/airlayer_gate.py` to
   point to the new `IO80211_<ver>.h`, and update `darwin <major>` in
   `Tools/airlayer_builds.txt`.
4. Boot the target build with `rtlairtrust=<build>`, verify with
   `python3 Tools/airlayer_gate.py status`, then run
   `python3 Tools/airlayer_gate.py learn --yes` and rebuild with
   `./build_airlayer.sh`.

## Boot-args

| Boot-arg | Effect |
|---|---|
| `rtlair=2` | Layer active: native Wi-Fi (scan, join, data) |
| `rtlawdl=1` | Creates `awdl0` |
| `rtlawdl_tx=1` | AWDL transmit (needed for AirDrop) |
| `rtlawdl_mcc=1` | Serve AWDL slots while associated off the social channels |
| `rtlawdl_2g_bubble=1` | On 2.4 GHz-only radios, report `-48 dBm` for AF RSSI in `[-85, -49] dBm` |
| `rtlawdl_ch=N` | Preferred park channel (`6`, `44`, `149`, or `0`; defaults to `6` on 2.4 GHz-only) |
| `rtlawdl_ratemax=N` | Cap the AWDL data rate (index into 6/12/24/36/48/54/65 Mb/s; capped `<= 4` on 2.4 GHz-only) |
| `rtlairtrust=<build>` | Start on a macOS build not yet in `Tools/airlayer_builds.txt` |

> **Recommended daily-driver config on RTL8188EUS + BT 2.0 clones:** use `rtlair=2 rtlairtrust=<build>` only and keep `rtlawdl=1` disabled. Budget `0A12:0001` (`bcdDevice = 0x0134`) Bluetooth clones have no BLE radio (so native AirDrop discovery cannot work), and early `awdl0` initialization can stall RTL8188EUS RX.

## Status

Verified for native 2.4 GHz Wi-Fi on macOS 26.7.5 (`25G450`) with RTL8188EUS (`2357:010C`, `RTL8188AirLayer.kext 0.33.0` + `TahoeRealtekWiFi.kext`). AirDrop / AWDL remains experimental and is **not** supported with BT 2.0 clones that lack BLE. Originally adapted from dual-band testing on macOS 26.7.3 (`25G342`) with RTL8821CU.
