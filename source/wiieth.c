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
#include <ogc/lwp_watchdog.h>
#include <ogc/semaphore.h>
#include <unistd.h>

static struct netif nif;
static volatile int started, link_up, stopping;
static volatile unsigned mdio_errors, down_samples, down_events, up_events, rx_alloc_fail, rx_enqueue_fail;
static void (*sniff)(const unsigned char *frame, int len);
static wiieth_log_fn log_fn;
static const char *hostname = "wii";
static unsigned int fixed_ip, fixed_mask, fixed_gateway;   // host byte order; 0 = DHCP
void wiieth_set_address(unsigned int ip, unsigned int netmask, unsigned int gateway) { fixed_ip = ip; fixed_mask = netmask; fixed_gateway = gateway; }
static int have_address(void) { return fixed_ip || dhcp_supplied_address(&nif); }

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
extern int asix_phy_restart(void);
static volatile unsigned link_restarts;
static int link_settled;
unsigned turbo_link_restarts(void){return link_restarts;}
/* Restart the adapter's link when it drops before it has ever held for 20 seconds (it sometimes flaps right after
 * launch), or when it stays down, or its Ethernet chip stops answering, for 6 seconds. At most once every 8 seconds, so negotiation gets time to finish. */
static void link_recover(unsigned down_polls,int dropped){
    static u64 last;
    if(!((dropped&&!link_settled)||down_polls>=12))return;
    if(last&&ticks_to_millisecs(gettime()-last)<8000)return;
    ++link_restarts;
    wiieth_logf("turbo: link down, restarting the adapter's connection (try %u)",link_restarts);
    asix_phy_restart();
    last=gettime();
}
/* A link that delivers packets is up, so do not ask the chip about it: that check costs several control
 * transfers and delayed the traffic it ran into (stalls of up to 0.2 s, once a second, Dec 29, 2026). */
extern unsigned turbo_rx_frames(void);
static volatile int poll_always;
static volatile unsigned poll_count, poll_skipped, poll_max_us, poll_sum_us;
void turbo_link_poll(int always) { poll_always = always; poll_count = poll_skipped = poll_max_us = poll_sum_us = 0; }
void turbo_link_poll_diag(char *b, int n) { snprintf(b, n, "always=%d checks=%u skipped=%u max_us=%u sum_us=%u", poll_always, poll_count, poll_skipped, poll_max_us, poll_sum_us); }
/* The AX88772 sometimes keeps a packet that arrives right after a send, and only hands it over when the next one
 * comes in (seen Dec 29, 2026: about 5% of small files waited 100-250 ms for that). So if nothing is received for
 * 3 ms after a send, nudge it. Mode 2 asks the connected PC for one small packet, a TCP keepalive on the FTP
 * control connection; mode 1 rewrites the receive control register. */
