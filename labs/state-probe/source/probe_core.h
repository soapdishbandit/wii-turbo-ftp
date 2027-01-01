/* Logic of the read-only state probe. No IOS calls here, so tests/test_probe_core.c can run on a PC.
 * READ ONLY: there is deliberately no write helper of any kind in this file. */
#ifndef PROBE_CORE_H
#define PROBE_CORE_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifndef PROBE_READ
#define PROBE_READ(a) (*(const volatile uint32_t *)(a))
#endif

/* ---- USB 2.0 controller (EHCI) ---- */
#define P_AHBPROT 0xCD800064u
#define P_EHCI    0xCD040000u
typedef struct { bool access, known; uint32_t cap, hcs, cmd, sts, intr, flag, port[4]; } ehci_regs;
static inline bool probe_access(void) { return PROBE_READ(P_AHBPROT) == 0xFFFFFFFFu; }
static inline unsigned probe_itc(uint32_t cmd) { return (cmd >> 16) & 0xffu; }

/* Hardware access is checked first. Without it the controller is not touched. */
static inline ehci_regs probe_ehci(void) {
    ehci_regs r; memset(&r, 0, sizeof r);
    r.access = probe_access();
    if (!r.access) return r;
    r.cap = PROBE_READ(P_EHCI);
    r.known = (r.cap & 0xffff00ffu) == 0x01000010u;   /* EHCI 1.00 with a 16-byte capability block */
    if (!r.known) return r;
    r.hcs = PROBE_READ(P_EHCI + 0x04u);
    r.cmd = PROBE_READ(P_EHCI + 0x10u);
    r.sts = PROBE_READ(P_EHCI + 0x14u);
    r.intr = PROBE_READ(P_EHCI + 0x18u);
    r.flag = PROBE_READ(P_EHCI + 0x50u);
    unsigned ports = r.hcs & 15u;
    for (unsigned i = 0; i < 4 && i < ports; i++) r.port[i] = PROBE_READ(P_EHCI + 0x54u + 4u * i);
    return r;
}
static inline int probe_ehci_text(char *out, size_t n, const ehci_regs *r) {
    if (!r->access) return snprintf(out, n, "access=0 (no hardware access; controller not read)");
    if (!r->known) return snprintf(out, n, "access=1 unexpected controller cap=%08x; not read further", (unsigned)r->cap);
    return snprintf(out, n, "access=1 itc=%u cmd=%08x sts=%08x intr=%08x flag=%08x hcs=%08x ports=%08x/%08x/%08x/%08x",
        probe_itc(r->cmd), (unsigned)r->cmd, (unsigned)r->sts, (unsigned)r->intr, (unsigned)r->flag, (unsigned)r->hcs,
        (unsigned)r->port[0], (unsigned)r->port[1], (unsigned)r->port[2], (unsigned)r->port[3]);
}

/* ---- Network settings ---- */
#define NCD_BYTES 7004u
#define NCD_PROFILE_BYTES 2332u
/* Only reading the active (3) and the saved (5) copy is allowed. 4 changes RAM and 6 writes NAND. */
static inline bool probe_ncd_allowed(unsigned cmd) { return cmd == 3 || cmd == 5; }
/* The block also holds the Wi-Fi name and key, so only the interface type and profile flags are ever printed. */
static inline int probe_ncd_text(char *out, size_t n, const uint8_t *c) {
    return snprintf(out, n, "interface=%u flags=%02x/%02x/%02x", c[4],
        c[8], c[8 + NCD_PROFILE_BYTES], c[8 + 2 * NCD_PROFILE_BYTES]);
}

/* ---- ASIX AX88772 family: the complete list of requests the probe can send, all device-to-host ---- */
typedef struct { uint8_t request, length; const char *name; } ax_read_item;
static const ax_read_item ax_reads[] = {
    {0x0f, 2, "rx_ctl"}, {0x11, 3, "ipg"}, {0x15, 8, "multicast"}, {0x1a, 2, "medium"}, {0x13, 6, "mac"},
};
#define AX_READS (sizeof ax_reads / sizeof *ax_reads)
static inline bool probe_ax_supported(uint16_t vid, uint16_t pid) {
    return vid == 0x0b95 && (pid == 0x7720 || pid == 0x772a || pid == 0x772b || pid == 0x7e2b);
}
/* The last three bytes of the MAC address are hidden: the maker part is enough to spot a wrong reading. */
static inline int probe_ax_text(char *out, size_t n, const ax_read_item *it, const uint8_t *b) {
    int k = snprintf(out, n, "%s=", it->name);
    for (unsigned i = 0; i < it->length && k > 0 && (size_t)k < n; i++)
        k += it->request == 0x13 && i >= 3 ? snprintf(out + k, n - k, "xx") : snprintf(out + k, n - k, "%02x", b[i]);
    return k;
}
#endif
