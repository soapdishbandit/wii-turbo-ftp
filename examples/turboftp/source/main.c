#define LIBOGC_INTERNAL
#include <ogc/disc_io.h>
#undef LIBOGC_INTERNAL
// Wii Turbo FTP: standalone experimental server based on libwiieth (MIT).
#include <gccore.h>
#include <wiiuse/wpad.h>
#include <ogc/lwp_watchdog.h>
#include <ogc/usbstorage.h>
#include <ogc/ipc.h>
#include <sdcard/wiisd_io.h>
#include <fat.h>
#include <network.h>
#include <wiieth.h>
#include <wiieth_asix.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <stdint.h>
#include <inttypes.h>
#include <errno.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <time.h>

#define PATHLEN 768
#define BUFSIZE (256*1024)
#define USB_WRITE_BATCH (96*1024)
#define USB_BLOCK (64*1024)
#define FATMAX UINT64_C(4294967295)
static volatile int stopping;
#ifndef TURBO_VERSION
#define TURBO_VERSION "1.5-test1"
#endif
static int sd_ok, usb_ok;
#include "problem_log.h"
#include "fs_ident.h"
static char usb_why[64];
static unsigned int ip;
static char ipstr[16];
static unsigned char transfer_buf[BUFSIZE] __attribute__((aligned(32)));

static unsigned char read_buf[BUFSIZE] __attribute__((aligned(32)));
static unsigned char *mem2_buf;
#define BURST_MAX (6u*1024u*1024u)
static unsigned char *burst_buf;
static size_t burst_bytes;
static bool burst_ready(void){return burst_buf&&burst_bytes&&SYS_IsDMAAddress(burst_buf,32)&&SYS_IsDMAAddress(burst_buf+burst_bytes-32,32);}
static bool burst_fits(size_t window,unsigned mode){return burst_ready()&&window<=BURST_MAX&&window<=burst_bytes/(mode==3?3:2);}
extern void turbo_rx_depth(int);
static unsigned last_mem2;
static bool mem2_ready(void){return mem2_buf!=NULL&&SYS_IsDMAAddress(mem2_buf,32)&&SYS_IsDMAAddress(mem2_buf+2*BUFSIZE-32,32);}
static unsigned passive_port=50000;
static unsigned int turbo_last_peer;
#define CLIENT_CONFIG "sd:/apps/skynet-turbo-ftp-v02/clients.txt"
static unsigned int allowed[16];static unsigned allowed_count;
static int allow_peer(unsigned int a){for(unsigned i=0;i<allowed_count;i++)if(a==allowed[i])return 1;return 0;}
static bool load_clients(void){
    FILE *f=fopen(CLIENT_CONFIG,"r");if(!f)return false;
    char line[128];bool ok=true;allowed_count=0;
    while(fgets(line,sizeof line,f)){
        if(!strchr(line,'\n')&&!feof(f)){ok=false;break;}
        char *q=strchr(line,'#');if(q)*q=0;q=line;while(isspace((unsigned char)*q))q++;
        if(!*q)continue;
        unsigned a,b,c,d;char extra;
        if(sscanf(q,"%u.%u.%u.%u %c",&a,&b,&c,&d,&extra)!=4||a>255||b>255||c>255||d>255||a==0||a>=224||allowed_count==16){ok=false;break;}
        unsigned addr=htonl((a<<24)|(b<<16)|(c<<8)|d);if(!allow_peer(addr))allowed[allowed_count++]=addr;
    }
    if(ferror(f))ok=false;
    fclose(f);
    if(!ok)allowed_count=0;
    return ok&&allowed_count>0;
}
static void video_init(void) {
    VIDEO_Init(); GXRModeObj *m=VIDEO_GetPreferredMode(NULL);
    void *fb=MEM_K0_TO_K1(SYS_AllocateFramebuffer(m));
    console_init(fb,20,20,m->fbWidth,m->xfbHeight,m->fbWidth*VI_DISPLAY_PIX_SZ);
    VIDEO_Configure(m);VIDEO_SetNextFramebuffer(fb);VIDEO_SetBlack(false);VIDEO_Flush();VIDEO_WaitVSync();
}
static int quit_pressed(void) {
    WPAD_ScanPads();PAD_ScanPads();
    return (WPAD_ButtonsDown(0)&WPAD_BUTTON_HOME)||(PAD_ButtonsDown(0)&PAD_BUTTON_START);
}
#define UI_GREEN "\x1b[32m"
#define UI_YELLOW "\x1b[33m"
#define UI_RED "\x1b[31m"
#define UI_WHITE "\x1b[37m"
static bool ui_debug;
static unsigned ram_lab;
/* NCD layout cross-checked with Dolphin WiiNetConfig.h and WiiBrew.
 * No NCDWriteConfig (6), ISFS writes, or IOS modifications. Real IOS semantics
 * are experimental. Preserve exact original bytes, restore on every exit. */
#include "ncd_plan.h"
#include "ehci_tick.h"
#define NCD_SLOT 7040u
/* A uses NCD_NONE, so no saved Wi-Fi profile is needed. Passed the RAM lab on IOS58
 * (Dec 27, 2026). Debug 2 / Y keeps the 1.0.0 saved Wi-Fi handoff for comparison. */
#define LAB_NONE 3u
#define LAB_PLACEHOLDER 4u
static s32 ncd_open=-999,ncd_active=-999,ncd_saved=-999,ncd_close=-999,ncd_equal=-1;
static s32 ncd_active_status=-999,ncd_saved_status=-999,ncd_set=-999,ncd_set_status=-999,ncd_verify=-1;
static unsigned ncd_active_changed,ncd_saved_changed,ncd_from,ncd_to;
static u32 ncd_ipc_before,ncd_ipc_after;
static bool ncd_restore_needed,ncd_noop,ncd_restore_ok=true;
static enum ncd_mode ncd_used;static unsigned ncd_diff,ncd_diff_at;static const char *ncd_why="";
static u8 *ncd_buf;
static bool ncd_ready(void){return ncd_buf&&SYS_IsDMAAddress(ncd_buf,32)&&SYS_IsDMAAddress(ncd_buf+3*NCD_SLOT+32,32);}
static s32 ncd_call(s32 fd,unsigned cmd,u8 *data,s32 *status){
    u8 *r=ncd_buf+3*NCD_SLOT;ioctlv *v=(ioctlv*)(r+32);
    memset(r,0xcc,32);v[0].data=data;v[0].len=NCD_SIZE;v[1].data=r;v[1].len=32;
    s32 rc=IOS_Ioctlv(fd,cmd,cmd==4?1:0,cmd==4?1:2,v);
    DCInvalidateRange(r,32);if(cmd!=4)DCInvalidateRange(data,NCD_SLOT);
    *status=((s32*)r)[0];return rc;
}
static s32 ncd_handle(void){static const char path[] __attribute__((aligned(32)))="/dev/net/ncd/manage";return IOS_Open(path,IPC_OPEN_NONE);}
static void ncd_wipe(void){if(ncd_ready()){memset(ncd_buf,0,3*NCD_SLOT+64);DCFlushRange(ncd_buf,3*NCD_SLOT+64);}}
static bool ncd_restore(void){
    if(!ncd_restore_needed){ncd_wipe();return true;}
    u8 *original=ncd_buf,*check=original+NCD_SLOT,*saved=check+NCD_SLOT;
    s32 fd=ncd_handle(),st=-999,rc=-999;bool active_ok=false,saved_ok=false;
    if(fd>=0){
        rc=ncd_call(fd,4,original,&st);
        if(rc==0&&st==0){memset(check,0xa5,NCD_SLOT);s32 x=-999;active_ok=ncd_call(fd,3,check,&x)==0&&x==0&&!memcmp(original,check,NCD_SIZE);}
        /* ReadConfig can refresh cached configuration. Only use after restore attempt. */
        memset(saved,0x5a,NCD_SLOT);s32 x=-999;saved_ok=ncd_call(fd,5,saved,&x)==0&&x==0&&!memcmp(original,saved,NCD_SIZE);
        IOS_Close(fd);
    }
    if(ui_debug||ram_lab||!active_ok||!saved_ok)printf("  NCD restore ioctl=%d status=%d active=%s saved=%s\n",(int)rc,(int)st,active_ok?"MATCH":"UNVERIFIED",saved_ok?"MATCH":"UNVERIFIED");
    ncd_restore_needed=false;ncd_wipe();return active_ok&&saved_ok;
}
static ncd_address fixed_address;static int fixed_result;
static bool ncd_handoff(void){
    if(!ncd_ready())return false;
    u8 *a=ncd_buf,*b=a+NCD_SLOT,*c=b+NCD_SLOT;
    ncd_ipc_before=(u32)IPC_GetBufferHi()-(u32)IPC_GetBufferLo();
    memset(a,0xa5,NCD_SLOT);memset(b,0x5a,NCD_SLOT);
    ncd_open=ncd_handle();if(ncd_open<0){ncd_wipe();return false;}
    ncd_active=ncd_call(ncd_open,3,a,&ncd_active_status);
    ncd_saved=ncd_call(ncd_open,5,b,&ncd_saved_status);
    for(unsigned i=0;i<NCD_SIZE;i++){if(a[i]!=0xa5)++ncd_active_changed;if(b[i]!=0x5a)++ncd_saved_changed;}
    ncd_equal=!memcmp(a,b,NCD_SIZE);
    if(ncd_active||ncd_saved||ncd_active_status||ncd_saved_status){ncd_why="Could not read the Wii network settings.";goto done;}
    if(!ncd_equal){ncd_why="Active and saved network settings differ; restart the Wii.";goto done;}
    ncd_plan plan;
    ncd_used=ram_lab==2?NCD_SAVED_WIFI:ram_lab==LAB_PLACEHOLDER?NCD_PLACEHOLDER:NCD_NONE;
    enum ncd_result r=ncd_make_plan(a,c,ncd_used,gettime(),&plan);
    /* Wi-Fi already selected in Wii Settings: nothing to hand off, same as 1.0.0. */
    if(r==NCD_REFUSED&&!ram_lab&&a[NCD_IF]==1){
        ncd_used=NCD_SAVED_WIFI;r=ncd_make_plan(a,c,ncd_used,gettime(),&plan);
    }
    ncd_from=plan.from;ncd_to=plan.to;ncd_why=plan.why;
    if(r==NCD_REFUSED)goto done;
    fixed_result=ncd_static_address(a,&fixed_address);
    if(r==NCD_NOOP){ncd_noop=true;ncd_verify=1;goto done;}
    ncd_why="The Wii did not accept the temporary network settings.";
    /* Mark restoration required even if ioctl fails: side effects uncertain. */
    ncd_restore_needed=true;ncd_set=ncd_call(ncd_open,4,c,&ncd_set_status);
    if(ncd_set==0&&ncd_set_status==0){memset(b,0x5a,NCD_SLOT);s32 st=-999;ncd_verify=ncd_call(ncd_open,3,b,&st)==0&&st==0&&!memcmp(b,c,NCD_SIZE);
        for(unsigned i=NCD_SIZE;i--;)if(b[i]!=c[i]){++ncd_diff;ncd_diff_at=i;}}
 done:
    ncd_close=IOS_Close(ncd_open);ncd_ipc_after=(u32)IPC_GetBufferHi()-(u32)IPC_GetBufferLo();
    if(ui_debug||ram_lab||ncd_verify!=1||ncd_close!=0)printf("  NCD profiles: %u -> %u | read equal=%d\n",ncd_from,ncd_to,(int)ncd_equal);
    if(ui_debug||ram_lab||ncd_verify!=1||ncd_close!=0)printf("  NCD set=%d status=%d verify=%d close=%d\n",(int)ncd_set,(int)ncd_set_status,(int)ncd_verify,(int)ncd_close);
    if(ncd_diff)printf("  NCD readback differs: %u bytes, first at %u\n",ncd_diff,ncd_diff_at);
    if(ncd_verify!=1||ncd_close!=0){if(*ncd_why)printf("  " UI_YELLOW "%s" UI_WHITE "\n",ncd_why);ncd_restore_ok=ncd_restore();return false;}
    if(ncd_noop)ncd_wipe();else{memset(b,0,2*NCD_SLOT+64);DCFlushRange(b,2*NCD_SLOT+64);}
    return true;
}
static u64 lab_started;
static unsigned usb_samples,usb_changes,usb_count,usb_initial,usb_other,usb_eth,usb_gone_s,usb_back_s;
static bool usb_was_missing,usb_snapshot_ready;
static u32 usb_signature,usb_original_id,usb_current_id;
static s32 usb_list_rc;
static bool dashboard_ready,usb_space_valid,sd_space_valid;
static u64 usb_free_bytes,sd_free_bytes,session_bytes,session_us;
static unsigned session_files,session_failed;
static unsigned ui_peer,ui_mbps;static char ui_duplex[8]="unknown";
static void refresh_space(void){
    struct statvfs st;usb_space_valid=usb_ok&&statvfs("usb:/",&st)==0&&st.f_frsize>0;
    if(usb_space_valid)usb_free_bytes=(u64)st.f_bavail*st.f_frsize;
}
/* Which Wii storage a transfer uses, from its FTP path. Text only, set once per transfer. */
static const char *direction(bool writing,const char *path){
    if(!strncmp(path,"/usb1",5))return writing?"PC -> Wii USB":"Wii USB -> PC";
    if(!strncmp(path,"/sd",3))return writing?"PC -> Wii SD":"Wii SD -> PC";
    return writing?"PC -> Wii":"Wii -> PC";
}
/* libogc console cursor coordinates are zero-based. Reserve rows 0-16. */
/* Sizes on screen use the same units as the speed: 1 MB = 1,000,000 bytes. GB from 1 GB up. */
static const char *amount(char b[24],u64 bytes){
    if(bytes<1000000000u)snprintf(b,24,"%u MB",(unsigned)(bytes/1000000u));
    else snprintf(b,24,"%u.%02u GB",(unsigned)(bytes/1000000000u),(unsigned)(bytes/10000000u%100));
    return b;
}
static void dash_line(unsigned row,const char *fmt,...){
    char b[256];va_list ap;va_start(ap,fmt);vsnprintf(b,sizeof b,fmt,ap);va_end(ap);
    printf("\x1b[%u;0H\x1b[2K%s",row+2,b);
}
static void usb_timeline_poll(void){
    usb_device_entry entries[32] ATTRIBUTE_ALIGN(32);u8 count=0;
    usb_list_rc=USB_GetDeviceList(entries,32,0,&count);++usb_samples;
    unsigned elapsed=(unsigned)(ticks_to_microsecs(gettime()-lab_started)/1000000u);
    if(usb_list_rc>=0){
        u32 sig=0,id=0;unsigned eth=0;
        for(unsigned i=0;i<count;i++){
            sig^=((u32)entries[i].device_id*16777619u)^((u32)entries[i].vid<<16)^entries[i].pid;
            if(entries[i].vid==0x0b95&&(entries[i].pid==0x7720||entries[i].pid==0x772a||entries[i].pid==0x772b||entries[i].pid==0x7e2b)){++eth;id=(u32)entries[i].device_id;}
        }
        if(!usb_snapshot_ready){usb_initial=count;usb_original_id=id;usb_snapshot_ready=true;}
        else if(sig!=usb_signature||count!=usb_count)++usb_changes;
        if(!eth&&usb_original_id&&!usb_was_missing){usb_was_missing=true;usb_gone_s=elapsed;}
        if(eth&&usb_was_missing&&!usb_back_s)usb_back_s=elapsed;
        usb_signature=sig;usb_count=count;usb_eth=eth;usb_other=count-eth;usb_current_id=id;
    }
    if(dashboard_ready&&!ui_debug&&ram_lab){
        dash_line(14,"  USB t=%us count=%u other=%u eth=%u changes=%u",elapsed,usb_count,usb_other,usb_eth,usb_changes);
        dash_line(15,"  Gone=%us back=%us ID=%08x",usb_gone_s,usb_back_s,usb_current_id);
    }else if(ui_debug&&(usb_samples==1||elapsed%10==0))printf("  USB t=%us count=%u other=%u eth=%u changes=%u gone=%u back=%u id=%08x\n",elapsed,usb_count,usb_other,usb_eth,usb_changes,usb_gone_s,usb_back_s,usb_current_id);
}
static void dash_stats(void){
    u64 speed=session_us?session_bytes*100/session_us:0;
    dash_line(14,"  Transfers: %u completed / %u failed | %s",session_files,session_failed,amount((char[24]){0},session_bytes));
    dash_line(15,"  Session average: %llu.%02llu MB/s",(unsigned long long)(speed/100),(unsigned long long)(speed%100));
}
static void dash_peer(void){
    if(ui_peer)dash_line(8,"  FTP: %s:21 | Client: %u.%u.%u.%u",ipstr,ui_peer>>24,(ui_peer>>16)&255,(ui_peer>>8)&255,ui_peer&255);
    else dash_line(8,"  FTP: %s:21 | Waiting for client",ipstr);
}
static void refresh_sd_space(void){
    struct statvfs st;sd_space_valid=sd_ok&&statvfs("sd:/",&st)==0&&st.f_frsize>0;
    if(sd_space_valid)sd_free_bytes=(u64)st.f_bavail*st.f_frsize;
}
static void dash_volume(unsigned row,const char *label,bool mounted,bool valid,u64 bytes){
    if(ram_lab){dash_line(row,"  %-14s NOT MOUNTED (RAM ONLY)",label);return;}
    if(!mounted){bool why=row==4&&*usb_why;dash_line(row,"  %-14s " UI_YELLOW "UNAVAILABLE" UI_WHITE "%s%s",label,why?" | ":"",why?usb_why:"");return;}
    if(valid)dash_line(row,"  %-14s " UI_GREEN "READY" UI_WHITE " | %s free",label,amount((char[24]){0},bytes));
    else dash_line(row,"  %-14s " UI_GREEN "READY" UI_WHITE " | Free space unknown",label);
}
static void dash_sd_space(void){dash_volume(3,"SD card:",sd_ok,sd_space_valid,sd_free_bytes);}
static void dash_space(void){dash_volume(4,"USB storage:",usb_ok,usb_space_valid,usb_free_bytes);}
static void refresh_dashboard_space(const char *v){
    bool sd=!strncmp(v,"/sd/",4),usb=!strncmp(v,"/usb1/",6);
    if((sd&&!sd_ok)||(usb&&!usb_ok)||(!sd&&!usb))return;
    if(dashboard_ready&&!ui_debug)dash_line(17,"  Checking available space...");
    if(sd)refresh_sd_space();else refresh_space();
    if(dashboard_ready&&!ui_debug){if(sd)dash_sd_space();else dash_space();dash_line(17,"");}
}
static void dashboard(void){
    printf("\x1b[2J\x1b[0;0H");dashboard_ready=true;
    dash_line(0,"  " UI_GREEN "WII TURBO FTP" UI_WHITE);
    dash_line(1,"  v" TURBO_VERSION " | %s",ram_lab==LAB_NONE?"RAM Lab: No Interface":ram_lab==LAB_PLACEHOLDER?"RAM Lab: Placeholder Wi-Fi":ram_lab==2?"RAM NCD Handoff Lab":ram_lab==1?"RAM USB Timeline Lab":"Ready");
    dash_line(2,"  ----------------------------------------------");
    dash_sd_space();
    dash_space();
    if(ram_lab)dash_line(5,"  SD / USB file access disabled");else dash_line(5,"");
    dash_line(6,"  Turbo engine: %s",ram_lab?UI_GREEN "RAM TEST ONLY" UI_WHITE:burst_fits(6144u*1024u,3)?UI_GREEN "ACTIVE" UI_WHITE:UI_YELLOW "UNAVAILABLE" UI_WHITE);
    dash_line(7,"  Ethernet: %u Mbps / %s",ui_mbps,!strcmp(ui_duplex,"full")?"Full Duplex":!strcmp(ui_duplex,"half")?"Half Duplex":"Unknown");
    dash_peer();dash_line(9,"  ----------------------------------------------");
    dash_line(10,"  " UI_GREEN "READY FOR TRANSFERS" UI_WHITE);
    dash_line(13,"  ----------------------------------------------");dash_stats();
    dash_line(16,"  HOME / START: Safe Exit");
    dash_line(17,"");
    if(ram_lab>=2){dash_line(20,"  NCD profile %u -> %u | %s",ncd_from,ncd_to,ncd_noop?"Wi-Fi already active":"Temporary handoff");dash_line(21,"  Active verified=%d | restore=%s",(int)ncd_verify,ncd_restore_needed?"armed":"not needed");}
}
static void log_line(const char *line) {
    if(!strncmp(line,"turbo:",6)&&(strstr(line,"down")||strstr(line,"MDIO")))turbo_problem("%s",line);
    if(!ui_debug&&!strncmp(line,"wiieth: adapter up:",19))return;
    int mbps;char duplex[8];
    if(sscanf(line,"turbo: link up, %d Mbit/s %7s duplex",&mbps,duplex)==2){
        ui_mbps=mbps;snprintf(ui_duplex,sizeof ui_duplex,"%s",duplex);
        if(!ui_debug){if(dashboard_ready){dash_line(7,"  Ethernet: %u Mbps / %s",ui_mbps,!strcmp(ui_duplex,"full")?"Full Duplex":!strcmp(ui_duplex,"half")?"Half Duplex":"Unknown");dash_line(17,"");}else printf("  Ethernet: " UI_GREEN "%d Mbps / %s duplex" UI_WHITE "\n",mbps,duplex);return;}
    }
    if(dashboard_ready&&!ui_debug&&ram_lab&&!strncmp(line,"USB rm=",7)){dash_line(18,"  %.53s",line);if(strlen(line)>53)dash_line(19,"  %s",line+53);return;}
    if(dashboard_ready&&!ui_debug){if(strstr(line,"confirmed link down"))dash_line(7,"  Ethernet: " UI_RED "LINK DOWN" UI_WHITE);dash_line(17,"  Warning: %.53s",line);}
    else printf("  %s\n",line);
}
/* Only the FTP thread draws progress; never render from USB callbacks or
 * workers. Once per two seconds at existing buffer boundaries, no extra thread. */
