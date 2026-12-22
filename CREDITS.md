# Credits and third-party acknowledgements

**This fork:** [ELAVL-BAT/RTL8188EUS-Native-macOS](https://github.com/ELAVL-BAT/RTL8188EUS-Native-macOS) — RTL8188EUS Tahoe adaptations, HT RX rate & AWDL off-channel fixes, `RTL8188AirLayer` / `RTL8188AirLayerVentura` packaging, and `CSR8510USBConfig.kext` (`bluetooth-csr8510/`).

**Upstream `TahoeRealtekWiFi` copyright (retained under GPL-2.0):** © 2026 DNMTechLabs ([danielnmaldonado/TahoeRealtekWiFi](https://github.com/danielnmaldonado/TahoeRealtekWiFi), [dnmtechlabs@gmail.com](mailto:dnmtechlabs@gmail.com)), with `unified-airlayer` integration by [schorpy/TahoeRealtekWiFi](https://github.com/schorpy/TahoeRealtekWiFi).

This repository combines original Hackintosh integration and fixes with upstream code, firmware, specifications, and implementation references from independent projects. Neither this fork nor any upstream notice replaces or transfers any third-party copyright. Original author notices, license terms, and source-specific provenance remain applicable and are retained with their respective files.

## Linux and Realtek wireless driver credits

The `TahoeRealtekWiFi` core source draws on the work of Linux wireless developers and Realtek driver contributors. Depending on the component, this includes imported or adapted implementation material, hardware tables and definitions, and reference implementations. Credits include:

- [Linux kernel](https://github.com/torvalds/linux) wireless and Realtek drivers, including `rtw88`, `rtl8xxxu`, and `rtlwifi`.
- Realtek Corporation, for relevant hardware definitions, HALMAC components, driver material and separately licensed firmware.
- [RinCat/RTL88x2BU-Linux-Driver](https://github.com/RinCat/RTL88x2BU-Linux-Driver), for pinned Realtek HALMAC/chip identity source references.
- [lwfinger/rtw88](https://github.com/lwfinger/rtw88) and [lwfinger/rtl8xxxu](https://github.com/lwfinger/rtl8xxxu), for documented Linux driver references.
- [aircrack-ng/rtl8812au](https://github.com/aircrack-ng/rtl8812au), for documented RTL8812AU technical references.
- Linux firmware maintainers and contributors of the firmware images whose origins and redistribution conditions are tracked under `firmware/`.
- Linux wireless-regdb contributors, whose original license is retained under `vendor/wireless-regdb/LICENSE`.

Individual contributors, including Jes Sorensen and Larry Finger where credited by the imported files, retain their own notices. Exact upstream revisions, selected licenses, per-component attribution, and the distinction between imported code and reference-only material are recorded in the `*-Upstream.json` files under `src/` and in the original [TahoeRealtekWiFi](https://github.com/danielnmaldonado/TahoeRealtekWiFi) repository's `docs/SOURCES.md`.

## Native macOS Wi-Fi Layer (AirLayer)

- [DrogaBox](https://github.com/DrogaBox), author of [RTL8814Native](https://github.com/DrogaBox/RTL8814Native): the AirLayer (`airlayer/`, renamed here to `RTL8188AirLayer.kext`, originally `RTL8814AirLayer`) that presents the adapter to macOS as an Apple Wi-Fi card, the `rtlRadio*` radio ABI design (`include/rtw/RTLRadioABI.h`), the IO80211 class layouts, the reverse engineering of the macOS IO80211 / Skywalk / AWDL stack, and the genuine CSR8510 A10 `SupportsMultipleAdvertising` analysis (`AWDL_AIRDROP_BLE_CONTROLADOR.md` §8). GPL-2.0; see [airlayer/LICENSE](airlayer/LICENSE) and [airlayer/README.md](airlayer/README.md) for the upstream commit and the changes made here.
- [schorpy](https://github.com/schorpy) ([`schorpy/RTL8821CU`](https://github.com/schorpy/RTL8821CU) / [`schorpy/TahoeRealtekWiFi`](https://github.com/schorpy/TahoeRealtekWiFi)): `unified-airlayer` integration and `RTL88AirLayer` port.

## Bluetooth (`CSR8510USBConfig.kext`)

- `CSR8510USBConfig.kext` (`bluetooth-csr8510/CSR8510USBConfig/`) is a Lilu plugin authored in this fork to enable classic Bluetooth 2.0 + EDR audio on budget `0A12:0001` (`bcdDevice = 0x0134`, BlueCore4-ROM) clones on macOS 12+.

## Other upstream contributors (not Linux-derived)

- [OpenBSD](https://github.com/openbsd/src): `rtwn`, `net80211`, protocol and cryptographic code, with original BSD/ISC and other notices preserved.
- [FreeBSD](https://github.com/freebsd/freebsd-src): Realtek `rtwn` source and radio/descriptor reference implementations, credited according to each file.
- [OpenIntelWireless/itlwm](https://github.com/OpenIntelWireless/itlwm): the macOS-compatible `net80211` integration and related source adaptations.
- [xen-proc/rtl8812au-macos](https://github.com/xen-proc/rtl8812au-macos): documented Realtek RF register/readback references.
- Apple: macOS kernel frameworks (`IOKit`, `IO80211Family`, `IOSkywalkFamily`) the kexts build against.

## Acidanthera dependencies (`Lilu`, `BlueToolFixup`, `MacKernelSDK`)

- [Acidanthera/Lilu](https://github.com/acidanthera/Lilu) (BSD-3-Clause): required runtime dependency for `CSR8510USBConfig.kext` (which builds and loads as a Lilu plugin) and for `BlueToolFixup.kext`. Not bundled in this repository.
- [Acidanthera/BrcmPatchRAM](https://github.com/acidanthera/BrcmPatchRAM) (`BlueToolFixup.kext`, BSD-3-Clause): required runtime dependency for third-party USB Bluetooth controllers on macOS 12+. Not bundled in this repository.
- [Acidanthera/MacKernelSDK](https://github.com/acidanthera/MacKernelSDK) (BSD-3-Clause): pinned macOS kernel build SDK fetched during compilation, not bundled into this repository.

## Licenses and source provenance

The GPL-2.0 project license does not supersede separately licensed upstream components. In particular, preserve source-level copyright notices, SPDX identifiers, permissions and conditions for BSD/ISC/MIT components, and the separate firmware redistribution terms. Refer to:

- [LICENSE-GPL-2.0.txt](LICENSE-GPL-2.0.txt)
- [vendor/itl80211/LICENSE.itlwm](vendor/itl80211/LICENSE.itlwm)
- [vendor/wireless-regdb/LICENSE](vendor/wireless-regdb/LICENSE)
- [firmware/urtwn-license](firmware/urtwn-license) and [firmware/LICENCE.rtlwifi_firmware.txt](firmware/LICENCE.rtlwifi_firmware.txt)
- [airlayer/LICENSE](airlayer/LICENSE)
- Component-specific license files and `*-Upstream.json` provenance under `src/`.

This acknowledgement file is a directory of credits, not a relicensing statement or a claim of authorship over upstream code.
