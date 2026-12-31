/*-------------------------------------------------------------

usbstorage.c -- Bulk-only USB mass storage support

Copyright (C) 2008 - 2026
Sven Peter (svpe) <svpe@gmx.net>
Michael Wiedenbauer (shagkur)
Dave Murphy (WinterMute)
tueidj, rodries, Tantric
Extrems' Corner.org

This software is provided 'as-is', without any express or implied
warranty.  In no event will the authors be held liable for any
damages arising from the use of this software.

Permission is granted to anyone to use this software for any
purpose, including commercial applications, and to alter it and
redistribute it freely, subject to the following restrictions:

1.	The origin of this software must not be misrepresented; you
must not claim that you wrote the original software. If you use
this software in a product, an acknowledgment in the product
documentation would be appreciated but is not required.

2.	Altered source versions must be plainly marked as such, and
must not be misrepresented as being the original software.

3.	This notice may not be removed or altered from any source
distribution.

-------------------------------------------------------------*/

#if defined(HW_RVL)
/* Skynet experimental derivative: profiling and disposable-file-only two/three-request USB v5 write lab. */

#include <gccore.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdarg.h>
#include <sys/time.h>
#include <errno.h>
#include <stdio.h>
#include <inttypes.h>
#include <lwp_heap.h>
#include <malloc.h>

#include "asm.h"
#include "processor.h"
#include "disc_io.h"
#include "timesupp.h"

#define	HEAP_SIZE					(18*1024)
#define	TAG_START					0x0BADC0DE

#define	CBW_SIZE					31
#define	CBW_SIGNATURE				0x43425355
#define	CBW_IN						(1 << 7)
#define	CBW_OUT						0

#define	CSW_SIZE					13
#define	CSW_SIGNATURE				0x53425355

#define	SCSI_TEST_UNIT_READY		0x00
#define	SCSI_REQUEST_SENSE			0x03
#define	SCSI_INQUIRY				0x12
#define SCSI_START_STOP				0x1B
#define	SCSI_READ_CAPACITY			0x25
#define	SCSI_READ_10				0x28
#define	SCSI_WRITE_10				0x2A
#define	SCSI_READ_16				0x88
#define	SCSI_WRITE_16				0x8A
#define	SCSI_SERVICE_ACTION_IN_16	0x9E

#define	SCSI_SAI_READ_CAPACITY_16	0x10

#define	SCSI_SENSE_REPLY_SIZE		18
#define	SCSI_SENSE_NOT_READY		0x02
#define	SCSI_SENSE_MEDIUM_ERROR		0x03
#define	SCSI_SENSE_HARDWARE_ERROR	0x04

#define	USB_CLASS_MASS_STORAGE		0x08
#define	MASS_STORAGE_RBC_COMMANDS		0x01
#define	MASS_STORAGE_ATA_COMMANDS		0x02
#define	MASS_STORAGE_QIC_COMMANDS		0x03
#define	MASS_STORAGE_UFI_COMMANDS		0x04
#define	MASS_STORAGE_SFF8070_COMMANDS	0x05
#define	MASS_STORAGE_SCSI_COMMANDS		0x06
#define	MASS_STORAGE_BULK_ONLY		0x50

#define USBSTORAGE_GET_MAX_LUN		0xFE
#define USBSTORAGE_RESET			0xFF

#define	USB_ENDPOINT_BULK			0x02

#define USBSTORAGE_CYCLE_RETRIES	3
#define USBSTORAGE_TIMEOUT			2
/* Reads and writes. A sleeping hard drive can accept the first command into its own memory and
 * only stall on a later one while it spins up, so every command gets this long, not just the first. */
#define USBSTORAGE_IO_TIMEOUT		20

#define INVALID_LUN					-2

#define MAX_TRANSFER_SIZE_V0		4096
#define MAX_TRANSFER_SIZE_V5		(16*1024)

#define DEVLIST_MAXSIZE    			8

static heap_cntrl __heap;
static bool __inited = false;
static u64 usb_last_used = 0;
static lwpq_t __usbstorage_waitq = 0;
static u32 usbtimeout = USBSTORAGE_TIMEOUT;

/*
The following is for implementing a DISC_INTERFACE
as used by libfat
*/

static usbstorage_handle __usbfd;
static u8 __lun = 0;
static bool __mounted = false;
static u16 __vid = 0;
static u16 __pid = 0;
static bool usb2_mode=true;

static s32 __usbstorage_reset(usbstorage_handle *dev);
static s32 __usbstorage_clearerrors(usbstorage_handle *dev, u8 lun);
s32 USBStorage_Inquiry(usbstorage_handle *dev, u8 lun);

/* XXX: this is a *really* dirty and ugly way to send a bulkmessage with a timeout
 *      but there's currently no other known way of doing this and it's in my humble
 *      opinion still better than having a function blocking forever while waiting
 *      for the USB data/IOS reply..
 */

/* Skynet 0.6.8: observational timing only; callback, alarm and USB protocol unchanged. */
static volatile bool ipc_watch;
static volatile u64 ipc_callback_tick;
static struct {u64 ios,wake,submit,gap,ios_max,wake_max,gap_max,worst_ios,worst_wake;unsigned samples,missing,gaps,slow_ios,slow_wake;} ipc_prof;
static u64 ipc_previous_return;
static volatile u32 usb_callbacks;
static s32 __usb_blkmsg_cb(s32 retval, void *dummy)
{
	++usb_callbacks;
	usbstorage_handle *dev = (usbstorage_handle *)dummy;
	if(ipc_watch)ipc_callback_tick=gettime();
	dev->retval = retval;
	SYS_CancelAlarm(dev->alarm);
	LWP_ThreadBroadcast(__usbstorage_waitq);
	return 0;
}

static s32 __usb_deviceremoved_cb(s32 retval,void *arg)
{
	__mounted = false;
	return 0;
}

static void __usb_timeouthandler(syswd_t alarm,void *cbarg)
{
	usbstorage_handle *dev = (usbstorage_handle*)cbarg;
	dev->retval = USBSTORAGE_ETIMEDOUT;
	LWP_ThreadBroadcast(__usbstorage_waitq);
}

static void __usb_settimeout(usbstorage_handle *dev, u32 secs)
{
	struct timespec ts;

	ts.tv_sec = secs;
	ts.tv_nsec = 0;
	SYS_SetAlarm(dev->alarm,&ts,__usb_timeouthandler,dev);
}

static s32 __USB_BlkMsgTimeout(usbstorage_handle *dev, u8 bEndpoint, u16 wLength, void *rpData, u32 timeout)
{
	s32 retval;

    bool observe=ipc_watch;
    u64 begin=0,submitted=0;
    if(observe){begin=gettime();ipc_callback_tick=0;if(ipc_previous_return){u64 gap=begin-ipc_previous_return;ipc_prof.gap+=gap;++ipc_prof.gaps;if(gap>ipc_prof.gap_max)ipc_prof.gap_max=gap;}}
	const u32 callbacks = usb_callbacks;
	dev->retval = USBSTORAGE_PROCESSING;
	retval = USB_WriteBlkMsgAsync(dev->usb_fd, bEndpoint, wLength, rpData, __usb_blkmsg_cb, (void *)dev);
    if(observe)submitted=gettime();
	if(retval < 0) return retval;

	__usb_settimeout(dev, timeout);

	do {
		retval = dev->retval;
		if(retval!=USBSTORAGE_PROCESSING) break;
		else LWP_ThreadSleep(__usbstorage_waitq);
	} while(retval==USBSTORAGE_PROCESSING);

    if(observe){
        u64 end=gettime(),cb=ipc_callback_tick;ipc_previous_return=end;
        if(retval>=0&&cb>=begin&&cb<=end){
            u64 ios=cb-begin,wake=end-cb;++ipc_prof.samples;
            ipc_prof.ios+=ios;ipc_prof.wake+=wake;ipc_prof.submit+=submitted-begin;
            if(ios>ipc_prof.ios_max)ipc_prof.ios_max=ios;
            if(wake>ipc_prof.wake_max)ipc_prof.wake_max=wake;
            if(ticks_to_microsecs(ios)>=100000)++ipc_prof.slow_ios;
            if(ticks_to_microsecs(wake)>=100000)++ipc_prof.slow_wake;
            if(ios+wake>ipc_prof.worst_ios+ipc_prof.worst_wake){ipc_prof.worst_ios=ios;ipc_prof.worst_wake=wake;}
        }else ++ipc_prof.missing;
    }
	if (retval<0)
		USB_ClearHalt(dev->usb_fd, bEndpoint);
	/* The cancelled request still reports back. Let it, or it could be mistaken for the next one. */
	if (retval==USBSTORAGE_ETIMEDOUT)
		for (int i=0; i<200 && usb_callbacks==callbacks; i++) usleep(10000);

	return retval;
}

