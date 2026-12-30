/* How often may the Wii's USB 2.0 controller report finished transfers?
 * EHCI USBCMD bits 23:16 (Interrupt Threshold Control) count 125 us steps; the EHCI default is 8 = 1 ms.
 * IOS owns this register. We read it freely, but change only that one field, only while the
 * controller looks exactly as expected, and always put the original value back.
 * Nothing here is saved: a power cycle or IOS reload resets the controller. */
#ifndef EHCI_TICK_H
#define EHCI_TICK_H
#include <stdint.h>
#include <stdbool.h>
#ifndef EHCI_READ
#include <ogc/machine/processor.h>
#define EHCI_READ(a) read32(a)
#define EHCI_WRITE(a,v) write32(a,v)
#define EHCI_LOCK(l) _CPU_ISR_Disable(l)
#define EHCI_UNLOCK(l) _CPU_ISR_Restore(l)
#endif
#define EHCI_AHBPROT 0xCD800064u
#define EHCI_BASE    0xCD040000u
#define EHCI_CMD     (EHCI_BASE+0x10u)
#define EHCI_STS     (EHCI_BASE+0x14u)
#define EHCI_ITC(v)  (((v)>>16)&0xffu)

typedef struct {bool ahb,sane;uint32_t cap,cmd,sts,intr;} ehci_view;

/* Read-only. Touches the controller only when homebrew has full hardware access. */
static inline ehci_view ehci_look(void){
    ehci_view v={0};
    v.ahb=EHCI_READ(EHCI_AHBPROT)==0xFFFFFFFFu;
    if(!v.ahb)return v;
    v.cap=EHCI_READ(EHCI_BASE);v.cmd=EHCI_READ(EHCI_CMD);v.sts=EHCI_READ(EHCI_STS);v.intr=EHCI_READ(EHCI_BASE+0x18u);
    unsigned itc=EHCI_ITC(v.cmd);
    /* Version 1.00, 16-byte capability block, running, not halted, no host error, one legal ITC value. */
    v.sane=(v.cap&0xffff00ffu)==0x01000010u&&(v.cmd&1)&&!(v.cmd&2)&&!(v.sts&0x1010u)&&itc&&!(itc&(itc-1))&&itc<=64;
    return v;
}
/* 0 = changed and read back; negative = refused or not accepted. */
static inline int ehci_change(uint32_t mask,uint32_t value);
static inline int ehci_set_itc(unsigned itc){
    if(itc!=1&&itc!=2&&itc!=4&&itc!=8)return -1;
    return ehci_change(0x00ff0000u,(uint32_t)itc<<16);
}
static inline int ehci_change(uint32_t mask,uint32_t value){
    if(!ehci_look().sane)return -2;
    for(int i=0;i<1000;i++){
        uint32_t level;EHCI_LOCK(level);
        uint32_t cmd=EHCI_READ(EHCI_CMD),sts=EHCI_READ(EHCI_STS);
        /* Skip moments when IOS is mid-change: doorbell or reset set, or a schedule bit that has not settled. */
        bool quiet=(cmd&1)&&!(cmd&0x42u)&&!!(cmd&0x20u)==!!(sts&0x8000u)&&!!(cmd&0x10u)==!!(sts&0x4000u);
        if(quiet)EHCI_WRITE(EHCI_CMD,(cmd&~mask)|value);
        EHCI_UNLOCK(level);
        if(quiet)return (EHCI_READ(EHCI_CMD)&mask)==value?0:-3;
    }
    return -4;
}
#endif
