// libwiieth: the wired network - the ASIX driver (asix.c) as an lwIP netif, DHCP, a link watcher, and socket calls
// with libogc's conventions (see wiieth.h).
//
// Copyright (c) 2026 Mitchell Vizensky. SPDX-License-Identifier: MIT
#include <stdarg.h>
#include "lwip/opt.h"
#include "lwip/tcpip.h"
#include "lwip/netif.h"
#include "lwip/dhcp.h"
#include "lwip/etharp.h"
#include "lwip/sockets.h"
#include "lwip/pbuf.h"
#include "lwip/stats.h"
#include "lwip/priv/tcp_priv.h"
#include "netif/ethernet.h"
#include "wiieth_asix.h"
#include "wiieth.h"
#include "wiieth_internal.h"

static struct netif nif;
static volatile int started, link_up, stopping;
static volatile unsigned mdio_errors, down_samples, down_events, up_events, rx_alloc_fail, rx_enqueue_fail;
static void (*sniff)(const unsigned char *frame, int len);
static wiieth_log_fn log_fn;
static const char *hostname = "wii";
#ifdef TURBO_DHCP_DIAG
#include "dhcp_diag_packet.h"
static volatile unsigned diag_tx[9],diag_rx[9];
static volatile int diag_active=1,diag_start_rc=-999;
static void diag_count(volatile unsigned *counts,const u8 *f,unsigned n){
    unsigned type=dhcp_diag_type(f,n);
    if(type)++counts[type==255?0:type];
}
void wiieth_dhcp_diag(char *out,int size){
    unsigned state=255,tries=0;
    if(started){
        LOCK_TCPIP_CORE();
        struct dhcp *d=netif_dhcp_data(&nif);
        if(d){state=d->state;tries=d->tries;}
        UNLOCK_TCPIP_CORE();
    }
    snprintf(out,size,"start=%d state=%u tries=%u DISCOVER=%u OFFER=%u REQUEST=%u ACK=%u NAK=%u other=%u/%u",
        diag_start_rc,state,tries,diag_tx[1],diag_rx[2],diag_tx[3],diag_rx[5],diag_rx[6],diag_tx[0],diag_rx[0]);
}
void wiieth_dhcp_diag_stop(void){diag_active=0;}
#endif

void wiieth_set_log(wiieth_log_fn fn) { log_fn = fn; }
void wiieth_set_hostname(const char *name) { if (name && *name) hostname = name; }
void wiieth_sniff_hook(void (*fn)(const unsigned char *frame, int len)) { sniff = fn; }

void wiieth_logf(const char *fmt, ...) {
    if (!log_fn) return;
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    size_t n = strlen(line);
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
    if (n) log_fn(line);
}

extern int asix_send_pbuf(const struct pbuf *);
static volatile unsigned tx_direct_mode,tx_direct_short,tx_direct_chain,tx_direct_bytes;
void turbo_tx_direct(unsigned n){if(n<=2)tx_direct_mode=n;}
void turbo_tx_direct_diag(char *out,int size){snprintf(out,size,"mode=%u short=%u chain=%u bytes=%u",tx_direct_mode,tx_direct_short,tx_direct_chain,tx_direct_bytes);}
static err_t low_output(struct netif *n, struct pbuf *p) {
    static u8_t frame[1536] __attribute__((aligned(32)));
#ifdef TURBO_DHCP_DIAG
    if(diag_active && p->tot_len<=sizeof frame){
        unsigned len=pbuf_copy_partial(p,frame,p->tot_len,0);
        diag_count(diag_tx,frame,len);
    }
#endif
    // asix_send copies the payload before returning; no DMA buffer is borrowed.
    if (p->tot_len == p->len && p->len >= 60 && p->len <= 1514)
        return asix_send(p->payload, p->len) ? ERR_IF : ERR_OK;
    unsigned mode=tx_direct_mode;
    if(mode&&(mode==2||p->tot_len==p->len)&&p->tot_len>=14&&p->tot_len<=1514){
        int r=asix_send_pbuf(p);
        if(r!=-2){
            if(!r){if(p->tot_len==p->len)++tx_direct_short;else ++tx_direct_chain;tx_direct_bytes+=p->tot_len;}
            return r?ERR_IF:ERR_OK;
        }
    }
    u16_t len = pbuf_copy_partial(p, frame, sizeof frame, 0);
    if (len < 60) { memset(frame + len, 0, 60 - len); len = 60; }   // minimum Ethernet frame
    return asix_send(frame, len) ? ERR_IF : ERR_OK;
}