static struct {bool enabled;u64 start,last,previous,base,total;} progress;
static void progress_begin(bool enabled,bool writing,const char *path,u64 base,u64 total){
    memset(&progress,0,sizeof progress);
    progress.enabled=enabled;progress.start=progress.last=gettime();progress.previous=progress.base=base;progress.total=total;if(!enabled)return;
    const char *name=strrchr(path,'/');name=name?name+1:path;
    char safe[45];size_t i=0;for(;i<sizeof safe-1&&name[i];i++)safe[i]=(name[i]>=32&&name[i]<127)?name[i]:'?';safe[i]=0;
    if(dashboard_ready&&!ui_debug){dash_line(10,"  %s | %.38s",direction(writing,path),safe);dash_line(11,"  Starting transfer...");dash_line(12,"");dash_line(17,"");}
    else printf("\n  %s | %s\n",direction(writing,path),safe);
}
static void progress_update(u64 bytes,bool final){
    if(!progress.enabled)return;
    u64 now=gettime(),us=ticks_to_microsecs(now-progress.last);
    if(!final&&us<2000000)return;
    u64 delta=bytes>=progress.previous?bytes-progress.previous:0;
    u64 speed=us?delta*100/us:0; /* hundredths of decimal MB/s */
    if(final){us=ticks_to_microsecs(now-progress.start);speed=us&&bytes>=progress.base?(bytes-progress.base)*100/us:0;}
    char size[24],whole[24];amount(size,bytes);amount(whole,progress.total);
    if(dashboard_ready&&!ui_debug){
        u64 elapsed=ticks_to_microsecs(now-progress.start)/1000000u;
        if(progress.total){unsigned pct=(unsigned)(bytes>=progress.total?100:bytes*100/progress.total);char bar[17];for(unsigned i=0;i<16;i++)bar[i]=i<pct*16/100?'#':'-';bar[16]=0;
            dash_line(11,"  [%s] %3u%% %s/%s %u.%02u MB/s",bar,pct,size,whole,(unsigned)(speed/100),(unsigned)(speed%100));
            if(speed&&bytes<progress.total&&!final){u64 eta=(progress.total-bytes+speed*10000u-1)/(speed*10000u);dash_line(12,"  Elapsed: %02llu:%02llu | ETA: %02llu:%02llu",(unsigned long long)(elapsed/60),(unsigned long long)(elapsed%60),(unsigned long long)(eta/60),(unsigned long long)(eta%60));}
            else dash_line(12,"  Elapsed: %02llu:%02llu | ETA: %s",(unsigned long long)(elapsed/60),(unsigned long long)(elapsed%60),final?"--":"calculating");
        }else{dash_line(11,"  %s transferred | %u.%02u MB/s",size,(unsigned)(speed/100),(unsigned)(speed%100));dash_line(12,"  Elapsed: %02llu:%02llu | ETA: size unknown",(unsigned long long)(elapsed/60),(unsigned long long)(elapsed%60));}
        if(!ram_lab)dash_line(17,"");
    }else if(progress.total){
        unsigned pct=(unsigned)(bytes>=progress.total?100:bytes*100/progress.total);
        char bar[21];for(unsigned i=0;i<20;i++)bar[i]=i<pct/5?'#':'-';bar[20]=0;
        printf("\r  [%s] %3u%% %s/%s %2u.%02u MB/s  ",bar,pct,size,whole,(unsigned)(speed/100),(unsigned)(speed%100));
    }else printf("\r  %s transferred | %2u.%02u MB/s             ",size,(unsigned)(speed/100),(unsigned)(speed%100));
    if(final){progress.enabled=false;}else{progress.last=now;progress.previous=bytes;}
}
static void closefd(int *s) { if(*s>=0)wiieth_close(*s);*s=-1; }
static int sendall(int s,const void *p,size_t n) {
    const char *b=p;
    while(n && !stopping) {int r=wiieth_send(s,b,n,0);if(r<=0)return -1;b+=r;n-=r;}
    return n?-1:0;
}
struct read_job { FILE *f; unsigned char *buf; size_t n; int error; size_t capacity; };
static void *read_ahead(void *arg) {
    struct read_job *j=arg;
    j->n=fread(j->buf,1,j->capacity,j->f);
    j->error=ferror(j->f);
    return NULL;
}
struct persistent_reader { struct read_job job; sem_t start, done; int quit; };
static void *reader_loop(void *arg) {
    struct persistent_reader *r=arg;
    for(;;){LWP_SemWait(r->start);if(r->quit)break;read_ahead(&r->job);LWP_SemPost(r->done);}
    return NULL;
}
static u64 retr_send_us,retr_wait_us;
static unsigned retr_jobs,retr_capacity;
static unsigned retr_chunk_mib=5,retr_priority=58;
static unsigned retr_align_units,retr_align_active_bytes;
static u64 retr_read_us,retr_read_max;
static unsigned retr_reads;
struct triple_reader { FILE *f; unsigned char *base; size_t cap,n[3]; int error[3]; sem_t free,ready; volatile int quit; };
static void *triple_loop(void *arg){
    struct triple_reader *r=arg; unsigned i=0;
    for(;;){LWP_SemWait(r->free);if(r->quit)break;
        u64 tick=gettime();r->n[i]=fread(r->base+i*r->cap,1,r->cap,r->f);r->error[i]=ferror(r->f);u64 elapsed=ticks_to_microsecs(gettime()-tick);retr_read_us+=elapsed;if(elapsed>retr_read_max)retr_read_max=elapsed;++retr_reads;
        int last=r->error[i]||r->n[i]<r->cap;LWP_SemPost(r->ready);if(last)break;i=(i+1)%3;
    }return NULL;
}
static int send_triple(int d,FILE *f,uint64_t *done){
    size_t cap=(size_t)retr_chunk_mib*1024u*1024u;
    if(cap>burst_bytes/3)cap=2u*1024u*1024u;
    if(retr_align_active_bytes && retr_align_active_bytes<=burst_bytes/3)cap=retr_align_active_bytes;
    struct triple_reader r={.f=f,.base=burst_buf,.cap=cap};
    if(LWP_SemInit(&r.free,3,3)<0)return 0;
    if(LWP_SemInit(&r.ready,0,3)<0){LWP_SemDestroy(r.free);return 0;}
    lwp_t worker;if(LWP_CreateThread(&worker,triple_loop,&r,NULL,32*1024,retr_priority)<0){LWP_SemDestroy(r.free);LWP_SemDestroy(r.ready);return 0;}
    unsigned i=0;int ok=1;retr_capacity=r.cap;
    while(!stopping){u64 tick=gettime();LWP_SemWait(r.ready);retr_wait_us+=ticks_to_microsecs(gettime()-tick);
        size_t n=r.n[i];if(r.error[i]){ok=0;break;}if(!n)break;
        tick=gettime();int result=sendall(d,r.base+i*r.cap,n);retr_send_us+=ticks_to_microsecs(gettime()-tick);++retr_jobs;
        if(result<0){ok=0;break;}*done+=n;progress_update(*done,false);if(n<r.cap)break;LWP_SemPost(r.free);i=(i+1)%3;
    }
    r.quit=1;LWP_SemPost(r.free);LWP_JoinThread(worker,NULL);LWP_SemDestroy(r.free);LWP_SemDestroy(r.ready);return ok&&!stopping;
}
static int send_file_pipeline(int d, FILE *f, uint64_t *done) {
    retr_send_us=retr_wait_us=retr_read_us=retr_read_max=0;retr_jobs=retr_reads=0;
    if(burst_ready()&&burst_bytes>=6u*1024u*1024u)return send_triple(d,f,done);
    size_t capacity=BUFSIZE;
    unsigned char *first=transfer_buf,*second=read_buf;
    if(burst_ready()&&burst_bytes>=4u*1024u*1024u){capacity=2u*1024u*1024u;first=burst_buf;second=burst_buf+capacity;}
    retr_capacity=capacity;
    struct persistent_reader r={.job={f,first,0,0,capacity}};
    if(LWP_SemInit(&r.start,0,1)<0)return 0;
    if(LWP_SemInit(&r.done,0,1)<0){LWP_SemDestroy(r.start);return 0;}
    lwp_t worker;
    if(LWP_CreateThread(&worker,reader_loop,&r,NULL,32*1024,50)<0){LWP_SemDestroy(r.start);LWP_SemDestroy(r.done);return 0;}
    int ok=1;
    u64 tick=gettime();LWP_SemPost(r.start);LWP_SemWait(r.done);retr_wait_us+=ticks_to_microsecs(gettime()-tick);
    while(!stopping){
        if(r.job.error){ok=0;break;}
        size_t n=r.job.n;unsigned char *buf=r.job.buf;
        if(!n)break;
        if(n<capacity){tick=gettime();if(sendall(d,buf,n)<0)ok=0;else *done+=n;retr_send_us+=ticks_to_microsecs(gettime()-tick);++retr_jobs;break;}
        r.job.buf=buf==first?second:first;
        LWP_SemPost(r.start);
        tick=gettime();int result=sendall(d,buf,n);retr_send_us+=ticks_to_microsecs(gettime()-tick);++retr_jobs;
        tick=gettime();LWP_SemWait(r.done);retr_wait_us+=ticks_to_microsecs(gettime()-tick);
        if(result<0){ok=0;break;}*done+=n;progress_update(*done,false);
    }
    r.quit=1;LWP_SemPost(r.start);LWP_JoinThread(worker,NULL);
    LWP_SemDestroy(r.start);LWP_SemDestroy(r.done);
    return ok&&!stopping;
}
extern void turbo_write_rate_set(unsigned);
extern void turbo_write_rate_diag(char *,int);
extern int turbo_tx_depth(int);
extern void turbo_txpipe_reset(void);
extern void turbo_txpipe_diag(char *,int);
/* Read-ahead for small sequential USB reads (FAT free-space searches read 4 KiB at a time).
 * Holds one 128 KiB window. Any overlapping write drops it before and after the write. */
#define RA_SECTORS 256u
static u8 *ra_buf;static bool ra_on,ra_valid;static mutex_t ra_lock=LWP_MUTEX_NULL;
extern void turbo_readbulk_set(unsigned);extern unsigned turbo_readbulk_get(void);
static sec_t ra_first,ra_next;static unsigned ra_run,ra_fills,ra_hits,ra_drops;
static void ra_init(void){
    if(SYS_GetArena2Size()<2u*1024u*1024u||LWP_MutexInit(&ra_lock,false)!=0)return;
    ra_buf=SYS_AllocArenaMem2Lo(RA_SECTORS*512u,32);ra_on=ra_buf!=NULL;
}
static void ra_enable(bool on){if(!ra_buf)return;LWP_MutexLock(ra_lock);ra_on=on;ra_valid=false;ra_run=0;LWP_MutexUnlock(ra_lock);}
static void ra_drop(sec_t first,sec_t count){
    if(!ra_buf)return;
    LWP_MutexLock(ra_lock);
    if(ra_valid&&first<ra_first+RA_SECTORS&&ra_first<first+count){ra_valid=false;++ra_drops;}
    LWP_MutexUnlock(ra_lock);
}
/* Returns true only when the whole request was served from the window. */
static bool ra_read(DISC_INTERFACE *disc,sec_t lba,sec_t count,void *buf){
    if(!ra_buf)return false;
    bool hit=false;
    LWP_MutexLock(ra_lock);
    if(ra_on&&count<=8&&disc->bytesPerSector==512){
        ra_run=lba==ra_next?ra_run+1:0;ra_next=lba+count;
        bool inside=ra_valid&&lba>=ra_first&&lba+count<=ra_first+RA_SECTORS;
        if(!inside&&ra_run>=4&&lba+RA_SECTORS<=disc->numberOfSectors){
            /* Downloads use 63.5 KiB USB reads. The window fails with those every time (seen Dec 29, 2026:
             * a pause of over a second per 32 MB), so it always uses the standard 16 KiB. Same thread as the download. */
            unsigned bulk=turbo_readbulk_get();turbo_readbulk_set(16384);
            ra_valid=disc->readSectors(disc,lba,RA_SECTORS,ra_buf);ra_first=lba;
            turbo_readbulk_set(bulk);
            if(ra_valid){++ra_fills;inside=true;}
        }
        if(inside){memcpy(buf,ra_buf+(size_t)(lba-ra_first)*512u,(size_t)count*512u);++ra_hits;hit=true;}
    }
    LWP_MutexUnlock(ra_lock);
    return hit;
}
/* Lab CPU meter: a lowest-priority thread adds up the time nothing else wanted. */
static volatile int cpu_on;static volatile u64 cpu_idle,cpu_since;
static void *cpu_meter(void *unused){
    u64 last=gettime();
    for(;;){
        if(!cpu_on){usleep(50000);last=gettime();continue;}
        u64 now=gettime(),d=now-last;last=now;
        if(d<microsecs_to_ticks(3))cpu_idle+=d;
    }
    return NULL;
}
static void cpu_reset(void){cpu_idle=0;cpu_since=gettime();}
/* Measured Dec 27, 2026: downloads need two sends queued in IOS; uploads do best with one,
 * and with drive writes spread to 18 MB/s instead of full-speed bursts. */
