/* IPv4 allowlist: addresses and masks use host-order 32-bit values. */
#ifndef CLIENT_ALLOWLIST_H
#define CLIENT_ALLOWLIST_H
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <ctype.h>
#include <string.h>

#define CLIENT_RULE_MAX 16
typedef struct {
    struct { uint32_t network, mask; } rule[CLIENT_RULE_MAX];
    unsigned count;
} client_allowlist;

static inline bool client_allowlist_matches(const client_allowlist *list,uint32_t addr){
    if((addr>>24)==0||(addr>>24)>=224)return false;
    for(unsigned i=0;i<list->count;i++)
        if((addr&list->rule[i].mask)==list->rule[i].network)return true;
    return false;
}

static inline bool client_number(const char **p,unsigned limit,unsigned *value){
    unsigned n=0;
    if(**p<'0'||**p>'9')return false;
    do{
        unsigned digit=(unsigned)(**p-'0');
        if(n>(limit-digit)/10)return false;
        n=n*10+digit;
        if(n>limit)return false;
        ++*p;
    }while(**p>='0'&&**p<='9');
    *value=n;
    return true;
}

static inline bool client_allowlist_line(client_allowlist *list,char *line){
    char *comment=strchr(line,'#');
    if(comment)*comment=0;
    const char *p=line;
    while(isspace((unsigned char)*p))++p;
    if(!*p)return true;
    uint32_t addr=0;
    unsigned octet,prefix=32;
    for(unsigned i=0;i<4;i++){
        if(!client_number(&p,255,&octet))return false;
        addr=(addr<<8)|octet;
        if(i<3&&*p++!='.')return false;
    }
    if(*p=='/'){
        ++p;
        if(!client_number(&p,32,&prefix)||prefix==0)return false;
    }
    while(isspace((unsigned char)*p))++p;
    if(*p||(addr>>24)==0||(addr>>24)>=224)return false;
    uint32_t mask=UINT32_MAX<<(32-prefix);
    uint32_t network=addr&mask;
    /* Do not let a very broad rule normalize into the reserved 0/8 range. */
    if((network>>24)==0)return false;
    for(unsigned i=0;i<list->count;i++)
        if(list->rule[i].network==network&&list->rule[i].mask==mask)return true;
    if(list->count==CLIENT_RULE_MAX)return false;
    list->rule[list->count].network=network;
    list->rule[list->count].mask=mask;
    ++list->count;
    return true;
}

/* A malformed entry invalidates the whole config, including earlier rules. */
static inline bool client_allowlist_load(client_allowlist *list,FILE *f){
    char line[128];
    unsigned len=0;
    int c;
    list->count=0;
    while((c=fgetc(f))!=EOF){
        if(c=='\n'){
            line[len]=0;
            if(!client_allowlist_line(list,line))goto fail;
            len=0;
        }else{
            if(c==0||len==sizeof line-1)goto fail;
            line[len++]=(char)c;
        }
    }
    if(ferror(f))goto fail;
    if(len){
        line[len]=0;
        if(!client_allowlist_line(list,line))goto fail;
    }
    return list->count!=0;
fail:
    list->count=0;
    return false;
}

static inline unsigned client_prefix(uint32_t mask){
    unsigned count=0;
    while(mask&UINT32_C(0x80000000)){++count;mask<<=1;}
    return count;
}

static inline void client_format(char *out,size_t size,uint32_t addr,unsigned prefix){
    snprintf(out,size,"%u.%u.%u.%u/%u",(unsigned)(addr>>24),
        (unsigned)((addr>>16)&255),(unsigned)((addr>>8)&255),(unsigned)(addr&255),prefix);
}
#endif