/* RX thread owns the staged pbufs. Never hold the core lock during USB I/O.
 * Flush at the end of each USB completion, or when the small batch fills. */
static volatile unsigned rx_core_batch=1;
static struct pbuf *rx_pending[32];
static unsigned rx_pending_count;
static volatile unsigned rx_batch_calls,rx_batch_frames,rx_batch_max;
void turbo_rx_core_batch(unsigned n){if(n==1||n==2||n==4||n==8||n==16||n==32)rx_core_batch=n;}
void turbo_rx_core_diag(char *out,int size){snprintf(out,size,"batch=%u calls=%u frames=%u max=%u",rx_core_batch,rx_batch_calls,rx_batch_frames,rx_batch_max);}
static void rx_flush(void){
    unsigned count=rx_pending_count;
    if(!count)return;
    LOCK_TCPIP_CORE();
    for(unsigned i=0;i<count;i++){
        struct pbuf *p=rx_pending[i];
        if(ethernet_input(p,&nif)!=ERR_OK){++rx_enqueue_fail;pbuf_free(p);}
    }
    UNLOCK_TCPIP_CORE();
    rx_pending_count=0;
    ++rx_batch_calls;rx_batch_frames+=count;if(count>rx_batch_max)rx_batch_max=count;
}
static void rx(const u8 *frame, int len) {
#ifdef TURBO_DHCP_DIAG
    if(diag_active && len>0)diag_count(diag_rx,frame,(unsigned)len);
#endif
    if (sniff) sniff(frame, len);
    unsigned batch=rx_core_batch;
    if(batch==1&&rx_pending_count)rx_flush();
    struct pbuf *p = pbuf_alloc(PBUF_RAW, len, PBUF_POOL);
    if (!p) { ++rx_alloc_fail; return; }
    if (p->len >= len) memcpy(p->payload, frame, len);
    else if (pbuf_take(p, frame, len) != ERR_OK) { ++rx_alloc_fail; pbuf_free(p); return; }
    if(batch==1){
        if (nif.input(p, &nif) != ERR_OK) { ++rx_enqueue_fail; pbuf_free(p); }
    }else{
        if(rx_pending_count>=sizeof(rx_pending)/sizeof(rx_pending[0]))rx_flush();
        rx_pending[rx_pending_count++]=p;
        if(rx_pending_count>=batch)rx_flush();
    }
}

static err_t nif_init(struct netif *n) {
    n->name[0] = 'e';
    n->name[1] = 'n';
    n->output = etharp_output;
    n->linkoutput = low_output;
    n->mtu = 1500;
    n->hwaddr_len = 6;
    asix_mac(n->hwaddr);
    n->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;
    n->hostname = hostname;
    return ERR_OK;
}

// The PHY's link state, polled: on a change, the MAC gets the negotiated speed/duplex and lwIP hears about it
// (DHCP restarts on link up).
static void link_watch(void *unused) {
    unsigned consecutive_down = 0, consecutive_error = 0, polls = 0;
    while (!stopping) {
        int mbps = 0, full = 0;
        // Stable links need only BMSR status; retain periodic full PHY samples.
        int full_sample = !link_up || consecutive_down || consecutive_error || polls % 8 == 0;
        int sample = asix_link_sample(full_sample ? &mbps : NULL, full_sample ? &full : NULL);
        if (sample < 0) {
            ++mdio_errors;
            ++consecutive_error;
            consecutive_down = 0;
            if (consecutive_error == 1 || consecutive_error % 10 == 0){
                wiieth_logf("turbo: MDIO unavailable (%u consecutive, %u total); retaining link state", consecutive_error, mdio_errors);
                if(asix_ownership_enabled()){char diag[160];asix_ownership_diag(diag,sizeof diag);wiieth_logf("%s",diag);}
            }
        } else {
            if (consecutive_error) wiieth_logf("turbo: MDIO recovered after %u errors", consecutive_error);
            consecutive_error = 0;
            if (sample == 0) {
                ++down_samples;
                ++consecutive_down;
                if (link_up && consecutive_down == 1) wiieth_logf("turbo: valid down sample 1/3");
                if (link_up && consecutive_down >= 3) {
                    ++down_events;
                    link_up = 0;
                    wiieth_logf("turbo: confirmed link down (3 valid samples)");
                    LOCK_TCPIP_CORE();
                    netif_set_link_down(&nif);
                    UNLOCK_TCPIP_CORE();
                }
            } else {
                consecutive_down = 0;
                if (!link_up && asix_apply_link()) {
                    ++up_events;
                    link_up = 1;
                    wiieth_logf("turbo: link up, %d Mbit/s %s duplex", mbps, full ? "full" : "half");
                    LOCK_TCPIP_CORE();
                    netif_set_link_up(&nif);
                    UNLOCK_TCPIP_CORE();
                }
            }
        }
        /* Preserve PHY sampling cadence; collect detailed counters only on
           explicit SITE requests, not periodic console output. */
        ++polls;
        sys_msleep(consecutive_error >= 10 ? 2000 : (link_up && !consecutive_down && !consecutive_error ? 1000 : 500));
    }
}

