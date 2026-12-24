// SPDX-License-Identifier: MIT
#ifndef DHCP_DIAG_PACKET_H
#define DHCP_DIAG_PACKET_H
// Return DHCP message type, 255 for DHCP ports without a valid type, 0 for other traffic.
// Ethernet IPv4, no VLAN/fragment support (diagnostic counters only).
static inline unsigned dhcp_diag_type(const unsigned char *f, unsigned n) {
    if (n < 42 || f[12] != 8 || f[13] || (f[14] >> 4) != 4 || f[23] != 17 ||
        (f[20] & 0x3f) || f[21]) return 0;
    unsigned ih = (f[14] & 15) * 4, iplen = (f[16] << 8) | f[17];
    if (ih < 20 || iplen < ih + 8 || iplen > n - 14) return 0;
    const unsigned char *u = f + 14 + ih;
    unsigned src = (u[0] << 8) | u[1], dst = (u[2] << 8) | u[3], len = (u[4] << 8) | u[5];
    if (!((src == 67 && dst == 68) || (src == 68 && dst == 67))) return 0;
    if (len < 248 || len > iplen - ih) return 255;
    const unsigned char *b = u + 8;
    if (b[236] != 99 || b[237] != 130 || b[238] != 83 || b[239] != 99) return 255;
    for (unsigned i = 240; i < len - 8;) {
        unsigned code = b[i++];
        if (code == 255) break;
        if (!code) continue;
        if (i >= len - 8) break;
        unsigned k = b[i++];
        if (k > len - 8 - i) break;
        if (code == 53 && k == 1 && b[i] >= 1 && b[i] <= 8) return b[i];
        i += k;
    }
    return 255;
}
#endif
