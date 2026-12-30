// libwiieth: ASIX AX88772(A/B) USB LAN adapter driver over IOS58's /dev/usb/ven (see wiieth_asix.h). The reset
// sequence follows Linux's drivers/net/usb/asix_devices.c (ax88772_hw_reset): the chip comes up with its internal
// PHY powered down (IPPD), which is why a driver that doesn't know that (IOS's, for some adapters) never gets a link
// light.
//
// Copyright (c) 2026 Mitchell Vizensky. SPDX-License-Identifier: MIT
#include <gccore.h>
#include <ogc/usb.h>
#include <ogc/cond.h>
#include <ogc/semaphore.h>
#include <time.h>
#include <ogc/lwp_watchdog.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "wiieth_asix.h"
#include "lwip/pbuf.h"

#define AX_CMD_SET_SW_MII        0x06
#define AX_CMD_READ_MII_REG      0x07
#define AX_CMD_WRITE_MII_REG     0x08
#define AX_CMD_SET_HW_MII        0x0a
#define AX_CMD_WRITE_RX_CTL      0x10
#define AX_CMD_WRITE_IPG0        0x12
#define AX_CMD_READ_NODE_ID      0x13
#define AX_CMD_WRITE_NODE_ID     0x14
#define AX_CMD_READ_PHY_ID       0x19
#define AX_CMD_READ_MEDIUM       0x1a
#define AX_CMD_WRITE_MEDIUM      0x1b
#define AX_CMD_WRITE_GPIOS       0x1f
#define AX_CMD_SW_RESET          0x20
#define AX_CMD_SW_PHY_SELECT     0x22

#define AX_SWRESET_CLEAR 0x00
#define AX_SWRESET_PRL   0x08
#define AX_SWRESET_PRTE  0x04
#define AX_SWRESET_IPRL  0x20
#define AX_SWRESET_IPPD  0x40                // internal PHY power down

#define AX_GPIO_GPO2EN 0x10
#define AX_GPIO_GPO_2  0x20
#define AX_GPIO_RSE    0x80

#define AX_MEDIUM_FD  0x0002
#define AX_MEDIUM_AC  0x0004
#define AX_MEDIUM_RFC 0x0010
#define AX_MEDIUM_TFC 0x0020
#define AX_MEDIUM_RE  0x0100
#define AX_MEDIUM_PS  0x0200                 // 100 Mbit/s
#define AX_RX_CTL_AB  0x0008                 // accept broadcast
#define AX_RX_CTL_AM  0x0010                 // accept multicast (in the hash; we leave the hash empty)
#define AX_RX_CTL_MFB_16384 0x0300
#define AX_RX_CTL_SO  0x0080                 // start operation
#define AX88772_IPG0 0x15
#define AX88772_IPG1 0x0c
#define AX88772_IPG2 0x12

#define MII_BMCR 0
#define MII_BMSR 1
#define MII_PHYSID1 2
#define MII_ADVERTISE 4
#define MII_LPA 5
#define BMCR_RESET 0x8000
#define BMCR_ANENABLE 0x1000
#define BMCR_ANRESTART 0x0200
#define BMSR_LSTATUS 0x0004
#define BMSR_ANEGCOMPLETE 0x0020
#define ADVERTISE_PAUSE_CAP 0x0400
#define ADVERTISE_ALL_CSMA 0x01e1            // 10/100 half/full + CSMA

#define TX_BUF 32768
#define RX_BUF 16384
#define RX_STREAM (RX_BUF * 2 + 1600)

static s32 fd = -1;                          // IOS ven: the handle is the device id, which may be negative
static int opened;
static u8 ep_in, ep_out, phy_id;
static u16 maxpkt_out = 64;
static u8 mac[6];
static u8 *cbuf, *txbuf, *rxbuf, *rxbuf2;             // 32-byte aligned for IOS
static mutex_t tx_lock = LWP_MUTEX_NULL;
/* Receive requests have their own lock. They used to share ctrl_lock, so a packet that arrived during the link
 * check waited for all of its control transfers. asix_close takes every lock before it marks the driver closed. */
static mutex_t rx_lock = LWP_MUTEX_NULL;
static mutex_t ctrl_lock = LWP_MUTEX_NULL;     // control transfers (cbuf, the MII mode): link watcher vs. asix_stats
static volatile u32 rx_calls, rx_usb_bytes, rx_max, rx_zero;
static volatile u32 rx_frames, rx_bytes, rx_bad, tx_frames, tx_err, rx_err;
static volatile s32 last_rx_err;
static int ownership_lab;
static volatile unsigned removal_events;
static volatile s32 removal_result=-999,removal_hook=-999;
static s32 original_handle=-1;
static volatile s32 mdio_sw,mdio_read_rc,mdio_hw;
static volatile unsigned mdio_raw;
static s32 ownership_removed(s32 result,void *unused){(void)unused;removal_result=result;++removal_events;return 0;}
void asix_ownership_enable(int enabled){ownership_lab=enabled;}
int asix_ownership_enabled(void){return ownership_lab;}
static lwp_t rx_thread = LWP_THREAD_NULL;
static volatile int rx_running;
#define TX_SLOTS 224
static struct { u16 len; u8 frame[1514]; } txq[TX_SLOTS];
static mutex_t queue_lock = LWP_MUTEX_NULL;
static cond_t queue_ready, queue_space;
static unsigned qhead, qcount, qpeak, qfull, qfail;
static volatile int tx_running;
static lwp_t tx_thread = LWP_THREAD_NULL;
static int asix_send_sync(const void *frame, int len);
static void *tx_worker(void *unused);
#define TX_DEPTH_MAX 3
struct tx_slot { u8 *buf; sem_t done; volatile s32 result; unsigned frames; u64 submitted; volatile u64 completed; };
static struct tx_slot tx_slots[TX_DEPTH_MAX];
static unsigned tx_slots_ready=1;

static asix_rx_fn rx_fn;
static void (*rx_flush_fn)(void);
void asix_set_rx_flush(void (*fn)(void)){rx_flush_fn=fn;}
static u16 dev_pid;
static char steps[512];                      // every reset step's result, for asix_open's msg
static int steps_n;
static void step(const char *name, s32 r) {
    if (steps_n < (int)sizeof steps - 24) steps_n += snprintf(steps + steps_n, sizeof steps - steps_n, " %s=%d", name, (int)r);
}

static void msleep(int ms) { usleep(ms * 1000); }