static s32 __USB_CtrlMsgTimeout(usbstorage_handle *dev, u8 bmRequestType, u8 bmRequest, u16 wValue, u16 wIndex, u16 wLength, void *rpData)
{
	s32 retval;

	dev->retval = USBSTORAGE_PROCESSING;
	retval = USB_WriteCtrlMsgAsync(dev->usb_fd, bmRequestType, bmRequest, wValue, wIndex, wLength, rpData, __usb_blkmsg_cb, (void *)dev);
	if(retval < 0) return retval;

	__usb_settimeout(dev, usbtimeout);

	do {
		retval = dev->retval;
		if(retval!=USBSTORAGE_PROCESSING) break;
		else LWP_ThreadSleep(__usbstorage_waitq);
	} while(retval==USBSTORAGE_PROCESSING);

	return retval;
}

static u8 *arena_ptr=NULL;
static u8 *cbw_buffer=NULL;

s32 USBStorage_Initialize(void)
{
	u32 level;

	if(__inited)
		return IPC_OK;

	_CPU_ISR_Disable(level);
	if(!arena_ptr) {
		arena_ptr = SYS_AllocArenaMem2Hi(HEAP_SIZE, 32);
		if(!arena_ptr) {
			_CPU_ISR_Restore(level);
			return IPC_ENOMEM;
		}
	}
	__lwp_heap_init(&__heap, arena_ptr, HEAP_SIZE, 32);
	cbw_buffer=(u8*)__lwp_heap_allocate(&__heap, 32);
	LWP_InitQueue(&__usbstorage_waitq);
	__inited = true;
	_CPU_ISR_Restore(level);
	return IPC_OK;
}

static s32 __send_cbw(usbstorage_handle *dev, u8 lun, u32 len, u8 flags, const u8 *cb, u8 cbLen)
{
	s32 retval = USBSTORAGE_OK;

	if(cbLen == 0 || cbLen > 16)
		return IPC_EINVAL;

	memset(cbw_buffer, 0, CBW_SIZE);

	__stwbrx(cbw_buffer, 0, CBW_SIGNATURE);
	__stwbrx(cbw_buffer, 4, ++dev->tag);
	__stwbrx(cbw_buffer, 8, len);
	cbw_buffer[12] = flags;
	cbw_buffer[13] = lun;
	cbw_buffer[14] = cbLen;

	memcpy(cbw_buffer + 15, cb, cbLen);

	if(dev->suspended == 1)
	{
		USB_ResumeDevice(dev->usb_fd);
		dev->suspended = 0;
	}

	retval = __USB_BlkMsgTimeout(dev, dev->ep_out, CBW_SIZE, (void *)cbw_buffer, usbtimeout);

	if(retval == CBW_SIZE) return USBSTORAGE_OK;
	else if(retval > 0) return USBSTORAGE_ESHORTWRITE;

	return retval;
}

static s32 __read_csw(usbstorage_handle *dev, u8 *status, u32 *dataResidue, u32 timeout)
{
	s32 retval = USBSTORAGE_OK;
	u32 signature, tag, _dataResidue, _status;

	memset(cbw_buffer, 0, CSW_SIZE);

	retval = __USB_BlkMsgTimeout(dev, dev->ep_in, CSW_SIZE, cbw_buffer, timeout);
	if(retval > 0 && retval != CSW_SIZE) return USBSTORAGE_ESHORTREAD;
	else if(retval < 0) return retval;

	signature = __lwbrx(cbw_buffer, 0);
	tag = __lwbrx(cbw_buffer, 4);
	_dataResidue = __lwbrx(cbw_buffer, 8);
	_status = cbw_buffer[12];

	if(signature != CSW_SIGNATURE) return USBSTORAGE_ESIGNATURE;

	if(dataResidue != NULL)
		*dataResidue = _dataResidue;
	if(status != NULL)
		*status = _status;

	if(tag != dev->tag) return USBSTORAGE_ETAG;

	return USBSTORAGE_OK;
}

static struct {
    u64 ticks[4],max[4],worst[4],worst_total;
    unsigned calls[4],commands,retries,errors,slow100,slow500,bounce;
    u32 worst_len; s32 last_error;
} bot_prof;
void turbo_bot_reset(void){memset(&bot_prof,0,sizeof bot_prof);memset(&ipc_prof,0,sizeof ipc_prof);ipc_previous_return=0;}
void turbo_ipc_diag(char *b,int n){
    snprintf(b,n,"samples=%u missing=%u gaps=%u ios_us=%" PRIu64 " wake_us=%" PRIu64 " submit_us=%" PRIu64 " gap_us=%" PRIu64 " ios_max_us=%" PRIu64 " wake_max_us=%" PRIu64 " gap_max_us=%" PRIu64 " slow_ios=%u slow_wake=%u worst_ios_us=%" PRIu64 " worst_wake_us=%" PRIu64,
    ipc_prof.samples,ipc_prof.missing,ipc_prof.gaps,(uint64_t)ticks_to_microsecs(ipc_prof.ios),(uint64_t)ticks_to_microsecs(ipc_prof.wake),(uint64_t)ticks_to_microsecs(ipc_prof.submit),(uint64_t)ticks_to_microsecs(ipc_prof.gap),(uint64_t)ticks_to_microsecs(ipc_prof.ios_max),(uint64_t)ticks_to_microsecs(ipc_prof.wake_max),(uint64_t)ticks_to_microsecs(ipc_prof.gap_max),ipc_prof.slow_ios,ipc_prof.slow_wake,(uint64_t)ticks_to_microsecs(ipc_prof.worst_ios),(uint64_t)ticks_to_microsecs(ipc_prof.worst_wake));
}
/* Distinct DMA buffers and callbacks. No CBW/CSW overlap; up to three data requests
 * from the same SCSI WRITE may be outstanding. No reuse before callback drain. */
static unsigned queue_mode=1;
/* Session-selected SCSI READ data chunk only; no change to write or IPC buffers. */
#define READ_MAX_BYTES 65024u
_Static_assert(READ_MAX_BYTES <= UINT16_MAX && READ_MAX_BYTES % 512 == 0, "READ USB length must fit u16 and sectors");
static unsigned read_bulk_bytes=16384;
static bool read_prof_on;
static struct {unsigned calls,full,short_reads,bounce,errors,max,commands,exact_commands,command_errors;u64 bytes,ticks,max_ticks,command_tail_bytes;} read_dma_prof;
void turbo_readbulk_set(unsigned bytes){read_bulk_bytes=(bytes==32768||bytes==49152||bytes==57344||bytes==59392||bytes==61440||bytes==63488||bytes==READ_MAX_BYTES)?bytes:16384;}
unsigned turbo_readbulk_get(void){return read_bulk_bytes;}
void turbo_read_dma_begin(void){memset(&read_dma_prof,0,sizeof read_dma_prof);read_prof_on=true;}
void turbo_read_dma_end(void){read_prof_on=false;}
void turbo_read_align_diag(char *b,int n){snprintf(b,n,"commands=%u exact_commands=%u tail_commands=%u tail_bytes=%" PRIu64 " command_errors=%u",read_dma_prof.commands,read_dma_prof.exact_commands,read_dma_prof.commands-read_dma_prof.exact_commands,(uint64_t)read_dma_prof.command_tail_bytes,read_dma_prof.command_errors);}
void turbo_read_dma_diag(char *b,int n){snprintf(b,n,"calls=%u full=%u short=%u bounce=%u errors=%u max_bytes=%u bytes=%" PRIu64 " elapsed_us=%" PRIu64 " max_us=%" PRIu64,read_dma_prof.calls,read_dma_prof.full,read_dma_prof.short_reads,read_dma_prof.bounce,read_dma_prof.errors,read_dma_prof.max,(uint64_t)read_dma_prof.bytes,(uint64_t)ticks_to_microsecs(read_dma_prof.ticks),(uint64_t)ticks_to_microsecs(read_dma_prof.max_ticks));}


static bool direct_dma=true;
static unsigned direct_count,bounce_count;
void turbo_direct_set(unsigned enabled){direct_dma=enabled!=0;}
void turbo_direct_diag(char *b,int n){snprintf(b,n,"enabled=%u direct=%u bounce=%u",direct_dma,direct_count,bounce_count);}
static bool queue_failed;
static struct {unsigned pairs,submitted,completed,cancelled,errors,timeouts,drain_waits;u64 elapsed,max;} queue_prof;
static struct {unsigned writes,exact,short_requests,min_tail,max_tail;u64 bytes,tail_bytes;} align_prof;
static unsigned rolling_pace_us;
/* Spread each command's data over time instead of bursting, so Ethernet keeps getting USB turns.
 * Bytes per second; 0 = original full-speed bursts. */