/* USB controller tick. IOS lets the controller report finished transfers once per 1 ms; 0.25 ms cuts
 * the waiting between drive commands. Measured Dec 29, 2026: hard drive uploads 10.5 -> 11.4 MB/s,
 * with two receives always waiting. With only one waiting it stalls badly, hence the floor.
 * The SD card is the opposite: 0.25 ms costs it 1 MB/s up and 2.8 MB/s down. So the tick follows the
 * storage each transfer uses, is only written when that changes, and is put back on exit. */
#define TICK_IOS 8u
#define TICK_FAST 2u
extern void turbo_rx_depth_floor(int);
extern const char *asix_close_note(void);
static bool pause_manual;
static volatile bool tick_fast,tick_touched,tick_ok;static bool tick_manual;static volatile unsigned tick_now=TICK_IOS;
static int tick_set(unsigned itc){
    if(itc<=TICK_FAST){turbo_rx_depth_floor(2);turbo_rx_depth(2);}
    tick_fast=false; /* first, so tick_check never sees half a change */
    int r=ehci_set_itc(itc);tick_touched=true;
    tick_now=itc;tick_fast=r==0&&itc<=TICK_FAST;
    if(r==0&&itc>TICK_FAST)turbo_rx_depth_floor(1);
    return r;
}
static void tick_begin(void){
    ehci_view v=ehci_look();
    if(!v.sane||EHCI_ITC(v.cmd)!=TICK_IOS){turbo_problem("fast USB timing not used: ahb=%d cmd=%08x sts=%08x",v.ahb,(unsigned)v.cmd,(unsigned)v.sts);return;}
    tick_ok=true;
}
/* FTP thread, between transfers. */
static void tick_for(bool usb){
    if(!tick_ok||tick_manual||tick_fast==usb)return;
    int r=tick_set(usb?TICK_FAST:TICK_IOS);
    if(r){tick_ok=false;turbo_problem("USB timing change not accepted (%d)",r);if(tick_set(TICK_IOS))turbo_problem("USB timing not put back");}
}
/* Once a second, needs two in a row: if IOS put its own value back, return to the matching receive settings. */
static void tick_check(void){
    static unsigned wrong;
    ehci_view v=ehci_look();
    if(!tick_fast||!v.ahb||EHCI_ITC(v.cmd)==tick_now)wrong=0;
    else if(++wrong>=2){tick_ok=tick_fast=false;turbo_rx_depth_floor(1);turbo_problem("USB timing was changed by the system: cmd=%08x",(unsigned)v.cmd);}
}
static bool tick_end(void){return EHCI_ITC(ehci_look().cmd)==TICK_IOS||tick_set(TICK_IOS)==0;}
static unsigned tx_pipe_depth=2,up_tx_depth=1,up_rate=18000;static bool up_auto=true;
static struct {u64 fill_us, wait_us, write_us, sector_us, sector_bytes, finish_us; unsigned jobs, calls, sector_calls, sector_max_us, write_max_us, errors; u64 slow_lba, slow_count, slow_before_bytes; unsigned over50,over100,over500;} storage_prof;
static struct {u64 read_us,flush_us,other_max,offset,slow_read,slow_write,slow_flush;unsigned reads,flushes,slow_reads,slow_writes,slow_flushes;} fs_prof;
static size_t usb_write_batch=USB_WRITE_BATCH;
extern void turbo_bot_reset(void);
extern void turbo_bot_diag(char *,int);
extern void turbo_ipc_diag(char *,int);
extern void turbo_queue_set(unsigned);
extern void turbo_rolling_set(unsigned);
extern void turbo_rolling_pace_set(unsigned);
extern void turbo_adapt_set(unsigned);
extern void turbo_adapt_sample(unsigned);
extern void turbo_adapt_diag(char *,int);
extern void turbo_rolling_pace_diag(char *,int);
extern void turbo_writebulk_set(unsigned);
extern void turbo_direct_set(unsigned);
extern void turbo_direct_diag(char *,int);
extern void turbo_queue_reset(void);
extern void turbo_queue_diag(char *,int);
extern void turbo_contention_set(unsigned);
extern void turbo_contention_diag(char *,int);
extern void turbo_align_diag(char *,int);
static unsigned last_priority=55;
static DISC_INTERFACE traced;
extern void turbo_retry_diag(char *,int);
#ifdef TURBO_FAULT
extern void turbo_usb_fault(unsigned);
#endif
static unsigned usb_slowest_us; /* longest single drive command since launch */
struct write_job { FILE *f; unsigned char *buf; size_t n; int error; };
static void *write_behind(void *arg) {
    struct write_job *j=arg;
    u64 start=gettime();
    u64 r=fs_prof.read_us,w=storage_prof.sector_us,f=fs_prof.flush_us;unsigned rc=fs_prof.reads,wc=storage_prof.sector_calls,fc=fs_prof.flushes;
    j->error=fwrite(j->buf,1,j->n,j->f)!=j->n;
    unsigned us=(unsigned)ticks_to_microsecs(gettime()-start);
    u64 dr=fs_prof.read_us-r,dw=storage_prof.sector_us-w,df=fs_prof.flush_us-f;
    u64 other=us>dr+dw+df?us-dr-dw-df:0;
    if(other>fs_prof.other_max){fs_prof.other_max=other;fs_prof.offset=(u64)storage_prof.jobs*j->n;fs_prof.slow_read=dr;fs_prof.slow_write=dw;fs_prof.slow_flush=df;fs_prof.slow_reads=fs_prof.reads-rc;fs_prof.slow_writes=storage_prof.sector_calls-wc;fs_prof.slow_flushes=fs_prof.flushes-fc;}
    storage_prof.write_us+=us;++storage_prof.jobs;
    if(us>storage_prof.write_max_us)storage_prof.write_max_us=us;
    if(j->error)++storage_prof.errors;
    return NULL;
}
static struct {u64 dispatch_us;unsigned created,submitted,persistent,fallback;} worker_prof;
struct writer_context {struct write_job *job;sem_t start,done;int quit;};
static void *persistent_writer_loop(void *arg){
    struct writer_context *w=arg;
    for(;;){LWP_SemWait(w->start);if(w->quit)break;write_behind(w->job);LWP_SemPost(w->done);}
    return NULL;
}
static int receive_file_pipeline(int d, FILE *f, uint64_t *done, size_t batch,int persistent,int use_mem2,unsigned priority) {
    last_priority=priority;
    if(use_mem2&&!mem2_ready())return 0;
    unsigned char *a=use_mem2?mem2_buf:transfer_buf;
    unsigned char *b=use_mem2?mem2_buf+BUFSIZE:read_buf;
    unsigned char *buf=a;last_mem2=use_mem2;
    struct write_job j={f,NULL,0,0};
    lwp_t worker;
    struct writer_context w={.job=&j};
    int active=0,ok=1;
    if(persistent){
        u64 start=gettime();
        if(LWP_SemInit(&w.start,0,1)<0)return 0;
        if(LWP_SemInit(&w.done,0,1)<0){LWP_SemDestroy(w.start);return 0;}
        if(LWP_CreateThread(&worker,persistent_writer_loop,&w,NULL,32*1024,priority)<0){LWP_SemDestroy(w.start);LWP_SemDestroy(w.done);return 0;}
        worker_prof.created=1;worker_prof.persistent=1;
        worker_prof.dispatch_us+=ticks_to_microsecs(gettime()-start);
    }
    while(!stopping) {
        size_t filled=0;
        int n=1;
        u64 start=gettime();
        while(filled<batch&&!stopping) {
            n=wiieth_recv(d,buf+filled,batch-filled,0);
            ++storage_prof.calls;
            if(n<=0)break;
            filled+=n;
        }
        storage_prof.fill_us+=ticks_to_microsecs(gettime()-start);
        if(active) {
            start=gettime();if(persistent)LWP_SemWait(w.done);else LWP_JoinThread(worker,NULL);active=0;
            storage_prof.wait_us+=ticks_to_microsecs(gettime()-start);
            if(j.error){ok=0;break;}
            *done+=j.n;
        }
        if(n<0||stopping||*done+filled>FATMAX||(sizeof(off_t)<8&&*done+filled>INT32_MAX)){ok=0;break;}
        if(filled) {
            j.buf=buf;j.n=filled;j.error=0;
            start=gettime();++worker_prof.submitted;
            if(persistent){LWP_SemPost(w.start);active=1;}
            else {active=LWP_CreateThread(&worker,write_behind,&j,NULL,32*1024,priority)==0;if(active)++worker_prof.created;}
            worker_prof.dispatch_us+=ticks_to_microsecs(gettime()-start);
            if(!active){++worker_prof.fallback;write_behind(&j);if(j.error){ok=0;break;}*done+=j.n;}
            buf=buf==a?b:a;
        }
        /* Report completed writes, using the existing two-second UI throttle. */
        progress_update(*done,false);
        if(n==0)break;
    }
    if(active){u64 start=gettime();if(persistent)LWP_SemWait(w.done);else LWP_JoinThread(worker,NULL);storage_prof.wait_us+=ticks_to_microsecs(gettime()-start);if(j.error)ok=0;else *done+=j.n;}
    if(persistent){w.quit=1;LWP_SemPost(w.start);LWP_JoinThread(worker,NULL);LWP_SemDestroy(w.start);LWP_SemDestroy(w.done);}
    return ok&&!stopping;
}
// A/B lab: preserve 96 KiB (or selected) filesystem writes, but group them
// behind a larger RAM receive window. RX reduction is a target, not cancellation.
static struct {unsigned windows,mode,high,low,peak,switches;u64 recv_us,drain_us;} burst_prof;
struct burst_job {FILE *f;unsigned char *buf;size_t n,batch,written;int error;unsigned high;};
static void *burst_write(void *arg){
    struct burst_job *j=arg;
    for(size_t pos=0;pos<j->n&&!stopping;){
        size_t n=j->n-pos;if(n>j->batch)n=j->batch;
        struct write_job w={j->f,j->buf+pos,n,0};write_behind(&w);
        if(w.error){j->error=1;break;}
        pos+=n;j->written=pos;
    }
    if(j->written!=j->n)j->error=1;
    turbo_rx_depth(j->high);
    return NULL;
}
static int receive_burst(int d,FILE *f,uint64_t *done,size_t window,size_t batch,unsigned mode,unsigned high,unsigned low){
    if(!burst_fits(window,mode)||!window||!batch)return 0;
    unsigned char *a=burst_buf,*b=burst_buf+window,*buf=a;
    struct burst_job j={.f=f,.batch=batch,.high=high};lwp_t worker;
    int active=0,ok=1;last_mem2=1;last_priority=55;
    burst_prof.mode=mode;burst_prof.high=high;burst_prof.low=low;
    turbo_rx_depth(high);
    while(!stopping){
        size_t filled=0;int n=1;u64 t=gettime();
        while(filled<window&&!stopping){n=wiieth_recv(d,buf+filled,window-filled,0);++storage_prof.calls;if(n<=0)break;filled+=n;}
        u64 elapsed=ticks_to_microsecs(gettime()-t);storage_prof.fill_us+=elapsed;burst_prof.recv_us+=elapsed;
        if(active){t=gettime();LWP_JoinThread(worker,NULL);active=0;elapsed=ticks_to_microsecs(gettime()-t);storage_prof.wait_us+=elapsed;burst_prof.drain_us+=elapsed;*done+=j.written;if(j.error){ok=0;break;}}
        if(n<0||stopping||*done+filled>FATMAX||(sizeof(off_t)<8&&*done+filled>INT32_MAX)){ok=0;break;}
        if(filled){
            ++burst_prof.windows;j.buf=buf;j.n=filled;j.written=0;j.error=0;
            turbo_rx_depth(low);++worker_prof.submitted;
            if(mode==2){t=gettime();active=LWP_CreateThread(&worker,burst_write,&j,NULL,32*1024,55)==0;worker_prof.dispatch_us+=ticks_to_microsecs(gettime()-t);if(active)++worker_prof.created;else ++worker_prof.fallback;}
            if(!active){t=gettime();burst_write(&j);burst_prof.drain_us+=ticks_to_microsecs(gettime()-t);*done+=j.written;if(j.error){ok=0;break;}}
            buf=buf==a?b:a;
        }
        if(n==0)break;
    }
    if(active){u64 t=gettime();LWP_JoinThread(worker,NULL);u64 elapsed=ticks_to_microsecs(gettime()-t);storage_prof.wait_us+=elapsed;burst_prof.drain_us+=elapsed;*done+=j.written;if(j.error)ok=0;}
    turbo_rx_depth(high);
    return ok&&!stopping;
}
/* Three-slot SPSC FIFO. One filesystem writer, two counting semaphores, and
 * a mutex for occupancy/error publication. The writer drains ownership even
 * after failure; a zero-length sentinel terminates it before fclose. */
static unsigned contention_active;
/* Writer-phase RX policy; only changes the desired receive depth. The ASIX
 * worker retains ownership of every pending buffer until its callback. */
static unsigned rxphase_active;
static struct {unsigned busy,idle,switches,target;} rxphase_prof;
static void rxphase_apply(bool busy){
    if(!rxphase_active)return;
    unsigned target=rxphase_active>=4?rxphase_active-1:(rxphase_active==1||(rxphase_active==2&&busy)||(rxphase_active==3&&!busy))?2:1;
    if(busy)++rxphase_prof.busy;else ++rxphase_prof.idle;
    if(target!=rxphase_prof.target){++rxphase_prof.switches;rxphase_prof.target=target;turbo_rx_depth(target);}
}

static struct {unsigned writer_waits,writer_slow,receiver_waits,receiver_slow;u64 writer_us,writer_max,receiver_us,receiver_max;} ring_contention;
struct ring_ctx {FILE *f;size_t window,batch,len[72];unsigned slots;sem_t free,ready;mutex_t lock;unsigned occupied,high,low,rx,adaptive;volatile int error;uint64_t written;};
static void ring_update(struct ring_ctx *r){
    unsigned target=r->occupied>=(r->slots*2+2)/3?r->low:r->high;
    if(!rxphase_active&&target!=r->rx){r->rx=target;++burst_prof.switches;turbo_rx_depth(target);}
    if(r->occupied>burst_prof.peak)burst_prof.peak=r->occupied;
}
static void *ring_writer(void *arg){
    struct ring_ctx *r=arg;unsigned i=0;
    for(;;){
        u64 tick=contention_active?gettime():0;
        LWP_SemWait(r->ready);size_t len=r->len[i];
        if(contention_active&&len){u64 us=ticks_to_microsecs(gettime()-tick);++ring_contention.writer_waits;ring_contention.writer_us+=us;if(us>ring_contention.writer_max)ring_contention.writer_max=us;if(us>=1000)++ring_contention.writer_slow;}
        if(!len){LWP_SemPost(r->free);break;}
        rxphase_apply(true);
        for(size_t pos=0;pos<len&&!r->error&&!stopping;){
            size_t n=len-pos;if(n>r->batch)n=r->batch;
            if(r->adaptive){
                LWP_MutexLock(r->lock);unsigned occupied=r->occupied;LWP_MutexUnlock(r->lock);
                turbo_adapt_sample(occupied);
            }
            struct write_job w={r->f,burst_buf+i*r->window+pos,n,0};write_behind(&w);
            if(w.error){r->error=1;break;}
            pos+=n;r->written+=n;
        }
        rxphase_apply(false);
        if(stopping)r->error=1;
        LWP_MutexLock(r->lock);--r->occupied;ring_update(r);LWP_MutexUnlock(r->lock);
        i=(i+1)%r->slots;LWP_SemPost(r->free);
    }
    return NULL;
}
static unsigned recv_batch_kib=0;
static unsigned fifo_kib=3072;
static struct {unsigned windows,slow500,slow1000;u64 first_us,rest_us,max_us;} uptrace;
static void upload_trace(u64 us){
    if(!uptrace.windows)uptrace.first_us=us;else uptrace.rest_us+=us;
    ++uptrace.windows;if(us>uptrace.max_us)uptrace.max_us=us;
    if(us>500000)++uptrace.slow500;
    if(us>1000000)++uptrace.slow1000;
}

