/* Commit a new single-rule file only after validation, preserving the old file. */
#include "client_editor.h"
#include <errno.h>
#include <sys/stat.h>

bool client_config_path(char *out,size_t size,const char *boot){
    if(!boot)return false;
    size_t prefix=!strncmp(boot,"sd:/",4)?4:!strncmp(boot,"usb:/",5)?5:0;
    if(!prefix)return false;
    const char *slash=strrchr(boot,'/');
    if(!slash||!slash[1])return false;
    const char *p=boot+prefix;
    while(p<slash){
        const char *end=strchr(p,'/');
        size_t n=(size_t)(end-p);
        if(!n||(n==1&&p[0]=='.')||(n==2&&p[0]=='.'&&p[1]=='.'))return false;
        p=end+1;
    }
    if(!strcmp(slash+1,".")||!strcmp(slash+1,".."))return false;
    size_t dir=(size_t)(slash-boot+1);
    if(dir+sizeof "clients.txt">size)return false;
    memcpy(out,boot,dir);
    memcpy(out+dir,"clients.txt",sizeof "clients.txt");
    return true;
}

bool client_save_single(const char *path,const client_allowlist *list){
    if(list->count!=1)return false;
    char line[32],temp[800],backup[800];
    client_format(line,sizeof line,list->rule[0].network,client_prefix(list->rule[0].mask));
    if(snprintf(temp,sizeof temp,"%s.new",path)>=(int)sizeof temp)return false;
    struct stat st;
    if(stat(temp,&st)==0||errno!=ENOENT)return false;
    FILE *f=fopen(temp,"wb");
    if(!f)return false;
    bool ok=fprintf(f,"%s\n",line)>0;
    if(fclose(f)!=0)ok=false;
    if(!ok){remove(temp);return false;}
    f=fopen(temp,"rb");
    client_allowlist check;
    if(!f){remove(temp);return false;}
    ok=client_allowlist_load(&check,f)&&check.count==1&&
        check.rule[0].network==list->rule[0].network&&check.rule[0].mask==list->rule[0].mask;
    if(fclose(f)!=0)ok=false;
    if(!ok){remove(temp);return false;}
    bool old=stat(path,&st)==0;
    if(!old&&errno!=ENOENT){remove(temp);return false;}
    if(old){
        if(!S_ISREG(st.st_mode)){remove(temp);return false;}
        bool found=false;
        for(unsigned i=0;i<1000;i++){
            if(snprintf(backup,sizeof backup,"%s.bak.%u",path,i)>=(int)sizeof backup)break;
            if(stat(backup,&st)!=0){found=errno==ENOENT;break;}
        }
        if(!found||rename(path,backup)!=0){remove(temp);return false;}
    }
    if(rename(temp,path)!=0){
        if(old)rename(backup,path);
        remove(temp);
        return false;
    }
    return true;
}