static s32 ax_write(u8 cmd, u16 value, u16 index, u16 size, const void *data) {
    LWP_MutexLock(ctrl_lock);
    if (!opened) { LWP_MutexUnlock(ctrl_lock); return -1; }   // closed meanwhile (asix_close)
    if (size) memcpy(cbuf, data, size);
    DCFlushRange(cbuf, 64);                  // IOS reads memory, not our cache (control transfers aren't flushed for us)
    s32 r = USB_WriteCtrlMsg(fd, USB_CTRLTYPE_DIR_HOST2DEVICE | USB_CTRLTYPE_TYPE_VENDOR | USB_CTRLTYPE_REC_DEVICE,
                             cmd, value, index, size, size ? cbuf : NULL);
    LWP_MutexUnlock(ctrl_lock);
    return r;
}
static s32 ax_read(u8 cmd, u16 value, u16 index, u16 size, void *data) {
    LWP_MutexLock(ctrl_lock);
    if (!opened) { LWP_MutexUnlock(ctrl_lock); return -1; }
    DCFlushRange(cbuf, 64);                  // nothing dirty may land on top of what the adapter sends
    s32 r = USB_ReadCtrlMsg(fd, USB_CTRLTYPE_DIR_DEVICE2HOST | USB_CTRLTYPE_TYPE_VENDOR | USB_CTRLTYPE_REC_DEVICE,
                            cmd, value, index, size, cbuf);
    DCInvalidateRange(cbuf, 64);             // ...and read what it sent, not our cache (without this, stale bytes)
    if (r >= 0) memcpy(data, cbuf, size);
    LWP_MutexUnlock(ctrl_lock);
    return r;
}

int asix_vendor(int in, int cmd, int value, int index, int len, u8 *data) {
    if (!opened || len < 0 || len > 32) return -1;
    return in ? ax_read(cmd, value, index, len, data) : ax_write(cmd, value, index, len, data);
}

int asix_mdio_read(int reg) {
    u8 b[2] = {0xff, 0xff};
    if (!opened) return -1;
    LWP_MutexLock(ctrl_lock);
    s32 sw = ax_write(AX_CMD_SET_SW_MII, 0, 0, 0, NULL);
    s32 r = sw < 0 ? sw : ax_read(AX_CMD_READ_MII_REG, phy_id, reg, 2, b);
    s32 hw = ax_write(AX_CMD_SET_HW_MII, 0, 0, 0, NULL);
    if(ownership_lab){mdio_sw=sw;mdio_read_rc=r;mdio_hw=hw;mdio_raw=b[0]|b[1]<<8;}
    LWP_MutexUnlock(ctrl_lock);
    return r < 0 || hw < 0 ? -1 : b[0] | b[1] << 8;
}
static void mdio_write(int reg, u16 val) {
    u8 b[2] = { val & 0xff, val >> 8 };
    LWP_MutexLock(ctrl_lock);
    ax_write(AX_CMD_SET_SW_MII, 0, 0, 0, NULL);
    ax_write(AX_CMD_WRITE_MII_REG, phy_id, reg, 2, b);
    ax_write(AX_CMD_SET_HW_MII, 0, 0, 0, NULL);
    LWP_MutexUnlock(ctrl_lock);
}

// The AX88772 family's ids (Linux asix_devices.c). Other ASIX chips (AX88178, AX88179 gigabit) speak a different
// protocol and are left alone.
static int supported(const usb_device_entry *d) {
    return d->vid == ASIX_VID && (d->pid == 0x7720 || d->pid == 0x772a || d->pid == 0x772b || d->pid == 0x7e2b);
}

int asix_present(u16 *pid) {
    static usb_device_entry devs[8] ATTRIBUTE_ALIGN(32);
    u8 cnt = 0;
    if (USB_GetDeviceList(devs, 8, 0, &cnt) < 0) return 0;
    for (int i = 0; i < cnt; i++)
        if (supported(&devs[i])) { if (pid) *pid = devs[i].pid; return 1; }
    return 0;
}

void asix_ownership_diag(char *out,int size){
    usb_device_entry devs[32] ATTRIBUTE_ALIGN(32);u8 count=0;unsigned same=0,seen=0;
    s32 r=USB_GetDeviceList(devs,32,0,&count);
    if(r>=0)for(unsigned i=0;i<count;i++){if(supported(&devs[i])){++seen;if(devs[i].device_id==original_handle)++same;}}
    snprintf(out,size,"USB rm=%u same=%u seen=%u list=%d ctl=%d/%d/%d rx=%d raw=%04x hook=%d cb=%d",removal_events,same,seen,(int)r,(int)mdio_sw,(int)mdio_read_rc,(int)mdio_hw,(int)last_rx_err,mdio_raw,(int)removal_hook,(int)removal_result);
}
int asix_is_open(void) { return opened; }
void asix_mac(u8 out[6]) { memcpy(out, mac, 6); }