static unsigned align_slot_kib,align_slots,align_batch_kib;
static int receive_ring(int d,FILE *f,uint64_t *done,size_t window,size_t batch,unsigned high,unsigned low,unsigned priority,bool align,unsigned adaptive){
    if(!burst_fits(window,3)||!window||!batch)return 0;
    unsigned slots=3;
    if(fifo_kib&&fifo_kib*1024u<=window){size_t arena=window*3;window=fifo_kib*1024u;slots=arena/window;if(slots<3||slots>72||window<batch)return 0;}
    /* Keep the original number of FIFO slots; align each slot to complete writes. */
    if(align){window=(window/batch)*batch;if(window<batch)return 0;}
    align_slot_kib=window/1024u;align_slots=slots;align_batch_kib=batch/1024u;
    struct ring_ctx r={.f=f,.window=window,.batch=batch,.slots=slots,.high=high,.low=low,.rx=high,.adaptive=adaptive};lwp_t worker;
    if(LWP_SemInit(&r.free,slots,slots)!=0)return 0;
    if(LWP_SemInit(&r.ready,0,slots)!=0){LWP_SemDestroy(r.free);return 0;}
    if(LWP_MutexInit(&r.lock,false)!=0){LWP_SemDestroy(r.free);LWP_SemDestroy(r.ready);return 0;}
    if(LWP_CreateThread(&worker,ring_writer,&r,NULL,32*1024,priority)!=0){LWP_MutexDestroy(r.lock);LWP_SemDestroy(r.free);LWP_SemDestroy(r.ready);return 0;}
    worker_prof.created=1;worker_prof.persistent=1;last_mem2=1;last_priority=priority;
    burst_prof.mode=3;burst_prof.high=high;burst_prof.low=low;turbo_rx_depth(high);
    rxphase_apply(false);
    unsigned i=0;uint64_t received=*done;int ok=1,owned=0;
    while(!stopping&&!r.error){
        u64 t=gettime();LWP_SemWait(r.free);owned=1;
        u64 elapsed=ticks_to_microsecs(gettime()-t);storage_prof.wait_us+=elapsed;burst_prof.drain_us+=elapsed;
        if(contention_active){++ring_contention.receiver_waits;ring_contention.receiver_us+=elapsed;if(elapsed>ring_contention.receiver_max)ring_contention.receiver_max=elapsed;if(elapsed>=1000)++ring_contention.receiver_slow;}
        if(stopping||r.error){ok=0;break;}
        size_t filled=0;int n=1;t=gettime();
        while(filled<window&&!stopping&&!r.error){size_t limit=recv_batch_kib*1024u;size_t want=window-filled;if(limit&&want>limit)want=limit;n=wiieth_recv(d,burst_buf+i*window+filled,want,limit?0x02:0);++storage_prof.calls;if(n<=0)break;filled+=n;}
        elapsed=ticks_to_microsecs(gettime()-t);storage_prof.fill_us+=elapsed;burst_prof.recv_us+=elapsed;if(filled)upload_trace(elapsed);
        if(n<0||stopping||r.error||received+filled>FATMAX||(sizeof(off_t)<8&&received+filled>INT32_MAX)){ok=0;break;}
        if(filled){
            r.len[i]=filled;received+=filled;++burst_prof.windows;++worker_prof.submitted;
            LWP_MutexLock(r.lock);++r.occupied;ring_update(&r);LWP_MutexUnlock(r.lock);
            LWP_SemPost(r.ready);owned=0;i=(i+1)%slots;progress_update(received,false);
        }
        if(n==0)break;
    }
    // Preserve FIFO order; the sentinel occupies the next free slot.
    u64 t=gettime();if(!owned)LWP_SemWait(r.free);r.len[i]=0;LWP_SemPost(r.ready);LWP_JoinThread(worker,NULL);
    u64 elapsed=ticks_to_microsecs(gettime()-t);storage_prof.wait_us+=elapsed;burst_prof.drain_us+=elapsed;
    *done+=r.written;if(r.error||*done!=received)ok=0;
    LWP_MutexDestroy(r.lock);LWP_SemDestroy(r.free);LWP_SemDestroy(r.ready);turbo_rx_depth(high);
    return ok&&!stopping;
}
static int reply(int s,int code,const char *fmt,...) {
    char b[1024];int n=snprintf(b,sizeof b,"%d ",code);
    va_list ap;va_start(ap,fmt);int m=vsnprintf(b+n,sizeof b-n-3,fmt,ap);va_end(ap);
    if(m<0)return -1;
    n+=m;
    if(n>(int)sizeof b-3)n=sizeof b-3;
    b[n++]='\r';b[n++]='\n';return sendall(s,b,n);
}
static int listen_on(int port) {
    struct sockaddr_in a;memset(&a,0,sizeof a);a.sin_family=AF_INET;a.sin_port=htons(port);a.sin_addr.s_addr=INADDR_ANY;
    int s=wiieth_socket(AF_INET,SOCK_STREAM,0);
    if(s<0)return -1;
    if(wiieth_bind(s,&a,sizeof a)<0||wiieth_listen(s,2)<0||wiieth_set_nonblock(s,1)<0){closefd(&s);return -1;}
    return s;
}
/* The data connection usually arrives within a few ms, so look often at first. The old fixed 50 ms sleep was
 * nearly all of the time a small file took (measured Dec 29, 2026). */
