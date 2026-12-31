# Wii Turbo FTP v1.5

**USB drives are found more reliably, and the opening screen shows your Wii's last IP address.**

## What's new
- **Better USB drive detection.** v1.4 looked for a USB drive only once at startup, so it could miss one that other apps found. The app now keeps looking for up to 20 seconds if a drive is connected, or about 3 seconds if it doesn't see one. Press B to skip the wait. Reported by slaan1974 in [issue #6](https://github.com/soapdishbandit/wii-turbo-ftp/issues/6), who confirmed that his 2 TB SanDisk SSD is now found.
- **Opens more FAT32 drives.** FAT32 inside a "logical" partition can now be opened.
- **Says what's wrong with a drive.** Instead of only "UNAVAILABLE", the screen shows a reason such as `NTFS; needs FAT32`, `drive not responding` or `no drive found`. If the app saw a drive it couldn't use, it saves the details in `error-log.txt`.
- **IP address on the opening screen.** It shows the last address your Wii used, starting with the second launch. Suggested by slaan1974 in [issue #5](https://github.com/soapdishbandit/wii-turbo-ftp/issues/5).

## Benchmarks
Nothing changed in how files are transferred, so the [v1.4 benchmarks](https://github.com/soapdishbandit/wii-turbo-ftp/releases/tag/v1.4) still apply: up to 11.8 MB/s to USB, 11.3 MB/s to SD and 11.8 MB/s back to the PC. In a quick check on our Wii, 67 MB files copied both ways to USB and SD, and every file matched.

## Also good to know
- Tested on one original Wii (IOS58) with an Apple A1277 adapter, a FAT32 USB hard drive with extra power and a FAT32 SD card. slaan1974 tested startup and drive detection with a Ugreen adapter and his SSD.
- The logical partition support was only checked with simulated drives on a PC, not with a real one.
- "Ethernet shutdown incomplete" can still appear on exit after the adapter has dropped off USB. Restart the Wii if you see it, and send us your `error-log.txt`.
- A USB hard drive with its own power, or extra power, is still recommended.

## Install or update
Extract the ZIP to the root of your SD card. **Updating:** let it replace the existing files; your `clients.txt` is kept. **New install:** in `apps/skynet-turbo-ftp-v02`, copy `clients.example.txt` to `clients.txt` and put in your PC's IP address. No Wi-Fi setup is needed. **Tried the test version?** You can delete `apps/wii-turbo-ftp-15-test1`.

Use it on a trusted home network only: FTP isn't encrypted, and access is limited by IP address, not by password. Keep backups.

AI-assisted: Jeremy B. (soapdishbandit) directed the project and tested on real hardware. Claude (Anthropic) wrote the 1.5 changes; ChatGPT (OpenAI) did the 1.0.0 work. Based on libwiieth by Mitchell Vizensky, with lwIP and libogc2.

---

# Wii Turbo FTP v1.4

**SD card uploads are about 30% faster, and the app can start with no connection selected in Wii Settings.**

## Benchmarks
Average speeds in MB/s for whole transfers, start to finish, measured December 29, 2026. 1 MB = 1,000,000 bytes.

| 268 MB files | 1.3 | **1.4** | Change |
|---|---:|---:|---:|
| PC to SD card | 8.48 | **11.18** | +32% |
| SD card to PC | 11.73 | **11.73** | same |
| PC to USB hard drive | 11.67 | **11.66** | same |
| USB hard drive to PC | 11.72 | **11.72** | same |

| One 2.1 GB file | **1.4** |
|---|---:|
| PC to SD card | **11.34** |
| SD card to PC | **11.84** |

- The most 100 Mbps Ethernet can carry is about 11.87 MB/s.
- 1.4 speeds: three runs for SD, two for USB and one for the 2.1 GB file. 1.3 speeds: three runs each.
- Every file was read back and matched. SD tests also covered file sizes from empty to 10 MB, a resumed upload and an upload cut off partway.
- Tested on one original Wii (IOS58) with an Apple A1277 adapter, a FAT32 USB hard drive with extra power, a FAT32 SD card and a wired Linux PC. Your results will depend on your hardware and SD card.

## What's new
- **Faster SD card uploads.** The card wasn't the limit: with no network involved, ours writes at 17 to 20 MB/s. Our tests suggest the same small processor in the Wii serves both the SD card and the network adapter, so every piece of network data holds up the card. The app now collects that data in fewer, fuller pieces and writes to the card 3 MB at a time.
- **No connection needed in Wii Settings.** The app used to stop if no internet connection was selected. Now it starts the Ethernet adapter anyway and asks your router for an address. Added and tested by wei134102 in [pull request #4](https://github.com/soapdishbandit/wii-turbo-ftp/pull/4).
- **Turbo engine status.** It now shows ACTIVE when you only use an SD card.

## Also good to know
- **AX88772B/C adapters:** the new SD upload change has only been tested on the Apple A1277. If you have another adapter, please report how it works.
- Starting with no connection selected was tested by wei134102 on his Wii with an AX88772B/C adapter, not on ours.
- "Ethernet shutdown incomplete" can still appear on exit after the adapter has dropped off USB. Restart the Wii if you see it, and send us your `error-log.txt`.
- A USB hard drive with its own power, or extra power, is still recommended.

## Install or update
Extract the ZIP to the root of your SD card. **Updating:** let it replace the existing files; your `clients.txt` is kept. **New install:** in `apps/skynet-turbo-ftp-v02`, copy `clients.example.txt` to `clients.txt` and put in your PC's IP address. No Wi-Fi setup is needed.

Use it on a trusted home network only: FTP isn't encrypted, and access is limited by IP address, not by password. Keep backups.

AI-assisted: Jeremy B. (soapdishbandit) directed the project and tested on real hardware. Claude (Anthropic) wrote the SD upload change; ChatGPT (OpenAI) did the 1.0.0 work. Based on libwiieth by Mitchell Vizensky, with lwIP and libogc2.

---

# Wii Turbo FTP v1.3

**Uploads to USB drives now match downloads at close to the full speed of 100 Mbps Ethernet, small files take about half the time, and the app reconnects by itself.**

## Benchmarks
Average speeds in MB/s for whole transfers, start to finish, measured December 29, 2026. 1 MB = 1,000,000 bytes.

| 268 MB files | 1.2 | **1.3** | Change |
|---|---:|---:|---:|
| PC to USB hard drive | 11.39 | **11.67** | +2% |
| USB hard drive to PC | 11.73 | **11.72** | same |
| PC to SD card | 8.55 | **8.48** | about the same |
| SD card to PC | 11.73 | **11.73** | same |

| One 2.1 GB file | 1.2 | **1.3** | Change |
|---|---:|---:|---:|
| PC to USB hard drive | 11.45 | **11.81** | +3% |
| USB hard drive to PC | 11.85 | **11.84** | same |

| 20 KB files, milliseconds each | Before | **1.3** | Change |
|---|---:|---:|---:|
| PC to USB hard drive | 99 | **48** | about half |
| USB hard drive to PC | 35 | **14** | less than half |
| PC to SD card | 72 | **33** | less than half |
| SD card to PC | 37 | **19** | about half |

- The most 100 Mbps Ethernet can carry is about 11.87 MB/s.
- 1.3 speeds: three runs for each 268 MB file, one for the 2.1 GB file. Small files: averages of 120 files for 1.3, and 40 for "before", which is a test build that handled small files the way 1.2 does.
- Every file was read back and matched.
- Tested on one original Wii (IOS58) with an Apple A1277 adapter, a FAT32 USB hard drive with extra power, a FAT32 SD card and a wired Linux PC. Your results will depend on your hardware.

## What's new
- **Faster uploads to USB drives.** When the adapter's small buffer filled up, it asked the network to pause, and the pauses cost more time than they saved. During uploads to a USB drive the app now switches those requests off. SD card uploads keep them, because they are faster that way.
- **Much faster small files.** Two fixes:
  - The app used to wait a fixed 50 ms before looking for each file's data connection. It now looks right away.
  - The adapter sometimes held on to a packet until the next one arrived, which froze about 1 in 20 small files for up to a quarter second. If the Wii hears nothing for 3 ms after sending, it now asks the PC for one tiny reply, which frees the stuck packet.
- **Reconnects by itself.** If the Ethernet link drops during startup, or stays down for 6 seconds, the app restarts the adapter's connection. In our tests it was back 10 to 14 seconds after the link was cut. It also keeps waiting for an IP address instead of giving up after 20 seconds. If your PC disappears, the Wii is free for a new connection within about 40 seconds.
- **Manual IP address.** If you set one for the wired connection in Wii Settings, the app uses it instead of DHCP. Suggested by SugoiEndeavor on GBAtemp.
- **Clearer screen.** Transfers now say `PC -> Wii USB`, `Wii SD -> PC` and so on, and all sizes are in MB and GB. Free space will look higher than before, but only the unit changed.

## Also good to know
- **AX88772B/C adapters:** wei134102 confirmed that the official 1.2 release works with his (USB ID `0b95:772b`), using an SD card. The new upload and small-file changes in 1.3 have only been tested on the Apple A1277, so please report how they work on other adapters.
- "Ethernet shutdown incomplete" can still appear on exit after the adapter has dropped off USB. Restart the Wii if you see it, and send us your `error-log.txt`.
- A USB hard drive with its own power, or extra power, is still recommended.

## Install or update
Extract the ZIP to the root of your SD card. **Updating:** let it replace the existing files; your `clients.txt` is kept. **New install:** in `apps/skynet-turbo-ftp-v02`, copy `clients.example.txt` to `clients.txt` and put in your PC's IP address. You need a wired connection selected and tested in Wii Settings; no Wi-Fi setup is needed.

Use it on a trusted home network only: FTP isn't encrypted, and access is limited by IP address, not by password. Keep backups.

AI-assisted: Jeremy B. (soapdishbandit) directed the project and tested on real hardware. Claude (Anthropic) wrote the 1.3 changes; ChatGPT (OpenAI) did the 1.0.0 work and advised on this release. Based on libwiieth by Mitchell Vizensky, with lwIP and libogc2.

---

# Wii Turbo FTP v1.2

**Uploads to USB drives now run at about 96% of the adapter's full speed, a 2 GB download reached 99.8%, and sleeping USB drives are handled.**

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

## What's new
- **Faster uploads to USB drives.** The Wii's USB controller normally reports finished work once every 1 ms. During USB drive transfers the app asks for every 0.25 ms, so the drive and the network wait on each other less. The original setting is put back when you exit, and nothing is saved to the Wii.
- **Big downloads from USB no longer pause.** 1.1.0 added a read-ahead that fails during USB downloads of roughly 150 MB and up. The files were still correct, but each failure cost time. On a test build of 1.2 with the same bug, a 692 MB file ran at 8.4 MB/s; it now runs at 11.7. We did not measure 1.1.0 itself, but its published speeds came from 256 MiB files that did not trigger the bug, so expect bigger ones to have been slower.
- **Uploading after the USB drive has been idle.** This was the known issue in 1.1.0. The app gave a sleeping drive extra time for its first command only. Every command now gets up to 20 seconds. If one still fails, the app resets the drive connection, waits for the drive, and repeats that command once. In our 12-minute idle test the drive really did fall asleep and reject the first write. The app recovered in under 4 seconds and the file matched.
- **Read errors reported by a USB drive are no longer ignored.** Earlier versions could accept a read that the drive had marked as failed.
- **Error log.** If something goes wrong, details are saved to `error-log.txt` next to your `clients.txt`. Nothing is written otherwise.
- **AX88772B/C adapters** (USB ID 0b95:772b) should now get an IP address, and the app says when it timed out waiting for one. This fix was written by [wei134102](https://github.com/wei134102) in [pull request #2](https://github.com/soapdishbandit/wii-turbo-ftp/pull/2). Thank you! It is in this release as [commit 868347c](https://github.com/soapdishbandit/wii-turbo-ftp/commit/868347c52f36eb897f6823ec52a6b2c3d20d2961). We could only confirm that the Apple A1277 still works.

## Also good to know
- Seen once in 1.1.0 and not explained: "Ethernet shutdown incomplete" on exit. Restarting the app cleared it. If you see it, please send us your `error-log.txt`.
- Other adapters, including the official Wii LAN adapter, still need testing. Please report results.

## Install or update
Extract the ZIP to the root of your SD card. **Updating:** let it replace the existing files; your `clients.txt` is kept. **New install:** in `apps/skynet-turbo-ftp-v02`, copy `clients.example.txt` to `clients.txt` and put in your PC's IP address. You need a wired connection selected and tested in Wii Settings; no Wi-Fi setup is needed.

Use it on a trusted home network only: FTP isn't encrypted, and access is limited by IP address, not by password. Keep backups.

AI-assisted: Jeremy B. (soapdishbandit) directed the project and tested on real hardware. Claude (Anthropic) wrote the 1.2 changes; ChatGPT (OpenAI) did the 1.0.0 work and advised on this release. Based on libwiieth by Mitchell Vizensky, with lwIP and libogc2.

---

# Wii Turbo FTP v1.1.0

**Copying files from your Wii to your PC now runs at nearly the full speed of the Wii's Ethernet adapter.**

## Benchmarks
Average speeds in MB/s for 256 MiB files, measured December 27, 2026:

| | 1.0.1 | **1.1.0** | Change |
|---|---:|---:|---:|
| USB hard drive to PC | 8.19 | **11.72** | +43% |
| SD card to PC | 9.16 | **11.73** | +28% |
| PC to USB hard drive | 9.34 | **10.54** | +13% |
| PC to SD card | 8.43 | **8.48** | about the same |

- These time the whole transfer, start to finish. While data is flowing, downloads run at 11.86 MB/s. The most 100 Mbps Ethernet can carry is about 11.87.
- Two of the four 1.0.1 hard drive uploads were slowed, at least one of them by the free-space pause fixed in this release. Without those two, 1.0.1 averaged 10.22, so the everyday upload gain is about 3%.
- Each figure averages four runs for the hard drive and two for SD in 1.1.0 (one for SD in 1.0.1, tested as its release candidate). Every file was read back and matched, with no network or drive errors.
- Tested on one original Wii (IOS58) with an Apple A1277 adapter, a FAT32 USB hard drive with extra power, a FAT32 SD card and a wired Linux PC. Your results will depend on your hardware.

## What's new
- **Much faster downloads from the Wii.** The app used to hand the Ethernet adapter one batch of data, wait for it to finish, then hand over the next. It now keeps two queued, so the connection never sits idle.
- **No more long pause while finding free space.** On a fairly full USB drive, an upload could stall for about 8 seconds. The same drive reads now take 0.73 seconds instead of 6.15.
- **Slightly faster uploads to USB.** Drive writes are spread out evenly, so they get in the way of the network less.

## Known issue: please read
**Uploading after the USB drive has been idle can fail.** In our testing of a 1.1.0 test build, the first upload after about 7 idle minutes failed. 1.0.0 and 1.0.1 use the same drive code, so they should be affected too. The app waits only 2 seconds for the drive, and we think the drive had gone to sleep.

- **To avoid it:** if your USB drive has sat unused for more than a few minutes, exit and reopen the app before you upload, delete or rename anything on it.
- **If you see "USB WRITE ... FAIL" on screen:** stop, press HOME to exit, and check the drive for errors on a PC before writing to it again.
- In our case, a check afterwards found no damage to any existing files. A fix is planned for the next release.

## Also good to know
- Some AX88772B/C adapters (USB ID 0b95:772b) may fail to get an IP address. A community fix is under review in pull request #2.
- Other adapters, including the official Wii LAN adapter, still need testing. Please report results.

## Install or update
Extract the ZIP to the root of your SD card. **Updating:** let it replace the existing files; your `clients.txt` is kept. **New install:** in `apps/skynet-turbo-ftp-v02`, copy `clients.example.txt` to `clients.txt` and put in your PC's IP address. You need a wired connection selected and tested in Wii Settings; no Wi-Fi setup is needed.

Use it on a trusted home network only: FTP isn't encrypted, and access is limited by IP address, not by password. Keep backups.

AI-assisted: Jeremy B. (soapdishbandit) directed the project and tested on real hardware. Claude (Anthropic) wrote the 1.1.0 changes; ChatGPT (OpenAI) did the 1.0.0 work and advised on this release. Based on libwiieth by Mitchell Vizensky, with lwIP and libogc2.

---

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
