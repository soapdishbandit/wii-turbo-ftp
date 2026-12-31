# Wii Turbo FTP — Project 80

Transfer files between your computer and your Wii’s SD card or USB drive over **wired Ethernet**. Leave the drive plugged into the Wii. In testing, 2.1 GB files averaged **11.81 MB/s to the Wii’s USB drive**, **11.34 MB/s to its SD card** and **11.84 MB/s back to the PC**.

**[Download Wii Turbo FTP v1.5 for the Homebrew Channel](https://github.com/soapdishbandit/wii-turbo-ftp/releases/download/v1.5/Wii-Turbo-FTP-1.5-HBC.zip)** · [Latest release and checksums](https://github.com/soapdishbandit/wii-turbo-ftp/releases/latest) · [Buy me a coffee](https://buymeacoffee.com/soapdishbandit)

[Setup](#setup) · [FTP settings](#ftp-settings) · [Troubleshooting](#troubleshooting) · [Benchmarks](#benchmarks)

## Before you start

- **Wii:** Homebrew Channel with IOS58 and AHB access, an SD card for the app, and a compatible USB Ethernet adapter. The Wii’s built-in Wi-Fi cannot carry these transfers. You don’t need a saved Wi-Fi profile.
- **Computer:** An FTP client on the same trusted local network. For best speeds, connect the computer by Ethernet too.
- **Storage:** A FAT32 SD card or USB drive. Back up important files first. Each file must be smaller than 4 GiB.

> [!IMPORTANT]
> FTP traffic is unencrypted. Wii Turbo FTP checks the connecting computer’s IP address and accepts any password. Use it only on a trusted, isolated network. Never expose it to the internet or forward port 21 on your router.

## Setup

**Updating?** Exit Wii Turbo FTP first. Extract the new Homebrew Channel ZIP to the root of your SD card and allow it to replace the app files. Your existing `clients.txt` stays in place. If your computer’s IP address has changed, update it there.

### First install

1. Connect the Wii’s USB Ethernet adapter. In **Wii Settings → Internet → Connection Settings**, select the wired connection and run a successful connection test. If you set a manual IP address there, Wii Turbo FTP uses it. Otherwise it asks your router for one. Since v1.4, the app can also start with no connection selected in Wii Settings.
2. Extract the **HBC ZIP** linked above to the root of your SD card. Check that you have `SD:/apps/skynet-turbo-ftp-v02/boot.dol`.
3. In that same folder, copy `clients.example.txt` and name the copy `clients.txt`.
4. Open `clients.txt` and replace `192.0.2.10` with **your computer’s local IPv4 address**. Save the file. You can list up to 16 trusted computers, one address per line. Wildcards aren’t supported.
5. Put the SD card back in the Wii, launch **Wii Turbo FTP** from the Homebrew Channel and press **A**. Wait for the Wii to display its IP address. Since v1.5, the opening screen also shows the last address it used.

## FTP settings

**The PC’s address goes in `clients.txt`. The Wii’s address goes in your FTP client.**

| Setting | What to enter |
|---|---|
| Host | The IP address shown on the TV |
| Port | `21` |
| Protocol | FTP, plain connection |
| Login | Anonymous. If prompted, use `anonymous` and a placeholder password. |
| Connection mode | Passive |
| Transfer type | Binary |

Choose the Wii’s SD card or USB drive in your FTP client. **Upload** sends files from the PC to the Wii. **Download** copies files from the Wii to the PC. The Wii dashboard shows transfer progress and free space.

**When finished**, wait for transfers to complete, disconnect the FTP client and press **HOME** on the Wii Remote or **START** on a GameCube controller. Wait for shutdown to finish before unplugging anything. Restart the Wii if you see a shutdown warning.

## Troubleshooting

| Problem | What to check |
|---|---|
| FTP is disabled or the PC can’t connect | Check that the file is named `clients.txt`, not `clients.txt.txt`. An empty, missing or invalid file disables FTP. Confirm the PC’s current IPv4 address is listed. |
| Automatic handoff fails | Select one wired connection in Wii Settings and run its connection test again. Since v1.0.1, no second connection is required. |
| The Wii doesn’t get an IP address | Check the cable, adapter and router’s DHCP service. If you set a manual IP address in Wii Settings, check that it fits your network. v1.2 and later include a fix for AX88772B/C adapters with USB ID `0b95:772b`. |
| The Ethernet link drops | Wait about 15 seconds. Since v1.3, the app restarts the adapter’s connection by itself. If it keeps happening, try another cable or switch port. |
| The USB drive disconnects or won’t mount | Since v1.5, the dashboard says why a drive can’t be used, such as `NTFS; needs FAT32` or `no drive found`. If the drive is FAT32, check its power first. The Wii may struggle to power both the drive and adapter. Use a self-powered drive or a suitable external supply that won’t feed power back into the Wii. An unpowered splitter adds no power. |
| A drive or shutdown error appears | Stop transfers and check `error-log.txt` next to `clients.txt` on the SD card. Restart the Wii after a shutdown warning. |

The **Apple A1277** (ASIX AX88772, `0b95:7720`) is the adapter I tested for this release. slaan1974 confirmed that the v1.5 test version starts with a **Ugreen** adapter and finds his 2 TB SanDisk SSD. wei134102 confirmed that v1.2 works with an **AX88772B/C** adapter (`0b95:772b`), an SD card and an internal USB hard drive. Other adapters, including the official Wii LAN adapter, need more testing. [Report a problem or share your results](https://github.com/soapdishbandit/wii-turbo-ftp/issues) with your adapter model, storage type and app version. Review any logs for private information before posting.

## What changed in v1.5

- USB drives that need more time to start are found more reliably.
- FAT32 drives set up as a logical partition can be opened.
- If a USB drive can’t be used, the screen says why.
- The opening screen shows the last IP address your Wii used.

[Read the full v1.5 release notes](https://github.com/soapdishbandit/wii-turbo-ftp/releases/tag/v1.5)

## Benchmarks

Average speeds in **MB/s** for complete 268 MB transfers, including startup and completion time. v1.5 didn’t change how files are transferred, so these v1.4 results still apply.

| Direction | v1.3 | v1.4 |
|---|---:|---:|
| PC → Wii USB drive | 11.67 | **11.66** |
| Wii USB drive → PC | 11.72 | **11.72** |
| PC → Wii SD card | 8.48 | **11.18** |
| Wii SD card → PC | 11.73 | **11.73** |

A separate **2.1 GB** file uploaded to the SD card at **11.34 MB/s** and downloaded at **11.84 MB/s** in one round trip. With v1.3, a 2.1 GB file uploaded to the USB drive at **11.81 MB/s** and downloaded at **11.84 MB/s**. The most 100 Mbps Ethernet can carry is about 11.87 MB/s. Every benchmark file matched on readback.

Average time in **milliseconds** for each 20 KB file. v1.4 and v1.5 didn’t change how small files are handled.

| Direction | Before | v1.3 |
|---|---:|---:|
| PC → Wii USB drive | 99 | **48** |
| Wii USB drive → PC | 35 | **14** |
| PC → Wii SD card | 72 | **33** |
| Wii SD card → PC | 37 | **19** |

I tested on one original Wii running IOS58 with an Apple A1277, a FAT32 USB hard drive with supplemental power, a FAT32 SD card and a wired Linux PC. The speeds are from December 29, 2026. The v1.4 speeds average three SD runs and two USB runs. The v1.3 speeds average three runs per direction. Small-file times average 120 files for v1.3 and 40 for “before,” a test build that handled small files the way v1.2 does. Your hardware may give different results.

<details>
<summary>Performance tips and how it works</summary>

Check that the adapter negotiated 100 Mbps full duplex. If your switch supports IEEE 802.3x flow control, you can try enabling it on the relevant ports. It’s optional.

Wii Turbo FTP uses a direct ASIX USB Ethernet driver, lwIP, buffered storage and two queued sends for downloads. It temporarily changes the Wii’s active network configuration and uses faster USB controller timing during USB drive transfers. During uploads to a USB drive, it also stops the adapter from asking your switch to pause. During uploads to an SD card, it collects network data in fewer, fuller pieces, because each one holds up the card. If nothing arrives for 3 ms after a send, it asks the PC for one tiny reply, which frees packets that some adapters hold back. It restores the original settings on exit without writing permanent network profiles.

Clients can send `SITE XSIZE` followed by the expected byte count before an upload to enable percentage and time estimates. Leave experimental tuning commands for controlled testing.

</details>

## Why Project 80?

I wanted to copy my own game backups without unplugging the Wii’s hard drive every time. My original goal was sustained uploads of **80 Mbps (10 MB/s)** over my home network. That’s where the name came from.

## Planned PC companion

Wii Turbo FTP Manager is an early private prototype. It isn’t included in the Wii download. The plan is to browse and queue personally owned backups, organize Wii and GameCube folders, and show progress and estimated time remaining. Planned features include RVZ-to-ISO conversion with DolphinTool, compatible Wii-to-WBFS conversion, FAT32 size checks, split WBFS files and optional SHA-256 verification. No game files will be distributed.

## Support and development

Wii Turbo FTP is free and open source. [Buy me a coffee](https://buymeacoffee.com/soapdishbandit) if you’d like to support hardware testing and development. Every feature is free.

For source builds, see [Build instructions](BUILD.md) and the [release checklist](PUBLIC-RELEASE-GATE.md). Independent code review and hardware testing are welcome.

## Credits and development disclosure

- **Jeremy B. (soapdishbandit)** created and maintains the project, directed development and tested it on original hardware.
- **ChatGPT (OpenAI)** assisted with implementation, debugging, optimization, build scripts and documentation.
- **Claude (Anthropic)** assisted with the v1.0.1 network handoff, v1.1.0 to v1.4 performance improvements, USB drive and connection fixes through v1.5, and tests.

Development relied heavily on AI assistance. Hardware testing doesn’t replace independent source review.

- Mitchell Vizensky (hotdog-face): original [libwiieth](https://github.com/hotdog-face/libwiieth) and WIIZARD project, which provided the Ethernet driver and networking foundation.
- wei134102: AX88772B/C receive fix and clearer IP address timeout ([pull request #2](https://github.com/soapdishbandit/wii-turbo-ftp/pull/2)), starting with no connection selected ([pull request #4](https://github.com/soapdishbandit/wii-turbo-ftp/pull/4)), and testing v1.2 on that adapter.
- slaan1974: reported the USB drive problem fixed in v1.5, suggested showing the IP address on the opening screen, and tested both.
- SugoiEndeavor (GBAtemp): suggested using the manual IP address from Wii Settings.
- Extrems and libogc2 contributors, including Sven Peter, Michael Wiedenbauer (shagkur), Dave Murphy (WinterMute), tueidj, rodries and Tantric: underlying libraries and original USB mass-storage implementation. Modified storage driver retains its original notice.
- lwIP contributors: TCP/IP stack.
- devkitPro contributors: development toolchain.
- WiiXplorer/FTPii contributors: inspiration and a native-network comparison tool. Wii Turbo FTP does not claim to reuse their FTP source.

See [LICENSE](LICENSE), [lwIP’s license](lwip/COPYING) and [third-party notices](third_party). The HBC ZIP includes additional library notices. The release also includes pinned dependency sources. This notice review is informational and does not imply legal certification or upstream endorsement.