static bool small_fast=true;
static int accept_wait(int ls,unsigned int peer,int ms) {
    int nap=50;
    for(int t=0;!stopping && (ms<0||t<ms);t+=nap) {
        nap=!small_fast?50:ms<0?10:t<250?1:10;
        struct sockaddr_in a;unsigned int alen=sizeof a;memset(&a,0,sizeof a);
        int s=wiieth_accept(ls,&a,&alen);
        if(s>=0) {
            if(!allow_peer(a.sin_addr.s_addr)||(peer && a.sin_addr.s_addr!=peer)){closefd(&s);continue;}
            if(!peer)turbo_last_peer=a.sin_addr.s_addr;
            wiieth_set_nonblock(s,0);wiieth_set_timeout(s,1500,5000);
            if(!peer)wiieth_set_keepalive(s,20,5,4); /* one client at a time: let go of a PC that vanished within 40 s */
            if(small_fast)wiieth_set_nodelay(s,1); /* do not hold back a last partial packet */
            return s;
        }
        if(s!=-EAGAIN&&s!=-EWOULDBLOCK) return -1;
        usleep(nap*1000);
    }
    return -1;
}
// Canonical FTP virtual paths; only mounted FAT filesystems are accessible.
static int resolve(const char *cwd,const char *arg,char *out) {
    char temp[PATHLEN*2];int n=snprintf(temp,sizeof temp,"%s%s%s",arg[0]=='/'?"":cwd,arg[0]=='/'?"":"/",arg);
    if(n<0||n>=(int)sizeof temp)return -1;
    strcpy(out,"/");char *save=NULL;
    for(char *p=strtok_r(temp,"/",&save);p;p=strtok_r(NULL,"/",&save)){
        if(!strcmp(p,"."))continue;
        if(!strcmp(p,"..")){char *last=strrchr(out,'/');if(last==out)out[1]=0;else *last=0;continue;}
        size_t len=strlen(p);
        if(!len||len>255||p[len-1]==' '||p[len-1]=='.'||strpbrk(p,"\\:\r\n\"*?<>|"))return -1;
        for(size_t i=0;i<len;i++)if((unsigned char)p[i]<32)return -1;
        if(strlen(out)+len+2>=PATHLEN)return -1;
        if(strcmp(out,"/"))strcat(out,"/");
        strcat(out,p);
    }
    return 0;
}
static int physical(const char *v,char *p) {
    if(!strncmp(v,"/sd",3)&&(v[3]==0||v[3]=='/')&&sd_ok)
        return snprintf(p,PATHLEN,"sd:/%s",v[3]?v+4:"")<PATHLEN?0:-1;
    if(!strncmp(v,"/usb1",5)&&(v[5]==0||v[5]=='/')&&usb_ok)
        return snprintf(p,PATHLEN,"usb:/%s",v[5]?v+6:"")<PATHLEN?0:-1;
    return -1;
}
static int protected_path(const char *v){return !strcmp(v,"/")||!strcmp(v,"/sd")||!strcmp(v,"/usb1");}
/* Where the time of the last transfer went. */
static struct {u64 mark;unsigned accept,open,move,finish,space;} stage;
static unsigned stage_lap(void){u64 t=gettime();unsigned us=(unsigned)ticks_to_microsecs(t-stage.mark);stage.mark=t;return us;}
static int open_data(int c,int *pasv,unsigned int peer) {
    if(*pasv<0){reply(c,425,"Use PASV first");return -1;}
    if(reply(c,150,"Opening binary data connection")<0){closefd(pasv);return -1;}
    int d=accept_wait(*pasv,peer,10000);closefd(pasv);
    if(d<0)reply(c,425,"Data connection failed");
    else wiieth_set_timeout(d,15000,15000);
    return d;
}
static int listing_line(int d,const char *name,int dir,uint64_t size,time_t t,int shortlist) {
    char b[1024],dt[64]="Jan 01 00:00";struct tm *tm=localtime(&t);
    if(tm)strftime(dt,sizeof dt,"%b %d %H:%M",tm);
    int n=shortlist?snprintf(b,sizeof b,"%s\r\n",name):snprintf(b,sizeof b,"%crwxr-xr-x 1 wii wii %" PRIu64 " %s %s\r\n",dir?'d':'-',size,dt,name);
    return n<0||n>=(int)sizeof b?-1:sendall(d,b,n);
}
static int list_dir(int d,const char *v,int shortlist) {
    if(!strcmp(v,"/")){
        if(sd_ok&&listing_line(d,"sd",1,0,0,shortlist)<0)return -1;
        if(usb_ok&&listing_line(d,"usb1",1,0,0,shortlist)<0)return -1;
        return 0;
    }
    char p[PATHLEN];if(physical(v,p)<0)return -1;
    struct stat st;if(stat(p,&st)<0)return -1;
    if(!S_ISDIR(st.st_mode))return listing_line(d,strrchr(v,'/')+1,0,st.st_size,st.st_mtime,shortlist);
    DIR *dir=opendir(p);if(!dir)return -1;
    struct dirent *e;int rc=0;
    while(!stopping&&(e=readdir(dir))){
        if(!strcmp(e->d_name,".")||!strcmp(e->d_name,"..")||strpbrk(e->d_name,"\r\n"))continue;
        char q[PATHLEN];int n=snprintf(q,sizeof q,"%s/%s",p,e->d_name);
        if(n<0||n>=(int)sizeof q||stat(q,&st)<0){rc=-1;break;}
        if(listing_line(d,e->d_name,S_ISDIR(st.st_mode),st.st_size,st.st_mtime,shortlist)<0){rc=-1;break;}
    }
    closedir(dir);return stopping?-1:rc;
}
static int get_line(int c,char *line,size_t max) {
    size_t n=0;int overflow=0;
    while(!stopping){
        char x;int r=wiieth_recv(c,&x,1,0);
        if(r==-EAGAIN||r==-EWOULDBLOCK||r==-ETIMEDOUT)continue;
        if(r<=0)return -1;
        if(x=='\n'){line[n]=0;return overflow?-2:0;}
        if(x=='\r')continue;
        if(!x||n+1>=max)overflow=1;else line[n++]=x;
    }
    return -1;
}
extern void turbo_rx_depth(int);
extern void turbo_rx_diag(char *,int);
extern void turbo_rx_bulk_set(unsigned);
extern void turbo_readbulk_set(unsigned);
extern unsigned turbo_readbulk_get(void);
extern void turbo_read_dma_begin(void);
extern void turbo_read_dma_end(void);
extern void turbo_read_dma_diag(char *,int);
extern void turbo_read_align_diag(char *,int);
extern void turbo_pause_diag(char *,int);
extern void turbo_nudge(int),turbo_nudge_diag(char *,int);
extern void turbo_link_poll(int),turbo_link_poll_diag(char *,int);
extern int turbo_phy_off(int),turbo_tx_pause(int);extern unsigned turbo_link_restarts(void);
extern void turbo_rxpipe_set(unsigned);
extern void turbo_rxpipe_diag(char *,int);
extern int turbo_rx_priority(int);
extern int turbo_tx_priority(int);
extern void turbo_rx_core_batch(unsigned);
extern int turbo_rx_recover(void);
extern void turbo_rx_recover_diag(char *,int);
extern void turbo_rx_core_diag(char *,int);
extern void turbo_tx_direct(unsigned);
extern void turbo_tx_direct_diag(char *,int);
extern void turbo_usb_profile(char *,int);
extern void turbo_net_diag(char *,int);
extern void asix_queue_stats(char *,int);
extern void turbo_netlab_tx(unsigned,unsigned);
extern void turbo_netlab_txdiag(char *,int);
extern void turbo_netlab_wnd(unsigned);
extern void turbo_netlab_wnddiag(char *,int);
static void client(int c,unsigned int peer) {
    char cwd[PATHLEN]="/",line[1024],v[PATHLEN],p[PATHLEN],rename_from[PATHLEN]="";
    usb_write_batch=USB_WRITE_BATCH; // tuning is scoped to this FTP session
    retr_chunk_mib=5;retr_priority=58;turbo_readbulk_set(16384);
    unsigned retr_bulk_bytes=65024;retr_align_units=0;retr_align_active_bytes=0;
    int write_rx_depth=3;int writer_mode=0;int memory_mode=0;unsigned priority=55;unsigned queue_depth=1;unsigned burst_mode=0;size_t burst_window=768*1024;unsigned burst_low=1;unsigned net_delay=0,net_limit=24,net_wnd=4;turbo_queue_set(1);
    unsigned ram_ack_delay=125;
    unsigned ram_rx_depth=1;
    unsigned hdd_ack_delay=0;
    unsigned hdd_rx_bulk=16;turbo_rx_bulk_set(16);
    unsigned hdd_queue=2,hdd_batch_kib=504,hdd_rolling=1,hdd_write_bulk=57344;turbo_rolling_set(0);turbo_writebulk_set(32768);
    unsigned hdd_pace_us=0;turbo_rolling_pace_set(0);
    unsigned hdd_adapt=0;turbo_adapt_set(0);
    unsigned contention=0;contention_active=0;turbo_contention_set(0);
    unsigned hdd_rxphase=2;bool rxphase_auto=true;rxphase_active=0;
    unsigned display=1;uint64_t expected_upload=0;
    int pasv=-1,logged=0,binary=1;uint64_t rest=0;reply(c,220,"Wii Turbo FTP " TURBO_VERSION "; LAN only");
    while(!stopping) {
        turbo_rx_depth(2);
        int l=get_line(c,line,sizeof line);if(l==-2){reply(c,500,"Line too long");continue;}if(l<0)break;
        char *arg=strchr(line,' ');if(arg){*arg++=0;while(*arg==' ')arg++;}else arg=line+strlen(line);
        for(char *x=line;*x;x++)*x=toupper((unsigned char)*x);
        if(!strcmp(line,"QUIT")){reply(c,221,"Bye");break;}
        if(!strcmp(line,"USER")){logged=0;reply(c,331,"Password required");continue;}
        if(!strcmp(line,"PASS")){logged=1;reply(c,230,"Local client accepted");continue;}
        if(!logged){reply(c,530,"Login first");continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"RAMLAB")){reply(c,200,"mode=%u usb_mounted=%d sd_mounted=%d ncd_open=%d active=%d saved=%d equal=%d close=%d",ram_lab,usb_ok,sd_ok,(int)ncd_open,(int)ncd_active,(int)ncd_saved,(int)ncd_equal,(int)ncd_close);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"USBTIME")){reply(c,200,"samples=%u changes=%u initial=%u count=%u other=%u eth=%u gone_s=%u back_s=%u original=%08x current=%08x list=%d",usb_samples,usb_changes,usb_initial,usb_count,usb_other,usb_eth,usb_gone_s,usb_back_s,usb_original_id,usb_current_id,(int)usb_list_rc);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"NCDHANDOFF")){reply(c,200,"mode=%d from=%u to=%u set=%d status=%d verified=%d restore_pending=%d",(int)ncd_used,ncd_from,ncd_to,(int)ncd_set,(int)ncd_set_status,(int)ncd_verify,ncd_restore_needed);continue;}
        if(ram_lab>=2&&!strcmp(line,"SITE")&&!strcmp(arg,"NCDREAD")){reply(c,200,"active=%d saved=%d equal=%d changed=%u/%u status=%d/%d ipc_free=%u/%u close=%d",(int)ncd_active,(int)ncd_saved,(int)ncd_equal,ncd_active_changed,ncd_saved_changed,(int)ncd_active_status,(int)ncd_saved_status,ncd_ipc_before,ncd_ipc_after,(int)ncd_close);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"USBOWNER")){char diag[160];asix_ownership_diag(diag,sizeof diag);reply(c,200,"%s",diag);continue;}
        if(ram_lab){
            bool allowed=(!strcmp(line,"STOR")&&(!strcmp(arg,"/ramtest-opt")||!strcmp(arg,"/ramtest")))||(!strcmp(line,"RETR")&&!strcmp(arg,"/ramtest"))||!strcmp(line,"PASV")||!strcmp(line,"EPSV")||!strcmp(line,"TYPE")||!strcmp(line,"NOOP")||!strcmp(line,"SYST")||!strcmp(line,"FEAT")||(!strcmp(line,"SITE")&&(!strcmp(arg,"RXDIAG")||!strcmp(arg,"UPLOADTRACE")));
            if(!allowed){reply(c,550,"RAM lab: storage and other commands disabled");continue;}
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"SDSPACE")){refresh_sd_space();if(dashboard_ready&&!ui_debug)dash_sd_space();if(sd_space_valid)reply(c,200,"free_bytes=%" PRIu64,sd_free_bytes);else reply(c,451,"SD free space unavailable");continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"SPACE")){if(dashboard_ready&&!ui_debug)dash_line(17,"  Checking USB free space...");refresh_space();if(dashboard_ready&&!ui_debug){dash_space();dash_line(17,"");}if(usb_space_valid)reply(c,200,"free_bytes=%" PRIu64,usb_free_bytes);else reply(c,451,"Free space unavailable");continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"DIRECTDMA")){char b[128];turbo_direct_diag(b,sizeof b);reply(c,200,"%s",b);continue;}
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"DIRECTDMA 0")||!strcmp(arg,"DIRECTDMA 1"))){turbo_direct_set(arg[10]=='1');char b[128];turbo_direct_diag(b,sizeof b);reply(c,200,"%s",b);continue;}

        if(!strcmp(line,"SITE")&&(!strcmp(arg,"RXRECOVER")||!strcmp(arg,"RXRECOVER RUN"))){
            int result=0;if(!strcmp(arg,"RXRECOVER RUN"))result=turbo_rx_recover();
            char diag[128];turbo_rx_recover_diag(diag,sizeof diag);
            reply(c,result<0?451:200,"result=%d %s",result,diag);continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"DISPLAY")||!strcmp(arg,"DISPLAY 0")||!strcmp(arg,"DISPLAY 1"))){
            if(arg[7]){display=arg[8]=='1';}reply(c,200,"on=%u session transfer display",display);continue;
        }
        if(!strcmp(line,"SITE")&&!strncmp(arg,"XSIZE ",6)){
            char *end;errno=0;uint64_t n=strtoull(arg+6,&end,10);
            if(!isdigit((unsigned char)arg[6])||*end||errno||n>FATMAX){expected_upload=0;reply(c,501,"XSIZE bytes (0 clears)");continue;}
            expected_upload=n;reply(c,200,"expected_bytes=%" PRIu64 " next STOR display only",n);continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"HDDRXPHASE")||!strncmp(arg,"HDDRXPHASE ",11))){
            unsigned mode;char extra;
            if(arg[10]){
                if(sscanf(arg+11,"%u %c",&mode,&extra)!=1||mode>5){reply(c,501,"HDDRXPHASE 0=fixed1 1=fixed2 2=busy2/idle1 3=busy1/idle2 4=fixed3 5=fixed4");continue;}
                hdd_rxphase=mode;rxphase_auto=false;
            }
            reply(c,200,"mode=%u session optimized USB uploads only",hdd_rxphase);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"RXPHASEPROFILE")){reply(c,200,"mode=%u busy=%u idle=%u switches=%u target=%u",hdd_rxphase,rxphase_prof.busy,rxphase_prof.idle,rxphase_prof.switches,rxphase_prof.target);continue;}
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"CONTENTION")||!strcmp(arg,"CONTENTION 0")||!strcmp(arg,"CONTENTION 1"))){
            if(arg[10])contention=arg[11]=='1';
            reply(c,200,"on=%u session optimized uploads only",contention);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"DMACONTENTION")){char diag[512];turbo_contention_diag(diag,sizeof diag);reply(c,200,"%s",diag);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"RINGCONTENTION")){reply(c,200,"writer_waits=%u writer_slow=%u writer_us=%" PRIu64 " writer_max_us=%" PRIu64 " receiver_waits=%u receiver_slow=%u receiver_us=%" PRIu64 " receiver_max_us=%" PRIu64,ring_contention.writer_waits,ring_contention.writer_slow,(uint64_t)ring_contention.writer_us,(uint64_t)ring_contention.writer_max,ring_contention.receiver_waits,ring_contention.receiver_slow,(uint64_t)ring_contention.receiver_us,(uint64_t)ring_contention.receiver_max);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"UPLOADTRACE")){
            reply(c,200,"windows=%u first_us=%" PRIu64 " rest_us=%" PRIu64 " max_us=%" PRIu64 " slow500=%u slow1000=%u",uptrace.windows,(uint64_t)uptrace.first_us,(uint64_t)uptrace.rest_us,(uint64_t)uptrace.max_us,uptrace.slow500,uptrace.slow1000);continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"HDDWBULK")||!strncmp(arg,"HDDWBULK ",9))){
            if(arg[8]){
                unsigned k;char extra;
                if(!strcmp(arg+9,"63.5"))hdd_write_bulk=65024;
                else if(sscanf(arg+9,"%u %c",&k,&extra)==1&&(k==32||k==48||k==56||k==58||k==60||k==62))hdd_write_bulk=k*1024u;
                else{reply(c,501,"HDDWBULK 32/48/56/58/60/62/63.5 KiB");continue;}
            }
            reply(c,200,"write_bulk_kib=%u%s rolling USB uploads, session only",hdd_write_bulk/1024,hdd_write_bulk%1024?".5":"");continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"HDDADAPT")||!strncmp(arg,"HDDADAPT ",9))){
            unsigned mode;char extra;
            if(arg[8]){
                if(sscanf(arg+9,"%u %c",&mode,&extra)!=1||mode>2){reply(c,501,"HDDADAPT 0=fixed 1=depth1/2 2=depth2/3 (rolling queue 2 only)");continue;}
                hdd_adapt=mode;
            }
            reply(c,200,"mode=%u rolling USB adaptive storage, session only",hdd_adapt);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"ADAPTPROFILE")){char diag[256];turbo_adapt_diag(diag,sizeof diag);reply(c,200,"mode=%u %s",hdd_adapt,diag);continue;}
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"HDDPACE")||!strncmp(arg,"HDDPACE ",8))){
            unsigned us;char extra;
            if(arg[7]){
                if(sscanf(arg+8,"%u %c",&us,&extra)!=1||(us!=0&&us!=10&&us!=25&&us!=50)){reply(c,501,"HDDPACE 0/10/25/50 us");continue;}
                hdd_pace_us=us;
            }
            reply(c,200,"pace_us=%u rolling USB refill, session only",hdd_pace_us);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"PACEPROFILE")){char diag[256];turbo_rolling_pace_diag(diag,sizeof diag);reply(c,200,"pace_us=%u %s",hdd_pace_us,diag);continue;}
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"HDDROLL")||!strcmp(arg,"HDDROLL 0")||!strcmp(arg,"HDDROLL 1"))){
            if(arg[7])hdd_rolling=arg[8]=='1';
            reply(c,200,"rolling=%u optimized USB upload queue 2/3, session only",hdd_rolling);continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"HDDWRITE")||!strncmp(arg,"HDDWRITE ",9))){
            unsigned q,k;char extra;
            if(arg[8]){
                if(sscanf(arg+9,"%u %u %c",&q,&k,&extra)!=2||q<1||q>3||(k!=464&&k!=480&&k!=496&&k!=504&&k!=508&&k!=512&&k!=522&&k!=768&&k!=1024)){reply(c,501,"HDDWRITE queue(1/2/3) batch_KiB(464/480/496/504/508/512/522/768/1024)");continue;}
                hdd_queue=q;hdd_batch_kib=k;
            }
            reply(c,200,"queue=%u batch_kib=%u optimized USB uploads, session only",hdd_queue,hdd_batch_kib);continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"HDDRXBULK")||!strncmp(arg,"HDDRXBULK ",10))){
            unsigned k;char extra;
            if(arg[9]){
                if(sscanf(arg+10,"%u %c",&k,&extra)!=1||(k!=8&&k!=12&&k!=16)){reply(c,501,"HDDRXBULK 8/12/16 KiB");continue;}
                hdd_rx_bulk=k;
            }
            reply(c,200,"rx_bulk_kib=%u optimized USB uploads, session only",hdd_rx_bulk);continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"HDDACK")||!strncmp(arg,"HDDACK ",7))){
            unsigned delay;char extra;
            if(arg[6]){
                if(sscanf(arg+7,"%u %c",&delay,&extra)!=1||(delay!=0&&delay!=50&&delay!=75&&delay!=100&&delay!=125&&delay!=150&&delay!=250&&delay!=500)){reply(c,501,"HDDACK 0/50/75/100/125/150/250/500 (optimized USB uploads, session only)");continue;}
                hdd_ack_delay=delay;
            }
            reply(c,200,"delay_us=%u optimized USB uploads, session only",hdd_ack_delay);continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"ACKLAB")||!strncmp(arg,"ACKLAB ",7))){
            unsigned delay;char extra;
            if(arg[6]){
                if(sscanf(arg+7,"%u %c",&delay,&extra)!=1||(delay!=0&&delay!=50&&delay!=125&&delay!=250&&delay!=500)){reply(c,501,"ACKLAB 0/50/125/250/500 (RAM test only)");continue;}
                ram_ack_delay=delay;
            }
            reply(c,200,"delay_us=%u RAM test only",ram_ack_delay);continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"RAMRX")||!strncmp(arg,"RAMRX ",6))){
            unsigned depth;char extra;
            if(arg[5]){
                if(sscanf(arg+6,"%u %c",&depth,&extra)!=1||depth<1||depth>4){reply(c,501,"RAMRX 1/2/3/4 (RAM test only)");continue;}
                ram_rx_depth=depth;
            }
            reply(c,200,"depth=%u RAM test only",ram_rx_depth);continue;
        }
        if(!strcmp(line,"STOR")&&!strcmp(arg,"/ramtest-opt")){
            if(!burst_fits(6144u*1024u,3)){reply(c,451,"MEM2 arena unavailable");continue;}
            turbo_rx_depth(ram_rx_depth);int d=open_data(c,&pasv,peer);if(d<0)continue;
            turbo_netlab_tx(ram_ack_delay,24);turbo_netlab_wnd(4);
            memset(&uptrace,0,sizeof uptrace);
            const size_t window=3u*1024u*1024u;size_t done=0;unsigned i=0;int ok=1,n=1;
            if(ram_lab)progress_begin(true,true,"RAM benchmark",0,0);
            while(!stopping&&n>0){
                size_t filled=0;u64 t=gettime();
                while(filled<window&&!stopping){
                    n=wiieth_recv(d,burst_buf+i*window+filled,window-filled,0);
                    if(n<=0)break;
                    filled+=(size_t)n;
                }
                if(filled)upload_trace(ticks_to_microsecs(gettime()-t));
                done+=filled;i=(i+1)%6;if(ram_lab)progress_update(done,false);
                if(n<0||done>256u*1024u*1024u){ok=0;break;}
            }
            closefd(&d);turbo_netlab_tx(0,24);turbo_netlab_wnd(4);
            if(ram_lab){progress_update(done,true);dash_line(10,"  RAM test: %s",ok&&!stopping?"COMPLETE":"FAILED");}
            reply(c,ok&&!stopping?226:426,"Optimized RAM test bytes=%u",(unsigned)done);continue;
        }
        if((!strcmp(line,"RETR")||!strcmp(line,"STOR"))&&!strcmp(arg,"/ramtest")){
            turbo_rx_depth(!strcmp(line,"STOR")?write_rx_depth:2);
            int d=open_data(c,&pasv,peer);if(d<0)continue;
            size_t done=0;int ok=1;
            if(!strcmp(line,"RETR")){
                memset(transfer_buf,0x5a,BUFSIZE);
                while(done<20*1024*1024&&!stopping){
                    size_t n=20*1024*1024-done;if(n>BUFSIZE)n=BUFSIZE;
                    if(sendall(d,transfer_buf,n)<0){ok=0;break;}done+=n;
                }
            }else{
                while(!stopping){
                    int n=wiieth_recv(d,transfer_buf,BUFSIZE,0);
                    if(n<=0){if(n<0)ok=0;break;}done+=n;
                    if(done>64*1024*1024){ok=0;break;}
                }
            }
            closefd(&d);reply(c,ok&&!stopping?226:426,"RAM test bytes=%u",(unsigned)done);continue;
        }
        if(!strcmp(line,"RETR")&&!strcmp(arg,"/ramtest-big")){
            /* 128 MiB from the same MEM2 buffers and 5 MiB sends as a real USB download. */
            const size_t chunk=5u*1024u*1024u;
            if(!burst_ready()||burst_bytes<3*chunk){reply(c,451,"MEM2 arena unavailable");continue;}
            memset(burst_buf,0x5a,3*chunk);
            int d=open_data(c,&pasv,peer);if(d<0)continue;
            size_t done=0,total=128u*1024u*1024u;int ok=1;unsigned i=0;
            turbo_txpipe_reset();cpu_reset();turbo_tx_depth(tx_pipe_depth);
            while(done<total&&!stopping){size_t n=total-done<chunk?total-done:chunk;if(sendall(d,burst_buf+i*chunk,n)<0){ok=0;break;}done+=n;i=(i+1)%3;}
            turbo_tx_depth(1);closefd(&d);reply(c,ok&&!stopping?226:426,"RAM test bytes=%u",(unsigned)done);continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"TXPIPE")||!strncmp(arg,"TXPIPE ",7))){
            if(arg[6]){if(strlen(arg)!=8||arg[7]<'1'||arg[7]>'3'){reply(c,501,"TXPIPE 1 (original), 2 or 3");continue;}tx_pipe_depth=arg[7]-'0';}
            char diag[320];turbo_txpipe_diag(diag,sizeof diag);reply(c,200,"set=%u %s",tx_pipe_depth,diag);continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"UPLAB")||!strncmp(arg,"UPLAB ",6))){
            /* USB uploads: Ethernet send depth, then drive write rate in KB/s (0 = original bursts). */
            unsigned t,r;char extra,d[96];
            if(arg[5]){if(sscanf(arg+6,"%u %u %c",&t,&r,&extra)!=2||t<1||t>3||(r&&(r<8000||r>30000))){reply(c,501,"UPLAB tx_depth(1-3) rate_kb(0 or 8000-30000)");continue;}up_tx_depth=t;up_rate=r;up_auto=false;}
            turbo_write_rate_diag(d,sizeof d);reply(c,200,"up_tx=%u up_rate=%u %s",up_tx_depth,up_rate,d);continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"READAHEAD")||!strcmp(arg,"READAHEAD 0")||!strcmp(arg,"READAHEAD 1"))){
            if(arg[9])ra_enable(arg[10]=='1');
            reply(c,200,"on=%d fills=%u hits=%u dropped=%u",ra_on,ra_fills,ra_hits,ra_drops);continue;
        }
        if(!strcmp(line,"SITE")&&!strncmp(arg,"FATSCAN ",8)){
            /* Read-only: 8 MiB of small sequential reads, like a free-space search. Returns time and checksum. */
            unsigned at;char extra;
            if(!usb_ok||sscanf(arg+8,"%u %c",&at,&extra)!=1||(uint64_t)at+16384>(uint64_t)traced.numberOfSectors||traced.bytesPerSector!=512){reply(c,501,"FATSCAN first_sector (USB, 512-byte sectors)");continue;}
            static u8 page[4096] ATTRIBUTE_ALIGN(32);uint32_t sum=2166136261u;bool ok=true;u64 t=gettime();
            for(unsigned i=0;i<2048&&ok&&!stopping;i++){ok=traced.readSectors(&traced,at+i*8u,8,page);const u32 *w=(const u32*)page;for(unsigned k=0;k<1024;k++)sum=(sum^w[k])*16777619u;}
            reply(c,ok?200:451,"ok=%d us=%u sum=%u",ok,(unsigned)ticks_to_microsecs(gettime()-t),(unsigned)sum);continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"CPU")||!strcmp(arg,"CPU 0")||!strcmp(arg,"CPU 1"))){
            if(arg[3]){
                static lwp_t meter=LWP_THREAD_NULL;
                if(arg[4]=='1'&&meter==LWP_THREAD_NULL&&LWP_CreateThread(&meter,cpu_meter,NULL,NULL,8*1024,1)!=0){meter=LWP_THREAD_NULL;reply(c,451,"CPU meter unavailable");continue;}
                cpu_reset();cpu_on=arg[4]=='1';
            }
            reply(c,200,"on=%d idle_us=%" PRIu64 " elapsed_us=%" PRIu64,cpu_on,(uint64_t)ticks_to_microsecs(cpu_idle),(uint64_t)ticks_to_microsecs(gettime()-cpu_since));continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"EHCI")){
            ehci_view v=ehci_look();
            reply(c,200,"ahb=%d sane=%d itc=%u fast=%d lab=%u usb_mounted=%d cmd=%08x sts=%08x",v.ahb,v.sane,EHCI_ITC(v.cmd),tick_fast,ram_lab,usb_ok,(unsigned)v.cmd,(unsigned)v.sts);continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"TXPAUSE 0")||!strcmp(arg,"TXPAUSE 1"))){pause_manual=true;int r=turbo_tx_pause(arg[8]=='1');reply(c,r<0?451:200,"result=%d",r);continue;}
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"SMALLFAST 0")||!strcmp(arg,"SMALLFAST 1"))){small_fast=arg[10]=='1';reply(c,200,"on=%d",small_fast);continue;}
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"LINKPOLL 0")||!strcmp(arg,"LINKPOLL 1"))){turbo_link_poll(arg[9]=='1');reply(c,200,"always=%c",arg[9]);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"LINKPOLL")){char d[128];turbo_link_poll_diag(d,sizeof d);reply(c,200,"%s",d);continue;}
        if(!strcmp(line,"SITE")&&!strncmp(arg,"NUDGE ",6)&&arg[6]>='0'&&arg[6]<='2'&&!arg[7]){turbo_nudge(arg[6]-'0');reply(c,200,"mode=%c",arg[6]);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"NUDGE")){char d[96];turbo_nudge_diag(d,sizeof d);reply(c,200,"%s",d);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"STAGES")){reply(c,200,"accept=%u open=%u move=%u finish=%u space=%u",stage.accept,stage.open,stage.move,stage.finish,stage.space);continue;}
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"LINKTEST 1")||!strcmp(arg,"LINKTEST 2"))){reply(c,200,"restarts=%u; Ethernet goes off in 0.3 s",turbo_link_restarts());usleep(300000);turbo_phy_off(arg[9]-'0');continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"LINKINFO")){reply(c,200,"restarts=%u address=%s",turbo_link_restarts(),fixed_result>0?"manual":"dhcp");continue;}
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"TICK 1")||!strcmp(arg,"TICK 2")||!strcmp(arg,"TICK 8"))){
            tick_manual=true;int r=tick_set(arg[5]-'0');reply(c,r?451:200,"result=%d itc=%u fast=%d",r,EHCI_ITC(ehci_look().cmd),tick_fast);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"USBRETRY")){char d[120];turbo_retry_diag(d,sizeof d);reply(c,200,"%s slowest_us=%u",d,usb_slowest_us);continue;}
#ifdef TURBO_FAULT
        if(!strcmp(line,"SITE")&&!strncmp(arg,"USBFAULT ",9)&&arg[9]=='1'&&!arg[10]){turbo_usb_fault(arg[9]-'0');reply(c,200,"armed=%c",arg[9]);continue;}