static void tcpip_ready(void *sem) { sys_sem_signal((sys_sem_t *)sem); }

int wiieth_present(void) { return asix_present(NULL); }

int wiieth_start(char *msg, int size) {
    if (started) { snprintf(msg, size, "already running"); return 0; }
    char dmsg[640];
    if (asix_open(dmsg, sizeof dmsg) < 0) {
        snprintf(msg, size, "adapter: %s", dmsg);
        wiieth_logf("wiieth: %s", msg);
        return -1;
    }
    wiieth_logf("wiieth: adapter up: %s", dmsg);
    sys_sem_t ready;
    sys_sem_new(&ready, 0);
    tcpip_init(tcpip_ready, &ready);
    sys_arch_sem_wait(&ready, 0);
    sys_sem_free(&ready);
    LOCK_TCPIP_CORE();
    netif_add(&nif, IP4_ADDR_ANY4, IP4_ADDR_ANY4, IP4_ADDR_ANY4, NULL, nif_init, tcpip_input);
    netif_set_default(&nif);
    netif_set_up(&nif);
#ifdef TURBO_DHCP_DIAG
    diag_start_rc=dhcp_start(&nif);
#else
    dhcp_start(&nif);
#endif
    UNLOCK_TCPIP_CORE();
    asix_set_rx_flush(rx_flush);
    asix_start_rx(rx);
    sys_thread_new("wiieth-link", link_watch, NULL, 8 * 1024, 55);
    started = 1;
    snprintf(msg, size, "%s", dmsg);
    return 0;
}

unsigned int wiieth_ip(void) {
    if (!started || !link_up || !dhcp_supplied_address(&nif)) return 0;
    return ip4_addr_get_u32(netif_ip4_addr(&nif));
}

unsigned int wiieth_gateway(void) {
    if (!wiieth_ip()) return 0;
    return ip4_addr_get_u32(netif_ip4_gw(&nif));
}

int wiieth_link(void) { return link_up; }

int wiieth_stop(int timeout_ms) {
    if (!started) return 1;
    stopping = 1;
    int clean = asix_close(timeout_ms);      // (the link watcher then reads link down and tells lwIP; no USB)
    wiieth_logf("wiieth: stopped%s", clean ? "" : " (USB close or worker drain incomplete)");
    return clean;
}

void wiieth_status(char *out, int size) {
    char st[256];
    asix_stats(st, sizeof st);
    if (!started) { snprintf(out, size, "not started; %s", st); return; }
    char a[16], g[16];
    ip4addr_ntoa_r(netif_ip4_addr(&nif), a, sizeof a);
    ip4addr_ntoa_r(netif_ip4_gw(&nif), g, sizeof g);
    snprintf(out, size, "ip=%s gw=%s dhcp=%s %s | mdio=%u down=%u/%u up=%u drop=%u/%u", a, g, dhcp_supplied_address(&nif) ? "bound" : "waiting", st, mdio_errors, down_samples, down_events, up_events, rx_alloc_fail, rx_enqueue_fail);
}

static int res(int r) { return r < 0 ? (errno ? -errno : -EIO) : r; }

