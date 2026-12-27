/* Console UI: edit only before the Ethernet/FTP workers are launched. */
#include "client_editor.h"
#include <gccore.h>
#include <wiiuse/wpad.h>
#include <ogc/lwp_watchdog.h>

enum { K_LEFT=1,K_RIGHT=2,K_UP=4,K_DOWN=8,K_A=16,K_B=32,K_EDIT=64,K_QUIT=128,K_ONCE=256 };
static unsigned buttons(u32 w,u32 g){
    return ((w&WPAD_BUTTON_LEFT)||(g&PAD_BUTTON_LEFT)?K_LEFT:0)|
        ((w&WPAD_BUTTON_RIGHT)||(g&PAD_BUTTON_RIGHT)?K_RIGHT:0)|
        ((w&WPAD_BUTTON_UP)||(g&PAD_BUTTON_UP)?K_UP:0)|
        ((w&WPAD_BUTTON_DOWN)||(g&PAD_BUTTON_DOWN)?K_DOWN:0)|
        ((w&WPAD_BUTTON_A)||(g&PAD_BUTTON_A)?K_A:0)|
        ((w&WPAD_BUTTON_B)||(g&PAD_BUTTON_B)?K_B:0)|
        ((w&WPAD_BUTTON_1)||(g&PAD_BUTTON_X)?K_EDIT:0)|
        ((w&WPAD_BUTTON_HOME)||(g&PAD_BUTTON_START)?K_QUIT:0)|
        ((w&WPAD_BUTTON_2)||(g&PAD_BUTTON_Y)?K_ONCE:0);
}
static unsigned read_keys(bool repeat){
    static unsigned last_dir;
    static u64 next_tick;
    WPAD_ScanPads();PAD_ScanPads();
    unsigned down=buttons(WPAD_ButtonsDown(0),PAD_ButtonsDown(0));
    unsigned dir=buttons(WPAD_ButtonsHeld(0),PAD_ButtonsHeld(0))&(K_UP|K_DOWN);
    u64 now=gettime();
    if(dir!=last_dir){last_dir=dir;next_tick=now+millisecs_to_ticks(350);}
    else if(repeat&&dir&&now>=next_tick){down|=dir;next_tick=now+millisecs_to_ticks(70);}
    return down;
}

static int edit_rule(client_allowlist *list,const char *path){
    unsigned field[5]={192,168,1,10,32},selected=0;
    if(list->count){
        uint32_t a=list->rule[0].network;
        field[0]=a>>24;field[1]=(a>>16)&255;field[2]=(a>>8)&255;field[3]=a&255;
        field[4]=client_prefix(list->rule[0].mask);
    }
    const char *message="";
    bool redraw=true;
    for(;;){
        if(redraw){
            printf("\x1b[2J\x1b[0;0H\n  EDIT FTP CLIENT IP / SUBNET\n\n  ");
            for(unsigned i=0;i<5;i++){
                printf("%s%3u%s",i==selected?"[":" ",field[i],i==selected?"]":" ");
                if(i<4)printf(i==3?"/":".");
            }
            printf("\n\n  LEFT / RIGHT: Select field\n  UP / DOWN: Change number (hold to repeat)\n"
                   "  A: Save this rule and start FTP\n  2 / Y: Start once without saving\n"
                   "  B: Back   HOME / START: Exit\n\n"
                   "  Saving replaces the old list; backup kept.\n"
                   "  Start with /32 for one IP; lower the prefix only for a trusted subnet.\n  All matching clients can access files.\n  %s\n",message);
            redraw=false;
        }
        unsigned k=read_keys(true);
        if(k&K_QUIT)return -1;
        if(k&K_B)return 0;
        if(k&K_LEFT){selected=(selected+4)%5;redraw=true;}
        else if(k&K_RIGHT){selected=(selected+1)%5;redraw=true;}
        if(k&(K_UP|K_DOWN)){
            unsigned low=selected==0||selected==4?1:0;
            unsigned high=selected==0?223:selected==4?32:255;
            // Prefix is clamped: UP at /32 must not accidentally broaden to /1.
            if(selected==4){
                if((k&K_UP)&&field[4]<high)++field[4];
                else if((k&K_DOWN)&&field[4]>low)--field[4];
            }else if(k&K_UP)field[selected]=field[selected]==high?low:field[selected]+1;
            else field[selected]=field[selected]==low?high:field[selected]-1;
            redraw=true;
        }
        if(k&(K_A|K_ONCE)){
            char line[32];
            snprintf(line,sizeof line,"%u.%u.%u.%u/%u",field[0],field[1],field[2],field[3],field[4]);
            client_allowlist proposed={0};
            if(!client_allowlist_line(&proposed,line)||proposed.count!=1){
                message="Invalid subnet. FTP remains disabled.";redraw=true;
            }else if((k&K_A)&&!client_save_single(path,&proposed)){
                message="Save failed. 2/Y: use once or B: back.";redraw=true;
            }else{
                *list=proposed;
                printf("\x1b[2J\x1b[0;0H\n  Client subnet accepted.\n");
                return 1;
            }
        }
        VIDEO_WaitVSync();
    }
}
bool client_configure(client_allowlist *list,bool valid,const char *path){
    bool redraw=true;
    for(;;){
        if(redraw){
            printf("\x1b[2J\x1b[0;0H\n  FTP CLIENT ACCESS\n\n");
            if(valid){
                printf("  Saved rules: %u\n",list->count);
                for(unsigned i=0;i<list->count&&i<6;i++){
                    char line[32];
                    client_format(line,sizeof line,list->rule[i].network,client_prefix(list->rule[i].mask));
                    printf("  %s\n",line);
                }
                if(list->count>6)printf("  ... and %u more\n",list->count-6);
                printf("\n  A: Use saved rules and start FTP\n");
            }else printf("  No valid clients.txt. FTP disabled.\n\n");
            printf("  1 / X: Edit IP / subnet\n  HOME / START: Exit without starting\n");
            redraw=false;
        }
        unsigned k=read_keys(false);
        if(k&K_QUIT)return false;
        if(valid&&(k&K_A)){printf("\x1b[2J\x1b[0;0H\n  Saved client rules accepted.\n");return true;}
        if(k&K_EDIT){
            int result=edit_rule(list,path);
            if(result!=0)return result>0;
            redraw=true;
        }
        VIDEO_WaitVSync();
    }
}
