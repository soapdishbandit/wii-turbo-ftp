#include <assert.h>
#include "../examples/turboftp/source/fs_ident.h"
static uint8_t disk[64*4096];static unsigned ss;static int fail_at=-1;
static int rd(void *c,uint64_t lba,uint8_t *b){(void)c;if((int)lba==fail_at||(lba+1)*ss>sizeof disk)return 0;memcpy(b,disk+lba*ss,ss);return 1;}
static uint8_t *s(unsigned n){return disk+n*ss;}
static void sig(uint8_t *b){b[510]=0x55;b[511]=0xaa;}
static void part(int i,int type,unsigned at){uint8_t *e=disk+446+16*i;e[4]=type;e[8]=at;sig(disk);}
static void clear(void){memset(disk,0,sizeof disk);fail_at=-1;}
static fs_fat fat;static char out[64];static uint8_t buf[4096];
static int go(void){return fs_ident(rd,0,buf,ss,out,sizeof out,&fat);}
int main(void){
    for(ss=512;ss<=4096;ss*=8){
        clear();assert(go()&&!strcmp(out,"no known format"));
        memcpy(disk,"WBFS",4);assert(go()&&!strcmp(out,"WBFS"));
        clear();sig(disk);memcpy(disk+3,"NTFS    ",8);assert(go()&&!strcmp(out,"NTFS"));
        clear();part(0,7,8);sig(s(8));memcpy(s(8)+3,"NTFS    ",8);part(1,12,16);sig(s(16));memcpy(s(16)+82,"FAT32   ",8);
        assert(go()&&!strcmp(out,"NTFS, FAT32")&&fat.found&&fat.start==16);
        clear();part(0,7,8);sig(s(8));memcpy(s(8)+3,"EXFAT   ",8);assert(go()&&!strcmp(out,"exFAT"));
        clear();part(0,0x83,8);s(8)[1024+56]=0x53;s(8)[1024+57]=0xef;assert(go()&&!strcmp(out,"Linux ext"));
        clear();part(0,12,8);memcpy(s(8),"WBFS",4);assert(go()&&!strcmp(out,"WBFS"));
        clear();part(0,15,8);assert(go()&&!strcmp(out,"no known format"));
        /* two logical drives, NTFS then FAT32 */
        part(0,15,8);sig(s(8));s(8)[450]=7;s(8)[454]=2;s(8)[466]=5;s(8)[470]=8;sig(s(10));memcpy(s(10)+3,"NTFS    ",8);
        sig(s(16));s(16)[450]=12;s(16)[454]=3;sig(s(19));memcpy(s(19)+82,"FAT32   ",8);
        assert(go()&&!strcmp(out,"NTFS, FAT32")&&fat.found&&fat.start==19);
        s(16)[466]=5;s(16)[470]=8;assert(go()&&fat.start==19); /* a loop in the chain must end */
        clear();part(0,0xee,1);memcpy(s(1),"EFI PART",8);s(1)[72]=2;s(1)[84]=128;s(2)[0]=1;s(2)[32]=8;sig(s(8));memcpy(s(8)+3,"NTFS    ",8);
        assert(go()&&!strcmp(out,"NTFS"));
        s(2)[36]=1;assert(go()&&!strcmp(out,"no known format"));
        fail_at=0;assert(!go());
        clear();part(0,7,8);fail_at=8;assert(go()&&!strcmp(out,"unreadable")&&!fat.found);
        clear();for(int i=0;i<4;i++)part(i,7,250);assert(go());
    }
    ss=8192;assert(!go());
    puts("PASS: fs_ident");return 0;
}
