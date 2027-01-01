/* Wii State Probe: reads and logs USB controller, network-setting and Ethernet adapter state.
 *
 * READ ONLY. It never writes a hardware register, a network setting or NAND, and never reloads or patches IOS.
 * The only thing it writes is its own text log on the SD card.
 * It does not use the Wii Remote: libogc's Wii Remote code can save pairing data to NAND (CONF_SaveChanges). */
#include <errno.h>
#include <fat.h>
#include <gccore.h>
#include <malloc.h>
#include <ogc/machine/processor.h>
#include <ogc/usb.h>
#include <sdcard/wiisd_io.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <unistd.h>
#include "probe_core.h"

#define VERSION "0.1"
#define DIR_PATH "sd:/apps/wii-state-probe"
#define LOG_PATH DIR_PATH "/log.txt"
static unsigned run;
static bool log_ok = true;
static volatile bool reset_pressed;
static void on_reset(u32 irq, void *ctx) { (void)irq; (void)ctx; reset_pressed = true; }

static void video(void) {
    VIDEO_Init();
    GXRModeObj *m = VIDEO_GetPreferredMode(NULL);
    void *fb = MEM_K0_TO_K1(SYS_AllocateFramebuffer(m));
    console_init(fb, 20, 20, m->fbWidth, m->xfbHeight, m->fbWidth * VI_DISPLAY_PIX_SZ);
    VIDEO_Configure(m); VIDEO_SetNextFramebuffer(fb); VIDEO_SetBlack(FALSE); VIDEO_Flush();
    VIDEO_WaitVSync(); if (m->viTVMode & VI_NON_INTERLACE) VIDEO_WaitVSync();
}
/* Every line is written and closed at once, so a freeze in the next step cannot lose it. */
static void say(const char *fmt, ...) {
    char line[400]; va_list ap; va_start(ap, fmt); vsnprintf(line, sizeof line, fmt, ap); va_end(ap);
    printf("  %s\n", line);
    if (!log_ok) return;
    FILE *f = fopen(LOG_PATH, "a");
    if (!f) { log_ok = false; printf("  LOG WRITE FAILED\n"); return; }
    bool good = fprintf(f, "run=%u %s\n", run, line) > 0;
    if (fclose(f)) good = false;
    if (!good) { log_ok = false; printf("  LOG WRITE FAILED\n"); }
}
static unsigned next_run(void) {
    FILE *f = fopen(LOG_PATH, "r"); unsigned last = 0, n; char line[420];
    if (!f) return 1;
    while (fgets(line, sizeof line, f)) if (sscanf(line, "run=%u ", &n) == 1 && n > last) last = n;
    fclose(f); return last + 1;
}

/* ---- network settings ---- */
static s32 ncd_read(s32 fd, unsigned cmd, u8 *data, u8 *work) {
    if (!probe_ncd_allowed(cmd)) return -9999;
    ioctlv *v = (ioctlv *)(work + 32);
    memset(work, 0, 64); memset(data, 0, 7040);
    v[0].data = data; v[0].len = NCD_BYTES; v[1].data = work; v[1].len = 32;
    DCFlushRange(data, 7040);
    s32 r = IOS_Ioctlv(fd, cmd, 0, 2, v);
    DCInvalidateRange(work, 32); DCInvalidateRange(data, 7040);
    return r ? r : *(s32 *)work;
}
static void network_settings(s32 heap) {
    static const struct { unsigned cmd; const char *name; } step[4] = {{3, "active#1"}, {3, "active#2"}, {5, "saved"}, {3, "active#3"}};
    static const char path[] ATTRIBUTE_ALIGN(32) = "/dev/net/ncd/manage";
    u8 *first = iosAlloc(heap, 7040), *b = iosAlloc(heap, 7040), *work = iosAlloc(heap, 64);
    if (!first || !b || !work) { say("net: no memory"); return; }
    s32 fd = IOS_Open(path, IPC_OPEN_NONE);
    if (fd < 0) { say("net: open=%d", (int)fd); return; }
    bool have = false;
    for (int i = 0; i < 4; i++) {
        u8 *d = have ? b : first; char t[80];
        s32 r = ncd_read(fd, step[i].cmd, d, work);
        if (r) { say("net: %s error=%d; stopped", step[i].name, (int)r); break; }
        probe_ncd_text(t, sizeof t, d);
        say("net: %s %s%s", step[i].name, t, !have ? "" : memcmp(first, b, NCD_BYTES) ? " DIFFERS from active#1" : " same as active#1");
        have = true;
    }
    IOS_Close(fd);
    memset(first, 0, 7040); memset(b, 0, 7040); DCFlushRange(first, 7040); DCFlushRange(b, 7040);   /* they held the Wi-Fi key */
}

