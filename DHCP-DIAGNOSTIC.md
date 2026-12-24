# DHCP diagnostic 1 (Wii, 2026-12-24)

Two Wiis report a 100 Mbps full duplex link, PID 772b, then fail before an address is obtained. This is not proof of root cause. The original app's 20-second timeout conflates adapter reset failure and DHCP timeout.

- Upstream comparison: hotdog-face/libwiieth v0.1.0, unmodified wiieth-hello release DOL, archive SHA-256 9ba8e6d310fd6f2f6fd27265cfd30e19ef6b5ea377743f59f0adb9dc30f6f47f; original MIT and lwIP notices accompany the release.
- Build: python tools/build_windows.py --dhcp-diag --out build/local-dhcp-diag
- A = original receive control (0x0388); 1/X = volatile 0x0198 on PID 772b only. No IOS or EEPROM writes. This is a diagnostic experiment, not a confirmed fix. Rationale: [AX88772B/C driver notes](https://github.com/ramenatorr/wii-ax88772bc-patch), RX control bit 9 differs on B/C.
- Keep existing clients.txt and normal network handoff; diagnostics do not widen access rules. DHCP wait is up to about 60 seconds; snapshots every 5 seconds. Re-enter application for each mode.
- App-relative dhcp-diag.log appends adapter revision, RXCTL readback, DHCP start result, state, tries, Discover/Offer/Request/ACK/NAK counts, USB RX completion/bytes/errors, TX counts, and final result. Packet counts at lwIP boundary are not guarantees of on-wire transmission; counters include LAN DHCP broadcasts. No packet contents stored.
- test_dhcp_diag_packet.c passes host GCC -Wall -Wextra -Werror; PowerPC build and DOL section/entry checks passed. Actual adapter network behavior was subsequently verified; see results below.
- The independent HBC examples were deployed separately for A/B testing; the original FTP app was left unchanged during diagnosis.

If both modes emit DHCP Discover but have zero RX or bad RX, compare original example, USB transfer errors, and RX format. If RX frames are healthy but no Offer, check router DHCP/adapter on PC and link path. If Offer arrives but no Request/ACK, inspect lwIP DHCP state and checksum/identity acceptance. Do not assume a fixed address will repair a broken RX path.

## Hardware A/B result and production fix
- Upstream wiieth-hello v0.1.0 acquired an address on the same adapter.
- PID 772b, bcdDevice 0002, IOS58: A RXCTL 0x0388 readback, 60s DHCP timeout; 5 Discover, 0 Offer/ACK; 268 USB RX completions, 266 invalid frame headers, no USB transfer errors.
- 1/X RXCTL 0x0198 readback, DHCP bound at 6s; 9 received frames, 0 bad headers, 2 Offer, 1 Request, 2 ACK. This confirms a receive framing mismatch, not a broken cable or DHCP server.
- Normal builds automatically set 0x0198 for PID 772b; 7720/772a/7e2b unchanged. Diagnostic builds retain selectable original/alternate settings. Other B/C revisions and USB HDD throughput still need hardware tests.
- Public upstream source tag v0.1.0 uses RX control 0x0088 (no bit 9), matching the independent test. Reference: https://github.com/hotdog-face/libwiieth/blob/v0.1.0/source/asix.c

## CIDR2 SD-only FTP acceptance

One 256 MiB passive binary FTP transfer pair: upload 47.374 s (5.666 MB/s), download 36.433 s (7.368 MB/s), SHA-256 identical. The test file was deleted. No USB disk was mounted; the USB-specific Turbo engine status was UNAVAILABLE. The client used SITE XSIZE 268435456 for the upload display. This is one hardware test, not a universal speed guarantee.
