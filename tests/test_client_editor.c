#include "../examples/turboftp/source/client_editor.h"
#include <gccore.h>
#include <wiiuse/wpad.h>
#include <assert.h>
static const unsigned *seq;
static unsigned count,pos,current,ngc;
static u64 time;
static void sequence(const unsigned *s,unsigned n,unsigned gc){seq=s;count=n;pos=0;ngc=gc;}
void WPAD_ScanPads(void){assert(pos<count);current=seq[pos++];time+=16;}
void PAD_ScanPads(void){}
u32 WPAD_ButtonsDown(int k){(void)k;return ngc?0:current;}
u32 WPAD_ButtonsHeld(int k){return WPAD_ButtonsDown(k);}
u32 PAD_ButtonsDown(int k){(void)k;return ngc?current:0;}
u32 PAD_ButtonsHeld(int k){return PAD_ButtonsDown(k);}
u64 gettime(void){return time;}
void VIDEO_WaitVSync(void){}
int main(int argc,char **argv){
    assert(argc==2);
    const char *path=argv[1];
    client_allowlist list={0};
    char original[]="10.0.0.10/32";
    assert(client_allowlist_line(&list,original));
    const unsigned use[]={WPAD_BUTTON_A};
    sequence(use,1,0);assert(client_configure(&list,true,path));assert(list.rule[0].network==0x0a00000a);
    const unsigned cancel[]={WPAD_BUTTON_1,WPAD_BUTTON_B,WPAD_BUTTON_HOME};
    sequence(cancel,3,0);assert(!client_configure(&list,true,path));assert(list.rule[0].network==0x0a00000a);
    list.count=0;
    const unsigned default_once[]={WPAD_BUTTON_1,WPAD_BUTTON_2};
    sequence(default_once,2,0);assert(client_configure(&list,false,path));
    assert(list.count==1&&list.rule[0].network==0xc0a8010a&&list.rule[0].mask==0xffffffff);
    assert(client_allowlist_matches(&list,0xc0a8010a));
    assert(!client_allowlist_matches(&list,0xc0a8010b));
    list.count=0;
    const unsigned clamp[]={WPAD_BUTTON_1,WPAD_BUTTON_LEFT,WPAD_BUTTON_UP,WPAD_BUTTON_2};
    sequence(clamp,4,0);assert(client_configure(&list,false,path));
    assert(list.rule[0].mask==0xffffffff);
    list.count=0;
    const unsigned save[]={WPAD_BUTTON_1,WPAD_BUTTON_LEFT,WPAD_BUTTON_DOWN,WPAD_BUTTON_DOWN,WPAD_BUTTON_DOWN,WPAD_BUTTON_DOWN,WPAD_BUTTON_DOWN,WPAD_BUTTON_DOWN,WPAD_BUTTON_DOWN,WPAD_BUTTON_DOWN,WPAD_BUTTON_A};
    sequence(save,11,0);assert(client_configure(&list,false,path));
    assert(list.count==1&&list.rule[0].network==0xc0a80100&&list.rule[0].mask==0xffffff00);
    assert(client_allowlist_matches(&list,0xc0a8010b));
    assert(!client_allowlist_matches(&list,0xc0a8020b));
    FILE *f=fopen(path,"rb");assert(f);client_allowlist saved;
    assert(client_allowlist_load(&saved,f));assert(!fclose(f));
    assert(saved.rule[0].network==list.rule[0].network&&saved.rule[0].mask==list.rule[0].mask);
    const unsigned reuse[]={WPAD_BUTTON_A};
    sequence(reuse,1,0);assert(client_configure(&list,true,path));
    assert(list.rule[0].mask==0xffffff00);
    const unsigned once[]={PAD_BUTTON_X,PAD_BUTTON_UP,PAD_BUTTON_Y};
    sequence(once,3,1);assert(client_configure(&list,true,path));
    assert(list.rule[0].network==0xc1a80100);
    f=fopen(path,"rb");assert(f);assert(client_allowlist_load(&saved,f));assert(!fclose(f));
    assert(saved.rule[0].network==0xc0a80100&&saved.rule[0].mask==0xffffff00);
    assert(!remove(path));
    puts("PASS: /32 default and clamp, explicit /24, Wii/NGC save, cancel, reuse and session-only paths");
    return 0;
}