static u8 *rxbuf3, *rxbuf4;
int asix_open(char *msg, int size) {
    if (opened) { snprintf(msg, size, "already open"); return 0; }
    if (!cbuf) {
        // In MEM2 (an IPC heap): control replies written to a MEM1 buffer never showed up (reads returned the bytes
        // the buffer held before, every time).
        s32 heap = iosCreateHeap(64 + TX_BUF + 4 * RX_BUF + 512);
        if (heap >= 0) {
            cbuf = iosAlloc(heap, 64);
            txbuf = iosAlloc(heap, TX_BUF);
            rxbuf = iosAlloc(heap, RX_BUF);
            rxbuf2 = iosAlloc(heap, RX_BUF);
            rxbuf3 = iosAlloc(heap, RX_BUF);
            rxbuf4 = iosAlloc(heap, RX_BUF);
        }
        if (!cbuf || !txbuf || !rxbuf || !rxbuf2 || !rxbuf3 || !rxbuf4) { snprintf(msg, size, "no IPC heap for USB buffers (%d)", (int)heap); return -1; }
        LWP_MutexInit(&tx_lock, false);
        LWP_MutexInit(&ctrl_lock, true);
        LWP_MutexInit(&rx_lock, false);
        LWP_MutexInit(&queue_lock, false);
        LWP_CondInit(&queue_ready);
        LWP_CondInit(&queue_space);
        /* Extra send buffers come from the MEM2 arena, not the small IPC heap. Without them, depth stays 1. */
        tx_slots[0].buf=txbuf;
        if(LWP_SemInit(&tx_slots[0].done,0,1)==0)
            for(unsigned i=1;i<TX_DEPTH_MAX;i++){
                if(SYS_GetArena2Size()<2u*1024u*1024u||!(tx_slots[i].buf=SYS_AllocArenaMem2Lo(TX_BUF,32))||LWP_SemInit(&tx_slots[i].done,0,1)!=0)break;
                tx_slots_ready=i+1;
            }
    }
    static usb_device_entry devs[8] ATTRIBUTE_ALIGN(32);
    u8 cnt = 0;
    s32 r = USB_GetDeviceList(devs, 8, 0, &cnt);
    if (r < 0) { snprintf(msg, size, "USB_GetDeviceList %d", (int)r); return -1; }
    int i;
    for (i = 0; i < cnt && !supported(&devs[i]); i++) ;
    if (i == cnt) { snprintf(msg, size, "no AX88772-family adapter on USB (%d devices)", cnt); return -1; }
    dev_pid = devs[i].pid;
    r = USB_OpenDevice(devs[i].device_id, devs[i].vid, devs[i].pid, &fd);
    if (r < 0) {
        snprintf(msg, size, "USB_OpenDevice(id %d, %04x:%04x) = %d", (int)devs[i].device_id, devs[i].vid, devs[i].pid, (int)r);
        fd = -1;
        return -1;
    }

    usb_devdesc dd;
    memset(&dd, 0, sizeof dd);
    r = USB_GetDescriptors(fd, &dd);
    if (r < 0) { snprintf(msg, size, "USB_GetDescriptors %d", (int)r); USB_CloseDevice(&fd); fd = -1; return -1; }
    ep_in = ep_out = 0;
    if (dd.configurations && dd.configurations->interfaces) {
        usb_interfacedesc *ifc = dd.configurations->interfaces;
        for (int e = 0; e < ifc->bNumEndpoints; e++) {
            usb_endpointdesc *ep = &ifc->endpoints[e];
            if ((ep->bmAttributes & 3) != 2) continue;          // bulk only
            if (ep->bEndpointAddress & 0x80) ep_in = ep->bEndpointAddress;
            else { ep_out = ep->bEndpointAddress; maxpkt_out = ep->wMaxPacketSize; }
        }
    }
    USB_FreeDescriptors(&dd);
    if (!ep_in || !ep_out) { ep_in = 0x82; ep_out = 0x03; }   // the AX88772 layout

    u8 b[8] = { 0 };
    opened = 1;
    steps_n = 0;
    steps[0] = 0;
    step("open", r);
    step("handle", fd);
    step("cfg", USB_SetConfiguration(fd, 1));
    r = ax_write(AX_CMD_WRITE_GPIOS, AX_GPIO_RSE | AX_GPIO_GPO_2 | AX_GPIO_GPO2EN, 0, 0, NULL);
    step("gpio", r);
    msleep(5);
    if (r < 0) {
        snprintf(msg, size, "vendor requests refused (handle %d):%s", (int)fd, steps);
        opened = 0;
        USB_CloseDevice(&fd); fd = -1; return -1;
    }
    r = ax_read(AX_CMD_READ_PHY_ID, 0, 0, 2, b);
    step("phyid", r);
    step("phyid0", b[0]);
    step("phyid1", b[1]);
    // Every AX88772/A/B has its PHY inside at address 0x10, whatever READ_PHY_ID says: a TRENDnet TU2-ET100
    // (AX88772B) answers 0x03 here, and taking that for an external PHY powered the internal one down (the "ext"
    // reset below): no link lights. Boards with an external PHY aren't supported; the branch is kept for reference.
    phy_id = 0x10;
    int embd = 1;
    step("physel", ax_write(AX_CMD_SW_PHY_SELECT, embd, 0, 0, NULL));
    if (embd) {
        step("ippd", ax_write(AX_CMD_SW_RESET, AX_SWRESET_IPPD, 0, 0, NULL));
        msleep(10);
        step("clear", ax_write(AX_CMD_SW_RESET, AX_SWRESET_CLEAR, 0, 0, NULL));   // PHY powered up
        msleep(60);
        step("iprl", ax_write(AX_CMD_SW_RESET, AX_SWRESET_IPRL | AX_SWRESET_PRL, 0, 0, NULL));
    } else {
        step("ext", ax_write(AX_CMD_SW_RESET, AX_SWRESET_IPPD | AX_SWRESET_PRL, 0, 0, NULL));
    }
    msleep(150);
    step("rxoff", ax_write(AX_CMD_WRITE_RX_CTL, 0, 0, 0, NULL));
    step("ipg", ax_write(AX_CMD_WRITE_IPG0, AX88772_IPG0 | AX88772_IPG1 << 8, AX88772_IPG2, 0, NULL));
    step("mac", ax_read(AX_CMD_READ_NODE_ID, 0, 0, 6, mac));
    step("setmac", ax_write(AX_CMD_WRITE_NODE_ID, 0, 0, 6, mac));
    step("bmcr0", asix_mdio_read(MII_BMCR));
    mdio_write(MII_BMCR, BMCR_RESET);
    for (int t = 0; t < 50 && (asix_mdio_read(MII_BMCR) & BMCR_RESET); t++) msleep(10);
    mdio_write(MII_ADVERTISE, ADVERTISE_ALL_CSMA | ADVERTISE_PAUSE_CAP);
    mdio_write(MII_BMCR, BMCR_ANENABLE | BMCR_ANRESTART);
    step("adv", asix_mdio_read(MII_ADVERTISE));
    step("bmcr", asix_mdio_read(MII_BMCR));
    step("medium", ax_write(AX_CMD_WRITE_MEDIUM, AX_MEDIUM_FD | AX_MEDIUM_AC | AX_MEDIUM_RE |
                            AX_MEDIUM_PS, 0, 0, NULL));
    // AX88772B/C PID 772b uses bit 9 for a different RX header format.
    // Keep the four-byte header expected by the current receive parser.
    // On bcdDevice 0002, 0x0198 resolved DHCP timeout and invalid RX headers.
    u16 rx_ctl = dev_pid == 0x772b ? 0x0198 :
        (AX_RX_CTL_SO | AX_RX_CTL_AB | AX_RX_CTL_MFB_16384);
    step("rxctl", rx_ctl);
    step("rxon", ax_write(AX_CMD_WRITE_RX_CTL, rx_ctl, 0, 0, NULL));
    snprintf(msg, size, "pid %04x phy 0x%02x%s mac %02x:%02x:%02x:%02x:%02x:%02x ep in 0x%02x out 0x%02x/%u physid %04x;%s",
             dev_pid, phy_id, embd ? " (internal)" : "", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], ep_in, ep_out,
             maxpkt_out, asix_mdio_read(MII_PHYSID1) & 0xffff, steps);
    if(ownership_lab){original_handle=fd;removal_hook=USB_DeviceRemovalNotifyAsync(fd,ownership_removed,NULL);}
    tx_running = 1;
    if (LWP_CreateThread(&tx_thread, tx_worker, NULL, NULL, 16*1024, 61) < 0) tx_running = 0;
    return 0;
}