static unsigned rolling_rate;
static struct {unsigned waits;u64 ticks;} rate_prof;
void turbo_write_rate_set(unsigned kb_per_s){rolling_rate=kb_per_s>=8000&&kb_per_s<=30000?kb_per_s*1000u:0;rate_prof.waits=0;rate_prof.ticks=0;}
void turbo_write_rate_diag(char *b,int n){snprintf(b,n,"waits=%u wait_us=%u",rate_prof.waits,(unsigned)ticks_to_microsecs(rate_prof.ticks));}
/* Only the filesystem writer selects depth, before entering fwrite. A SCSI
 * command snapshots it; no slot indexing changes while requests are live. */
static unsigned adaptive_mode,adaptive_target=2;
static struct {unsigned samples,low,high,switches,depth1,depth2,depth3,peak;} adaptive_prof;
void turbo_adapt_set(unsigned mode){adaptive_mode=mode<=2?mode:0;adaptive_target=adaptive_mode==1?1:2;}
void turbo_adapt_sample(unsigned occupied){
    if(!adaptive_mode)return;
    ++adaptive_prof.samples;if(occupied>adaptive_prof.peak)adaptive_prof.peak=occupied;
    unsigned next=adaptive_mode+(occupied>=2?1:0);
    if(occupied>=2)++adaptive_prof.high;else ++adaptive_prof.low;
    if(next!=adaptive_target){++adaptive_prof.switches;adaptive_target=next;}
}
void turbo_adapt_diag(char *b,int n){snprintf(b,n,"samples=%u low=%u high=%u switches=%u depth1=%u depth2=%u depth3=%u peak_slots=%u",adaptive_prof.samples,adaptive_prof.low,adaptive_prof.high,adaptive_prof.switches,adaptive_prof.depth1,adaptive_prof.depth2,adaptive_prof.depth3,adaptive_prof.peak);}

static struct {unsigned waits;u64 ticks,max_ticks;} pace_prof;
void turbo_rolling_pace_set(unsigned us){rolling_pace_us=(us==10||us==25||us==50)?us:0;}
void turbo_rolling_pace_diag(char *b,int n){snprintf(b,n,"waits=%u elapsed_us=%" PRIu64 " max_us=%" PRIu64,pace_prof.waits,(uint64_t)ticks_to_microsecs(pace_prof.ticks),(uint64_t)ticks_to_microsecs(pace_prof.max_ticks));}

void turbo_align_diag(char *b,int n){snprintf(b,n,"rolling_writes=%u exact=%u short_requests=%u bytes=%" PRIu64 " tail_bytes=%" PRIu64 " min_tail=%u max_tail=%u",align_prof.writes,align_prof.exact,align_prof.short_requests,(uint64_t)align_prof.bytes,(uint64_t)align_prof.tail_bytes,align_prof.min_tail,align_prof.max_tail);}
#define QUEUED_TRANSFER_SIZE (32*1024)
/* Static bounce space only; not allocated from the IOS IPC heap. */
#define ROLLING_MAX_BYTES 65024u
static unsigned char pair_buf[3][ROLLING_MAX_BYTES] ATTRIBUTE_ALIGN(32);
_Static_assert(ROLLING_MAX_BYTES <= UINT16_MAX && ROLLING_MAX_BYTES % 512 == 0, "USB DMA size must fit u16 and sectors");
/* Optional rolling data-phase telemetry. A slot's callback publishes its
 * timestamp before posting the same completion semaphore as before. */
static bool contention_on;
static struct {unsigned samples,missing,slow10,slow100,wake1,refills;u64 latency,wake,submit,refill,latency_max,wake_max,refill_max;} contention_prof;
void turbo_contention_set(unsigned on){contention_on=!!on;}
void turbo_contention_diag(char *b,int n){snprintf(b,n,"samples=%u missing=%u slow10ms=%u slow100ms=%u wake1ms=%u refills=%u latency_us=%" PRIu64 " wake_us=%" PRIu64 " submit_us=%" PRIu64 " refill_us=%" PRIu64 " latency_max_us=%" PRIu64 " wake_max_us=%" PRIu64 " refill_max_us=%" PRIu64,contention_prof.samples,contention_prof.missing,contention_prof.slow10,contention_prof.slow100,contention_prof.wake1,contention_prof.refills,(uint64_t)ticks_to_microsecs(contention_prof.latency),(uint64_t)ticks_to_microsecs(contention_prof.wake),(uint64_t)ticks_to_microsecs(contention_prof.submit),(uint64_t)ticks_to_microsecs(contention_prof.refill),(uint64_t)ticks_to_microsecs(contention_prof.latency_max),(uint64_t)ticks_to_microsecs(contention_prof.wake_max),(uint64_t)ticks_to_microsecs(contention_prof.refill_max));}
struct pair_slot {sem_t sem;volatile s32 result;bool pending,trace;u64 started,returned,callback;};
static struct pair_slot pair_slot[3];
static bool persistent_sem=true;
static unsigned sem_ready;
void turbo_sem_set(unsigned enabled){persistent_sem=enabled!=0;}
unsigned turbo_sem_get(void){return persistent_sem;}
void turbo_queue_set(unsigned depth){queue_mode=depth>=1&&depth<=3?depth:1;if(queue_mode>1)queue_failed=false;}
void turbo_queue_reset(void){memset(&queue_prof,0,sizeof queue_prof);memset(&align_prof,0,sizeof align_prof);memset(&pace_prof,0,sizeof pace_prof);memset(&adaptive_prof,0,sizeof adaptive_prof);memset(&contention_prof,0,sizeof contention_prof);direct_count=bounce_count=0;}
void turbo_queue_diag(char *b,int n){
    snprintf(b,n,"pairs=%u submitted=%u completed=%u cancelled=%u errors=%u timeouts=%u drain_waits=%u pair_us=%" PRIu64 " pair_max_us=%" PRIu64 " failed=%u",queue_prof.pairs,queue_prof.submitted,queue_prof.completed,queue_prof.cancelled,queue_prof.errors,queue_prof.timeouts,queue_prof.drain_waits,(uint64_t)ticks_to_microsecs(queue_prof.elapsed),(uint64_t)ticks_to_microsecs(queue_prof.max),(unsigned)queue_failed);
}
static s32 pair_complete(s32 result,void *arg){struct pair_slot *slot=arg;if(slot->trace)slot->callback=gettime();slot->result=result;LWP_SemPost(slot->sem);return 0;}
static s32 pair_write(usbstorage_handle *dev,u8 ep,const u8 *src,u32 timeout,unsigned depth){
    struct timespec limit={.tv_sec=timeout,.tv_nsec=0};
    s32 result=USBSTORAGE_OK;unsigned initialized=0;u64 start=gettime();
    ++queue_prof.pairs;
    void *dma[3];
    for(unsigned i=0;i<depth;i++){
        pair_slot[i].pending=false;pair_slot[i].trace=false;pair_slot[i].result=USBSTORAGE_PROCESSING;
        if(i>=sem_ready){
            if(LWP_SemInit(&pair_slot[i].sem,0,1)!=0){result=IPC_ENOMEM;break;}
            ++sem_ready;
        }
        ++initialized;
        const u8 *p=src+i*QUEUED_TRANSFER_SIZE;
        if(direct_dma&&SYS_IsDMAAddress(p,32)&&SYS_IsDMAAddress(p+QUEUED_TRANSFER_SIZE,1)){dma[i]=(void*)p;++direct_count;}
        else{memcpy(pair_buf[i],p,QUEUED_TRANSFER_SIZE);dma[i]=pair_buf[i];++bounce_count;}
    }
    if(initialized==depth){
        for(unsigned i=0;i<depth;i++){
            s32 r=USB_WriteBlkMsgAsync(dev->usb_fd,ep,QUEUED_TRANSFER_SIZE,dma[i],pair_complete,&pair_slot[i]);
            if(r<0){result=r;break;}
            pair_slot[i].pending=true;++queue_prof.submitted;
        }
        if(result>=0){
            for(unsigned i=0;i<depth;i++){
                if(LWP_SemTimedWait(pair_slot[i].sem,&limit)!=0){++queue_prof.timeouts;result=USBSTORAGE_ETIMEDOUT;break;}
                pair_slot[i].pending=false;++queue_prof.completed;
                if(pair_slot[i].result!=QUEUED_TRANSFER_SIZE){result=pair_slot[i].result<0?pair_slot[i].result:USBSTORAGE_EDATARESIDUE;break;}
            }
        }
    }
    if(result<0){
        ++queue_prof.errors;queue_failed=true;
        bool pending=false;for(unsigned i=0;i<initialized;i++)pending|=pair_slot[i].pending;
        if(pending){++queue_prof.cancelled;USB_ClearHalt(dev->usb_fd,ep); }
        // Cancellation may complete asynchronously. Never free a semaphore or DMA buffer
        // while IOS still owns it. A nonresponding IOS can require a console restart.
        for(unsigned i=0;i<initialized;i++)while(pair_slot[i].pending){
            if(LWP_SemTimedWait(pair_slot[i].sem,&limit)==0){pair_slot[i].pending=false;++queue_prof.completed;}
            else {++queue_prof.drain_waits;printf("USB queue recovery: waiting for IOS callback; do not unplug storage.\n");}
        }
    }
    if(!persistent_sem||result<0){for(unsigned i=0;i<sem_ready;i++)LWP_SemDestroy(pair_slot[i].sem);sem_ready=0;}
    u64 elapsed=gettime()-start;queue_prof.elapsed+=elapsed;if(elapsed>queue_prof.max)queue_prof.max=elapsed;
    return result<0?result:(s32)(depth*QUEUED_TRANSFER_SIZE);
}
/* Rolling FIFO: submit at most three data requests, reap in submission
 * order, and refill the reaped slot only after IOS returns ownership.
 * No CBW/CSW overlap or changes to IPC buffer allocation. */
