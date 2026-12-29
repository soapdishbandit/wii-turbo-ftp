# Wii Turbo FTP — Project 80

High-speed wired FTP for Nintendo Wii homebrew, derived from Mitchell Vizensky's [libwiieth](https://github.com/hotdog-face/libwiieth).

**Status:** 1.2 is a community release, tested on one Wii with one adapter. Independent review and community testing are welcome. A prebuilt Homebrew Channel package is available under Releases; keep backups.

## Hardware requirements — wired Ethernet only

**A compatible Wii USB-to-Ethernet (LAN) adapter is required. Wii Turbo FTP does not transfer files over the Wii's built-in Wi-Fi.** The PC and Wii must be reachable on the same trusted local network, with the Wii connected via Ethernet. A wired PC connection is recommended for maximum throughput.

- Tested adapter: Apple A1277, ASIX AX88772 (USB VID:PID `0b95:7720`). Other adapters, including the official Wii LAN adapter, need community validation; not every USB Ethernet chipset is supported.
- A wired connection must be selected and tested in Wii Settings. Since 1.0.1, no saved Wi-Fi connection is needed.

**USB power matters:** The Wii may not reliably power both a USB-to-Ethernet adapter and a bus-powered USB hard drive simultaneously. Our tested setup needed supplemental HDD power. Prefer a self-powered HDD/enclosure with its own AC adapter, or a suitable externally powered USB solution that supplies the drive without backfeeding power into the Wii. An ordinary unpowered USB splitter does not provide additional power. If you experience disconnections, mount failures or unstable transfers, check the power supply before troubleshooting software. A separate power supply is not necessary for an HDD that already has adequate independent power.

## Why Project 80?
I wanted a convenient way to transfer my own game backups over my existing wired home network, without unplugging the Wii’s USB hard drive and attaching it to my computer each time. A Wii-compatible Ethernet adapter seemed like the solution, but existing FTP transfer speeds were disappointingly slow. That practical frustration became Project 80: targeting sustained 80 Mbps (10 MB/s) PC-to-Wii file transfers.

## Benchmarks
Average speeds in MB/s for whole transfers, start to finish, measured December 29, 2026 (1.1.0 figures: December 27):

| 256 MiB files | 1.1.0 | **1.2** | Change |
|---|---:|---:|---:|
| PC to USB hard drive | 10.54 | **11.39** | +8% |
| USB hard drive to PC | 11.72 | **11.73** | same |
| PC to SD card | 8.48 | **8.55** | same |
| SD card to PC | 11.73 | **11.73** | same |

| One 2,000 MiB file, 1.2 | MB/s |
|---|---:|
| PC to USB hard drive | **11.45** |
| USB hard drive to PC | **11.85** |

- The most 100 Mbps Ethernet can carry is about 11.87 MB/s.
- 1.2 figures average three runs for the hard drive and two for the SD card; the 2,000 MiB file ran once. Every file was read back and matched, with no network or drive errors.
- Tested on one original Wii (IOS58) with an Apple A1277 adapter, a FAT32 USB hard drive with extra power, a FAT32 SD card and a wired Linux PC. Your results will depend on your hardware.

## Features
- SD and FAT32 USB storage, live transfer dashboard and free-space reporting.
- Direct ASIX USB Ethernet driver and lwIP; two queued sends for downloads, faster USB controller timing during USB drive transfers (restored on exit), and buffered storage I/O.
- Sleeping USB drives get time to wake, and a failed drive command is repeated once.
- Problems are saved to `error-log.txt` on the SD card.
- Temporary native network configuration handoff and restoration, with no persistent profile writes.
- Manual A startup; HOME/START safe shutdown.
- Client IPv4 allowlist. This is not password authentication; FTP is plaintext. Trusted isolated LAN only. Never expose to the internet.

## Performance setup
For best performance, enable IEEE 802.3x Ethernet flow control (pause frames) on the relevant wired switch ports if supported. Verify 100 Mbps full duplex. Results depend on the adapter, switch, client and storage; flow control is a tuning recommendation, not a universal requirement or a guarantee.