int asix_link_sample(int *mbps, int *full) {
    (void)asix_mdio_read(MII_BMSR);
    int bmsr = asix_mdio_read(MII_BMSR); // second read clears latched low
    if (bmsr < 0 || bmsr == 0xffff || bmsr == 0) return -1;
    if (!(bmsr & BMSR_LSTATUS)) return 0;
    if (!mbps && !full) return 1;
    int partner = asix_mdio_read(MII_LPA);
    int advert = asix_mdio_read(MII_ADVERTISE);
    if (partner < 0 || advert < 0 || partner == 0xffff || advert == 0xffff) return -1;
    int lpa = partner & advert;
    if (mbps) *mbps = lpa & 0x0180 ? 100 : 10;
    if (full) *full = lpa & 0x0100 ? 1 : lpa & 0x0080 ? 0 : (lpa & 0x0040) ? 1 : 0;
    return 1;
}

int asix_link(int *mbps, int *full) {
    return asix_link_sample(mbps, full) == 1;
}

static int tx_pause_off;   // see turbo_tx_pause
int asix_apply_link(void) {
    int mbps = 100, full = 1;
    if (!asix_link(&mbps, &full)) return 0;
    int adv=asix_mdio_read(MII_ADVERTISE),partner=asix_mdio_read(MII_LPA);
    int pause=full && adv>=0 && partner>=0 && adv!=0xffff && partner!=0xffff &&
        (adv & partner & ADVERTISE_PAUSE_CAP);
    u16 mode = AX_MEDIUM_AC | AX_MEDIUM_RE | (full ? AX_MEDIUM_FD : 0) |
               (pause ? AX_MEDIUM_RFC | (tx_pause_off ? 0 : AX_MEDIUM_TFC) : 0) |
               (mbps == 100 ? AX_MEDIUM_PS : 0);
    ax_write(AX_CMD_WRITE_MEDIUM, mode, 0, 0, NULL);
    return 1;
}

/* The link will not stay up: power-cycle the adapter's Ethernet side and negotiate again, as asix_open does.
 * USB transfers and the MAC setup are left alone. Called from the link watcher only. */
int asix_phy_restart(void){
    if(!opened)return -1;
    ax_write(AX_CMD_SW_RESET,AX_SWRESET_IPPD,0,0,NULL);msleep(10);
    ax_write(AX_CMD_SW_RESET,AX_SWRESET_CLEAR,0,0,NULL);msleep(60);
    ax_write(AX_CMD_SW_RESET,AX_SWRESET_IPRL|AX_SWRESET_PRL,0,0,NULL);msleep(150);
    mdio_write(MII_BMCR,BMCR_RESET);
    for(int t=0;t<50&&opened&&(asix_mdio_read(MII_BMCR)&BMCR_RESET);t++)msleep(10);
    mdio_write(MII_ADVERTISE,ADVERTISE_ALL_CSMA|ADVERTISE_PAUSE_CAP);
    mdio_write(MII_BMCR,BMCR_ANENABLE|BMCR_ANRESTART);
    return opened?0:-1;
}
/* Test aid for the recovery above: 1 = drop the link, as in the real glitch; 2 = power the Ethernet chip off. */
int turbo_phy_off(int how){
    if(how==2)return ax_write(AX_CMD_SW_RESET,AX_SWRESET_IPPD,0,0,NULL);
    mdio_write(MII_BMCR,0x0800);return 0;   /* BMCR power-down: link drops, registers still answer */
}
/* May the adapter ask the switch to pause when its 20 KB buffer fills? Measured Dec 29, 2026, MB/s:
 * uploads to a USB drive 11.39 with, 11.70 without; uploads to SD 8.5 with, 6.6 without. So it is set per
 * transfer. Only written when it changes; asix_apply_link keeps the choice when the link comes back. */
int turbo_tx_pause(int on){
    if(tx_pause_off==!on)return 0;
    tx_pause_off=!on;
    u8 m[2]={0,0};if(ax_read(AX_CMD_READ_MEDIUM,0,0,2,m)<0)return -1;
    unsigned v=m[0]|m[1]<<8;
    if(!(v&AX_MEDIUM_RFC))return 0;   /* the switch does not do flow control */
    v=on?v|AX_MEDIUM_TFC:v&~AX_MEDIUM_TFC;
    return ax_write(AX_CMD_WRITE_MEDIUM,v,0,0,NULL);
}

/* Rewrite the receive control register with its current value. Also frees a stuck packet (see nudge_loop). */
int turbo_rx_kick(void){return dev_pid==0x772b?-1:ax_write(AX_CMD_WRITE_RX_CTL,AX_RX_CTL_SO|AX_RX_CTL_AB|3<<8,0,0,NULL);}
/* For the nudge thread in wiieth.c: how many receives have completed, and how many frames were sent. */
unsigned turbo_rx_calls(void){return rx_calls;}
static void (*tx_notify)(void);
void turbo_tx_notify(void (*fn)(void)){tx_notify=fn;}

static int asix_send_sync(const void *frame, int len) {
    if (!opened || len <= 0 || len > 1514) return -1;
    LWP_MutexLock(tx_lock);
    if (!opened) { LWP_MutexUnlock(tx_lock); return -1; }
    u32 hdr = (u32)len | ((u32)(len ^ 0xffff) << 16);
    txbuf[0] = hdr; txbuf[1] = hdr >> 8; txbuf[2] = hdr >> 16; txbuf[3] = hdr >> 24;   // little-endian header
    memcpy(txbuf + 4, frame, len);
    int total = len + 4;
    if (total % maxpkt_out == 0) {           // a transfer that ends on a packet boundary needs this pad
        txbuf[total] = 0; txbuf[total + 1] = 0; txbuf[total + 2] = 0xff; txbuf[total + 3] = 0xff;
        total += 4;
    }
    DCFlushRange(txbuf, (total + 31) & ~31);
    s32 r = USB_WriteBlkMsg(fd, ep_out, total, txbuf);
    if (r < 0) tx_err++; else tx_frames++;
    LWP_MutexUnlock(tx_lock);
    return r < 0 ? -1 : 0;
}