static bool rolling_write_enabled=false;
static unsigned rolling_bulk_bytes=QUEUED_TRANSFER_SIZE;
void turbo_writebulk_set(unsigned bytes){rolling_bulk_bytes=(bytes==49152||bytes==57344||bytes==59392||bytes==61440||bytes==63488||bytes==ROLLING_MAX_BYTES)?bytes:QUEUED_TRANSFER_SIZE;}
void turbo_rolling_set(unsigned enabled){rolling_write_enabled=enabled!=0;}
static s32 rolling_write(usbstorage_handle *dev,u8 ep,const u8 *src,u32 timeout,u32 len){
    const unsigned chunk=rolling_bulk_bytes;
    unsigned tail=len%chunk; ++align_prof.writes;align_prof.bytes+=len;
    if(tail){++align_prof.short_requests;align_prof.tail_bytes+=tail;if(!align_prof.min_tail||tail<align_prof.min_tail)align_prof.min_tail=tail;if(tail>align_prof.max_tail)align_prof.max_tail=tail;}else ++align_prof.exact;
    const unsigned total=1+(len-1)/chunk;
    const unsigned selected=adaptive_mode?adaptive_target:queue_mode;
    const unsigned depth=selected<total?selected:total;
    if(depth==1)++adaptive_prof.depth1;else if(depth==2)++adaptive_prof.depth2;else if(depth==3)++adaptive_prof.depth3;
    struct timespec limit={.tv_sec=timeout,.tv_nsec=0};
    unsigned submitted=0,retired=0;
    const bool trace=contention_on;u64 previous_retire=0;
    s32 result=USBSTORAGE_OK;
    u64 start=gettime();
    ++queue_prof.pairs;
    for(unsigned i=0;i<depth;i++)pair_slot[i].pending=false;
    for(unsigned i=0;i<depth;i++){
        if(i>=sem_ready){
            if(LWP_SemInit(&pair_slot[i].sem,0,1)!=0){result=IPC_ENOMEM;break;}
            ++sem_ready;
        }
    }
    while(result>=0&&retired<total){
        while(submitted<total&&submitted-retired<depth){
            unsigned i=submitted%depth;
            unsigned offset=submitted*chunk;
            unsigned n=len-offset<chunk?len-offset:chunk;
            if(!n||n>ROLLING_MAX_BYTES||n>UINT16_MAX){result=IPC_EINVAL;break;}
            const u8 *p=src+offset;
            void *dma;
            if(direct_dma&&SYS_IsDMAAddress(p,32)&&SYS_IsDMAAddress(p+n,1)){dma=(void*)p;++direct_count;}
            else{memcpy(pair_buf[i],p,n);dma=pair_buf[i];++bounce_count;}
            /* Prime the initial queue without delay. Only yield before a refill,
               after the previous owner has completed. Never delay callbacks. */
            if(rolling_pace_us && submitted>=depth){
                u64 t=gettime();usleep(rolling_pace_us);u64 elapsed=gettime()-t;
                ++pace_prof.waits;pace_prof.ticks+=elapsed;
                if(elapsed>pace_prof.max_ticks)pace_prof.max_ticks=elapsed;
            }
            if(rolling_rate&&submitted){
                /* Chunk k starts no earlier than its place on an even schedule. */
                u64 due=start+microsecs_to_ticks((u64)offset*1000000u/rolling_rate),t=gettime();
                if(t<due){unsigned us=(unsigned)ticks_to_microsecs(due-t);if(us>20000)us=20000;if(us>=20){usleep(us);++rate_prof.waits;rate_prof.ticks+=gettime()-t;}}
            }
            pair_slot[i].result=USBSTORAGE_PROCESSING;
            pair_slot[i].trace=trace;
            if(trace){
                pair_slot[i].callback=0;pair_slot[i].started=gettime();
                if(previous_retire){u64 gap=pair_slot[i].started-previous_retire;++contention_prof.refills;contention_prof.refill+=gap;if(gap>contention_prof.refill_max)contention_prof.refill_max=gap;previous_retire=0;}
            }
            s32 r=USB_WriteBlkMsgAsync(dev->usb_fd,ep,(u16)n,dma,pair_complete,&pair_slot[i]);
            if(trace)pair_slot[i].returned=gettime();
            if(r<0){result=r;break;}
            pair_slot[i].pending=true;++submitted;++queue_prof.submitted;
        }
        if(result<0)break;
        unsigned i=retired%depth;
        if(LWP_SemTimedWait(pair_slot[i].sem,&limit)!=0){++queue_prof.timeouts;result=USBSTORAGE_ETIMEDOUT;break;}
        if(trace){
            u64 now=gettime(),cb=pair_slot[i].callback,begin=pair_slot[i].started;
            previous_retire=now;
            if(cb>=begin&&cb<=now){
                u64 lat=cb-begin,wake=now-cb;++contention_prof.samples;
                contention_prof.latency+=lat;contention_prof.wake+=wake;contention_prof.submit+=pair_slot[i].returned-begin;
                if(lat>contention_prof.latency_max)contention_prof.latency_max=lat;
                if(wake>contention_prof.wake_max)contention_prof.wake_max=wake;
                if(ticks_to_microsecs(lat)>=10000)++contention_prof.slow10;
                if(ticks_to_microsecs(lat)>=100000)++contention_prof.slow100;
                if(ticks_to_microsecs(wake)>=1000)++contention_prof.wake1;
            }else ++contention_prof.missing;
        }
        unsigned offset=retired*chunk;
        unsigned expected=len-offset<chunk?len-offset:chunk;
        pair_slot[i].pending=false;++retired;++queue_prof.completed;
        if(pair_slot[i].result!=(s32)expected){result=pair_slot[i].result<0?pair_slot[i].result:USBSTORAGE_EDATARESIDUE;break;}
    }
    if(result<0){
        ++queue_prof.errors;queue_failed=true;
        bool pending=false;for(unsigned i=0;i<depth;i++)pending|=pair_slot[i].pending;
        if(pending){++queue_prof.cancelled;USB_ClearHalt(dev->usb_fd,ep);}
        for(unsigned i=0;i<depth;i++)while(pair_slot[i].pending){
            if(LWP_SemTimedWait(pair_slot[i].sem,&limit)==0){pair_slot[i].pending=false;++queue_prof.completed;}
            else{++queue_prof.drain_waits;printf("USB rolling recovery: waiting for IOS callback; do not unplug storage.\n");}
        }
    }
    if(!persistent_sem||result<0){for(unsigned i=0;i<sem_ready;i++)LWP_SemDestroy(pair_slot[i].sem);sem_ready=0;}
    u64 elapsed=gettime()-start;queue_prof.elapsed+=elapsed;if(elapsed>queue_prof.max)queue_prof.max=elapsed;
    return result<0?result:(s32)len;
}
static void bot_phase(unsigned i,u64 start,u64 *cycle){
    u64 t=gettime()-start;bot_prof.ticks[i]+=t;++bot_prof.calls[i];
    if(t>bot_prof.max[i])bot_prof.max[i]=t;
    cycle[i]+=t;
}
void turbo_bot_diag(char *b,int n){
    snprintf(b,n,"cmds=%u chunks=%u bounce=%u retries=%u errors=%u last_error=%d cbw_us=%" PRIu64 " data_us=%" PRIu64 " csw_us=%" PRIu64 " reset_us=%" PRIu64 " cbw_max=%" PRIu64 " data_max=%" PRIu64 " csw_max=%" PRIu64 " reset_max=%" PRIu64 " slow100=%u slow500=%u worst_len=%u worst_total_us=%" PRIu64 " worst_cbw_us=%" PRIu64 " worst_data_us=%" PRIu64 " worst_csw_us=%" PRIu64 " worst_reset_us=%" PRIu64,
    bot_prof.commands,bot_prof.calls[1],bot_prof.bounce,bot_prof.retries,bot_prof.errors,bot_prof.last_error,
    (uint64_t)ticks_to_microsecs(bot_prof.ticks[0]),(uint64_t)ticks_to_microsecs(bot_prof.ticks[1]),(uint64_t)ticks_to_microsecs(bot_prof.ticks[2]),(uint64_t)ticks_to_microsecs(bot_prof.ticks[3]),
    (uint64_t)ticks_to_microsecs(bot_prof.max[0]),(uint64_t)ticks_to_microsecs(bot_prof.max[1]),(uint64_t)ticks_to_microsecs(bot_prof.max[2]),(uint64_t)ticks_to_microsecs(bot_prof.max[3]),bot_prof.slow100,bot_prof.slow500,bot_prof.worst_len,(uint64_t)ticks_to_microsecs(bot_prof.worst_total),
    (uint64_t)ticks_to_microsecs(bot_prof.worst[0]),(uint64_t)ticks_to_microsecs(bot_prof.worst[1]),(uint64_t)ticks_to_microsecs(bot_prof.worst[2]),(uint64_t)ticks_to_microsecs(bot_prof.worst[3]));
}
#ifdef TURBO_FAULT
/* Test build only: pretend the status of the next write commands never arrived. */
static volatile unsigned usb_fault;
void turbo_usb_fault(unsigned n){usb_fault=n;}
#endif
static s32 __cycle(usbstorage_handle *dev, u8 lun, u8 *buffer, u32 len, u8 *cb, u8 cbLen, u8 write, u8 *_status, u32 *_dataResidue)
{
	s32 retval = USBSTORAGE_OK;

	u8 status=0;
	u32 dataResidue = 0;
	u16 max_size;
	u8 ep = write ? dev->ep_out : dev->ep_in;
	s8 retries = USBSTORAGE_CYCLE_RETRIES + 1;
    const bool profile=write && (cb[0]==SCSI_WRITE_10 || cb[0]==SCSI_WRITE_16);
    const bool read_observe=read_prof_on && !write && (cb[0]==SCSI_READ_10 || cb[0]==SCSI_READ_16);
    if(read_observe){++read_dma_prof.commands;unsigned tail=len%read_bulk_bytes;if(!tail)++read_dma_prof.exact_commands;else read_dma_prof.command_tail_bytes+=tail;}
    u64 start=0, phase=0, cycle[4]={0};
    if(profile){start=gettime();++bot_prof.commands;}
	
	if(usb2_mode)
		max_size=(!write && (cb[0]==SCSI_READ_10 || cb[0]==SCSI_READ_16)) ? read_bulk_bytes : MAX_TRANSFER_SIZE_V5;
	else
		max_size=MAX_TRANSFER_SIZE_V0;

	LWP_MutexLock(dev->lock);
    ipc_watch=profile;ipc_previous_return=0;
	do
	{
		u8 *_buffer = buffer;
		u32 _len = len;
		retries--;

		if(retval == USBSTORAGE_ETIMEDOUT)
			break;

		if(profile)phase=gettime();
		retval = __send_cbw(dev, lun, len, (write ? CBW_OUT:CBW_IN), cb, cbLen);
		if(profile)bot_phase(0,phase,cycle);

		while(_len > 0 && retval >= 0)
		{
			u32 thisLen = _len > max_size ? max_size : _len;
            if(profile)phase=gettime();
            unsigned depth=_len/QUEUED_TRANSFER_SIZE;
            if(depth>queue_mode)depth=queue_mode;
            /* Split final four chunks into two pairs, avoiding a synchronous tail. */
            if(depth==3 && _len/QUEUED_TRANSFER_SIZE==4)depth=2;
            if(profile&&rolling_write_enabled&&queue_mode>=2&&queue_mode<=3&&!queue_failed&&usb2_mode&&dev->usb_fd<-1&&_len>=2*rolling_bulk_bytes){
                /* Preserve the original 32 KiB path; larger requests can include
                   a final sector-aligned short request in the same FIFO. */
                u32 rolling_len=rolling_bulk_bytes==QUEUED_TRANSFER_SIZE?(_len/QUEUED_TRANSFER_SIZE)*QUEUED_TRANSFER_SIZE:_len;
                ipc_previous_return=0;
                retval=rolling_write(dev,ep,_buffer,usbtimeout,rolling_len);
                ipc_previous_return=0;
                bot_phase(1,phase,cycle);bot_prof.calls[1]+=(rolling_len-1)/rolling_bulk_bytes;
                if(retval==(s32)rolling_len){_len-=retval;_buffer+=retval;}
                else if(retval>=0)retval=USBSTORAGE_EDATARESIDUE;
                continue;
            }
            if(profile&&queue_mode>1&&!queue_failed&&usb2_mode&&dev->usb_fd<-1&&depth>=2){
                ipc_previous_return=0;
                retval=pair_write(dev,ep,_buffer,usbtimeout,depth);
                ipc_previous_return=0;
                bot_phase(1,phase,cycle);bot_prof.calls[1]+=depth-1;
                if(retval==(s32)(depth*QUEUED_TRANSFER_SIZE)){_len-=retval;_buffer+=retval;}
                else if(retval>=0)retval=USBSTORAGE_EDATARESIDUE;
                continue;
            }

            u64 read_tick=read_observe?gettime():0;
			if (!SYS_IsDMAAddress(_buffer, 32) || !SYS_IsDMAAddress(_buffer + thisLen, 1)) {
				if(read_observe)++read_dma_prof.bounce;
				if(profile)++bot_prof.bounce;
				if (thisLen > dev->buffer_size)
					thisLen = dev->buffer_size;

				if (write) memcpy(dev->buffer, _buffer, thisLen);
				retval = __USB_BlkMsgTimeout(dev, ep, thisLen, dev->buffer, usbtimeout);
				if (!write && retval > 0)
					memcpy(_buffer, dev->buffer, retval);
			} else
				retval = __USB_BlkMsgTimeout(dev, ep, thisLen, _buffer, usbtimeout);

            if(read_observe){
                u64 elapsed=gettime()-read_tick;++read_dma_prof.calls;read_dma_prof.ticks+=elapsed;
                if(elapsed>read_dma_prof.max_ticks)read_dma_prof.max_ticks=elapsed;
                if(thisLen>read_dma_prof.max)read_dma_prof.max=thisLen;
                if(thisLen==read_bulk_bytes)++read_dma_prof.full;else ++read_dma_prof.short_reads;
                if(retval==(s32)thisLen)read_dma_prof.bytes+=thisLen;else ++read_dma_prof.errors;
            }
            if(profile)bot_phase(1,phase,cycle);
			if (retval == thisLen) {
				_len -= retval;
				_buffer += retval;
			}
			else if (retval != USBSTORAGE_ETIMEDOUT)
				retval = USBSTORAGE_EDATARESIDUE;
		}

		if (retval >= 0){
            if(profile)phase=gettime();
			retval = __read_csw(dev, &status, &dataResidue, usbtimeout);
            if(profile)bot_phase(2,phase,cycle);
#ifdef TURBO_FAULT
            if(profile&&retval>=0&&usb_fault){--usb_fault;retval=USBSTORAGE_ETIMEDOUT;}
#endif
        }

		if (retval < 0) {
            if(profile){++bot_prof.errors;bot_prof.last_error=retval;phase=gettime();}
			if (__usbstorage_reset(dev) == USBSTORAGE_ETIMEDOUT)
				retval = USBSTORAGE_ETIMEDOUT;
            if(profile){bot_phase(3,phase,cycle);if(queue_mode>1){queue_failed=true;retries=0;}else if(retval!=USBSTORAGE_ETIMEDOUT&&retries>0)++bot_prof.retries;}
		}
	} while (retval < 0 && retries > 0);
    if(profile){
        u64 elapsed=gettime()-start;
        u64 us=ticks_to_microsecs(elapsed);
        if(us>=100000)++bot_prof.slow100;
        if(us>=500000)++bot_prof.slow500;
        if(elapsed>bot_prof.worst_total){bot_prof.worst_total=elapsed;bot_prof.worst_len=len;memcpy(bot_prof.worst,cycle,sizeof cycle);}
    }
    if(read_observe&&(retval<0||status||dataResidue))++read_dma_prof.command_errors;
    ipc_watch=false;ipc_previous_return=0;
	LWP_MutexUnlock(dev->lock);

	if(_status != NULL)
		*_status = status;
	if(_dataResidue != NULL)
		*_dataResidue = dataResidue;

	return retval;
}