## Build and installation (experimental)
See BUILD.md. Download the release ZIP and extract its apps folder to the SD card root. Alternatively build from source and copy the resulting wiieth-turboftp.dol as boot.dol along with meta.xml, icon.png and clients.example.txt into apps/skynet-turbo-ftp-v02. Copy clients.example.txt to clients.txt in apps/skynet-turbo-ftp-v02 and replace the documentation example address with your trusted computer's actual IPv4 address. Missing or malformed configuration disables FTP. The handoff requires exactly one selected connection, wired and tested, and temporarily tells the Wii to use no interface of its own; ambiguous configurations fail closed. An already selected wireless profile has a separate no-op path, not broadly hardware-tested. Launch via HBC with IOS58/AHB access, press A, connect to displayed IP on port 21 in passive binary mode. SITE XSIZE followed by byte count supplies an expected upload size for progress percentage and ETA. Keep backups; don't unplug during I/O. Restart the Wii after any shutdown warning.

Only one adapter/console/storage combination has been validated. Other adapters, SD-only operation and profile configurations need testing. FAT32 individual file size limit applies.

## Roadmap: Wii Turbo FTP Manager (planned PC companion)

A separate desktop companion application is planned to make transferring personally owned Wii and GameCube backups easier. An early private prototype exists; the public companion app is not included in this release.

Planned features:
- Browse local backups and queue transfers to the Wii's SD card or USB drive.
- Convert Dolphin RVZ images to ISO using DolphinTool; convert supported Wii images to WBFS when appropriate using a compatible conversion utility.
- Automatically stage files in compatible folder layouts, with FAT32-aware size checks and split WBFS support where needed.
- Show conversion and transfer progress, estimated time remaining, and optional SHA-256 verification.
- Simplify connection setup and avoid unplugging the Wii's storage for routine transfers.

These are roadmap goals, not features of the currently downloadable Wii app. No game files will be distributed.

## Support the project

Wii Turbo FTP is free and open source. If you find it useful and would like to support future development, hardware testing, or the planned desktop companion, [buy me a coffee](https://buymeacoffee.com/soapdishbandit). Contributions are entirely optional; no features are locked behind payments. Thank you!

## Credits and development disclosure
Jeremy B. (soapdishbandit) — project creator/maintainer, requirements, direction, extensive hands-on testing on original hardware, repeated launch and transfer cycles, performance observations and validation. ChatGPT (OpenAI) — AI-assisted implementation and the substantial code changes, debugging, optimization, build scripts and documentation, directed and tested by Jeremy. Claude (Anthropic) — AI-assisted implementation of the 1.0.1 network handoff, the 1.1.0 and 1.2 speed changes, the USB drive fixes, and their tests. This is a heavily AI-assisted project; human hardware testing is not a substitute for independent source review.

- Mitchell Vizensky (hotdog-face): original libwiieth and WIIZARD project; Ethernet driver and networking foundation.
- wei134102: AX88772B/C receive fix and clearer IP address timeout (pull request #2).
- Extrems and libogc2 contributors, including Sven Peter, Michael Wiedenbauer (shagkur), Dave Murphy (WinterMute), tueidj, rodries and Tantric: underlying libraries and original USB mass-storage implementation. Modified storage driver retains its original notice.
- lwIP contributors: TCP/IP stack.
- devkitPro contributors: development toolchain.
- WiiXplorer/FTPii contributors: inspiration and native-network comparison tool, not a claim that their FTP source was reused.

See LICENSE, lwip/COPYING and third_party for existing notices. Experimental SITE tuning commands remain in the code; avoid using them outside controlled testing. The binary ZIP includes additional linked-library notices and the release includes pinned dependency sources. This is a practical notice review, not a legal certification. See BUILD.md and PUBLIC-RELEASE-GATE.md. No endorsement by upstream developers implied.
