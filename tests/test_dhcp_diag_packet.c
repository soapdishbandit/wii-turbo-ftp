#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "../source/dhcp_diag_packet.h"
int main(void){
    unsigned char f[286]={0};
    f[12]=8;f[14]=0x45;f[16]=1;f[17]=16;f[23]=17;
    f[35]=68;f[37]=67;f[38]=0;f[39]=252;
    f[278]=99;f[279]=130;f[280]=83;f[281]=99;
    f[282]=53;f[283]=1;f[284]=1;f[285]=255;
    assert(dhcp_diag_type(f,sizeof f)==1);
    f[35]=67;f[37]=68;f[284]=2;assert(dhcp_diag_type(f,sizeof f)==2);
    f[284]=5;assert(dhcp_diag_type(f,sizeof f)==5);
    assert(dhcp_diag_type(f,285)==0);
    f[283]=8;assert(dhcp_diag_type(f,sizeof f)==255);
    f[283]=1;f[278]=0;assert(dhcp_diag_type(f,sizeof f)==255);
    f[278]=99;f[20]=0x20;assert(dhcp_diag_type(f,sizeof f)==0);
    f[20]=0;f[37]=69;assert(dhcp_diag_type(f,sizeof f)==0);
    for(unsigned i=0;i<sizeof f;i++) assert(dhcp_diag_type(f,i)==0);
    puts("DHCP packet diagnostic tests passed");
}