static s32 __usbstorage_clearerrors(usbstorage_handle *dev, u8 lun)
{
	s32 retval;
	u8 cmd[6];
	u8 sense[SCSI_SENSE_REPLY_SIZE];
	u8 status = 0;

	memset(cmd, 0, sizeof(cmd));
	cmd[0] = SCSI_TEST_UNIT_READY;

	retval = __cycle(dev, lun, NULL, 0, cmd, sizeof(cmd), 0, &status, NULL);
	if (retval < 0) return retval;

	if (status)
	{
		cmd[0] = SCSI_REQUEST_SENSE;
		cmd[4] = SCSI_SENSE_REPLY_SIZE;
		memset(sense, 0, SCSI_SENSE_REPLY_SIZE);
		retval = __cycle(dev, lun, sense, SCSI_SENSE_REPLY_SIZE, cmd, sizeof(cmd), 0, NULL, NULL);
		if (retval>=0) {
			switch (sense[2]&0xF) {
				case SCSI_SENSE_NOT_READY:
					return USBSTORAGE_EINIT;
				case SCSI_SENSE_MEDIUM_ERROR:
				case SCSI_SENSE_HARDWARE_ERROR:
					return USBSTORAGE_ESENSE;
			}
		}
	}

	return retval;
}

static s32 __usbstorage_reset(usbstorage_handle *dev)
{
	u32 t = usbtimeout;
	usbtimeout = 1;
	s32 retval = __USB_CtrlMsgTimeout(dev, (USB_CTRLTYPE_DIR_HOST2DEVICE | USB_CTRLTYPE_TYPE_CLASS | USB_CTRLTYPE_REC_INTERFACE), USBSTORAGE_RESET, 0, dev->interface, 0, NULL);
	usbtimeout = t;
	usleep(60*1000);
	USB_ClearHalt(dev->usb_fd, dev->ep_in);usleep(10000); //from http://www.usb.org/developers/devclass_docs/usbmassbulk_10.pdf
	USB_ClearHalt(dev->usb_fd, dev->ep_out);usleep(10000);
	return retval;
}