#endif
        if(!strcmp(line,"SITE")&&!strcmp(arg,"USBGEOM")){
            reply(c,200,"sectors=%" PRIu64 " sector_bytes=%u block_sectors=%u capacity_bytes=%" PRIu64,(uint64_t)traced.numberOfSectors,(unsigned)traced.bytesPerSector,(unsigned)traced.sectorsPerBlock,(uint64_t)traced.numberOfSectors*traced.bytesPerSector);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"NETLAB")){reply(c,200,"delay_us=%u limit=%u wnd_segments=%u (new USB queuelab files only)",net_delay,net_limit,net_wnd);continue;}
        if(!strcmp(line,"SITE")&&!strncmp(arg,"NETLAB ",7)){
            unsigned d,l,w;char extra;
            if(sscanf(arg+7,"%u %u %u %c",&d,&l,&w,&extra)!=3||(d!=0&&d!=125&&d!=250&&d!=500)||(l!=24&&l!=48&&l!=96)||(w!=4&&w!=8&&w!=16&&w!=32)){reply(c,501,"NETLAB delay_us(0/125/250/500) batch(24/48/96) wnd_segments(4/8/16/32)");continue;}
            net_delay=d;net_limit=l;net_wnd=w;reply(c,200,"delay_us=%u limit=%u wnd_segments=%u",d,l,w);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"NETLABPROFILE")){char tx[256],wnd[128];turbo_netlab_txdiag(tx,sizeof tx);turbo_netlab_wnddiag(wnd,sizeof wnd);reply(c,200,"%s %s",tx,wnd);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"FIFO")){reply(c,200,"FIFO slot KiB=%u (0=original)",fifo_kib);continue;}
        if(!strcmp(line,"SITE")&&!strncmp(arg,"FIFO ",5)){unsigned k;char extra;if(sscanf(arg+5,"%u %c",&k,&extra)!=1||(k!=0&&k!=256&&k!=512&&k!=1024&&k!=2048&&k!=3072)){reply(c,501,"FIFO 0/256/512/1024/2048/3072");continue;}fifo_kib=k;reply(c,200,"FIFO slot KiB=%u",k);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"BURST")){reply(c,200,"mode=%u window_kib=%u low=%u high=%u available=%u arena_kib=%u",burst_mode,(unsigned)(burst_window/1024),burst_low,write_rx_depth,(unsigned)burst_ready(),(unsigned)(burst_bytes/1024));continue;}
        if(!strcmp(line,"SITE")&&!strncmp(arg,"BURST ",6)){
            unsigned m,k,l;char extra;
            if(sscanf(arg+6,"%u %u %u %c",&m,&k,&l,&extra)!=3||m>3||(k!=384&&k!=768&&k!=1536&&k!=3072&&k!=6144)||l<1||l>4||(m&&!burst_fits(k*1024u,m))){reply(c,501,"BURST mode(0=pipeline,1=serial,2=overlap,3=ring) KiB(384/768/1536/3072/6144) lowRX(1-4); requires enough MEM2");continue;}
            burst_mode=m;burst_window=k*1024;burst_low=l;reply(c,200,"Burst mode=%u window_kib=%u low=%u",m,k,l);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"BURSTPROFILE")){reply(c,200,"mode=%u windows=%u high=%u low=%u peak=%u switches=%u recv_us=%" PRIu64 " drain_us=%" PRIu64,burst_prof.mode,burst_prof.windows,burst_prof.high,burst_prof.low,burst_prof.peak,burst_prof.switches,(uint64_t)burst_prof.recv_us,(uint64_t)burst_prof.drain_us);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"QUEUE")){reply(c,200,"requested=%u (depth 2/3 only for new USB queuelab files)",queue_depth);continue;}
        if(!strcmp(line,"SITE")&&!strncmp(arg,"QUEUE ",6)){
            if(!strcmp(arg+6,"1"))queue_depth=1;else if(!strcmp(arg+6,"2"))queue_depth=2;else if(!strcmp(arg+6,"3"))queue_depth=3;else{reply(c,501,"Allowed: 1,2,3");continue;}
            reply(c,200,"Storage data queue depth=%u",queue_depth);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"ALIGNPROFILE")){char diag[256];turbo_align_diag(diag,sizeof diag);reply(c,200,"batch_kib=%u slot_kib=%u slots=%u %s",align_batch_kib,align_slot_kib,align_slots,diag);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"QUEUEPROFILE")){char diag[512];turbo_queue_diag(diag,sizeof diag);reply(c,200,"%s",diag);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"PRIORITY")){reply(c,200,"requested=%u last=%u",priority,last_priority);continue;}
        if(!strcmp(line,"SITE")&&!strncmp(arg,"PRIORITY ",9)){
            if(!strcmp(arg+9,"45"))priority=45;else if(!strcmp(arg+9,"55"))priority=55;else if(!strcmp(arg+9,"65"))priority=65;else{reply(c,501,"Allowed: 45,55,65");continue;}
            reply(c,200,"Writer priority=%u (ring and USB ioslab uploads)",priority);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"IPCPROFILE")){char diag[640];turbo_ipc_diag(diag,sizeof diag);reply(c,200,"%s",diag);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"MEMORY")){reply(c,200,"requested=%s available=%u last_mem2=%u mem1=%p mem2=%p",memory_mode?"MEM2":"MEM1",(unsigned)mem2_ready(),last_mem2,(void*)transfer_buf,(void*)mem2_buf);continue;}
        if(!strcmp(line,"SITE")&&!strncmp(arg,"MEMORY ",7)){
            if(!strcmp(arg+7,"MEM1"))memory_mode=0;else if(!strcmp(arg+7,"MEM2")&&mem2_ready())memory_mode=1;else{reply(c,501,"Allowed: MEM1,MEM2 (if available)");continue;}
            reply(c,200,"Memory mode=%s (MEM2 only for new USB memorylab files)",memory_mode?"MEM2":"MEM1");continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"WRITER")){reply(c,200,"Writer mode=%s (persistent only for new USB workerlab files)",writer_mode?"persistent":"spawn");continue;}
        if(!strcmp(line,"SITE")&&!strncmp(arg,"WRITER ",7)){
            if(!strcmp(arg+7,"SPAWN"))writer_mode=0;else if(!strcmp(arg+7,"PERSISTENT"))writer_mode=1;else{reply(c,501,"Allowed: SPAWN,PERSISTENT");continue;}
            reply(c,200,"Writer mode=%s",writer_mode?"persistent":"spawn");continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"WORKERPROFILE")){reply(c,200,"persistent=%u created=%u submitted=%u fallback=%u dispatch_us=%" PRIu64,worker_prof.persistent,worker_prof.created,worker_prof.submitted,worker_prof.fallback,(uint64_t)worker_prof.dispatch_us);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"RXDEPTH")){reply(c,200,"FTP write RX depth=%d",write_rx_depth);continue;}
        if(!strcmp(line,"SITE")&&!strncmp(arg,"RXDEPTH ",8)){
            if(strlen(arg+8)==1&&arg[8]>='1'&&arg[8]<='4')write_rx_depth=arg[8]-'0';else{reply(c,501,"Allowed RX depths: 1,2,3,4");continue;}
            reply(c,200,"FTP write RX depth=%d",write_rx_depth);continue;
        }
        if(!strcmp(line,"SITE")&&!strncmp(arg,"LOCALBENCH ",11)){
            char id[33]={0},extra;unsigned kb=0,q=1;
            int fields=sscanf(arg+11,"%32s %u %u %c",id,&kb,&q,&extra);
            bool valid=fields>=1&&fields<=3&&strlen(id)==32;
            for(size_t i=0;valid&&i<32;i++)if(!isxdigit((unsigned char)id[i]))valid=false;
            if(fields>=2&&(kb!=96&&kb!=256&&kb!=512))valid=false;
            if(q<1||q>3)valid=false;
            if(!valid||!usb_ok){reply(c,501,"LOCALBENCH 32hex [96/256/512 KiB [queue 1/2/3]]");continue;}
            const size_t bytes=64u*1024u*1024u,batch=fields>=2?(size_t)kb*1024u:usb_write_batch;
            unsigned char *localbuf=transfer_buf;
            if(fields>=2){
                if(!burst_ready()||burst_bytes<batch){reply(c,451,"MEM2 arena unavailable");continue;}
                localbuf=burst_buf;
            }else if(batch>sizeof transfer_buf){reply(c,501,"Local buffer too small");continue;}
            char localpath[128];snprintf(localpath,sizeof localpath,"usb:/skynet-local-%s.tmp",id);
            int fd=open(localpath,O_WRONLY|O_CREAT|O_EXCL,0600);
            if(fd<0){reply(c,550,"Cannot create exclusive temporary benchmark");continue;}
            FILE *f=fdopen(fd,"wb");if(!f){close(fd);unlink(localpath);reply(c,550,"Cannot open benchmark stream");continue;}
            setvbuf(f,NULL,_IONBF,0);
            for(size_t i=0;i<batch;i++)localbuf[i]=(unsigned char)(i*73+(i>>8)*19+(i>>16)*7);
            memset(&storage_prof,0,sizeof storage_prof);memset(&fs_prof,0,sizeof fs_prof);turbo_bot_reset();turbo_queue_reset();turbo_queue_set(q);
            size_t done=0;int ok=1;u64 start=gettime();
            while(done<bytes&&!stopping){size_t n=bytes-done;if(n>batch)n=batch;struct write_job j={f,localbuf,n,0};write_behind(&j);if(j.error){ok=0;break;}done+=n;}
            u64 end=gettime();if(fflush(f)!=0)ok=0;if(fclose(f)!=0)ok=0;
            storage_prof.finish_us=ticks_to_microsecs(gettime()-end);turbo_queue_set(1);
            reply(c,ok&&done==bytes&&!stopping?200:451,"local_bytes=%u elapsed_us=%" PRIu64 " batch=%u mem2=%u queue=%u; RETR /usb1/skynet-local-%s.tmp for verification",(unsigned)done,(uint64_t)ticks_to_microsecs(gettime()-start),(unsigned)batch,localbuf==burst_buf,q,id);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"BOTPROFILE")){char diag[768];turbo_bot_diag(diag,sizeof diag);reply(c,200,"%s",diag);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"SLOWWRITE")){
            reply(c,200,"max_us=%u lba=%" PRIu64 " count=%" PRIu64 " before_bytes=%" PRIu64 " over50ms=%u over100ms=%u over500ms=%u",storage_prof.sector_max_us,(uint64_t)storage_prof.slow_lba,(uint64_t)storage_prof.slow_count,(uint64_t)storage_prof.slow_before_bytes,storage_prof.over50,storage_prof.over100,storage_prof.over500);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"RECVBATCH")){reply(c,200,"TCP receive batch=%u KiB (0=original; ring uploads only)",recv_batch_kib);continue;}
        if(!strcmp(line,"SITE")&&!strncmp(arg,"RECVBATCH ",10)){
            unsigned k;char extra;
            if(sscanf(arg+10,"%u %c",&k,&extra)!=1||(k!=0&&k!=8&&k!=16&&k!=32&&k!=64)){reply(c,501,"RECVBATCH 0/8/16/32/64");continue;}
            recv_batch_kib=k;reply(c,200,"TCP receive batch=%u KiB",k);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"WRITEBATCH")){reply(c,200,"USB write batch=%u KiB",(unsigned)(usb_write_batch/1024));continue;}
        if(!strcmp(line,"SITE")&&!strncmp(arg,"WRITEBATCH ",11)){
            char *end;long kb=strtol(arg+11,&end,10);
            if(*end||(kb!=32&&kb!=64&&kb!=96&&kb!=128&&kb!=192&&kb!=256)){reply(c,501,"Allowed KiB: 32,64,96,128,192,256");continue;}
            usb_write_batch=(size_t)kb*1024;reply(c,200,"USB write batch=%ld KiB",kb);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"FSPROFILE")){reply(c,200,"read_us=%llu reads=%u flush_us=%llu flushes=%u other_max_us=%llu approx_offset=%llu slow_read_us=%llu slow_write_us=%llu slow_flush_us=%llu slow_reads=%u slow_writes=%u slow_flushes=%u",(unsigned long long)fs_prof.read_us,fs_prof.reads,(unsigned long long)fs_prof.flush_us,fs_prof.flushes,(unsigned long long)fs_prof.other_max,(unsigned long long)fs_prof.offset,(unsigned long long)fs_prof.slow_read,(unsigned long long)fs_prof.slow_write,(unsigned long long)fs_prof.slow_flush,fs_prof.slow_reads,fs_prof.slow_writes,fs_prof.slow_flushes);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"STORPROFILE")){
            reply(c,200,"jobs=%u recv_calls=%u fill_us=%" PRIu64 " wait_us=%" PRIu64 " write_us=%" PRIu64 " write_max_us=%u sector_calls=%u sector_bytes=%" PRIu64 " sector_us=%" PRIu64 " sector_max_us=%u finish_us=%" PRIu64 " errors=%u",storage_prof.jobs,storage_prof.calls,(uint64_t)storage_prof.fill_us,(uint64_t)storage_prof.wait_us,(uint64_t)storage_prof.write_us,storage_prof.write_max_us,storage_prof.sector_calls,(uint64_t)storage_prof.sector_bytes,(uint64_t)storage_prof.sector_us,storage_prof.sector_max_us,(uint64_t)storage_prof.finish_us,storage_prof.errors);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"NETDIAG")){char diag[640];turbo_net_diag(diag,sizeof diag);reply(c,200,"%s",diag);continue;}
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"READBULK")||!strncmp(arg,"READBULK ",9))){
            unsigned k;char extra;
            if(arg[8]){
                if(!strcmp(arg+9,"63.5"))retr_bulk_bytes=65024;
                else if(sscanf(arg+9,"%u %c",&k,&extra)==1&&(k==16||k==32||k==48||k==56||k==58||k==60||k==62))retr_bulk_bytes=k*1024u;
                else{reply(c,501,"READBULK 16/32/48/56/58/60/62/63.5 KiB");continue;}
            }
            reply(c,200,"read_bulk_kib=%u%s SCSI READ only (USB RETR)",retr_bulk_bytes/1024,retr_bulk_bytes%1024?".5":"");continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"READALIGN")||!strncmp(arg,"READALIGN ",10))){
            unsigned units;char extra;
            if(arg[9]){
                if(sscanf(arg+10,"%u %c",&units,&extra)!=1||(units!=0&&units!=64&&units!=80&&units!=81&&units!=96)||(units&&(!burst_ready()||(size_t)units*retr_bulk_bytes>burst_bytes/3))){reply(c,501,"READALIGN 0/64/80/81/96 DMA units, requires three MEM2 buffers");continue;}
                retr_align_units=units;
            }
            reply(c,200,"units=%u requested_bytes=%u session USB RETR only (0=READLAB MiB)",retr_align_units,retr_align_units*retr_bulk_bytes);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"READALIGNPROFILE")){char diag[256];turbo_read_align_diag(diag,sizeof diag);reply(c,200,"capacity=%u %s",retr_capacity,diag);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"READDMAPROFILE")){char diag[256];turbo_read_dma_diag(diag,sizeof diag);reply(c,200,"%s",diag);continue;}
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"READLAB")||!strncmp(arg,"READLAB ",8))){
            unsigned m,p;char extra;
            if(arg[7]){
                if(sscanf(arg+8,"%u %u %c",&m,&p,&extra)!=2||(m<2||m>6)||(p!=50&&p!=55&&p!=58)||!burst_ready()||(size_t)m*1024u*1024u>burst_bytes/3){reply(c,501,"READLAB MiB(2/3/4/5/6) priority(50/55/58), requires 3 buffers in MEM2");continue;}
                retr_chunk_mib=m;retr_priority=p;
            }
            reply(c,200,"chunk_mib=%u priority=%u arena_mib=%u",retr_chunk_mib,retr_priority,(unsigned)(burst_bytes/1048576u));continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"READPROFILE")){
            reply(c,200,"reads=%u read_us=%" PRIu64 " read_max_us=%" PRIu64 " chunk_mib=%u priority=%u",retr_reads,(uint64_t)retr_read_us,(uint64_t)retr_read_max,retr_chunk_mib,retr_priority);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"RETRPROFILE")){reply(c,200,"capacity=%u jobs=%u send_us=%" PRIu64 " wait_us=%" PRIu64,retr_capacity,retr_jobs,(uint64_t)retr_send_us,(uint64_t)retr_wait_us);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"TXDIAG")){char diag[256];asix_queue_stats(diag,sizeof diag);reply(c,200,"%s",diag);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"USBPROFILE")){char diag[256];turbo_usb_profile(diag,sizeof diag);reply(c,200,"%s",diag);continue;}
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"RXPRIORITY")||!strncmp(arg,"RXPRIORITY ",11))){
            int p=-1;char extra;
            if(arg[10]&&(sscanf(arg+11,"%d %c",&p,&extra)!=1||(p!=52&&p!=56&&p!=60&&p!=64))){reply(c,501,"RXPRIORITY 52/56/60/64");continue;}
            int actual=turbo_rx_priority(p);reply(c,actual<0?451:200,"RX thread priority=%d",actual);continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"TXPRIORITY")||!strncmp(arg,"TXPRIORITY ",11))){
            int p=-1;char extra;
            if(arg[10]&&(sscanf(arg+11,"%d %c",&p,&extra)!=1||(p!=55&&p!=58&&p!=61&&p!=64))){reply(c,501,"TXPRIORITY 55/58/61/64");continue;}
            int actual=turbo_tx_priority(p);reply(c,actual<0?451:200,"TX thread priority=%d",actual);continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"RXCORE")||!strncmp(arg,"RXCORE ",7))){
            unsigned n;char extra;
            if(arg[6]){
                if(sscanf(arg+7,"%u %c",&n,&extra)!=1||(n!=1&&n!=2&&n!=4&&n!=8&&n!=16&&n!=32)){reply(c,501,"RXCORE 1/2/4/8/16/32");continue;}
                turbo_rx_core_batch(n);
            }
            char diag[128];turbo_rx_core_diag(diag,sizeof diag);reply(c,200,"%s",diag);continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"TXDIRECT")||!strncmp(arg,"TXDIRECT ",9))){
            unsigned n;char extra;
            if(arg[8]){
                if(sscanf(arg+9,"%u %c",&n,&extra)!=1||n>2){reply(c,501,"TXDIRECT 0/1/2");continue;}
                turbo_tx_direct(n);
            }
            char diag[128];turbo_tx_direct_diag(diag,sizeof diag);reply(c,200,"%s",diag);continue;
        }
        if(!strcmp(line,"SITE")&&(!strcmp(arg,"RXPIPE")||!strcmp(arg,"RXPIPE 0")||!strcmp(arg,"RXPIPE 1"))){
            if(arg[6])turbo_rxpipe_set(arg[7]=='1');
            char diag[384];turbo_rxpipe_diag(diag,sizeof diag);reply(c,200,"%s",diag);continue;
        }
        if(!strcmp(line,"SITE")&&!strcmp(arg,"PAUSEINFO")){char diag[256];turbo_pause_diag(diag,sizeof diag);reply(c,200,"%s",diag);continue;}
        if(!strcmp(line,"SITE")&&!strcmp(arg,"RXDIAG")){char diag[256];turbo_rx_diag(diag,sizeof diag);reply(c,200,"%s",diag);continue;}
        if(!strcmp(line,"SYST")){reply(c,215,"UNIX Type: L8");continue;}
        if(!strcmp(line,"FEAT")){const char *f="211-Features\r\n SIZE\r\n REST STREAM\r\n EPSV\r\n UTF8\r\n211 End\r\n";sendall(c,f,strlen(f));continue;}
        if(!strcmp(line,"OPTS")&&!strcasecmp(arg,"UTF8 ON")){reply(c,200,"UTF8 on");continue;}
        if(!strcmp(line,"NOOP")){reply(c,200,"OK");continue;}
        if(!strcmp(line,"TYPE")){binary=!strcasecmp(arg,"I")||!strcasecmp(arg,"L 8");reply(c,200,"Type set");continue;}
        if(!strcmp(line,"MODE")&&!strcasecmp(arg,"S")){reply(c,200,"Stream");continue;}
        if(!strcmp(line,"STRU")&&!strcasecmp(arg,"F")){reply(c,200,"File");continue;}
        if(!strcmp(line,"PWD")){reply(c,257,"\"%s\"",cwd);continue;}
        if(!strcmp(line,"REST")){char *end;errno=0;unsigned long long x=strtoull(arg,&end,10);
            if(!isdigit((unsigned char)arg[0])||*end||errno||x>FATMAX){rest=0;reply(c,501,"Invalid offset");}else{rest=x;reply(c,350,"Restart at %" PRIu64,rest);}continue;}
        if(!strcmp(line,"PASV")||!strcmp(line,"EPSV")){
            closefd(&pasv);
            for(int i=0;i<16&&pasv<0;i++){passive_port=50000+(passive_port-50000+1)%16;pasv=listen_on(passive_port);}
            if(pasv<0){reply(c,425,"Cannot listen");continue;}
            if(!strcmp(line,"EPSV"))reply(c,229,"Entering Extended Passive Mode (|||%u|)",passive_port);
            else reply(c,227,"Entering Passive Mode (%u,%u,%u,%u,%u,%u)",ip>>24,(ip>>16)&255,(ip>>8)&255,ip&255,passive_port/256,passive_port%256);
            continue;
        }
        if(!strcmp(line,"ABOR")){closefd(&pasv);rest=0;reply(c,226,"Abort acknowledged");continue;}
        if(!strcmp(line,"CDUP"))arg="..";
        if((!strcmp(line,"LIST")||!strcmp(line,"NLST"))&&arg[0]=='-')arg="";
        if(resolve(cwd,arg,v)<0){reply(c,550,"Invalid path");continue;}
        int phys=physical(v,p);struct stat st;
        int exists=phys==0&&stat(p,&st)==0;
        if(!strcmp(line,"CWD")||!strcmp(line,"CDUP")){
            if(!strcmp(v,"/")||(exists&&S_ISDIR(st.st_mode))){strcpy(cwd,v);reply(c,250,"Directory changed");}else reply(c,550,"Directory unavailable");continue;}
        if(!strcmp(line,"LIST")||!strcmp(line,"NLST")){
            int d=open_data(c,&pasv,peer);if(d<0)continue;int r=list_dir(d,v,!strcmp(line,"NLST"));closefd(&d);reply(c,r?451:226,r?"Listing failed":"Listing complete");continue;}
        if(phys<0||protected_path(v)){reply(c,550,"Volume or path unavailable");continue;}
        if(!strcmp(line,"SIZE")){if(exists&&S_ISREG(st.st_mode))reply(c,213,"%" PRIu64,(uint64_t)st.st_size);else reply(c,550,"File unavailable");continue;}
        if(!strcmp(line,"MKD")){int ok=mkdir(p,0777)==0;if(ok)reply(c,257,"\"%s\" created",v);else reply(c,550,"Cannot create");if(ok)refresh_dashboard_space(v);continue;}
        if(!strcmp(line,"RMD")){int ok=rmdir(p)==0;reply(c,ok?250:550,"Remove directory");if(ok)refresh_dashboard_space(v);continue;}
        if(!strcmp(line,"DELE")){int ok=exists&&S_ISREG(st.st_mode)&&unlink(p)==0;reply(c,ok?250:550,"Remove file");if(ok)refresh_dashboard_space(v);continue;}
        if(!strcmp(line,"RNFR")){rename_from[0]=0;if(exists){strcpy(rename_from,p);reply(c,350,"Ready for RNTO");}else reply(c,550,"Source unavailable");continue;}
        if(!strcmp(line,"RNTO")){int ok=rename_from[0]&&!exists&&rename(rename_from,p)==0;rename_from[0]=0;reply(c,ok?250:550,ok?"Renamed":"Rename failed or destination exists");if(ok)refresh_dashboard_space(v);continue;}
        if(!strcmp(line,"RETR")||!strcmp(line,"STOR")){
            int writing=!strcmp(line,"STOR");uint64_t offset=rest;rest=0;
            uint64_t expected=writing?expected_upload:(exists?(uint64_t)st.st_size:0);if(writing)expected_upload=0;
            if(!binary){reply(c,504,"Use binary TYPE I");continue;}
            if(!writing&&(!exists||!S_ISREG(st.st_mode)||st.st_size<0||offset>(uint64_t)st.st_size)){reply(c,550,"File or offset unavailable");continue;}
            if(writing&&exists&&!S_ISREG(st.st_mode)){reply(c,550,"Not a file");continue;}
            if(writing&&exists&&!offset){reply(c,550,"Refusing overwrite; use a new filename or REST at existing length");continue;}
            if(writing&&offset&&(!exists||(uint64_t)st.st_size!=offset)){reply(c,550,"Resume requires exact existing file length");continue;}
            if(offset>(uint64_t)INT64_MAX||(sizeof(off_t)<8&&offset>INT32_MAX)){reply(c,551,"Offset exceeds build limit");continue;}
            bool qlab=writing&&!strncmp(v,"/usb1/skynet-queuelab-",22)&&strlen(v)==58&&!strcmp(v+strlen(v)-4,".tmp")&&!offset&&!exists;
            for(size_t i=22;qlab&&i<54;i++)if(!isxdigit((unsigned char)v[i]))qlab=false;
            bool optimized=writing&&!offset&&!exists&&!strncmp(v,"/usb1/",6)&&strncmp(v,"/usb1/skynet-",13)!=0&&burst_fits(6144u*1024u,3);
            tick_for(!strncmp(v,"/usb1/",6));
            if(writing&&!pause_manual)turbo_tx_pause(!(optimized&&tick_fast));
            if(rxphase_auto)hdd_rxphase=tick_fast?1:2;
            if(up_auto)up_rate=tick_fast?0:18000;
            turbo_rx_depth(optimized?hdd_rxphase>=4?(int)hdd_rxphase-1:(hdd_rxphase==1||hdd_rxphase==3?2:1):writing?(qlab||write_rx_depth==2?write_rx_depth:3):2);
            stage.mark=gettime();int d=open_data(c,&pasv,peer);if(d<0)continue;
            stage.accept=stage_lap();
            if(writing){memset(&rxphase_prof,0,sizeof rxphase_prof);memset(&ring_contention,0,sizeof ring_contention);memset(&uptrace,0,sizeof uptrace);last_mem2=0;memset(&storage_prof,0,sizeof storage_prof);memset(&fs_prof,0,sizeof fs_prof);memset(&worker_prof,0,sizeof worker_prof);turbo_bot_reset();turbo_queue_reset();memset(&burst_prof,0,sizeof burst_prof);}
            cpu_reset();
            FILE *f=fopen(p,writing?(offset?"ab":"wb"):"rb");
            if(!f){closefd(&d);reply(c,550,"Open failed");continue;}
            setvbuf(f,NULL,_IONBF,0);stage.open=stage_lap();
            const size_t block=!strncmp(v,"/usb1/",6)?USB_BLOCK:BUFSIZE;
            size_t filled=0;
            int ok=1;uint64_t done=offset;
            progress_begin(display,writing,v,offset,expected);
            if(!writing&&offset&&fseeko(f,(off_t)offset,SEEK_SET)!=0)ok=0;
            if(!writing&&ok){
                /* Only accelerate USB file download reads. Keep the tested
                   16 KiB driver baseline for uploads and filesystem metadata. */
                if(!strncmp(v,"/usb1/",6)){turbo_readbulk_set(retr_bulk_bytes);turbo_read_dma_begin();retr_align_active_bytes=retr_align_units*retr_bulk_bytes;}
                turbo_txpipe_reset();turbo_tx_depth(tx_pipe_depth);
                ok=send_file_pipeline(d,f,&done);
                turbo_tx_depth(1);
                retr_align_active_bytes=0;turbo_read_dma_end();turbo_readbulk_set(16384);
            }
            if(writing&&ok){
                bool lab=!strncmp(v,"/usb1/skynet-workerlab-",23)&&strlen(v)==59&&!strcmp(v+strlen(v)-4,".tmp")&&!offset&&!exists;
                for(size_t i=23;lab&&i<55;i++)if(!isxdigit((unsigned char)v[i]))lab=false;
                bool memlab=!strncmp(v,"/usb1/skynet-memorylab-",23)&&strlen(v)==59&&!strcmp(v+strlen(v)-4,".tmp")&&!offset&&!exists;
                for(size_t i=23;memlab&&i<55;i++)if(!isxdigit((unsigned char)v[i]))memlab=false;
                bool ioslab=!strncmp(v,"/usb1/skynet-ioslab-",20)&&strlen(v)==56&&!strcmp(v+strlen(v)-4,".tmp")&&!offset&&!exists;
                for(size_t i=20;ioslab&&i<52;i++)if(!isxdigit((unsigned char)v[i]))ioslab=false;
                turbo_queue_set(optimized?hdd_queue:qlab?queue_depth:1);
                if(qlab){turbo_netlab_tx(net_delay,net_limit);turbo_netlab_wnd(net_wnd);}
                if(optimized){rxphase_active=hdd_rxphase;contention_active=contention;turbo_contention_set(contention);turbo_writebulk_set(hdd_write_bulk);turbo_rolling_set(hdd_rolling);turbo_rolling_pace_set(hdd_pace_us);unsigned adaptive=(hdd_queue==2&&hdd_rolling)?hdd_adapt:0;turbo_adapt_set(adaptive);turbo_rx_bulk_set(hdd_rx_bulk);turbo_netlab_tx(hdd_ack_delay,24);turbo_netlab_wnd(4);turbo_tx_depth(up_tx_depth);turbo_write_rate_set(up_rate);ok=receive_ring(d,f,&done,6144u*1024u,hdd_batch_kib*1024u,1,1,priority,true,adaptive);turbo_write_rate_set(0);turbo_tx_depth(1);rxphase_active=0;contention_active=0;turbo_contention_set(0);turbo_rx_bulk_set(16);turbo_adapt_set(0);turbo_rolling_pace_set(0);turbo_rolling_set(0);turbo_writebulk_set(32768);}
                else if(qlab&&burst_mode==3)ok=receive_ring(d,f,&done,burst_window,usb_write_batch,write_rx_depth,burst_low,priority,false,0);
                else if(qlab&&burst_mode)ok=receive_burst(d,f,&done,burst_window,usb_write_batch,burst_mode,write_rx_depth,burst_low);
                /* The same small processor serves the SD card and the network adapter, and every receive holds up the card
                   (about 0.35 ms). One waiting receive carries 12 KB instead of 6, and the card likes 3 MiB writes:
                   11.5 MB/s instead of 8.5 (Dec 29, 2026). */
                else if(!strncmp(v,"/sd/",4)&&burst_fits(6144u*1024u,3)){rxphase_active=0;contention_active=0;ok=receive_ring(d,f,&done,6144u*1024u,3072u*1024u,1,1,55,true,0);turbo_rx_depth(2);}
                else ok=receive_file_pipeline(d,f,&done,!strncmp(v,"/usb1/",6)?usb_write_batch:BUFSIZE,lab&&writer_mode,memlab&&memory_mode,ioslab?priority:55);
                turbo_queue_set(1);
                if(qlab||optimized){turbo_netlab_tx(0,24);turbo_netlab_wnd(4);}
            }
            while(0){
                if(writing){
                    // Coalesce small TCP reads into aligned filesystem writes.
                    int n=wiieth_recv(d,transfer_buf+filled,block-filled,0);
                    if(n<0){ok=0;break;}
                    if(done+filled+(uint64_t)n>FATMAX||(sizeof(off_t)<8&&done+filled+(uint64_t)n>INT32_MAX)){ok=0;break;}
                    filled+=n;
                    if(filled==block||n==0){
                        if(filled&&fwrite(transfer_buf,1,filled,f)!=filled){printf("  Write error %d at %" PRIu64 "\n",errno,done);ok=0;break;}
                        done+=filled;filled=0;
                    }
                    if(n==0)break;
                }else{
                    size_t n=fread(transfer_buf,1,block,f);
                    if(n&&sendall(d,transfer_buf,n)<0){ok=0;break;}done+=n;
                    if(n<block){if(ferror(f))ok=0;break;}
                }
            }
            stage.move=stage_lap();
            u64 finish_start=gettime();
            if(writing&&fflush(f)!=0)ok=0;
            if(fclose(f)!=0)ok=0;
            if(writing)storage_prof.finish_us=ticks_to_microsecs(gettime()-finish_start);
            closefd(&d);
            stage.finish=stage_lap();
            progress_update(done,true);
            if(ok&&!stopping){++session_files;session_bytes+=done-offset;session_us+=ticks_to_microsecs(gettime()-progress.start);}else{++session_failed;turbo_problem("%s stopped after %llu bytes: %s%s",writing?"upload":"download",(unsigned long long)(done-offset),v,stopping?" (app closing)":"");}
            if(dashboard_ready&&!ui_debug){
                if(!display){dash_line(10,"  %s | %llu bytes",direction(writing,v),(unsigned long long)done);dash_line(11,"  Progress display disabled");}
                dash_line(12,"  %s",ok&&!stopping?UI_GREEN "TRANSFER COMPLETE" UI_WHITE:UI_RED "TRANSFER INTERRUPTED" UI_WHITE);dash_stats();dash_line(17,"");
            }else if(display)printf("%s\n",ok&&!stopping?UI_GREEN "OK" UI_WHITE:UI_RED "FAILED" UI_WHITE);
            else printf("  %s | %" PRIu64 " bytes | %s\n",direction(writing,v),done,ok&&!stopping?UI_GREEN "OK" UI_WHITE:UI_RED "FAILED" UI_WHITE);
            if(!stopping)reply(c,ok?226:426,ok?"Transfer complete":"Transfer interrupted; partial file retained");
            stage_lap();if(!stopping&&writing)refresh_dashboard_space(v);
            stage.space=stage_lap();
            if(!ok)problem_save();
            continue;
        }
        reply(c,502,"Command not implemented");
    }
    turbo_rx_depth(2);
    closefd(&pasv);
}
static volatile int ftp_finished;
static void *ftp_thread_body(void *unused){
    int ls=listen_on(21);if(ls<0){printf("FTP listener failed\n");return NULL;}
    if(!ui_debug)dashboard();else printf("  " UI_GREEN "READY FOR TRANSFERS" UI_WHITE "\n  FTP address: %s:21\n  Access: configured clients only\n  HOME / START - safe exit\n  --------------------------------\n",ipstr);
    while(!stopping){
        int c=accept_wait(ls,0,-1);if(c<0){if(!stopping)usleep(100000);continue;}
        // Retrieve peer from accept path via source address instead of assuming a new data connection.
        // For these two allowed hosts, pin data channels to the control peer below.
        unsigned int remote=ntohl(turbo_last_peer);
        ui_peer=remote;if(!ui_debug){dash_peer();dash_line(17,"");}else printf("  Client: %u.%u.%u.%u\n",remote>>24,(remote>>16)&255,(remote>>8)&255,remote&255);
        client(c,turbo_last_peer);closefd(&c);problem_save();ui_peer=0;if(!ui_debug){dash_peer();dash_line(17,"");}
    }
    closefd(&ls);return NULL;
}
static void *ftp_thread(void *unused){
    void *ret=ftp_thread_body(unused);ftp_finished=1;return ret;
}
static unsigned badread,badwrite;
static int write_allowed=1;
static void geo(DISC_INTERFACE *d){
    d->numberOfSectors=__io_usbstorage.numberOfSectors;
    d->bytesPerSector=__io_usbstorage.bytesPerSector;
    d->sectorsPerBlock=__io_usbstorage.sectorsPerBlock;
}
static bool trace_start(DISC_INTERFACE *d){
    bool ok=__io_usbstorage.startup(&__io_usbstorage);geo(d);if(ui_debug)printf("  USB %s: %s, sector %u\n",__func__,ok?"OK":"FAIL",d->bytesPerSector);return ok;
}
static bool trace_insert(DISC_INTERFACE *d){
    bool ok=__io_usbstorage.isInserted(&__io_usbstorage);geo(d);if(ui_debug)printf("  USB %s: %s, sector %u\n",__func__,ok?"OK":"FAIL",d->bytesPerSector);return ok;
}
static bool trace_read(DISC_INTERFACE *d,sec_t lba,sec_t count,void *buf){
    u64 t=gettime();bool ok=ra_read(&__io_usbstorage,lba,count,buf)||__io_usbstorage.readSectors(&__io_usbstorage,lba,count,buf);
    unsigned us=(unsigned)ticks_to_microsecs(gettime()-t);if(us>usb_slowest_us)usb_slowest_us=us;
    fs_prof.read_us+=us;++fs_prof.reads;
    if(!ok&&badread++<4)printf("USB READ LBA %" PRIu64 " n %" PRIu64 " %.3fs FAIL\n",(uint64_t)lba,(uint64_t)count,((double)ticks_to_microsecs(gettime()-t)/1e6));
    return ok;
}
static bool trace_write(DISC_INTERFACE *d,sec_t lba,sec_t count,const void *buf){
    if(!write_allowed){printf("Blocked write in read-only mode\n");return false;}
    ra_drop(lba,count);
    u64 t=gettime();bool ok=__io_usbstorage.writeSectors(&__io_usbstorage,lba,count,buf);
    ra_drop(lba,count);
    unsigned us=(unsigned)ticks_to_microsecs(gettime()-t);
    if(us>usb_slowest_us)usb_slowest_us=us;
    if(us>storage_prof.sector_max_us){storage_prof.sector_max_us=us;storage_prof.slow_lba=lba;storage_prof.slow_count=count;storage_prof.slow_before_bytes=storage_prof.sector_bytes;}
    if(us>=50000)++storage_prof.over50;
    if(us>=100000)++storage_prof.over100;
    if(us>=500000)++storage_prof.over500;
    ++storage_prof.sector_calls;storage_prof.sector_bytes+=(u64)count*d->bytesPerSector;storage_prof.sector_us+=us;
    if(!ok&&badwrite++<4)printf("USB WRITE LBA %" PRIu64 " n %" PRIu64 " %.3fs FAIL\n",(uint64_t)lba,(uint64_t)count,((double)ticks_to_microsecs(gettime()-t)/1e6));
    return ok;
}
static bool trace_flush(DISC_INTERFACE *d){u64 t=gettime();bool ok=__io_usbstorage.flush(&__io_usbstorage);fs_prof.flush_us+=ticks_to_microsecs(gettime()-t);++fs_prof.flushes;return ok;}
static bool trace_shutdown(DISC_INTERFACE *d){return __io_usbstorage.shutdown(&__io_usbstorage);}
static bool trace_erase(DISC_INTERFACE *d,sec_t a,sec_t n){return false;}
extern unsigned turbo_usb_scan(char *,int);
static int usb_sector(void *ctx,uint64_t lba,uint8_t *buf){return __io_usbstorage.readSectors(&__io_usbstorage,lba,1,buf);}
/* Drives may need time to spin up, so keep looking: 20 s if one is connected, 3 s if none is seen. */
static bool usb_find(void){
    static u8 sector[4096] __attribute__((aligned(32)));
    char found[40],scan[160]="";fs_fat fat={0};unsigned count=0,tries=0;bool skip=false;u64 start=gettime();
    for(;;){
        /* Second look at the exact place, for FAT32 volumes that the library does not find by itself. */
        if(fatMount("usb",&traced,0,256,8)||(fat.found&&fat.start&&fatMount("usb",&traced,(sec_t)fat.start,256,8))){usb_why[0]=0;if(tries)turbo_problem("USB drive ready after %u s",(unsigned)ticks_to_secs(gettime()-start));return true;}
        bool here=__io_usbstorage.startup(&__io_usbstorage)&&__io_usbstorage.isInserted(&__io_usbstorage),read=false;
        count=turbo_usb_scan(scan,sizeof scan);
        if(here){count=count?count:1;read=fs_ident(usb_sector,NULL,sector,__io_usbstorage.bytesPerSector,found,sizeof found,&fat);__io_usbstorage.shutdown(&__io_usbstorage);}
        ++tries;
        unsigned secs=(unsigned)ticks_to_secs(gettime()-start);
        bool fat=read&&strstr(found,"FAT32");
        if(read&&!fat)snprintf(usb_why,sizeof usb_why,"%s; needs FAT32",found);
        else if(fat)snprintf(usb_why,sizeof usb_why,"%s, could not be opened",found);
        else strcpy(usb_why,count?"drive not responding":"no drive found");
        if(skip||(read&&(!fat||tries>=3))||secs>=(count?20:3))break;
        if(tries==1)printf("        Looking for a USB drive... B: skip\n");
        for(int i=0;i<30&&!skip;i++){WPAD_ScanPads();PAD_ScanPads();skip=(WPAD_ButtonsDown(0)&WPAD_BUTTON_B)||(PAD_ButtonsDown(0)&PAD_BUTTON_B);VIDEO_WaitVSync();}
    }
    printf("  USB storage: " UI_YELLOW "%s" UI_WHITE "\n",usb_why);
    if(count){turbo_problem("USB drive not usable: %s, %u tries",usb_why,tries);turbo_problem("USB %s",scan);if(fat.found)turbo_problem("FAT32 %s",fat.detail);}
    return false;
}
/* The Wii only gets its address after A is pressed, so the opening screen shows the one from last time. */
#define ADDRESS_FILE "sd:/apps/skynet-turbo-ftp-v02/last-address.txt"
static bool address_read(char out[16]){
    FILE *f=fopen(ADDRESS_FILE,"r");if(!f)return false;
    char line[32]="",x;unsigned a,b,c,d;bool ok=fgets(line,sizeof line,f)&&sscanf(line,"%u.%u.%u.%u %c",&a,&b,&c,&d,&x)==4&&a<256&&b<256&&c<256&&d<256;
    fclose(f);if(ok)snprintf(out,16,"%u.%u.%u.%u",a&255,b&255,c&255,d&255);
    return ok;
}
static void address_save(void){
    char old[16];if(!sd_ok||(address_read(old)&&!strcmp(old,ipstr)))return;
    FILE *f=fopen(ADDRESS_FILE,"w");if(!f)return;
    fprintf(f,"%s\n",ipstr);fclose(f);
}
int main(void){
    video_init();WPAD_Init();PAD_Init();problem_init();
    printf("\n  ================================\n  " UI_GREEN "WII TURBO FTP" UI_WHITE "\n  v" TURBO_VERSION "\n  ================================\n");
    printf("  A: Start FTP   B: Debug options\n  HOME: Exit\n");
    if(fatMountSimple("sd",&__io_wiisd)){char last[16];if(address_read(last))printf("\n  Last IP address: " UI_GREEN "%s" UI_WHITE "\n",last);fatUnmount("sd");}
    for(;;){
        WPAD_ScanPads();PAD_ScanPads();
        u32 w=WPAD_ButtonsDown(0),g=PAD_ButtonsDown(0);
        if((w&WPAD_BUTTON_HOME)||(g&PAD_BUTTON_START))return 0;
        if((w&WPAD_BUTTON_B)||(g&PAD_BUTTON_B)){ui_debug=!ui_debug;printf("  Debug mode: %s\n",ui_debug?"ON":"OFF");if(ui_debug)printf("  1 / X: RAM USB timeline   2 / Y: RAM NCD handoff lab\n  + / R: RAM no-interface lab   - / L: RAM placeholder lab\n");}
        if(ui_debug&&((w&WPAD_BUTTON_1)||(g&PAD_BUTTON_X))){ram_lab=1;break;}
        if(ui_debug&&((w&WPAD_BUTTON_2)||(g&PAD_BUTTON_Y))){ram_lab=2;break;}
        if(ui_debug&&((w&WPAD_BUTTON_PLUS)||(g&PAD_TRIGGER_R))){ram_lab=LAB_NONE;break;}
        if(ui_debug&&((w&WPAD_BUTTON_MINUS)||(g&PAD_TRIGGER_L))){ram_lab=LAB_PLACEHOLDER;break;}
        if((w&WPAD_BUTTON_A)||(g&PAD_BUTTON_A))break;
        VIDEO_WaitVSync();
    }
    printf("\n  Starting... please wait.\n  [1/4] Preparing transfer buffers...\n");
    // Reserve once in the supported MEM2 arena, leaving ample room for the other subsystems.
    if(SYS_GetArena2Size()>=4u*1024u*1024u)mem2_buf=SYS_AllocArenaMem2Lo(2*BUFSIZE,32);
    if(!mem2_ready())printf("  Warning: MEM2 lab unavailable\n");
    // Reserve at most 18 MiB, leaving at least 12 MiB of arena space.
    const size_t candidates[]={18u*1024u*1024u,9u*1024u*1024u,3u*1024u*1024u};
    for(unsigned i=0;i<3&&!burst_buf;i++)if(SYS_GetArena2Size()>=candidates[i]+12u*1024u*1024u){burst_buf=SYS_AllocArenaMem2Lo(candidates[i],32);if(burst_buf)burst_bytes=candidates[i];}
    if(!burst_ready())printf("  Warning: high-speed buffer unavailable\n");
    if(ram_lab!=1&&SYS_GetArena2Size()>=4u*1024u*1024u)ncd_buf=SYS_AllocArenaMem2Lo(3*NCD_SLOT+64,32);
    ra_init();
    traced=__io_usbstorage;
    traced.startup=trace_start;traced.isInserted=trace_insert;traced.readSectors=trace_read;
    traced.writeSectors=trace_write;traced.eraseSectors=trace_erase;traced.flush=trace_flush;traced.shutdown=trace_shutdown;
    printf("  [2/4] Mounting and checking USB storage...\n");
    usb_ok=ram_lab?false:usb_find();
    if(ram_lab)printf("  HDD deliberately not mounted.\n");
    /* Public candidate: no game-specific disk warmup. */
    if(usb_ok){printf("        Checking available USB space...\n");refresh_space();}
    printf("  [3/4] Mounting SD card...\n");
    sd_ok=fatMountSimple("sd",&__io_wiisd);
    if(sd_ok&&!ram_lab){printf("        Checking available SD space...\n");refresh_sd_space();}
    printf("  SD card:     %s\n  USB storage: %s\n",sd_ok?UI_GREEN "READY" UI_WHITE:UI_YELLOW "UNAVAILABLE" UI_WHITE,usb_ok?UI_GREEN "READY" UI_WHITE:UI_YELLOW "UNAVAILABLE" UI_WHITE);
    printf("  Turbo engine: %s\n",burst_fits(6144u*1024u,3)?UI_GREEN "ACTIVE" UI_WHITE:UI_YELLOW "UNAVAILABLE" UI_WHITE);
    if(!sd_ok&&!usb_ok){while(!quit_pressed())VIDEO_WaitVSync();return 0;}
    if(!load_clients()){printf("  " UI_RED "No valid clients.txt; FTP disabled." UI_WHITE "\n  Configure SD:/apps/skynet-turbo-ftp-v02/clients.txt\n");while(!quit_pressed())VIDEO_WaitVSync();if(usb_ok)fatUnmount("usb");if(sd_ok)fatUnmount("sd");return 0;}
    if(ram_lab){
        if(!sd_ok||!fatUnmount("sd")){printf("  SD unmount failed; lab cancelled.\n");while(!quit_pressed())VIDEO_WaitVSync();return 0;}
        sd_ok=false;
        printf("  RAM lab: both storage volumes unmounted.\n");

    }
    if(ram_lab!=1&&!ncd_handoff()){
        printf("  Automatic handoff not verified; FTP cancelled. HOME: exit.\n");
        if(!ncd_restore_ok)printf("  " UI_RED "Network restore unverified; restart the Wii." UI_WHITE "\n");
        if(usb_ok){fatUnmount("usb");}
        if(sd_ok){fatUnmount("sd");}
        while(!quit_pressed()){VIDEO_WaitVSync();}
        return 0;
    }
    printf("  [4/4] Starting Ethernet and %s...\n",fixed_result>0?"using the address from Wii Settings":"requesting IP");
    if(fixed_result>0)wiieth_set_address(fixed_address.ip,fixed_address.mask,fixed_address.gateway);
    if(fixed_result<0){printf("  " UI_YELLOW "The manual IP address in Wii Settings is not usable; asking the router instead." UI_WHITE "\n");turbo_problem("manual IP address in Wii Settings not usable; used DHCP");}
    wiieth_set_log(log_line);wiieth_set_hostname("wii-turbo-ftp");
    asix_ownership_enable(1);
    lab_started=gettime();usb_timeline_poll();
    char msg[700];int started=wiieth_start(msg,sizeof msg)==0;
    if(started&&ram_lab==1){char diag[160];asix_ownership_diag(diag,sizeof diag);printf("  %s\n",diag);}
    int cancel=0;
    /* Keep waiting: the link watcher restarts a flapping connection by itself. */
    if(started)for(unsigned i=1;!ip;i++){
        if(quit_pressed()){cancel=1;break;}
        ip=wiieth_ip();if(ip)break;
        if(i%200==0){
            char status[384];wiieth_status(status,sizeof status);
            printf("  " UI_YELLOW "No %s after %u seconds. Still trying; HOME: exit." UI_WHITE "\n",fixed_result>0?"network connection":"IP address",i/10);
            if(ui_debug)printf("  %s\n",status);
            if(i==200)turbo_problem("no IP address after 20 s: %s",status);
        }
        usleep(100000);
    }
    if(!started||!ip){
        if(!started)printf("  Ethernet adapter initialization failed: %s\n",msg);
        if(!cancel)while(!quit_pressed())VIDEO_WaitVSync();
    }
    else{
        snprintf(ipstr,sizeof ipstr,"%u.%u.%u.%u",ip>>24,(ip>>16)&255,(ip>>8)&255,ip&255);
        if(!ram_lab){address_save();tick_begin();}
        lwp_t t;if(LWP_CreateThread(&t,ftp_thread,NULL,NULL,48*1024,50)==0){
            u64 last_sample=0;
            while(!quit_pressed()){if(ticks_to_microsecs(gettime()-last_sample)>=1000000u){last_sample=gettime();usb_timeline_poll();tick_check();}VIDEO_WaitVSync();}
            stopping=1;dashboard_ready=false;
            printf("\x1b[2J\x1b[0;0H\n\n  " UI_GREEN "WII TURBO FTP" UI_WHITE "\n  Shutting down safely...\n\n  Closing FTP; finishing current operation...\n");
            for(unsigned i=0;!ftp_finished;i++){
                if(i==250)printf("  Shutdown delayed by pending I/O. Do not unplug storage.\n");
                usleep(100000);
            }
            LWP_JoinThread(t,NULL);
            printf("  " UI_GREEN "[OK] FTP worker stopped" UI_WHITE "\n");
        }else{printf("FTP thread creation failed\n");while(!quit_pressed())VIDEO_WaitVSync();}
    }
    bool clean=true;
    if(usb_ok){bool unmounted=fatUnmount("usb");clean&=unmounted;if(!unmounted)turbo_problem("USB unmount failed");printf("  %s\n",unmounted?UI_GREEN "[OK] USB storage unmounted" UI_WHITE:UI_RED "[!] USB unmount failed" UI_WHITE);}
    problem_save();
    if(tick_touched){bool back=tick_end();clean&=back;if(!back)turbo_problem("USB timing not restored");printf("  %s\n",back?UI_GREEN "[OK] USB timing restored" UI_WHITE:UI_RED "[!] USB timing not restored; power-cycle the Wii" UI_WHITE);}
    if(started){printf("  Closing Ethernet...\n");bool stopped=wiieth_stop(5000);clean&=stopped;if(!stopped)turbo_problem("Ethernet shutdown incomplete: %s",asix_close_note());printf("  %s\n",stopped?UI_GREEN "[OK] Ethernet workers stopped" UI_WHITE:UI_RED "[!] Ethernet shutdown incomplete" UI_WHITE);}
    if(ram_lab!=1){bool restored=ncd_restore();clean&=restored;if(!restored)turbo_problem("network settings restore not confirmed");printf("  %s\n",restored?UI_GREEN "[OK] Native network configuration restored" UI_WHITE:UI_RED "[!] Network restore unverified; restart Wii" UI_WHITE);}
    problem_save();
    if(sd_ok){bool unmounted=fatUnmount("sd");clean&=unmounted;printf("  %s\n",unmounted?UI_GREEN "[OK] SD card unmounted" UI_WHITE:UI_RED "[!] SD unmount failed" UI_WHITE);}
    printf("\n  %s\n",clean?UI_GREEN "Shutdown complete." UI_WHITE:UI_YELLOW "Shutdown reported warnings." UI_WHITE);
    printf("  Returning to loader...\n");
    usleep(clean?1500000:6000000);
    return 0;
}
