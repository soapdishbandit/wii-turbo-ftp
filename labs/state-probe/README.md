# Wii State Probe 0.1 (experimental, read-only)

Reads and logs three kinds of state, so runs before and after an app launch or IOS reload can be compared:

1. **USB controller:** the timing value (`itc`, 8 = 1 ms) plus the command, status, interrupt, configured-flag and port registers.
2. **Network settings:** interface type and profile flags of the active and saved copies, and whether they match.
3. **Ethernet adapter (optional):** receive control, packet gaps, multicast filter, medium register and the maker part of the MAC address.

**Not yet run on a Wii or in an emulator.** Only the logic in `probe_core.h` has been tested, on a PC.

## What it does not do
- No writes to hardware registers, network settings or NAND, and no IOS reload, patch or install.
- No Wii Remote support, on purpose: libogc's Wii Remote code can save pairing data to NAND.
- It never logs your Wi-Fi name or key, IP address or full MAC address.

It writes one file, `sd:/apps/wii-state-probe/log.txt`. The optional adapter step sends USB read requests, and opening the
adapter may wake it from USB suspend. The Homebrew Channel may save its own settings to NAND when you select a different app.

## Use
1. Unplug USB drives. Copy the `apps` folder to the SD card.
2. Start **Wii State Probe** from the Homebrew Channel. The main readings take about 15 seconds.
3. To read the adapter too, press **RESET** on the Wii, or **A** on a GameCube controller, when asked. Otherwise it returns by itself after 20 seconds.

If it freezes, hold the power button, then unplug the Wii's power cord and the adapter for 30 seconds. Lines logged before the freeze are kept.

To remove it, delete `sd:/apps/wii-state-probe`.

## Build
```sh
docker run --rm --user "$(id -u):$(id -g)" -v "$PWD:/src" -w /src devkitpro/devkitppc@sha256:04bab308c032848c1ca5a09c02b4aaa4d505efd7996aab05b9a4eb15231b2868 sh -c 'PATH=/opt/devkitpro/tools/bin:$DEVKITPPC/bin:$PATH make'
gcc -Wall -Wextra -Werror -fsanitize=address,undefined tests/test_probe_core.c -o /tmp/t && /tmp/t
```
This uses libogc 3.2.1, not the libogc2 that Turbo FTP uses. MIT License, as in the repository root.
