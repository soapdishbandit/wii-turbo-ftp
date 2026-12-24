# Wii Turbo FTP — Project 80

High-speed wired FTP for Nintendo Wii homebrew, derived from Mitchell Vizensky's [libwiieth](https://github.com/hotdog-face/libwiieth).

**Status:** community-testing release candidate. The personal v1.0.0 passed hardware validation. The public RC removes a local game-specific disk warmup. The downstream CIDR2 build has now passed a single SD-only hardware upload/download test with an AX88772B/C-family adapter; see the separate measurements below. Independent review and community testing are welcome. A prebuilt Homebrew Channel package is available under Releases; use disposable test files and backups.

## Hardware requirements — wired Ethernet only

**A compatible Wii USB-to-Ethernet (LAN) adapter is required. Wii Turbo FTP does not transfer files over the Wii's built-in Wi-Fi.** The PC and Wii must be reachable on the same trusted local network, with the Wii connected via Ethernet. A wired PC connection is recommended for maximum throughput.

- Tested adapter: Apple A1277, ASIX AX88772 (USB VID:PID `0b95:7720`). CIDR2 also passed an SD-only test using ASIX USB VID:PID `0b95:772b`, device revision 0002. Other adapters need community validation; not every USB Ethernet chipset is supported.
- An existing tested wireless network profile may be needed for the temporary native-network handoff. This does **not** mean FTP traffic travels over Wi-Fi.

**USB power matters:** The Wii may not reliably power both a USB-to-Ethernet adapter and a bus-powered USB hard drive simultaneously. Our tested setup needed supplemental HDD power. Prefer a self-powered HDD/enclosure with its own AC adapter, or a suitable externally powered USB solution that supplies the drive without backfeeding power into the Wii. An ordinary unpowered USB splitter does not provide additional power. If you experience disconnections, mount failures or unstable transfers, check the power supply before troubleshooting software. A separate power supply is not necessary for an HDD that already has adequate independent power.

## Why Project 80?
I wanted a convenient way to transfer my own game backups over my existing wired home network, without unplugging the Wii’s USB hard drive and attaching it to my computer each time. A Wii-compatible Ethernet adapter seemed like the solution, but existing FTP transfer speeds were disappointingly slow. That practical frustration became Project 80: targeting sustained 80 Mbps (10 MB/s) PC-to-Wii file transfers.

## Measured performance (personal v1.0.0, December 7, 2026)

Apple A1277 (ASIX AX88772, 0b95:7720), 100 Mbps full duplex, original Wii, FAT32 USB HDD with auxiliary power, FAT32 SD, wired Windows client. Decimal MB/s.

| Storage | PC to Wii | Wii to PC |
|---|---:|---:|
| USB HDD, four 256 MiB pairs | 10.151 average | 8.784 average |
| SD, one 256 MiB pair | 8.219 | 9.944 |

All five SHA-256 comparisons matched; no reported Ethernet RX errors, USB removals or storage read errors. 2.5 GiB total transferred; test files removed and free space recovered. Not a universal speed guarantee or claim of a world record.

## Measured performance (downstream CIDR2, December 24, 2026)

Wii with IOS58, ASIX `0b95:772b` revision 0002 at 100 Mbps full duplex, SD card, Windows FTP client. One binary PASV transfer pair, 256 MiB each direction. Decimal MB/s measured on the client including transfer completion.

| Storage | PC to Wii | Wii to PC |
|---|---:|---:|
| SD, 256 MiB | 5.666 (47.374 s) | 7.368 (36.433 s) |

SHA-256 matched; temporary test file removed. DHCP reached BOUND after roughly 6 seconds with the corrected receive framing, compared with a 60-second timeout and 266 invalid frame headers using the previous framing. CIDR2 automatically selects the corrected framing for `772b`; see [DHCP-DIAGNOSTIC.md](DHCP-DIAGNOSTIC.md). Other hardware and USB HDD performance are not yet verified for CIDR2. The USB-specific Turbo engine indicator is not a requirement for SD transfers.