/* ---- adapter ---- */
static void adapter(s32 heap) {
    static usb_device_entry devs[16] ATTRIBUTE_ALIGN(32);
    u8 count = 0, *b = iosAlloc(heap, 64); int found = -1;
    s32 r = USB_Initialize();
    if (r < 0 || !b) { say("adapter: USB start=%d", (int)r); return; }
    for (int t = 0; t < 50 && found < 0; t++) {          /* the list fills in the background; wait up to 5 s */
        usleep(100000);
        if (USB_GetDeviceList(devs, 16, 0, &count) < 0) continue;
        for (int i = 0; i < count; i++) if (probe_ax_supported(devs[i].vid, devs[i].pid)) { found = i; break; }
    }
    if (found < 0) { say("adapter: not listed (%u other USB devices); not read", count); return; }
    say("adapter: %04x:%04x listed; opening", devs[found].vid, devs[found].pid);
    s32 fd = -1;
    r = USB_OpenDevice(devs[found].device_id, devs[found].vid, devs[found].pid, &fd);
    if (r < 0) { say("adapter: open=%d; not read", (int)r); return; }
    for (unsigned i = 0; i < AX_READS; i++) {
        char t[80]; memset(b, 0, 64); DCFlushRange(b, 64);
        r = USB_ReadCtrlMsg(fd, USB_CTRLTYPE_DIR_DEVICE2HOST | USB_CTRLTYPE_TYPE_VENDOR | USB_CTRLTYPE_REC_DEVICE,
                            ax_reads[i].request, 0, 0, ax_reads[i].length, b);
        DCInvalidateRange(b, 64);
        if (r < 0) { say("adapter: %s error=%d; stopped", ax_reads[i].name, (int)r); break; }
        probe_ax_text(t, sizeof t, &ax_reads[i], b); say("adapter: %s (result %d)", t, (int)r);
    }
    USB_CloseDevice(&fd);
}

/* Without a loader to return to, libogc would go to the Wii Menu and write a small state file to NAND on the way. */
static bool loader_present(void) { return !memcmp((const void *)0x80001804, "STUBHAXX", 8); }

static void controller(const char *when) { char t[300]; ehci_regs r = probe_ehci(); probe_ehci_text(t, sizeof t, &r); say("usb: %s %s", when, t); }

int main(void) {
    ehci_regs first = probe_ehci();                       /* before this app starts anything else */
    video();
    if (!loader_present()) {
        printf("\n\n  Start this app from the Homebrew Channel.\n  Nothing was read. Hold the power button to turn the Wii off.\n");
        for (;;) VIDEO_WaitVSync();
    }
     PAD_Init(); SYS_SetResetCallback(on_reset);
    printf("\n\n  WII STATE PROBE " VERSION "   read-only\n\n");
    if (!fatMountSimple("sd", &__io_wiisd)) { printf("  SD card not available. Nothing was read or logged.\n"); sleep(8); return 0; }
    mkdir(DIR_PATH, 0777);
    run = next_run();
    say("start version=" VERSION " IOS%d rev=%d", (int)IOS_GetVersion(), (int)IOS_GetRevision());
    char t[300]; probe_ehci_text(t, sizeof t, &first); say("usb: first %s", t);
    s32 heap = iosCreateHeap(3 * 7040 + 1024);
    if (heap < 0) say("no IOS memory (%d); network settings and adapter skipped", (int)heap);
    else network_settings(heap);
    if (first.access && first.known) {                    /* does the value hold still for 10 seconds? */
        unsigned itc = probe_itc(first.cmd), changes = 0;
        for (int i = 0; i < 10; i++) { sleep(1); ehci_regs r = probe_ehci(); if (r.access && r.known && probe_itc(r.cmd) != itc) { itc = probe_itc(r.cmd); ++changes; } }
        say("usb: 10 s watch itc=%u changes=%u", itc, changes);
    }
    controller("after");
    say("main readings done");
    if (heap >= 0 && log_ok) {
        printf("\n  Optional: press RESET on the Wii (or A on a GameCube pad) to read\n  the Ethernet adapter too. Returning to the loader in 20 seconds.\n");
        reset_pressed = false; bool go = false;
        for (int i = 0; i < 20 * 50 && !go; i++) {
            PAD_ScanPads(); u32 p = PAD_ButtonsDown(0);
            if (p & PAD_BUTTON_START) break;
            go = reset_pressed || (p & PAD_BUTTON_A); usleep(20000);
        }
        if (go) { adapter(heap); controller("after adapter"); }
    }
    say("end");
    printf("\n  %s\n  Returning to the loader...\n", log_ok ? "Saved to " LOG_PATH : "LOG INCOMPLETE: photograph this screen.");
    sleep(log_ok ? 5 : 30);
    fatUnmount("sd");
    return 0;
}
