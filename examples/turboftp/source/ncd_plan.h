/* Decides which temporary native-network configuration to hand to IOS.
 * Pure byte logic with no IOS calls, so tests/test_ncd_plan.c can run on a PC.
 * Layout follows Dolphin's WiiNetConfig.h: 8-byte header, then 3 x 2332-byte profiles. */
#ifndef NCD_PLAN_H
#define NCD_PLAN_H
#include <stdint.h>
#include <string.h>

#define NCD_SIZE 7004u
#define NCD_PROFILE 2332u
#define NCD_IF 4u            /* header: 0 none, 1 Wi-Fi, 2 wired */
#define NCD_WIRED 1u
#define NCD_DHCP 6u          /* DNS and IP from DHCP */
#define NCD_TESTED 32u
#define NCD_SELECTED 128u
#define NCD_SSID 1988u
#define NCD_SSID_LEN 2021u
#define NCD_ENCRYPTION 2025u /* 5 = WPA2-AES */
#define NCD_KEY_LEN 2029u
#define NCD_KEY 2032u

enum ncd_mode {
    NCD_SAVED_WIFI,          /* 1.0.0 behavior: switch to a saved, tested Wi-Fi profile */
    NCD_NONE,                /* 1.0.1 default: select no interface at all */
    NCD_PLACEHOLDER          /* experimental: RAM-only Wi-Fi profile that matches no real network */
};
enum ncd_result { NCD_REFUSED, NCD_NOOP, NCD_SWITCH };
typedef struct { unsigned from,to;const char *why; } ncd_plan;

static inline uint8_t *ncd_profile(uint8_t *cfg,unsigned i){return cfg+8+NCD_PROFILE*i;}

/* Reads `now`, writes the proposal to `next`. `next` is only meaningful for NCD_SWITCH. */
static inline enum ncd_result ncd_make_plan(const uint8_t *now,uint8_t *next,enum ncd_mode mode,uint64_t seed,ncd_plan *p){
    unsigned selected=0,wifi=0,source=0,target=0;
    p->from=p->to=0;p->why="";
    /* Already disconnected: do not hand off or write a temporary profile. */
    if(now[NCD_IF]==0&&mode==NCD_NONE){
        for(unsigned i=0;i<3;i++)if(now[8+NCD_PROFILE*i]&NCD_SELECTED){p->why="No interface but a connection is selected.";return NCD_REFUSED;}
        return NCD_NOOP;
    }
    if(now[NCD_IF]!=1&&now[NCD_IF]!=2){p->why="No active connection in Wii Settings.";return NCD_REFUSED;}
    for(unsigned i=0;i<3;i++){
        uint8_t f=now[8+NCD_PROFILE*i];
        if(f&NCD_SELECTED){++selected;source=i;}
        if((f&(NCD_TESTED|NCD_WIRED))==NCD_TESTED&&!wifi++)target=i;
    }
    if(selected!=1){p->why="Wii Settings must have exactly one selected connection.";return NCD_REFUSED;}
    uint8_t flags=now[8+NCD_PROFILE*source];
    p->from=source+1;
    if(now[NCD_IF]==1&&!(flags&NCD_WIRED)){
        if(mode!=NCD_SAVED_WIFI){p->why="Select the wired connection in Wii Settings for this lab.";return NCD_REFUSED;}
        p->to=source+1;return NCD_NOOP;
    }
    if(now[NCD_IF]!=2||(flags&(NCD_TESTED|NCD_WIRED))!=(NCD_TESTED|NCD_WIRED)){p->why="The wired connection has not passed its test in Wii Settings.";return NCD_REFUSED;}
    if(mode==NCD_SAVED_WIFI&&!wifi){p->why="No tested Wi-Fi connection is saved in Wii Settings.";return NCD_REFUSED;}
    memcpy(next,now,NCD_SIZE);
    ncd_profile(next,source)[0]&=(uint8_t)~NCD_SELECTED;
    if(mode==NCD_NONE){next[NCD_IF]=0;return NCD_SWITCH;}
    next[NCD_IF]=1;
    if(mode==NCD_PLACEHOLDER){
        /* Prefer an empty slot. Any slot is safe: this copy is never written to NAND. */
        target=(source+1)%3;
        for(unsigned i=0;i<3;i++)if(i!=source&&!now[8+NCD_PROFILE*i]){target=i;break;}
        static const char name[]="wii-turbo-ftp-unused",hex[]="0123456789abcdef";
        uint8_t *w=ncd_profile(next,target);
        memset(w,0,NCD_PROFILE);
        w[0]=NCD_TESTED|NCD_DHCP;
        memcpy(w+NCD_SSID,name,sizeof name-1);w[NCD_SSID_LEN]=sizeof name-1;
        w[NCD_ENCRYPTION]=5;w[NCD_KEY_LEN]=32;
        for(unsigned i=0;i<32;i++){seed=seed*UINT64_C(6364136223846793005)+UINT64_C(1442695040888963407);w[NCD_KEY+i]=hex[seed>>60];}
    }
    ncd_profile(next,target)[0]|=NCD_SELECTED;
    p->to=target+1;
    return NCD_SWITCH;
}

/* A fixed address set for the selected wired connection in Wii Settings (manual IP, DHCP off).
 * Addresses are plain numbers, first octet highest. 1 = use it, 0 = DHCP, -1 = set but unusable. */
#define NCD_IP_DHCP 4u
typedef struct {uint32_t ip,mask,gateway;} ncd_address;
static inline uint32_t ncd_be32(const uint8_t *b){return (uint32_t)b[0]<<24|(uint32_t)b[1]<<16|(uint32_t)b[2]<<8|b[3];}
static inline int ncd_static_address(const uint8_t *cfg,ncd_address *a){
    memset(a,0,sizeof *a);
    if(cfg[NCD_IF]!=2)return 0;
    for(unsigned i=0;i<3;i++){
        const uint8_t *p=cfg+8+NCD_PROFILE*i;
        if((p[0]&(NCD_SELECTED|NCD_WIRED))!=(NCD_SELECTED|NCD_WIRED))continue;
        if(p[0]&NCD_IP_DHCP)return 0;
        uint32_t ip=ncd_be32(p+4),mask=ncd_be32(p+8),gw=ncd_be32(p+12),host=~mask;
        if(ip>>24==0||ip>>24==127||ip>>24>=224)return -1;
        if(!mask||(host&(host+1))||host<3)return -1;             /* must be ones, then zeros, with room for hosts */
        if(!(ip&host)||(ip&host)==host)return -1;                 /* network or broadcast address */
        if((gw&mask)!=(ip&mask)||gw==ip)gw=0;                     /* only needed beyond the local network */
        a->ip=ip;a->mask=mask;a->gateway=gw;return 1;
    }
    return 0;
}
#endif