// Queue a private copy; the lwIP core never owns an IOS transfer buffer.
int asix_send(const void *frame, int len) {
    if (!opened || len < 14 || len > 1514) return -1;
    if (!tx_running) return asix_send_sync(frame,len);
    LWP_MutexLock(queue_lock);
    if (qcount == TX_SLOTS) {
        ++qfull;
        struct timespec wait = { .tv_sec=0, .tv_nsec=20000000 };
        if (opened) LWP_CondTimedWait(queue_space,queue_lock,&wait);
    }
    if (!opened || qcount == TX_SLOTS) {
        ++qfail; LWP_MutexUnlock(queue_lock); return -1;
    }
    unsigned tail=(qhead+qcount)%TX_SLOTS;
    txq[tail].len=len; memcpy(txq[tail].frame,frame,len);
    ++qcount; if(qcount>qpeak)qpeak=qcount;
    LWP_CondSignal(queue_ready); LWP_MutexUnlock(queue_lock);
    return 0;
}
/* Copy directly into private queue storage; no pbuf reference escapes. */
int asix_send_pbuf(const struct pbuf *p){
    if(!opened||!p||p->tot_len<14||p->tot_len>1514)return -1;
    if(!tx_running)return -2; /* caller uses original synchronous path */
    unsigned len=p->tot_len, padded=len<60?60:len;
    LWP_MutexLock(queue_lock);
    if(qcount==TX_SLOTS){
        ++qfull;
        struct timespec wait={.tv_sec=0,.tv_nsec=20000000};
        if(opened)LWP_CondTimedWait(queue_space,queue_lock,&wait);
    }
    if(!opened||qcount==TX_SLOTS){++qfail;LWP_MutexUnlock(queue_lock);return -1;}
    unsigned tail=(qhead+qcount)%TX_SLOTS;
    if(p->len==len)memcpy(txq[tail].frame,p->payload,len);
    else if(pbuf_copy_partial(p,txq[tail].frame,len,0)!=len){++qfail;LWP_MutexUnlock(queue_lock);return -1;}
    if(padded>len)memset(txq[tail].frame+len,0,padded-len);
    txq[tail].len=padded;
    ++qcount;if(qcount>qpeak)qpeak=qcount;
    LWP_CondSignal(queue_ready);LWP_MutexUnlock(queue_lock);return 0;
}
static unsigned batchcalls, batchframes, batchpeak;
static volatile unsigned netlab_delay,netlab_limit=24;
static volatile unsigned netlab_acks,netlab_ack_bytes,netlab_coalesces,netlab_calls,netlab_frames,netlab_bytes;
// Recognize only ordinary IPv4/TCP ACK-only frames; all other frames are sent normally.
static bool pure_ack(const u8 *f,unsigned len){
    if(len<54||f[12]!=8||f[13]!=0||(f[14]>>4)!=4||f[23]!=6)return false;
    unsigned ih=(f[14]&15)*4,iplen=(f[16]<<8)|f[17];
    if(ih<20||iplen<ih+20||iplen>len-14||(f[20]&0x3f)||f[21])return false;
    const u8 *t=f+14+ih;unsigned th=(t[12]>>4)*4;
    return th>=20&&iplen==ih+th&&t[13]==0x10;
}
void turbo_netlab_tx(unsigned delay,unsigned limit){netlab_delay=delay;netlab_limit=limit>=24&&limit<=96?limit:24;}
void turbo_netlab_txdiag(char *out,int size){snprintf(out,size,"acks=%u ack_bytes=%u coalesces=%u calls=%u frames=%u bytes=%u delay_us=%u limit=%u",netlab_acks,netlab_ack_bytes,netlab_coalesces,netlab_calls,netlab_frames,netlab_bytes,netlab_delay,netlab_limit);}
/* Send pipeline. Depth 1 is the original one-at-a-time path. Depth 2-3 prepares the
 * next batch while IOS still owns the previous one, so the wire does not go idle.
 * Only tx_worker touches these slots; the callback only publishes a result. */
static volatile unsigned tx_depth=1;
static volatile unsigned txpipe_calls,txpipe_peak;
static volatile u64 txpipe_usb,txpipe_wait,txpipe_idle,txpipe_build;
int turbo_tx_depth(int depth){if(depth>=1&&depth<=(int)tx_slots_ready)tx_depth=depth;return tx_depth;}
void turbo_txpipe_reset(void){txpipe_calls=txpipe_peak=0;txpipe_usb=txpipe_wait=txpipe_idle=txpipe_build=0;}
void turbo_txpipe_diag(char *out,int size){
    snprintf(out,size,"depth=%u max=%u calls=%u peak=%u usb_us=%u wait_us=%u idle_us=%u build_us=%u batch=%u/%u txerr=%u",
        tx_depth,tx_slots_ready,txpipe_calls,txpipe_peak,(unsigned)ticks_to_microsecs(txpipe_usb),(unsigned)ticks_to_microsecs(txpipe_wait),
        (unsigned)ticks_to_microsecs(txpipe_idle),(unsigned)ticks_to_microsecs(txpipe_build),batchframes,batchcalls,(unsigned)tx_err);
}
static s32 tx_complete(s32 result,void *arg){
    struct tx_slot *slot=arg;slot->completed=gettime();slot->result=result;LWP_SemPost(slot->done);return 0;
}
static void tx_reap(struct tx_slot *slot){
    u64 t=gettime();LWP_SemWait(slot->done);txpipe_wait+=gettime()-t;
    txpipe_usb+=slot->completed-slot->submitted;
    if(slot->result<0)++tx_err;else tx_frames+=slot->frames;
}
static void *tx_worker(void *unused) {
    unsigned next=0,inflight=0;
    for (;;) {
        u64 t=gettime();
        LWP_MutexLock(queue_lock);
        while(opened && !qcount) LWP_CondWait(queue_ready,queue_lock);
        if(!opened) {LWP_MutexUnlock(queue_lock);break;}
        unsigned delay=netlab_delay;
        bool coalesce=delay&&qcount<8&&pure_ack(txq[qhead].frame,txq[qhead].len);
        LWP_MutexUnlock(queue_lock);
        txpipe_idle+=gettime()-t;
        if(coalesce){++netlab_coalesces;usleep(delay);}
        unsigned depth=tx_depth;
        /* Oldest first. Depth 1 drains everything, then uses the original blocking call. */
        while(inflight>=depth){tx_reap(&tx_slots[(next+TX_DEPTH_MAX-inflight)%TX_DEPTH_MAX]);--inflight;}
        struct tx_slot *slot=&tx_slots[depth==1?0:next];
        u8 *out=slot->buf;
        LWP_MutexLock(tx_lock);
        LWP_MutexLock(queue_lock);
        if(!opened) {LWP_MutexUnlock(queue_lock);LWP_MutexUnlock(tx_lock);break;}
        t=gettime();
        unsigned count=0; int total=0;
        unsigned limit=netlab_limit;
        while(qcount && count<limit) {
            int len=txq[qhead].len;
            // Reserve the final 4 bytes for a possible USB termination header.
            if(total+4+((len+1)&~1)+4>TX_BUF)break;
            u32 hdr=(u32)len | ((u32)(len^0xffff)<<16);
            out[total]=hdr;out[total+1]=hdr>>8;out[total+2]=hdr>>16;out[total+3]=hdr>>24;
            if(pure_ack(txq[qhead].frame,len)){++netlab_acks;netlab_ack_bytes+=len;}
            memcpy(out+total+4,txq[qhead].frame,len);
            total+=4+len;
            if(len&1) out[total++]=0;
            qhead=(qhead+1)%TX_SLOTS;--qcount;++count;
        }
        LWP_CondBroadcast(queue_space); LWP_MutexUnlock(queue_lock);
        if(total%maxpkt_out==0) {
            out[total++]=0;out[total++]=0;out[total++]=255;out[total++]=255;
        }
        DCFlushRange(out,(total+31)&~31);
        txpipe_build+=gettime()-t;++txpipe_calls;
        if(depth==1){
            t=gettime();
            s32 r=USB_WriteBlkMsg(fd,ep_out,total,out);
            txpipe_usb+=gettime()-t;
            if(r<0) ++tx_err; else tx_frames+=count;
        }else{
            slot->frames=count;slot->submitted=gettime();
            s32 r=USB_WriteBlkMsgAsync(fd,ep_out,total,out,tx_complete,slot);
            if(r<0)++tx_err;
            else{next=(next+1)%TX_DEPTH_MAX;++inflight;if(inflight>txpipe_peak)txpipe_peak=inflight;}
        }
        if(tx_notify)tx_notify();
        ++batchcalls;batchframes+=count;if(count>batchpeak)batchpeak=count;
        ++netlab_calls;netlab_frames+=count;netlab_bytes+=total;
        LWP_MutexUnlock(tx_lock);
    }
    while(inflight){tx_reap(&tx_slots[(next+TX_DEPTH_MAX-inflight)%TX_DEPTH_MAX]);--inflight;}
    tx_running=0;return NULL;
}
void asix_queue_stats(char *out,int size) {
    LWP_MutexLock(queue_lock);
    snprintf(out,size,"txq=%u/%u full=%u reject=%u txerr=%u rxerr=%u bad=%u worker=%d batch=%u/%u peak=%u",
        qcount,qpeak,qfull,qfail,(unsigned)tx_err,(unsigned)rx_err,(unsigned)rx_bad,(int)tx_running,batchframes,batchcalls,batchpeak);
    LWP_MutexUnlock(queue_lock);
}

