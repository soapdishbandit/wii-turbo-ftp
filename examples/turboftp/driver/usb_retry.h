/* What to do when a USB drive command fails: once the drive says it is ready again, repeat the
 * same command one time. Reading or writing the same sectors with the same data twice is safe.
 * No hardware access here, so tests/test_usb_retry.c can run it on a PC. */
#ifndef USB_RETRY_H
#define USB_RETRY_H
#define USB_READY_WAIT_MS 20000u
#define USB_READY_POLL_MS 250u
typedef struct {
    int (*command)(void *);          /* negative = failed; the bus has already been reset */
    int (*ready)(void *);            /* negative = drive not ready yet */
    int (*present)(void *);          /* 0 = unplugged */
    unsigned long long (*now_ms)(void *);
    void (*sleep_ms)(void *,unsigned);
} usb_retry_ops;
typedef struct {unsigned failures,recovered,lost;int first_error;} usb_retry_stats;
static int usb_retry(const usb_retry_ops *op,void *arg,usb_retry_stats *st){
    int r=op->command(arg);
    if(r>=0)return r;
    ++st->failures;st->first_error=r;
    unsigned long long start=op->now_ms(arg);
    for(;;){
        if(!op->present(arg)){++st->lost;return r;}
        if(op->ready(arg)>=0)break;
        if(op->now_ms(arg)-start>=USB_READY_WAIT_MS){++st->lost;return r;}
        op->sleep_ms(arg,USB_READY_POLL_MS);
    }
    r=op->command(arg);
    if(r>=0)++st->recovered;else ++st->lost;
    return r;
}
#endif