s32 USBStorage_Open(usbstorage_handle *dev, s32 device_id, u16 vid, u16 pid)
{
	s32 retval = -1;
	u8 conf = -1;
	u8 *max_lun;
	u32 iConf, iInterface, iEp;
	usb_devdesc udd;
	usb_configurationdesc *ucd;
	usb_interfacedesc *uid;
	usb_endpointdesc *ued;

	max_lun = __lwp_heap_allocate(&__heap, 1);
	if (!max_lun)
		return IPC_ENOMEM;

	memset(dev, 0, sizeof(*dev));
	dev->usb_fd = -1;

	dev->tag = TAG_START;

	if (LWP_MutexInit(&dev->lock, false) != 0)
		goto free_and_return;

	if (SYS_CreateAlarm(&dev->alarm) != 0)
		goto free_and_return;

	retval = USB_OpenDevice(device_id, vid, pid, &dev->usb_fd);
	if (retval < 0)
		goto free_and_return;

	retval = USB_GetDescriptors(dev->usb_fd, &udd);
	if (retval < 0)
		goto free_and_return;

	for (iConf = 0; iConf < udd.bNumConfigurations; iConf++) {
		ucd = &udd.configurations[iConf];
		for (iInterface = 0; iInterface < ucd->bNumInterfaces; iInterface++) {
			uid = &ucd->interfaces[iInterface];
			if(uid->bInterfaceClass    == USB_CLASS_MASS_STORAGE && /*
				   (uid->bInterfaceSubClass == MASS_STORAGE_SCSI_COMMANDS
					|| uid->bInterfaceSubClass == MASS_STORAGE_RBC_COMMANDS
					|| uid->bInterfaceSubClass == MASS_STORAGE_ATA_COMMANDS
					|| uid->bInterfaceSubClass == MASS_STORAGE_QIC_COMMANDS
					|| uid->bInterfaceSubClass == MASS_STORAGE_UFI_COMMANDS
					|| uid->bInterfaceSubClass == MASS_STORAGE_SFF8070_COMMANDS) &&*/
				   uid->bInterfaceProtocol == MASS_STORAGE_BULK_ONLY)
			{
				
				if (uid->bNumEndpoints < 2)
					continue;

				dev->ep_in = dev->ep_out = 0;
				for (iEp = 0; iEp < uid->bNumEndpoints; iEp++) {
					ued = &uid->endpoints[iEp];
					if (ued->bmAttributes != USB_ENDPOINT_BULK)
						continue;

					if (ued->bEndpointAddress & USB_ENDPOINT_IN) {
						dev->ep_in = ued->bEndpointAddress;
					}
					else {
						dev->ep_out = ued->bEndpointAddress;
						if(ued->wMaxPacketSize > 64 && (dev->usb_fd>=0x20 || dev->usb_fd<-1)) 
							usb2_mode=true;
						else 
							usb2_mode=false;
					}
				}

				if (dev->ep_in != 0 && dev->ep_out != 0) {
					dev->configuration = ucd->bConfigurationValue;
					dev->interface = uid->bInterfaceNumber;
					dev->altInterface = uid->bAlternateSetting;
					goto found;
				}
			}
		}
	}

	USB_FreeDescriptors(&udd);
	retval = USBSTORAGE_ENOINTERFACE;
	goto free_and_return;

found:
	dev->bInterfaceSubClass = uid->bInterfaceSubClass;

	USB_FreeDescriptors(&udd);

	retval = USBSTORAGE_EINIT;
	// some devices return an error, ignore it
	USB_GetConfiguration(dev->usb_fd, &conf);

	if (conf != dev->configuration) USB_SetConfiguration(dev->usb_fd, dev->configuration);
	if (dev->altInterface !=0) USB_SetAlternativeInterface(dev->usb_fd, dev->interface, dev->altInterface);

	if(!usb2_mode)
		retval = USBStorage_Reset(dev);

	dev->suspended = 0;

	LWP_MutexLock(dev->lock);
	retval = __USB_CtrlMsgTimeout(dev, (USB_CTRLTYPE_DIR_DEVICE2HOST | USB_CTRLTYPE_TYPE_CLASS | USB_CTRLTYPE_REC_INTERFACE), USBSTORAGE_GET_MAX_LUN, 0, dev->interface, 1, max_lun);
	LWP_MutexUnlock(dev->lock);
	
	if (retval < 0)
		dev->max_lun = 1;
	else
		dev->max_lun = *max_lun + 1;

	if (retval == USBSTORAGE_ETIMEDOUT)
		goto free_and_return;

	retval = USBSTORAGE_OK;
	dev->sector_size = (u32 *) calloc(dev->max_lun, sizeof(u32));
	if(!dev->sector_size) {
		retval = IPC_ENOMEM;
		goto free_and_return;
	}

	dev->n_sectors = (u64 *) calloc(dev->max_lun, sizeof(u64));
	if(!dev->n_sectors) {
		retval = IPC_ENOMEM;
		goto free_and_return;
	}

	/* taken from linux usbstorage module (drivers/usb/storage/transport.c)
	 *
	 * Some devices (i.e. Iomega Zip100) need this -- apparently
	 * the bulk pipes get STALLed when the GetMaxLUN request is
	 * processed.   This is, in theory, harmless to all other devices
	 * (regardless of if they stall or not).
	 *
	 * 8/9/10: If anyone wants to actually use a Zip100, they can add this back.
	 * But for now, it seems to be breaking things more than it is helping.
	 */
	//USB_ClearHalt(dev->usb_fd, dev->ep_in);
	//USB_ClearHalt(dev->usb_fd, dev->ep_out);

	if(!dev->buffer_size)
		dev->buffer_size = MAX_TRANSFER_SIZE_V0;

	if(!dev->buffer)
		dev->buffer = __lwp_heap_allocate(&__heap, dev->buffer_size);

	if(!dev->buffer) {
		retval = IPC_ENOMEM;
	} else {
		USB_DeviceRemovalNotifyAsync(dev->usb_fd,__usb_deviceremoved_cb,dev);
		retval = USBSTORAGE_OK;
	}

free_and_return:
	if (max_lun)
		__lwp_heap_free(&__heap, max_lun);

	if (retval < 0) {
		USBStorage_Close(dev);
		return retval;
	}

	return 0;
}

s32 USBStorage_Close(usbstorage_handle *dev)
{
	__mounted = false;
	__lun = 0;
	__vid = 0;
	__pid = 0;

	if (dev->usb_fd != -1)
		USB_CloseDevice(&dev->usb_fd);

	LWP_MutexDestroy(dev->lock);
	SYS_RemoveAlarm(dev->alarm);

	free(dev->sector_size);
	free(dev->n_sectors);

	if (dev->buffer)
		__lwp_heap_free(&__heap, dev->buffer);

	memset(dev, 0, sizeof(*dev));
	dev->usb_fd = -1;
	return 0;
}

s32 USBStorage_Reset(usbstorage_handle *dev)
{
	s32 retval;

	LWP_MutexLock(dev->lock);
	retval = __usbstorage_reset(dev);
	LWP_MutexUnlock(dev->lock);

	return retval;
}

s32 USBStorage_GetMaxLUN(usbstorage_handle *dev)
{
	return dev->max_lun;
}

s32 USBStorage_MountLUN(usbstorage_handle *dev, u8 lun)
{
	s32 retval;

	if(lun >= dev->max_lun)
		return IPC_EINVAL;

	usleep(50);
	retval = __usbstorage_clearerrors(dev, lun);
	if (retval<0)
	{
		USBStorage_Reset(dev);
		retval = __usbstorage_clearerrors(dev, lun);
	}
	
	retval = USBStorage_Inquiry(dev,  lun);
	
	retval = USBStorage_ReadCapacity(dev, lun, &dev->sector_size[lun], &dev->n_sectors[lun]);
	if(retval >= 0 && (dev->sector_size[lun]<512 || dev->n_sectors[lun]==0))
		return INVALID_LUN;

	return retval;
}