## Features
- SD and FAT32 USB storage, live transfer dashboard and free-space reporting.
- Direct ASIX USB Ethernet driver and lwIP; buffered storage I/O and adaptive RX scheduling.
- Temporary native network configuration handoff and restoration, with no persistent profile writes.
- Manual A startup; HOME/START safe shutdown.
- Client IPv4 allowlist (single addresses or CIDR subnets, up to 16 rules). This is not password authentication; FTP is plaintext. Trusted isolated LAN only. Never expose to the internet.

## Performance setup
For best performance, enable IEEE 802.3x Ethernet flow control (pause frames) on the relevant wired switch ports if supported. Verify 100 Mbps full duplex. Results depend on the adapter, switch, client and storage; flow control is a tuning recommendation, not a universal requirement or a guarantee.

## Build and installation (experimental)
See BUILD.md. Download the release ZIP and extract its apps folder to the SD card root. Alternatively build from source and copy the resulting wiieth-turboftp.dol as boot.dol along with meta.xml, icon.png and clients.example.txt into apps/skynet-turbo-ftp-v02. Copy clients.example.txt to clients.txt beside the launched boot.dol on SD or USB and replace the documentation example address with your trusted computer's actual IPv4 address, or a trusted local subnet such as `192.168.1.0/24`. One address or CIDR per line; comments start with `#`. Prefixes must be 1-32; `0.0.0.0/0`, wildcards and malformed values are rejected. CIDR host bits are masked automatically. A subnet grants access to every matching device, so prefer a single IP where possible. Before FTP starts, A uses the saved rules and 1/X opens the Wii subnet editor. LEFT/RIGHT chooses an octet or CIDR prefix; UP/DOWN changes it (hold to repeat). A saves and starts, keeping the previous file as clients.txt.bak.N; 2/Y starts once without saving, B cancels, HOME/START exits. The saved rule replaces the old list only when confirmed. Missing or malformed configuration disables FTP until a valid rule is explicitly selected. Launchers must pass the actual SD or USB executable path as argv[0]. The tested wired-to-wireless handoff requires one selected, tested wired profile and exactly one existing tested wireless profile; ambiguous configurations fail closed. An already selected wireless profile has a separate no-op path, not broadly hardware-tested. Launch via HBC with IOS58/AHB access, press A, connect to displayed IP on port 21 in passive binary mode. SITE XSIZE followed by byte count supplies an expected upload size for progress percentage and ETA. Keep backups; don't unplug during I/O. Restart the Wii after any shutdown warning.

The original personal-release measurements and downstream CIDR2 SD measurement are separate hardware tests. Other adapters, USB HDD operation in CIDR2 and profile configurations need testing. FAT32 individual file size limit applies.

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
Jeremy B. (soapdishbandit) — project creator/maintainer, requirements, direction, extensive hands-on testing on original hardware, repeated launch and transfer cycles, performance observations and validation. ChatGPT (OpenAI) — AI-assisted implementation and the substantial code changes, debugging, optimization, build scripts and documentation, directed and tested by Jeremy. This is a heavily AI-assisted project; human hardware testing is not a substitute for independent source review.

- Mitchell Vizensky (hotdog-face): original libwiieth and WIIZARD project; Ethernet driver and networking foundation.
- Extrems and libogc2 contributors, including Sven Peter, Michael Wiedenbauer (shagkur), Dave Murphy (WinterMute), tueidj, rodries and Tantric: underlying libraries and original USB mass-storage implementation. Modified storage driver retains its original notice.
- lwIP contributors: TCP/IP stack.
- devkitPro contributors: development toolchain.
- WiiXplorer/FTPii contributors: inspiration and native-network comparison tool, not a claim that their FTP source was reused.

See LICENSE, lwip/COPYING and third_party for existing notices. Experimental SITE tuning commands remain in the code; avoid using them outside controlled testing. The binary ZIP includes additional linked-library notices and the release includes pinned dependency sources. This is a practical notice review, not a legal certification. See BUILD.md and PUBLIC-RELEASE-GATE.md. No endorsement by upstream developers implied.
