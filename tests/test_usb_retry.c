/* gcc -Wall -Wextra -Werror tests/test_usb_retry.c -o /tmp/t && /tmp/t */
#include <assert.h>
#include <stdio.h>
#include "../examples/turboftp/driver/usb_retry.h"
static int fail_commands,not_ready,unplugged,commands,polls;static unsigned long long clock_ms;
static int command(void *a){(void)a;++commands;return commands<=fail_commands?-10006:0;}
static int ready(void *a){(void)a;return polls++<not_ready?-1:0;}
static int present(void *a){(void)a;return !unplugged;}
static unsigned long long now(void *a){(void)a;return clock_ms;}
static void nap(void *a,unsigned ms){(void)a;clock_ms+=ms;}
static const usb_retry_ops ops={command,ready,present,now,nap};
static usb_retry_stats run(int f,int n,int u,int *r){
    usb_retry_stats s={0};fail_commands=f;not_ready=n;unplugged=u;commands=polls=0;clock_ms=5;
    *r=usb_retry(&ops,0,&s);return s;
}
int main(void){
    int r;usb_retry_stats s;
    s=run(0,0,0,&r);assert(r==0&&commands==1&&!polls&&!s.failures);
    s=run(1,0,0,&r);assert(r==0&&commands==2&&s.recovered==1&&!s.lost&&s.first_error==-10006);
    s=run(1,30,0,&r);assert(r==0&&commands==2&&s.recovered==1&&clock_ms==5+30*250);
    s=run(9,0,0,&r);assert(r<0&&commands==2&&s.lost==1&&!s.recovered);          /* one repeat, never more */
    s=run(1,1000000,0,&r);assert(r<0&&commands==1&&s.lost==1&&clock_ms<=5+20250); /* never ready: do not write */
    s=run(1,0,1,&r);assert(r<0&&commands==1&&s.lost==1&&!polls);                 /* unplugged */
    puts("PASS: usb retry");return 0;
}
