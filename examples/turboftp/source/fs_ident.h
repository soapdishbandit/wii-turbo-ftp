/* What is on this drive? Read-only, a handful of sectors. Used only when no FAT volume could be opened, so the
 * screen can say "NTFS" instead of just "unavailable". */
#ifndef FS_IDENT_H
#define FS_IDENT_H
#include <stdint.h>
#include <string.h>
#include <stdio.h>
typedef int (*fs_read)(void *ctx,uint64_t lba,uint8_t *buf);   /* one sector; nonzero = read */
static inline uint32_t fs_le32(const uint8_t *b){return b[0]|(uint32_t)b[1]<<8|(uint32_t)b[2]<<16|(uint32_t)b[3]<<24;}
static inline const char *fs_boot(const uint8_t *b){
    if(!memcmp(b,"WBFS",4))return "WBFS";
    if(b[510]!=0x55||b[511]!=0xaa)return NULL;
    if(!memcmp(b+3,"NTFS    ",8))return "NTFS";
    if(!memcmp(b+3,"EXFAT   ",8))return "exFAT";
    if(!memcmp(b+82,"FAT32   ",8))return "FAT32";
    if(!memcmp(b+54,"FAT1",4))return "FAT16";
    return NULL;
}
/* The first FAT32 volume: where it starts, and the numbers a FAT library checks (for the error log). */
typedef struct {int found;uint64_t start;char detail[100];} fs_fat;
static inline void fs_note(fs_fat *f,const char *n,const uint8_t *b,uint64_t lba){
    if(!n||strcmp(n,"FAT32")||f->found)return;
    f->found=1;f->start=lba;
    snprintf(f->detail,sizeof f->detail,"start=%lu bps=%u spc=%u rsv=%u fats=%u root=%u total=%lu fatsz=%lu ver=%u",(unsigned long)lba,b[11]|b[12]<<8,b[13],
        b[14]|b[15]<<8,b[16],b[17]|b[18]<<8,(unsigned long)fs_le32(b+32),(unsigned long)fs_le32(b+36),b[42]|b[43]<<8);
}
static inline const char *fs_at(fs_read rd,void *ctx,uint8_t *buf,unsigned ss,uint64_t lba,fs_fat *f){
    if(!rd(ctx,lba,buf))return "unreadable";
    const char *n=fs_boot(buf);if(n){fs_note(f,n,buf,lba);return n;}
    if(rd(ctx,lba+1024/ss,buf)){const uint8_t *s=buf+1024%ss;if(s[56]==0x53&&s[57]==0xef)return "Linux ext";}
    return "unknown";
}
static inline void fs_add(char *out,unsigned size,const char *n){
    if(!n||strstr(out,n))return;
    size_t at=strlen(out);snprintf(out+at,size-at,"%s%s",at?", ":"",n);
}
/* buf holds one sector (512 to 4096 bytes). Returns 0 if the drive could not be read; else out names what was found. */
static inline int fs_ident(fs_read rd,void *ctx,uint8_t *buf,unsigned ss,char *out,unsigned size,fs_fat *f){
    out[0]=0;memset(f,0,sizeof *f);
    if(ss<512||ss>4096||!rd(ctx,0,buf))return 0;
    const char *n=fs_boot(buf);
    if(n){fs_note(f,n,buf,0);fs_add(out,size,n);return 1;}
    uint32_t start[4]={0},ext=0;int gpt=0;
    if(buf[510]==0x55&&buf[511]==0xaa)for(int i=0;i<4;i++){
        const uint8_t *e=buf+446+16*i;
        if(e[4]==0xee)gpt=1;
        else if(e[4]==5||e[4]==15||e[4]==0x85)ext=fs_le32(e+8);
        else if(e[4])start[i]=fs_le32(e+8);
    }
    if(gpt){
        memset(start,0,sizeof start);
        if(!rd(ctx,1,buf))return 0;
        if(!memcmp(buf,"EFI PART",8)){
            uint32_t at=fs_le32(buf+72),each=fs_le32(buf+84);
            if(each>=128&&each<=ss/4&&rd(ctx,at,buf))for(int i=0;i<4;i++){
                const uint8_t *e=buf+each*i;uint8_t any=0;for(int k=0;k<16;k++)any|=e[k];
                if(any&&!fs_le32(e+36))start[i]=fs_le32(e+32);
            }
        }
    }
    for(int i=0;i<4;i++)if(start[i])fs_add(out,size,fs_at(rd,ctx,buf,ss,start[i],f));
    /* Logical drives inside an extended partition. The FAT library does not look there. */
    for(uint32_t at=ext,i=0;at&&i<16;i++){
        if(!rd(ctx,at,buf)||buf[510]!=0x55||buf[511]!=0xaa)break;
        uint32_t vol=fs_le32(buf+454),next=buf[466]?fs_le32(buf+470):0;int used=buf[450]!=0;
        if(used&&vol)fs_add(out,size,fs_at(rd,ctx,buf,ss,(uint64_t)at+vol,f));
        at=next?ext+next:0;
    }
    if(!out[0])fs_add(out,size,"no known format");
    return 1;
}
#endif
