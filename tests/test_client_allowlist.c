#include "../examples/turboftp/source/client_editor.h"
#include <assert.h>
#include <stdlib.h>

#define IP(a,b,c,d) (((uint32_t)(a)<<24)|((uint32_t)(b)<<16)|((uint32_t)(c)<<8)|(d))
static unsigned checks;
#define CHECK(x) do{assert(x);++checks;}while(0)

static bool load(client_allowlist *list,const char *data,size_t length,const char *fixture){
    FILE *f=fopen(fixture,"w+b");
    assert(f);
    assert(fwrite(data,1,length,f)==length);
    rewind(f);
    bool ok=client_allowlist_load(list,f);
    assert(!fclose(f));
    assert(!remove(fixture));
    return ok;
}
static bool parse(client_allowlist *list,const char *s,const char *fixture){
    return load(list,s,strlen(s),fixture);
}
int main(int argc,char **argv){
    assert(argc==2);
    const char *file=argv[1];
    client_allowlist l;
    CHECK(parse(&l,"# comment\r\n192.168.1.7\r\n10.0.2.99/24 # subnet\r\n172.16.0.0/16\n",file));
    CHECK(l.count==3);
    CHECK(client_allowlist_matches(&l,IP(192,168,1,7)));
    CHECK(!client_allowlist_matches(&l,IP(192,168,1,8)));
    CHECK(client_allowlist_matches(&l,IP(10,0,2,0)));
    CHECK(client_allowlist_matches(&l,IP(10,0,2,255)));
    CHECK(!client_allowlist_matches(&l,IP(10,0,3,1)));
    CHECK(client_allowlist_matches(&l,IP(172,16,255,1)));
    CHECK(!client_allowlist_matches(&l,IP(172,17,0,1)));
    CHECK(parse(&l,"192.168.1.5/31\n192.168.1.4/31\n192.168.1.9/32",file));
    CHECK(l.count==2);
    CHECK(client_allowlist_matches(&l,IP(192,168,1,4)));
    CHECK(client_allowlist_matches(&l,IP(192,168,1,5)));
    CHECK(!client_allowlist_matches(&l,IP(192,168,1,6)));
    CHECK(client_allowlist_matches(&l,IP(192,168,1,9)));
    const char *bad[]={"","  # empty\n","0.0.0.0","0.0.0.0/0","192.168.1.1/0","192.168.1.1/33","192.168.1.*","256.0.0.1","192.168.1.1/","192.168.1.1/-1","192.168.1.1 /24","192.168.1.1/24 trailing","192.168.1","192.168.1.99999999999999","224.0.0.1","1.2.3.4/1","192.168.1.1\ninvalid"};
    for(unsigned i=0;i<sizeof bad/sizeof bad[0];i++){
        CHECK(!parse(&l,bad[i],file));
        CHECK(l.count==0);
    }
    char longline[140];memset(longline,' ',sizeof longline);
    CHECK(!load(&l,longline,sizeof longline,file)&&!l.count);
    const char nul[]="192.168.1.1\0hidden\n";
    CHECK(!load(&l,nul,sizeof nul-1,file)&&!l.count);
    char many[400]="";
    for(unsigned i=1;i<=16;i++){char line[20];snprintf(line,sizeof line,"10.0.0.%u\n",i);strcat(many,line);}
    CHECK(parse(&l,many,file)&&l.count==16);
    strcat(many,"10.0.0.1\n");CHECK(parse(&l,many,file)&&l.count==16);
    strcat(many,"10.0.0.17\n");CHECK(!parse(&l,many,file)&&!l.count);
    char path[128];
    CHECK(client_config_path(path,sizeof path,"sd:/apps/new name/boot.dol")&&!strcmp(path,"sd:/apps/new name/clients.txt"));
    CHECK(client_config_path(path,sizeof path,"usb:/apps/turbo/boot.elf")&&!strcmp(path,"usb:/apps/turbo/clients.txt"));
    CHECK(client_config_path(path,sizeof path,"sd:/boot.dol")&&!strcmp(path,"sd:/clients.txt"));
    CHECK(!client_config_path(path,sizeof path,NULL));
    CHECK(!client_config_path(path,sizeof path,"boot.dol"));
    CHECK(!client_config_path(path,sizeof path,"sd:/apps/../boot.dol"));
    CHECK(!client_config_path(path,5,"sd:/boot.dol"));
    CHECK(!client_config_path(path,sizeof path,"fat:/apps/boot.dol"));
    CHECK(parse(&l,"192.168.1.25/24",file));
    FILE *f=fopen(file,"wb");assert(f);assert(fputs("10.0.0.1\n",f)>=0);assert(!fclose(f));
    CHECK(client_save_single(file,&l));
    f=fopen(file,"rb");assert(f);client_allowlist r;
    CHECK(client_allowlist_load(&r,f)&&r.count==1&&r.rule[0].network==IP(192,168,1,0)&&r.rule[0].mask==IP(255,255,255,0));assert(!fclose(f));
    char backup[800];snprintf(backup,sizeof backup,"%s.bak.0",file);
    f=fopen(backup,"rb");assert(f);
    CHECK(client_allowlist_load(&r,f)&&client_allowlist_matches(&r,IP(10,0,0,1)));assert(!fclose(f));
    /* Save again must preserve the first backup. */
    CHECK(client_save_single(file,&l));
    CHECK((f=fopen(backup,"rb"))!=NULL);assert(!fclose(f));
    CHECK(!remove(backup));
    snprintf(backup,sizeof backup,"%s.bak.1",file);CHECK(!remove(backup));
    CHECK(!remove(file));
    printf("PASS: %u checks\n",checks);
    return 0;
}
