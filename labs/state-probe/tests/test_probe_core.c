/* gcc -Wall -Wextra -Werror -fsanitize=address,undefined tests/test_probe_core.c -o /tmp/t && /tmp/t */
#include <assert.h>
#include <stdint.h>
static uint32_t prot, cap = 0x01000010; static unsigned reads;
static uint32_t rd(uint32_t a) {
    if (a == 0xCD800064u) return prot;
    assert(prot == ~0u); ++reads;                       /* the controller must never be touched without access */
    switch (a) {
    case 0xCD040000u: return cap; case 0xCD040004u: return 0x00102204; case 0xCD040010u: return 0x00040021;
    case 0xCD040014u: return 0x8000; case 0xCD040018u: return 0x37; case 0xCD040050u: return 1;
    case 0xCD040054u: case 0xCD040058u: case 0xCD04005Cu: case 0xCD040060u: return a & 0xff; }
    assert(!"unexpected address"); return 0;
}
#define PROBE_READ rd
#include "../source/probe_core.h"
int main(void) {
    char t[300]; ehci_regs r = probe_ehci(); assert(!r.access && !reads);
    probe_ehci_text(t, sizeof t, &r); assert(strstr(t, "access=0") && !strstr(t, "itc="));
    prot = ~0u; r = probe_ehci(); assert(r.known && reads == 10 && r.port[3] == 0x60);
    probe_ehci_text(t, sizeof t, &r); assert(strstr(t, "itc=4 ") && strlen(t) < sizeof t - 1);
    cap = 0x12345678; reads = 0; r = probe_ehci(); assert(!r.known && reads == 1); probe_ehci_text(t, sizeof t, &r); assert(!strstr(t, "itc="));
    for (unsigned c = 0; c < 256; c++) assert(probe_ncd_allowed(c) == (c == 3 || c == 5));
    static uint8_t cfg[NCD_BYTES]; memset(cfg, 'K', sizeof cfg); cfg[4] = 2; cfg[8] = 0xa7; cfg[8 + 2332] = 0x26; cfg[8 + 4664] = 0;
    probe_ncd_text(t, sizeof t, cfg); assert(!strcmp(t, "interface=2 flags=a7/26/00"));     /* and nothing else */
    for (unsigned i = 0; i < AX_READS; i++) {           /* only documented read requests, never a write or EEPROM one */
        uint8_t q = ax_reads[i].request; assert(q == 0x0f || q == 0x11 || q == 0x13 || q == 0x15 || q == 0x1a);
        uint8_t b[8] = {0x00, 0x0e, 0xc6, 0xaa, 0xbb, 0xcc, 1, 2}; probe_ax_text(t, sizeof t, &ax_reads[i], b);
        if (q == 0x13) assert(!strcmp(t, "mac=000ec6xxxxxx"));
        if (q == 0x1a) assert(!strcmp(t, "medium=000e"));
    }
    assert(probe_ax_supported(0x0b95, 0x7720) && !probe_ax_supported(0x0b95, 0x1790));
    puts("PASS: probe_core"); return 0;
}