s32 USBStorage_Inquiry(usbstorage_handle *dev, u8 lun)
{
	int n;
	s32 retval;
	u8 cmd[6];
	u8 response[36];

	memset(cmd, 0, sizeof(cmd));
	cmd[0] = SCSI_INQUIRY;
	cmd[4] = sizeof(response);

	for(n=0;n<2;n++)
	{
		memset(response, 0, sizeof(response));

		retval = __cycle(dev, lun, response, sizeof(response), cmd, sizeof(cmd), 0, NULL, NULL);
		if(retval>=0) break;
	}

	if(retval>=0) retval=*response & 31;
	/*
	if(retval>=0)
	{
		switch(retval)
		{
			// info from http://en.wikipedia.org/wiki/SCSI_Peripheral_Device_Type
			case 5: // CDROM
			case 7: // optical memory device (e.g., some optical disks)
				__dvd_mounted = 1;
				break;
			default:
				__dvd_mounted = 0;
				break;
		}
	}
	*/
	return retval;
}

s32 USBStorage_ReadCapacity(usbstorage_handle *dev, u8 lun, u32 *sector_size, u64 *n_sectors)
{
	s32 retval;
	u8 cmd[10];
	u8 response[8];

	memset(cmd, 0, sizeof(cmd));
	cmd[0] = SCSI_READ_CAPACITY;

	retval = __cycle(dev, lun, response, sizeof(response), cmd, sizeof(cmd), 0, NULL, NULL);
	if(retval < 0) return retval;

	if(n_sectors != NULL)
		*n_sectors = *(u32 *)(response + 0) + 1LL;
	if(sector_size != NULL)
		*sector_size = *(u32 *)(response + 4);

	if(n_sectors != NULL && *n_sectors == 0x100000000)
	{
		u8 cmd[16];
		u8 response[32];

		memset(cmd, 0, sizeof(cmd));
		cmd[0] = SCSI_SERVICE_ACTION_IN_16;
		cmd[1] = SCSI_SAI_READ_CAPACITY_16;
		cmd[13] = sizeof(response);

		retval = __cycle(dev, lun, response, sizeof(response), cmd, sizeof(cmd), 0, NULL, NULL);
		if(retval < 0) return retval;

		if(n_sectors != NULL)
			*n_sectors = *(u64 *)(response + 0) + 1LL;
		if(sector_size != NULL)
			*sector_size = *(u32 *)(response + 8);
	}

	return retval;
}

s32 USBStorage_IsDVD(void)
{
	u32 sectorsize;

	if(!__mounted || __usbfd.sector_size[__lun] != 2048)
		return 0;

	if(USBStorage_ReadCapacity(&__usbfd, __lun, &sectorsize, NULL) < 0)
		return 0;

	if(sectorsize == 2048)
		return 1;
	return 0;
}

/* lo_ej = load/eject, controls the tray
*  start = start(1) or stop(0) the motor (or eject(0), load(1))
*  imm = return before the command has completed
* it might be a good idea to call this before STM_ShutdownToStandby() so the USB HDD doesn't stay on
*/
s32 USBStorage_StartStop(usbstorage_handle *dev, u8 lun, u8 lo_ej, u8 start, u8 imm)
{
	u8 status = 0;
	s32 retval = USBSTORAGE_OK;
	u8 cmd[] = {
		SCSI_START_STOP,
		(imm&1),
		0,
		0,
		((lo_ej&1)<<1) | (start&1),
		0
	};

	if(lun >= dev->max_lun)
		return IPC_EINVAL;

	LWP_MutexLock(dev->lock);

	retval = __send_cbw(dev, lun, 0, CBW_IN, cmd, sizeof(cmd));

	// if imm==0, wait up to 10secs for spinup to finish
	if (retval >= 0)
		retval = __read_csw(dev, &status, NULL, (imm ? USBSTORAGE_TIMEOUT : 10));

	LWP_MutexUnlock(dev->lock);

	if(retval >=0 && status != 0)
		retval = USBSTORAGE_ESTATUS;

	return retval;
}

static s32 storage_read(usbstorage_handle *dev, u8 lun, u64 sector, u32 n_sectors, u8 *buffer)
{
	u8 status = 0;
	s32 retval;

	if(lun >= dev->max_lun || dev->sector_size[lun] == 0)
		return IPC_EINVAL;

	usbtimeout = USBSTORAGE_IO_TIMEOUT;
	// more than 60s since last use - make sure drive is awake
	if(diff_sec(usb_last_used, SYS_GetSystemTime()) > 60)
		USBStorage_MountLUN(dev, lun);

	if(dev->n_sectors[lun] >= 0x100000000)
	{
		u8 cmd[16];

		memset(cmd, 0, sizeof(cmd));
		cmd[0] = SCSI_READ_16;
		*(u64 *)(cmd +  2) = sector;
		*(u32 *)(cmd + 10) = n_sectors;

		retval = __cycle(dev, lun, buffer, n_sectors * dev->sector_size[lun], cmd, sizeof(cmd), 0, &status, NULL);
	}
	else
	{
		u8 cmd[10];

		memset(cmd, 0, sizeof(cmd));
		cmd[0] = SCSI_READ_10;
		*(u32 *)(cmd + 2) = sector;
		*(u16 *)(cmd + 7) = n_sectors;

		retval = __cycle(dev, lun, buffer, n_sectors * dev->sector_size[lun], cmd, sizeof(cmd), 0, &status, NULL);
	}

	if(retval >= 0 && status != 0)
		retval = USBSTORAGE_ESTATUS;

	usb_last_used = SYS_GetSystemTime();
	usbtimeout = USBSTORAGE_TIMEOUT;

	return retval;
}

static s32 storage_write(usbstorage_handle *dev, u8 lun, u64 sector, u32 n_sectors, const u8 *buffer)
{
	u8 status = 0;
    u32 residue=0;
	s32 retval;

	if(lun >= dev->max_lun || dev->sector_size[lun] == 0)
		return IPC_EINVAL;

	usbtimeout = USBSTORAGE_IO_TIMEOUT;
	// more than 60s since last use - make sure drive is awake
	if(diff_sec(usb_last_used, SYS_GetSystemTime()) > 60)
		USBStorage_MountLUN(dev, lun);

	if(dev->n_sectors[lun] >= 0x100000000)
	{
		u8 cmd[16];

		memset(cmd, 0, sizeof(cmd));
		cmd[0] = SCSI_WRITE_16;
		*(u64 *)(cmd +  2) = sector;
		*(u32 *)(cmd + 10) = n_sectors;

		retval = __cycle(dev, lun, (u8 *)buffer, n_sectors * dev->sector_size[lun], cmd, sizeof(cmd), 1, &status, &residue);
	}
	else
	{
		u8 cmd[10];

		memset(cmd, 0, sizeof(cmd));
		cmd[0] = SCSI_WRITE_10;
		*(u32 *)(cmd + 2) = sector;
		*(u16 *)(cmd + 7) = n_sectors;

		retval = __cycle(dev, lun, (u8 *)buffer, n_sectors * dev->sector_size[lun], cmd, sizeof(cmd), 1, &status, &residue);
	}

	if(retval >= 0 && (status != 0 || residue != 0)){
        retval=status?USBSTORAGE_ESTATUS:USBSTORAGE_EDATARESIDUE;
        ++bot_prof.errors;bot_prof.last_error=retval;
    }

	usb_last_used = SYS_GetSystemTime();
	usbtimeout = USBSTORAGE_TIMEOUT;

	return retval;
}

#include "usb_retry.h"
extern void turbo_problem(const char *fmt,...);
static usb_retry_stats retry_stats;
void turbo_retry_diag(char *b,int n){snprintf(b,n,"failures=%u recovered=%u lost=%u error=%d",retry_stats.failures,retry_stats.recovered,retry_stats.lost,retry_stats.first_error);}
struct storage_job {usbstorage_handle *dev;u64 sector;u32 count;u8 *buffer;u8 lun;bool write;};
static int job_command(void *a){
	struct storage_job *j=a;
	return j->write?storage_write(j->dev,j->lun,j->sector,j->count,j->buffer):storage_read(j->dev,j->lun,j->sector,j->count,j->buffer);
}
static int job_ready(void *a){struct storage_job *j=a;usbtimeout=5;s32 r=__usbstorage_clearerrors(j->dev,j->lun);usbtimeout=USBSTORAGE_TIMEOUT;return r;}
static int job_present(void *a){return __mounted;}
static unsigned long long job_now(void *a){return ticks_to_millisecs(gettime());}
static void job_sleep(void *a,unsigned ms){usleep(ms*1000);}
static s32 storage_run(struct storage_job *j){
	static const usb_retry_ops ops={job_command,job_ready,job_present,job_now,job_sleep};
	if(j->lun>=j->dev->max_lun||j->dev->sector_size[j->lun]==0)return IPC_EINVAL;
	unsigned before=retry_stats.failures;
	s32 r=usb_retry(&ops,j,&retry_stats);
	if(retry_stats.failures!=before)
		turbo_problem("USB drive %s failed (%d) at sector %u, %u sectors; second try %s",j->write?"write":"read",
			retry_stats.first_error,(unsigned)j->sector,(unsigned)j->count,r>=0?"worked":"failed");
	return r;
}
s32 USBStorage_Read(usbstorage_handle *dev, u8 lun, u64 sector, u32 n_sectors, u8 *buffer)
{
	struct storage_job j={dev,sector,n_sectors,buffer,lun,false};
	return storage_run(&j);
}
s32 USBStorage_Write(usbstorage_handle *dev, u8 lun, u64 sector, u32 n_sectors, const u8 *buffer)
{
	struct storage_job j={dev,sector,n_sectors,(u8 *)buffer,lun,true};
	return storage_run(&j);
}