extern int turbo_rx_kick(void);
extern unsigned turbo_rx_calls(void);
extern void turbo_tx_notify(void (*)(void));
static sem_t nudge_sem = LWP_SEM_NULL;
static volatile int nudge_mode = 2, nudge_armed, nudge_own;
static volatile unsigned nudge_count, nudge_worked;
void turbo_nudge(int mode) { nudge_mode = mode; nudge_count = nudge_worked = 0; }
void turbo_nudge_diag(char *b, int n) { snprintf(b, n, "mode=%d nudges=%u answered=%u", nudge_mode, nudge_count, nudge_worked); }
static void nudge_sent(void) {   // send thread, after each USB send
    if (nudge_own) { nudge_own = 0; return; }   // do not answer our own nudge with another one
    if (!nudge_mode || nudge_armed) return;
    nudge_armed = 1;
    LWP_SemPost(nudge_sem);
}
static void nudge_loop(void *unused) {
    while (!stopping) {
        LWP_SemWait(nudge_sem);
        if (stopping) break;
        unsigned seen = turbo_rx_calls();
        nudge_armed = 0;                          // a later send re-arms, so the newest one gets its full wait
        usleep(3000);
        for (int i = 0; i < 2 && !stopping && nudge_mode && !nudge_armed && seen == turbo_rx_calls(); i++) {
            if (nudge_mode == 1) turbo_rx_kick();
            else {
                LOCK_TCPIP_CORE();
                struct tcp_pcb *p = tcp_active_pcbs;
                while (p && !(p->local_port == 21 && p->state == ESTABLISHED)) p = p->next;
                if (p) { nudge_own = 1; tcp_keepalive(p); }
                UNLOCK_TCPIP_CORE();
                if (!p) break;
            }
            ++nudge_count;
            usleep(i ? 10000 : 5000);
            if (seen != turbo_rx_calls()) ++nudge_worked;
        }
    }
}
static void link_watch(void *unused) {
    unsigned seen_frames = 0;
    unsigned consecutive_down = 0, consecutive_error = 0, polls = 0;
    u64 up_since = 0;
    while (!stopping) {
        int mbps = 0, full = 0;
        unsigned frames = turbo_rx_frames();
        int receiving = frames != seen_frames;
        seen_frames = frames;
        if (link_up && receiving && !poll_always && !consecutive_down && !consecutive_error) {
            ++poll_skipped;
            if (ticks_to_millisecs(gettime() - up_since) >= 20000) link_settled = 1;
            sys_msleep(1000);
            continue;
        }
        // Stable links need only BMSR status; retain periodic full PHY samples.
        int full_sample = !link_up || consecutive_down || consecutive_error || polls % 8 == 0;
        u64 asked = gettime();
        int sample = asix_link_sample(full_sample ? &mbps : NULL, full_sample ? &full : NULL);
        unsigned us = (unsigned)ticks_to_microsecs(gettime() - asked);
        ++poll_count; poll_sum_us += us; if (us > poll_max_us) poll_max_us = us;
        if (sample < 0) {
            ++mdio_errors;
            ++consecutive_error;
            consecutive_down = 0;
            link_recover(consecutive_error, 0);   // the chip may have stopped answering altogether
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
                    link_recover(consecutive_down, 1);
                }
                else if (!link_up) link_recover(consecutive_down, 0);
            } else {
                consecutive_down = 0;
                if (link_up && ticks_to_millisecs(gettime() - up_since) >= 20000) link_settled = 1;
                if (!link_up && asix_apply_link()) {
                    up_since = gettime();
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
    ip4_addr_t fixed[3] = { { lwip_htonl(fixed_ip) }, { lwip_htonl(fixed_mask) }, { lwip_htonl(fixed_gateway) } };   // all zero for DHCP
    netif_add(&nif, &fixed[0], &fixed[1], &fixed[2], NULL, nif_init, tcpip_input);
    netif_set_default(&nif);
    netif_set_up(&nif);
    if (!fixed_ip) dhcp_start(&nif);
    UNLOCK_TCPIP_CORE();
    asix_set_rx_flush(rx_flush);
    asix_start_rx(rx);
    sys_thread_new("wiieth-link", link_watch, NULL, 8 * 1024, 55);
    if (LWP_SemInit(&nudge_sem, 0, 100) == 0) {
        sys_thread_new("wiieth-nudge", nudge_loop, NULL, 8 * 1024, 58);
        turbo_tx_notify(nudge_sent);
    }
    started = 1;
    snprintf(msg, size, "%s", dmsg);
    return 0;
}

unsigned int wiieth_ip(void) {
    if (!started || !link_up || !have_address()) return 0;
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
    snprintf(out, size, "ip=%s gw=%s dhcp=%s %s | mdio=%u down=%u/%u up=%u drop=%u/%u", a, g, fixed_ip ? "off" : dhcp_supplied_address(&nif) ? "bound" : "waiting", st, mdio_errors, down_samples, down_events, up_events, rx_alloc_fail, rx_enqueue_fail);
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
int wiieth_set_nodelay(int s, int on) { return res(lwip_setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on)); }
int wiieth_set_keepalive(int s, int idle_s, int every_s, int tries) {
    int on = 1;
    int r = res(lwip_setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on));
    if (r >= 0) r = res(lwip_setsockopt(s, IPPROTO_TCP, TCP_KEEPIDLE, &idle_s, sizeof idle_s));
    if (r >= 0) r = res(lwip_setsockopt(s, IPPROTO_TCP, TCP_KEEPINTVL, &every_s, sizeof every_s));
    return r < 0 ? r : res(lwip_setsockopt(s, IPPROTO_TCP, TCP_KEEPCNT, &tries, sizeof tries));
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
