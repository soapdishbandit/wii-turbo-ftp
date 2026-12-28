# Wii Turbo FTP v1.0.1

**You no longer need a Wi-Fi connection saved on your Wii.** Thanks to huncho on GBAtemp for reporting this.

## Fixed
- 1.0.0 refused to start unless exactly one tested Wi-Fi connection was saved in Wii Settings, even though files only ever travel over Ethernet. 1.0.1 works with none, one or two saved.
- If the app can't start networking, it now says why.

## What changed
Wii Turbo FTP runs its own Ethernet driver, so it first has to stop the Wii's built-in networking from using the adapter. 1.0.0 did that by temporarily switching the Wii to a saved Wi-Fi connection. 1.0.1 temporarily tells the Wii to use no connection at all. Your original settings are put back and checked when you exit, and nothing is written to the Wii's internal memory.

You still need your wired connection selected and passing its connection test in Wii Settings.

## Tested
One original Wii (IOS58), Apple A1277 adapter, FAT32 USB hard drive with auxiliary power, FAT32 SD card, wired Linux PC:
- Five minutes idle, then four 256 MiB uploads to memory only: adapter stayed connected, 11.71 to 11.82 MB/s.
- Seven files written to SD and USB, read back and compared: all matched, no receive errors.

| 256 MiB files | PC to Wii | Wii to PC |
|---|---:|---:|
| USB hard drive (four) | 8.04 to 10.24 MB/s | 8.13 to 8.24 MB/s |
| SD card (one) | 8.43 MB/s | 9.16 MB/s |

These tests used 1.0.1-rc1. The released boot.dol is the same code with the version labels changed.

## Known issues
- Uploads to a fairly full USB drive can pause for several seconds while the app looks for free space. The slowest upload above lost about 8 seconds this way. The transfer continues normally, and a fix is planned.
- Some AX88772B/C adapters (USB ID 0b95:772b) may fail to get an IP address. A community fix is under review in pull request #2.
- Other adapters, including the official Wii LAN adapter, still need testing. Please report results.

## Install or update
Extract the ZIP to the root of your SD card. **Updating:** let it replace the existing files; your `clients.txt` is kept. **New install:** in `apps/skynet-turbo-ftp-v02`, copy `clients.example.txt` to `clients.txt` and put in your PC's IP address.

Use it on a trusted home network only: FTP isn't encrypted, and access is limited by IP address, not by password. Keep backups.

AI-assisted: Jeremy B. (soapdishbandit) directed the project and tested on real hardware. Claude (Anthropic) wrote the 1.0.1 change; ChatGPT (OpenAI) did the 1.0.0 work. Based on libwiieth by Mitchell Vizensky, with lwIP and libogc2.

---

# Wii Turbo FTP — v1.0.0-public-rc1

Project 80: sustained 80 Mbps PC-to-Wii storage transfer target achieved on the personal build.

Personal v1.0.0 hardware results: four HDD upload/download pairs and one SD pair (256 MiB each), 2.5 GiB traffic, all five SHA-256 matches, all temporary files deleted. HDD average 10.151 MB/s upload and 8.784 MB/s download; SD 8.219/9.944 MB/s. No reported RX errors, USB removal events or storage read errors.

**Wired Ethernet only:** A compatible USB-to-Ethernet adapter is required on the Wii. Built-in Wi-Fi FTP is not supported. The tested adapter is Apple A1277 (ASIX AX88772, 0b95:7720). The temporary wireless-profile handoff does not carry FTP traffic over Wi-Fi. Other adapter models need community validation.

**USB power matters:** The Wii may not reliably power both a USB-to-Ethernet adapter and a bus-powered USB hard drive simultaneously. Our tested setup needed supplemental HDD power. Prefer a self-powered HDD/enclosure with its own AC adapter, or a suitable externally powered USB solution that supplies the drive without backfeeding power into the Wii. An ordinary unpowered USB splitter does not provide additional power. If you experience disconnections, mount failures or unstable transfers, check the power supply before troubleshooting software. A separate power supply is not necessary for an HDD that already has adequate independent power.

Features: standalone wired Ethernet FTP, optimized storage pipeline, temporary native-network handoff/restoration, live progress and storage space, manual startup, clean shutdown, IP allowlist.

The downloadable boot.dol is the public 1.0.0 RC1, based on the tested personal v1.0.0 but with a game-specific read-only warmup removed. It compiles successfully and has not been independently hardware-tested. Do not claim the RC has achieved the personal benchmark until retested. One hardware setup validated; community tests and independent source review welcome. FTP is plaintext, not authenticated by password; use trusted isolated LAN only. Back up data.

For best performance, enable IEEE 802.3x Ethernet flow control (pause frames) on the relevant wired switch ports if supported. Verify 100 Mbps full duplex. Results depend on the adapter, switch, client and storage; flow control is a tuning recommendation, not a universal requirement or a guarantee.

Installation: download the HBC ZIP, extract to SD, copy clients.example.txt to clients.txt and set your trusted client IP. Use IOS58/AHB access and press A. The ZIP includes licensing notices; corresponding libogc2 source and other pinned dependency sources are provided separately.

Heavily AI-assisted: Jeremy B. (soapdishbandit) directed the project and performed extensive real-hardware testing; ChatGPT implemented the code changes. Original libwiieth by Mitchell Vizensky, plus lwIP, libogc2/libfat and devkitPro contributors credited in README. No affiliation or endorsement implied.

**Future companion app:** Wii Turbo FTP Manager is planned as a separate desktop utility for selecting and queuing personal game backups, converting RVZ to ISO and supported Wii images to WBFS, staging compatible folder layouts, showing transfer progress and optionally verifying checksums. It is not included in this release.

**Optional support:** [Buy Jeremy B. (soapdishbandit) a coffee](https://buymeacoffee.com/soapdishbandit). Wii Turbo FTP remains free and open source.
