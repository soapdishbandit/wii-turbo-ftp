/* gcc -Wall -Wextra -Werror -fsanitize=address,undefined tests/test_ncd_plan.c -o /tmp/t && /tmp/t */
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include "../examples/turboftp/source/ncd_plan.h"
#pragma pack(push,1)
typedef struct{uint8_t a[4],name[255],b;uint16_t port;uint8_t user[32],c,pass[32];}proxy;
typedef struct{uint8_t flags,p1[3],ip[4],mask[4],gw[4],d1[4],d2[4],p2[2];uint16_t mtu;uint8_t p3[8];proxy x;uint8_t p4;proxy y;uint8_t p5[1297],
 ssid[32],p6,ssid_len,p7[3],enc,p8[3],key_len,unk,p9,key[64],p10[236];}profile;
typedef struct{uint32_t version;uint8_t conn,timeout,nwc,pad;profile c[3];}config;
#pragma pack(pop)
_Static_assert(sizeof(config)==NCD_SIZE&&sizeof(profile)==NCD_PROFILE&&offsetof(config,conn)==NCD_IF,"layout");
_Static_assert(offsetof(profile,ssid)==NCD_SSID&&offsetof(profile,ssid_len)==NCD_SSID_LEN&&offsetof(profile,enc)==NCD_ENCRYPTION&&offsetof(profile,key_len)==NCD_KEY_LEN&&offsetof(profile,key)==NCD_KEY,"layout");
enum{WIRED=0xa7,WIFI=0x26,WIFI_SEL=0xa6,WIFI_UNTESTED=0x06};
static config a,n;static ncd_plan p;
static void set(int conn,int x,int y,int z){memset(&a,0x11,sizeof a);a.conn=conn;a.c[0].flags=x;a.c[1].flags=y;a.c[2].flags=z;memset(&n,0,sizeof n);}
static int go(enum ncd_mode m){return ncd_make_plan((uint8_t*)&a,(uint8_t*)&n,m,1234,&p);}
int main(void){
    config want;
    /* Same bytes the 1.0.0 release produced for one wired and one Wi-Fi profile. */
    set(2,WIRED,WIFI,0);want=a;want.conn=1;want.c[0].flags=0x27;want.c[1].flags=0xa6;
    assert(go(NCD_SAVED_WIFI)==NCD_SWITCH&&p.from==1&&p.to==2&&!memcmp(&n,&want,sizeof n));
    set(2,WIFI,WIFI,WIRED);assert(go(NCD_SAVED_WIFI)==NCD_SWITCH&&p.from==3&&p.to==1&&n.c[1].flags==WIFI);
    set(1,WIRED&127,WIFI_SEL,0);assert(go(NCD_SAVED_WIFI)==NCD_NOOP&&p.to==2);
    assert(go(NCD_NONE)==NCD_REFUSED&&go(NCD_PLACEHOLDER)==NCD_REFUSED);
    /* No usable Wi-Fi profile */
    set(2,WIRED,0,0);assert(go(NCD_SAVED_WIFI)==NCD_REFUSED&&p.from==1&&*p.why);
    set(2,WIRED,WIFI_UNTESTED,0);assert(go(NCD_SAVED_WIFI)==NCD_REFUSED);
    set(2,WIRED,WIFI,0);want=a;want.conn=0;want.c[0].flags=0x27;
    assert(go(NCD_NONE)==NCD_SWITCH&&p.to==0&&!memcmp(&n,&want,sizeof n));
    /* Placeholder uses the empty slot and leaves the real Wi-Fi profile alone. */
    assert(go(NCD_PLACEHOLDER)==NCD_SWITCH&&p.to==3&&n.conn==1&&n.c[2].flags==0xa6&&n.c[0].flags==0x27);
    assert(!memcmp(&n.c[1],&a.c[1],sizeof(profile))&&n.c[2].ssid_len==20&&!memcmp(n.c[2].ssid,"wii-turbo-ftp-unused",20)&&n.c[2].key_len==32&&n.c[2].enc==5&&n.c[2].key[31]&&!n.c[2].key[32]);
    set(2,WIFI,WIRED,WIFI);assert(go(NCD_PLACEHOLDER)==NCD_SWITCH&&p.to==3);
    /* Refuse anything ambiguous in every mode. */
    for(int m=0;m<3;m++){
        set(0,0,0,0);assert(go(m)==(m==NCD_NONE?NCD_NOOP:NCD_REFUSED));
        set(0,WIRED,0,0);assert(go(m)==NCD_REFUSED);
        set(3,0,0,0);assert(go(m)==NCD_REFUSED);
        set(2,WIRED,WIRED,WIFI);assert(go(m)==NCD_REFUSED);
        set(2,WIRED&127,WIFI,0);assert(go(m)==NCD_REFUSED);
        set(2,WIRED&~32,WIFI,0);assert(go(m)==NCD_REFUSED);
        set(1,WIRED,WIFI,0);assert(go(m)==NCD_REFUSED);
        set(2,WIFI_SEL,0,0);assert(go(m)==NCD_REFUSED);
    }
    /* No selected connection: leave the proposal and current bytes untouched. */
    set(0,0,0,0);want=a;memset(&n,0x5a,sizeof n);config sentinel=n;
    assert(go(NCD_NONE)==NCD_NOOP&&p.from==0&&p.to==0&&!memcmp(&a,&want,sizeof a)&&!memcmp(&n,&sentinel,sizeof n));
    set(0,WIFI,WIRED&127,0);assert(go(NCD_NONE)==NCD_NOOP);
    for(unsigned mask=1;mask<8;mask++){
        set(0,(mask&1)?NCD_SELECTED:0,(mask&2)?NCD_SELECTED:0,(mask&4)?NCD_SELECTED:0);
        assert(go(NCD_NONE)==NCD_REFUSED);
    }
    puts("PASS: ncd_plan");return 0;
}
