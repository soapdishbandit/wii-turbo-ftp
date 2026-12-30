/* gcc -Wall -Wextra -Werror tests/test_ehci_tick.c -o /tmp/t && /tmp/t */
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
static uint32_t prot=~0u,cap=0x01000010,cmd,sts,intr=0x37;static int writes,ignore,busy;
static uint32_t rd(uint32_t a){switch(a){case 0xCD800064u:return prot;case 0xCD040000u:assert(prot==~0u);return cap;case 0xCD040010u:assert(prot==~0u);if(busy&&!--busy)cmd&=~0x40u;return cmd;case 0xCD040014u:return sts;case 0xCD040018u:return intr;}assert(0);}
static void wr(uint32_t a,uint32_t v){assert(a==0xCD040010u);assert(((v^cmd)&~0xff0000u)==0);++writes;if(!ignore)cmd=v;}
#define EHCI_READ rd
#define EHCI_WRITE wr
#define EHCI_LOCK(l) (l=0)
#define EHCI_UNLOCK(l) ((void)l)
#include "../examples/turboftp/source/ehci_tick.h"
static void ok(void){prot=~0u;cap=0x01000010;cmd=0x00080021;sts=0x8000;writes=ignore=busy=0;}
int main(void){
 ok();assert(ehci_look().sane&&!writes&&EHCI_ITC(cmd)==8);
 for(int i=1;i<=8;i*=2){assert(!ehci_set_itc(i));assert(cmd==(0x21u|(uint32_t)i<<16));}
 ok();assert(ehci_set_itc(3)&&ehci_set_itc(0)&&ehci_set_itc(16)&&!writes);
 ok();prot=0;assert(!ehci_look().ahb&&ehci_set_itc(1)==-2&&!writes);
 ok();cap=0x10000001;assert(ehci_set_itc(1)==-2&&!writes);
 ok();cmd=0x00080020;assert(ehci_set_itc(1)==-2&&!writes);
 ok();sts|=0x10;assert(ehci_set_itc(1)==-2&&!writes);
 ok();sts=0;assert(ehci_set_itc(1)==-4&&!writes);
 ok();cmd|=0x40;assert(ehci_set_itc(1)==-4&&!writes);
 ok();cmd|=0x40;busy=20;assert(!ehci_set_itc(1)&&writes==1);
 ok();ignore=1;assert(ehci_set_itc(1)==-3&&cmd==0x00080021);
 puts("PASS: only the wanted field ever changes; refuses anything unexpected");}