// Bulk-in transfers carry frames back to back, each after a 4-byte header (11-bit length, then its complement),
// padded to an even length; a frame may continue in the next transfer, so this works on a byte stream.
static volatile int rx_target=2;
/* Explicit lab recovery only: stop submitting, cancel RX endpoint, drain callbacks,
 * then restart using the existing buffers. No close/reopen or PHY reset. */
static volatile int rx_recover_gate;
static volatile unsigned rx_recover_done,rx_recover_cancelled;
#define RX_RECOVER_PAUSED (-99999)
int turbo_rx_recover(void){
    LWP_MutexLock(ctrl_lock);LWP_MutexLock(rx_lock);
    if(!opened||!rx_running||rx_recover_gate){LWP_MutexUnlock(rx_lock);LWP_MutexUnlock(ctrl_lock);return -1;}
    rx_recover_gate=1;
    s32 result=USB_ClearHalt(fd,ep_in);
    rx_recover_gate=result<0?0:2;
    LWP_MutexUnlock(rx_lock);LWP_MutexUnlock(ctrl_lock);
    if(result<0)return result;
    for(unsigned t=0;t<2000&&rx_recover_gate;t+=10)msleep(10);
    if(rx_recover_gate){rx_recover_gate=0;return -2;}
    return 0;
}
void turbo_rx_recover_diag(char *out,int size){
    snprintf(out,size,"gate=%d completed=%u cancelled=%u",(int)rx_recover_gate,(unsigned)rx_recover_done,(unsigned)rx_recover_cancelled);
}

/* With a 0.25 ms USB tick, a single waiting receive stalls badly (about 2 MB/s), so a floor can be set. */
static volatile int rx_depth_floor=1;
void turbo_rx_depth_floor(int n){rx_depth_floor=n==2?2:1;}
void turbo_rx_depth(int depth){if(depth<rx_depth_floor)depth=rx_depth_floor;rx_target=depth>=1&&depth<=4?depth:2;}
/* Keep DMA allocations unchanged; vary only submitted receive length. */
static volatile unsigned rx_bulk_bytes=RX_BUF;
void turbo_rx_bulk_set(unsigned k){rx_bulk_bytes=(k==8||k==12)?k*1024u:RX_BUF;}

