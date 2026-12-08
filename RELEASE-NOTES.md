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