s32 USBStorage_Suspend(usbstorage_handle *dev)
{
	if(dev->suspended == 1)
		return USBSTORAGE_OK;

	USB_SuspendDevice(dev->usb_fd);
	dev->suspended = 1;

	return USBSTORAGE_OK;
}

/*
The following is for implementing a DISC_INTERFACE
as used by libfat
*/

static bool __usbstorage_Startup(DISC_INTERFACE *disc)
{
	if(USB_Initialize() < 0 || USBStorage_Initialize() < 0)
		return false;

	return true;
}

/* Last look for a drive, so the app can say what went wrong. */
static struct {s32 list,open,lun;u8 count,seen;u16 vid,pid;} usb_scan;
unsigned turbo_usb_scan(char *out,int size)
{
	snprintf(out,size,"list=%d usb=%u drives=%u last=%04x:%04x open=%d lun=%d",(int)usb_scan.list,usb_scan.seen,usb_scan.count,usb_scan.vid,usb_scan.pid,(int)usb_scan.open,(int)usb_scan.lun);
	int n=strlen(out);
	if (__usbfd.sector_size && __mounted) snprintf(out+n,size-n," sector=%u size=%lluMB lun=%u/%u",(unsigned)__usbfd.sector_size[__lun],(unsigned long long)(__usbfd.n_sectors[__lun]*__usbfd.sector_size[__lun]/1000000),__lun,(unsigned)__usbfd.max_lun);
	return usb_scan.count;
}
static bool __usbstorage_IsInserted(DISC_INTERFACE *disc)
{
	usb_device_entry *buffer;
	u8 device_count;
	u8 i, j;
	u16 vid, pid;
	s32 maxLun;
	s32 retval;

	if(__mounted)
	{
		// device is not a USB DVD drive - always return true
		if (__usbfd.sector_size[__lun] != 2048)
			return true;

		// check if DVD is inserted
		if (USBStorage_ReadCapacity(&__usbfd, __lun, NULL, NULL) < 0)
			return false;
		else
			return true;
	}

	if(!__inited)
		return false;

	buffer = (usb_device_entry*)__lwp_heap_allocate(&__heap, DEVLIST_MAXSIZE * sizeof(usb_device_entry));
	if (!buffer)
		return false;

	memset(buffer, 0, DEVLIST_MAXSIZE * sizeof(usb_device_entry));

	memset(&usb_scan,0,sizeof usb_scan);device_count=0;
	if ((usb_scan.list=USB_GetDeviceList(buffer, DEVLIST_MAXSIZE, USB_CLASS_MASS_STORAGE, &device_count)) < 0)
	{
		if (__vid != 0 || __pid != 0)
			USBStorage_Close(&__usbfd);

		__lwp_heap_free(&__heap, buffer);
		return false;
	}

	usleep(100);

	if (__vid != 0 || __pid != 0) {
		for(i = 0; i < device_count; i++) {
			vid = buffer[i].vid;
			pid = buffer[i].pid;
			if(vid != 0 || pid != 0) {
				if((vid == __vid) && (pid == __pid)) {
					__mounted = true;
					__lwp_heap_free(&__heap,buffer);
					usleep(50); // I don't know why I have to wait but it's needed
					return true;
				}
			}
		}
		USBStorage_Close(&__usbfd); // device changed or unplugged, return false the first time to notify to the client that he must unmount devices
		__lwp_heap_free(&__heap,buffer);
		return false;
	}
	for (i = 0; i < device_count; i++) {
		vid = buffer[i].vid;
		pid = buffer[i].pid;
		if (vid == 0 || pid == 0)
			continue;
			
		if (vid == 0x0b95 && pid == 0x7720) // USB LAN
			continue;

		/* The list also has network adapters and other USB devices: count only what has a storage interface. */
		s32 opened=USBStorage_Open(&__usbfd, buffer[i].device_id, vid, pid);
		++usb_scan.seen;
		if (opened != USBSTORAGE_ENOINTERFACE) {++usb_scan.count;usb_scan.vid=vid;usb_scan.pid=pid;usb_scan.open=opened;}
		if (opened < 0)
			continue;

		maxLun = USBStorage_GetMaxLUN(&__usbfd);
		for (j = 0; j < maxLun; j++) {
			retval = usb_scan.lun = USBStorage_MountLUN(&__usbfd, j);

			if (retval == INVALID_LUN)
				continue;

			if (retval < 0)
			{
				__usbstorage_reset(&__usbfd);
				continue;
			}

			__mounted = true;
			__lun = j;
			__vid = vid;
			__pid = pid;
			usb_last_used = SYS_GetSystemTime()-secs_to_ticks(100);
			usleep(10000);
			break;
		}

		if (__mounted)
		{
			disc->numberOfSectors = __usbfd.n_sectors[__lun];
			disc->bytesPerSector = __usbfd.sector_size[__lun];

			switch (disc->bytesPerSector)
			{
				case 512:
					disc->sectorsPerBlock = 8;
					break;
				case 2048:
					disc->sectorsPerBlock = 16;
					break;
				case 4096:
					disc->sectorsPerBlock = 1;
					break;
				default:
					disc->sectorsPerBlock = 0;
					break;
			}
			break;
		}

		USBStorage_Close(&__usbfd);
	}
	__lwp_heap_free(&__heap, buffer);

	return __mounted;
}

static bool __usbstorage_ReadSectors(DISC_INTERFACE *disc, sec_t sector, sec_t numSectors, void *buffer)
{
	s32 retval;

	if (!__mounted)
		return false;

	retval = USBStorage_Read(&__usbfd, __lun, sector, numSectors, buffer);

	return retval >= 0;
}

static bool __usbstorage_WriteSectors(DISC_INTERFACE *disc, sec_t sector, sec_t numSectors, const void *buffer)
{
	s32 retval;

	if (!__mounted)
		return false;

	retval = USBStorage_Write(&__usbfd, __lun, sector, numSectors, buffer);

	return retval >= 0;
}

static bool __usbstorage_EraseSectors(DISC_INTERFACE *disc, sec_t sector, sec_t numSectors)
{
	return false;
}

static bool __usbstorage_Flush(DISC_INTERFACE *disc)
{
	return true;
}

static bool __usbstorage_Shutdown(DISC_INTERFACE *disc)
{
	if (__vid != 0 || __pid != 0)
		USBStorage_Close(&__usbfd);

	return true;
}

void USBStorage_Deinitialize(void)
{
	__usbstorage_Shutdown(&__io_usbstorage);
	LWP_CloseQueue(__usbstorage_waitq);
	__inited = false;
}

s32 USBStorage_ioctl(int request, ...)
{
    int retval = 0;
    va_list ap;
    
    if(!__mounted)
    	return -1;
    
    va_start(ap, request); 

    switch (request)
    {
        case B_RAW_DEVICE_COMMAND:
        {
            u8 write;
            raw_device_command *rdc = va_arg(ap, raw_device_command *);
		    write = (rdc->flags == B_RAW_DEVICE_DATA_IN) ? 0 : 1;
            retval = __cycle(&__usbfd, __lun, rdc->data, rdc->data_length, rdc->command, rdc->command_length, write, &rdc->scsi_status, NULL);
            break;
        }

        default:
			retval = -1;
		    break;
    }
    
    va_end(ap);
    return retval;
}

DISC_INTERFACE __io_usbstorage = {
	DEVICE_TYPE_WII_USB,
	FEATURE_MEDIUM_CANREAD | FEATURE_MEDIUM_CANWRITE | FEATURE_WII_USB,
	__usbstorage_Startup,
	__usbstorage_IsInserted,
	__usbstorage_ReadSectors,
	__usbstorage_WriteSectors,
	__usbstorage_EraseSectors,
	__usbstorage_Flush,
	__usbstorage_Shutdown,
	0,
	0,
	0
};

#endif /* HW_RVL */