static volatile u32 prof_samples,prof_usb_us,prof_usb_max,prof_ready_us,prof_ready_max;
/* Opt-in passive RX pipeline profile; cumulative counters, no resets or allocation. */
static volatile unsigned rxpipe_on,rxpipe_count,rxpipe_refill_count;
static volatile u32 rxpipe_usb_sum,rxpipe_usb_max,rxpipe_usb_slow;
static volatile u32 rxpipe_gap_sum,rxpipe_gap_max,rxpipe_gap_slow;
static volatile u32 rxpipe_parse_sum,rxpipe_parse_max,rxpipe_parse_slow;
static volatile u32 rxpipe_full,rxpipe_small;
static void rxpipe_measure(u32 us,volatile u32 *sum,volatile u32 *max,volatile u32 *slow,u32 threshold){
    *sum+=us;if(us>*max)*max=us;if(us>=threshold)++*slow;
}
void turbo_rxpipe_set(unsigned on){rxpipe_on=!!on;}
void turbo_rxpipe_diag(char *out,int size){
    snprintf(out,size,"on=%u n=%u refill=%u usb_sum=%u usb_max=%u usb10ms=%u gap_sum=%u gap_max=%u gap1ms=%u parse_sum=%u parse_max=%u parse1ms=%u full=%u small=%u",
      rxpipe_on,rxpipe_count,rxpipe_refill_count,rxpipe_usb_sum,rxpipe_usb_max,rxpipe_usb_slow,rxpipe_gap_sum,rxpipe_gap_max,rxpipe_gap_slow,rxpipe_parse_sum,rxpipe_parse_max,rxpipe_parse_slow,rxpipe_full,rxpipe_small);
}
struct rx_slot { u8 *buf; sem_t done; volatile s32 result; int pending; u64 submitted,completed; };
static s32 rx_complete(s32 result, void *arg) {
    struct rx_slot *slot=arg;slot->completed=gettime();slot->result=result;LWP_SemPost(slot->done);return 0;
}
static s32 rx_submit(struct rx_slot *slot) {
    DCInvalidateRange(slot->buf,RX_BUF);
    LWP_MutexLock(rx_lock);
    if(rx_recover_gate){LWP_MutexUnlock(rx_lock);return RX_RECOVER_PAUSED;}
    slot->submitted=gettime();
    s32 r=opened?USB_ReadBlkMsgAsync(fd,ep_in,rx_bulk_bytes,slot->buf,rx_complete,slot):-1;
    LWP_MutexUnlock(rx_lock);
    slot->pending=r>=0;return r;
}
static void *rx_loop(void *unused) {
    static u8 stream[RX_STREAM] ATTRIBUTE_ALIGN(32);
    int have=0,idx=0;
    // At depths 1-3 a spare allows early refill; at depth 4 refill after parsing.
    struct rx_slot slots[4]={{.buf=rxbuf},{.buf=rxbuf2},{.buf=rxbuf3},{.buf=rxbuf4}};
    if(LWP_SemInit(&slots[0].done,0,1)!=0){rx_running=0;return NULL;}
    if(LWP_SemInit(&slots[1].done,0,1)!=0){LWP_SemDestroy(slots[0].done);rx_running=0;return NULL;}
    if(LWP_SemInit(&slots[2].done,0,1)!=0){LWP_SemDestroy(slots[0].done);LWP_SemDestroy(slots[1].done);rx_running=0;return NULL;}
    if(LWP_SemInit(&slots[3].done,0,1)!=0){for(int i=0;i<3;i++)LWP_SemDestroy(slots[i].done);rx_running=0;return NULL;}
    int tail=0,count=0;
    unsigned error_streak=0;
    while(opened){
        if(rx_recover_gate&&!count){
            if(rx_recover_gate==2){have=0;idx=tail=0;error_streak=0;++rx_recover_done;rx_recover_gate=0;}
            else{msleep(1);continue;}
        }
        while(!rx_recover_gate&&count<rx_target && opened){
            s32 r=rx_submit(&slots[tail]);
            if(r==RX_RECOVER_PAUSED)break;
            if(r<0){rx_err++;last_rx_err=r;if(error_streak<6)++error_streak;msleep(10 << error_streak);break;}
            tail=(tail+1)%4;count++;
        }
        if(!count){msleep(20);continue;}
        struct rx_slot *slot=&slots[idx];
        LWP_SemWait(slot->done);slot->pending=0;--count;
        int refill_failed=0;
        s32 n=slot->result;
        int trace=rxpipe_on&&n>0&&n<=RX_BUF;
        u64 parse_start=0;
        if(trace){
            ++rxpipe_count;
            rxpipe_measure((u32)ticks_to_microsecs(slot->completed-slot->submitted),&rxpipe_usb_sum,&rxpipe_usb_max,&rxpipe_usb_slow,10000);
            if(n==RX_BUF)++rxpipe_full;
            if(n<=512)++rxpipe_small;
        }
        if(n>0 && (rx_calls & 15u)==0){
            u32 usb=(u32)ticks_to_microsecs(slot->completed-slot->submitted);
            u32 ready=(u32)ticks_to_microsecs(gettime()-slot->completed);
            ++prof_samples;prof_usb_us+=usb;prof_ready_us+=ready;
            if(usb>prof_usb_max)prof_usb_max=usb;
            if(ready>prof_ready_max)prof_ready_max=ready;
        }
        u8 *completed=slot->buf;
        if(n>0 && n<=RX_BUF) DCInvalidateRange(completed,(n+31u)&~31u);
        if(!opened)break;
        if(n<0&&rx_recover_gate){++rx_recover_cancelled;have=0;goto next_rx;}
        if(n<0){rx_err++;last_rx_err=n;have=0;if(error_streak<6)++error_streak;msleep(10 << error_streak);goto next_rx;}
        error_streak=0;
        rx_calls++; if(n==0){rx_zero++;goto next_rx;} rx_usb_bytes+=n; if((u32)n>rx_max)rx_max=n;
        if (n > RX_BUF) { rx_bad++; have = 0; goto next_rx; }
        // At depth 4 tail==idx after completion; defer refill until parsing finishes.
        // Never resubmit the buffer currently owned by the parser.
        if(!rx_recover_gate&&count<rx_target && opened && tail!=idx){
            s32 r=rx_submit(&slots[tail]);
            if(r>=0){
                if(trace){
                    ++rxpipe_refill_count;
                    rxpipe_measure((u32)ticks_to_microsecs(gettime()-slot->completed),&rxpipe_gap_sum,&rxpipe_gap_max,&rxpipe_gap_slow,1000);
                }
                tail=(tail+1)%4;++count;
            }
            else if(r!=RX_RECOVER_PAUSED){++rx_err;last_rx_err=r;refill_failed=1;}
        }
        if(trace)parse_start=gettime();
        if (have + n > RX_STREAM) have = 0;
        u8 *parse;
        if(have){memcpy(stream+have,completed,n);have+=n;parse=stream;}
        else {have=n;parse=completed;}
        int off=0;
        while(have-off>=4){
            u32 h=parse[off] | parse[off+1]<<8 | parse[off+2]<<16 | (u32)parse[off+3]<<24;
            int len=h&0x7ff;
            if(len!=(int)((~h>>16)&0x7ff)||len<14){rx_bad++;off=have;break;}
            if(have-off<4+((len+1)&~1))break;
            rx_frames++;rx_bytes+=len;
            if(rx_fn)rx_fn(parse+off+4,len);
            off+=4+((len+1)&~1);
        }
        have-=off;
        if(have)memmove(stream,parse+off,have);
next_rx:
        if(rx_flush_fn)rx_flush_fn();
        if(trace&&parse_start)rxpipe_measure((u32)ticks_to_microsecs(gettime()-parse_start),&rxpipe_parse_sum,&rxpipe_parse_max,&rxpipe_parse_slow,1000);
        idx=(idx+1)%4;
        if(refill_failed){if(error_streak<6)++error_streak;msleep(10 << error_streak);}
    }
    for(int i=0;i<4;i++){if(slots[i].pending)LWP_SemWait(slots[i].done);LWP_SemDestroy(slots[i].done);}
    rx_running = 0;
    return NULL;
}