int wiieth_socket(int domain, int type, int protocol) { return res(lwip_socket(domain, type, protocol)); }
int wiieth_bind(int s, const void *addr, int addrlen) { return res(lwip_bind(s, addr, addrlen)); }
int wiieth_listen(int s, int backlog) { return res(lwip_listen(s, backlog)); }
int wiieth_accept(int s, void *addr, unsigned int *addrlen) {
    socklen_t l = addrlen ? *addrlen : 0;
    int r = res(lwip_accept(s, addr, addrlen ? &l : NULL));
    if (addrlen) *addrlen = l;
    return r;
}
int wiieth_connect(int s, const void *addr, int addrlen) { return res(lwip_connect(s, addr, addrlen)); }
int wiieth_send(int s, const void *buf, int len, int flags) { return res(lwip_send(s, buf, len, flags)); }
int wiieth_recv(int s, void *buf, int len, int flags) { return res(lwip_recv(s, buf, len, flags)); }
int wiieth_sendto(int s, const void *buf, int len, int flags, const void *to, int tolen) {
    return res(lwip_sendto(s, buf, len, flags, to, tolen));
}
int wiieth_recvfrom(int s, void *buf, int len, int flags, void *from, unsigned int *fromlen) {
    socklen_t l = fromlen ? *fromlen : 0;
    int r = res(lwip_recvfrom(s, buf, len, flags, from, fromlen ? &l : NULL));
    if (fromlen) *fromlen = l;
    return r;
}
int wiieth_close(int s) { return res(lwip_close(s)); }
int wiieth_get_nonblock(int s) { int f = lwip_fcntl(s, F_GETFL, 0); return f < 0 ? res(f) : (f & O_NONBLOCK) != 0; }
int wiieth_set_nonblock(int s, int on) {
    int f = lwip_fcntl(s, F_GETFL, 0);
    if (f < 0) return res(f);
    return res(lwip_fcntl(s, F_SETFL, on ? (f | O_NONBLOCK) : (f & ~O_NONBLOCK)));
}
int wiieth_set_timeout(int s, int recv_ms, int send_ms) {
    struct timeval rt = { recv_ms / 1000, (recv_ms % 1000) * 1000 }, st = { send_ms / 1000, (send_ms % 1000) * 1000 };
    int r = res(lwip_setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &rt, sizeof rt));
    return r < 0 ? r : res(lwip_setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &st, sizeof st));
}

// Snapshot only: no reset or changes to live protocol state.
void turbo_net_diag(char *out,int size) {
    unsigned active=0,tw=0;
    LOCK_TCPIP_CORE();
    for(struct tcp_pcb *p=tcp_active_pcbs;p;p=p->next)++active;
    for(struct tcp_pcb *p=tcp_tw_pcbs;p;p=p->next)++tw;
    const struct stats_mem *pb=lwip_stats.memp[MEMP_PBUF_POOL], *pcb=lwip_stats.memp[MEMP_TCP_PCB], *seg=lwip_stats.memp[MEMP_TCP_SEG], *nc=lwip_stats.memp[MEMP_NETCONN];
    snprintf(out,size,"heap=%u/%u/%u err=%u pool=%u/%u/%u err=%u pcb=%u/%u err=%u seg=%u/%u err=%u conn=%u/%u err=%u active=%u tw=%u tcpin=%u tcpout=%u tcpdrop=%u tcperr=%u tcpchk=%u tcpmem=%u retrans=%u rxalloc=%u rxenqueue=%u mdio=%u",
      (unsigned)lwip_stats.mem.used,(unsigned)lwip_stats.mem.max,(unsigned)lwip_stats.mem.avail,(unsigned)lwip_stats.mem.err,
      (unsigned)pb->used,(unsigned)pb->max,(unsigned)pb->avail,(unsigned)pb->err,
      (unsigned)pcb->used,(unsigned)pcb->max,(unsigned)pcb->err,(unsigned)seg->used,(unsigned)seg->max,(unsigned)seg->err,(unsigned)nc->used,(unsigned)nc->max,(unsigned)nc->err,active,tw,
      (unsigned)lwip_stats.tcp.recv,(unsigned)lwip_stats.tcp.xmit,(unsigned)lwip_stats.tcp.drop,(unsigned)lwip_stats.tcp.err,(unsigned)lwip_stats.tcp.chkerr,(unsigned)lwip_stats.tcp.memerr,(unsigned)lwip_stats.mib2.tcpretranssegs,rx_alloc_fail,rx_enqueue_fail,mdio_errors);
    UNLOCK_TCPIP_CORE();
}

/* Skynet network lab controls: serialize lwIP watermark changes with TCP input. */
extern void turbo_wnd_set_core(unsigned);
extern void turbo_wnd_diag_core(unsigned *,unsigned *,unsigned *);
void turbo_netlab_wnd(unsigned segments){LOCK_TCPIP_CORE();turbo_wnd_set_core(segments);UNLOCK_TCPIP_CORE();}
void turbo_netlab_wnddiag(char *out,int size){unsigned seg,updates,reopen;LOCK_TCPIP_CORE();turbo_wnd_diag_core(&seg,&updates,&reopen);UNLOCK_TCPIP_CORE();snprintf(out,size,"wnd_segments=%u wnd_updates=%u wnd_reopen=%u",seg,updates,reopen);}