void asix_start_rx(asix_rx_fn fn) {
    rx_fn = fn;
    if (opened && rx_thread == LWP_THREAD_NULL) {
        rx_running = 1;
        if (LWP_CreateThread(&rx_thread, rx_loop, NULL, NULL, 16 * 1024, 60) < 0) rx_running = 0;
    }
}

void turbo_pause_diag(char *out,int size){
    int adv=asix_mdio_read(MII_ADVERTISE),lpa=asix_mdio_read(MII_LPA);
    u8 m[2]={0,0};int r=ax_read(AX_CMD_READ_MEDIUM,0,0,2,m);
    unsigned mode=m[0]|m[1]<<8;
    snprintf(out,size,"adv=%04x lpa=%04x medium=%04x read=%d rxpause=%u txpause=%u",
        adv&0xffff,lpa&0xffff,mode,r,!!(mode&AX_MEDIUM_RFC),!!(mode&AX_MEDIUM_TFC));
}
void asix_stats(char *out, int size) {
    if (!opened) { snprintf(out, size, "closed"); return; }
    u8 m[2] = { 0, 0 };
    ax_read(AX_CMD_READ_MEDIUM, 0, 0, 2, m);
    int bmsr = asix_mdio_read(MII_BMSR);
    bmsr = asix_mdio_read(MII_BMSR);
    int mbps = 0, full = 0, up = asix_link(&mbps, &full);
    snprintf(out, size, "link=%s%s bmcr=%04x bmsr=%04x lpa=%04x medium=%04x rx=%u/%uB bad=%u rxerr=%u(%d) tx=%u txerr=%u",
             up ? (mbps == 100 ? "100" : "10") : "down", up ? (full ? "FD" : "HD") : "", asix_mdio_read(MII_BMCR) & 0xffff,
             bmsr & 0xffff, asix_mdio_read(MII_LPA) & 0xffff, m[0] | m[1] << 8, (unsigned)rx_frames, (unsigned)rx_bytes,
             (unsigned)rx_bad, (unsigned)rx_err, (int)last_rx_err, (unsigned)tx_frames, (unsigned)tx_err);
}

// Before an IOS reload (exiting to the loader, launching another DOL) or a reset: no USB request may be in flight
// or follow, or IOS's relaunch can wedge. Waits for any control or bulk-out transfer, marks the driver closed (every
// later call fails at once), closes the device so the receive thread's pending bulk-in returns, and gives that
// thread up to timeout_ms to leave. Returns 1 if it did (0 = still blocked in IOS). Not reopenable.
static char close_note[120];
const char *asix_close_note(void){return close_note;}
int asix_close(int timeout_ms) {
    if (!opened) return !rx_running && !tx_running;
    LWP_MutexLock(ctrl_lock);
    LWP_MutexLock(rx_lock);
    LWP_MutexLock(tx_lock);
    opened = 0;
    LWP_MutexUnlock(tx_lock);
    LWP_MutexUnlock(rx_lock);
    LWP_MutexUnlock(ctrl_lock);
    LWP_MutexLock(queue_lock);
    LWP_CondBroadcast(queue_ready);
    LWP_CondBroadcast(queue_space);
    LWP_MutexUnlock(queue_lock);
    /* No new RX submissions can pass the opened check under rx_lock.
       On IOS USB v5, ClearHalt actually cancels the endpoint's pending
       requests. Drain callbacks before closing the device handle. */
    int waited=0, attempts=0;
    s32 cancel=-999, close_result=-999;
    /* V5 CloseDevice only unregisters removal callbacks; it does not
       cancel pending reads. Retry cancellation while RX is still alive. */
    while(rx_running && (fd>=0x20||fd<-1) && waited<timeout_ms){
        cancel=USB_ClearHalt(fd,ep_in);++attempts;
        int limit=waited+1000;if(limit>timeout_ms)limit=timeout_ms;
        for(;waited<limit&&(rx_running||tx_running);waited+=10)msleep(10);
    }
    /* Let queued sends finish; cancel only if they are stuck. */
    for(int t=0;tx_running&&t<2000;t+=10){if(t==1000&&(fd>=0x20||fd<-1))USB_ClearHalt(fd,ep_out);msleep(10);}
    /* Do not discard the device identifier before all callbacks drain. */
    close_result=USB_CloseDevice(&fd);
    fd=-1;
    for(int t=0;t<1000&&(rx_running||tx_running);t+=10)msleep(10);
    if(!rx_running&&rx_thread!=LWP_THREAD_NULL){LWP_JoinThread(rx_thread,NULL);rx_thread=LWP_THREAD_NULL;}
    if(!tx_running&&tx_thread!=LWP_THREAD_NULL){LWP_JoinThread(tx_thread,NULL);tx_thread=LWP_THREAD_NULL;}
    if(rx_running||tx_running||close_result<0){
        snprintf(close_note,sizeof close_note,"cancel=%d tries=%d close=%d rx=%d tx=%d removed=%u last_rx=%d",(int)cancel,attempts,(int)close_result,(int)rx_running,(int)tx_running,removal_events,(int)last_rx_err);
        printf("  USB cancel=%d (%d tries) close=%d\n",(int)cancel,attempts,(int)close_result);
        printf("  RX pending=%d TX pending=%d\n",(int)rx_running,(int)tx_running);
        return 0;
    }
    return 1;
}

unsigned turbo_rx_frames(void){return rx_frames;}
void turbo_rx_diag(char *out,int size){snprintf(out,size,"calls=%u bytes=%u max=%u zero=%u frames=%u bad=%u errors=%u last=%d pid=%04x",(unsigned)rx_calls,(unsigned)rx_usb_bytes,(unsigned)rx_max,(unsigned)rx_zero,(unsigned)rx_frames,(unsigned)rx_bad,(unsigned)rx_err,(int)last_rx_err,dev_pid);}

void turbo_usb_profile(char *out,int size){snprintf(out,size,"samples=%u usb_us_sum=%u usb_us_max=%u ready_us_sum=%u ready_us_max=%u",(unsigned)prof_samples,(unsigned)prof_usb_us,(unsigned)prof_usb_max,(unsigned)prof_ready_us,(unsigned)prof_ready_max);}

int turbo_rx_priority(int p){if(rx_thread==LWP_THREAD_NULL||!rx_running)return -1; if(p>=0&&LWP_SetThreadPriority(rx_thread,(u8)p)<0)return -1;return LWP_GetThreadPriority(rx_thread);}

int turbo_tx_priority(int p){if(tx_thread==LWP_THREAD_NULL||!tx_running)return -1; if(p>=0&&LWP_SetThreadPriority(tx_thread,(u8)p)<0)return -1;return LWP_GetThreadPriority(tx_thread);}
