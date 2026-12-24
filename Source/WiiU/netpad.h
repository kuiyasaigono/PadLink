#pragma once
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#define SETTINGS "fs:/vol/external01/wiiu/padlink.txt"
typedef struct { int fd; struct sockaddr_in to; uint32_t seq; } Link;
static inline int lan(const unsigned *ip) {
    unsigned a=ip[0],b=ip[1];
    return (a==10 || (a==192&&b==168) || (a==172&&b>=16&&b<=31)) && b<=255 && ip[2]<=255 && ip[3]>0 && ip[3]<255;
}
static inline int padIPSpace(unsigned char c){
    return c==' ' || (c>='\t' && c<='\r');
}
static inline int readPadIPStream(FILE *f,unsigned *ip){
    // Read one byte beyond the 128-byte limit so a truncated prefix never passes.
    unsigned char buf[129];
    if(!f || !ip)return 0;
    const size_t n=fread(buf,1,sizeof buf,f);
    if(n==sizeof buf || ferror(f) || !feof(f))return 0;
    size_t pos=(n>=3 && buf[0]==0xef && buf[1]==0xbb && buf[2]==0xbf)?3:0;
    while(pos<n && padIPSpace(buf[pos]))++pos;
    unsigned p[4];
    for(unsigned i=0;i<4;++i){
        const size_t first=pos;
        unsigned octet=0;
        while(pos<n && buf[pos]>='0' && buf[pos]<='9'){
            if(pos-first>=3)return 0;
            octet=octet*10+(buf[pos++]-'0');
        }
        if(pos==first || octet>255 || (pos-first>1 && buf[first]=='0'))return 0;
        p[i]=octet;
        if(i<3 && (pos==n || buf[pos++]!='.'))return 0;
    }
    while(pos<n && padIPSpace(buf[pos]))++pos;
    if(pos!=n || !lan(p))return 0;
    memcpy(ip,p,sizeof p);
    return 1;
}
static inline int readIP(unsigned *ip){
    FILE *f=fopen(SETTINGS,"rb");
    if(!f)return 0;
    int ok=readPadIPStream(f,ip);
    fclose(f);
    return ok;
}
static inline int startLink(Link *l,const unsigned *ip){
    if(!lan(ip))return 0;
    l->to.sin_family=AF_INET;
    l->to.sin_port=htons(32145);
    l->to.sin_addr.s_addr=htonl((ip[0]<<24)|(ip[1]<<16)|(ip[2]<<8)|ip[3]);
    l->fd=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);
    return l->fd>=0;
}
static inline int emitBytes(Link *l,const void *data,unsigned size){
    return l->fd>=0 && sendto(l->fd,data,size,MSG_DONTWAIT,(const struct sockaddr*)&l->to,sizeof(l->to))==(int)size;
}
static inline int statusMsg(Link *l,const char *s){
    char buf[69];
    snprintf(buf,sizeof buf,"PLT1%.64s",s);
    return emitBytes(l,buf,strlen(buf));
}
// Yield briefly between groups in larger JPEGs. The caller may abort
// a partial frame on foreground loss. Never retry a full frame indefinitely.
typedef int (*PadYield)(void *);
static inline int sendJPGPaced(Link *l,const uint8_t *data,unsigned size,PadYield pause,void *opaque){
    if(l->fd<0||!size||size>256*1200)return 0;
    struct {uint32_t magic,id;uint16_t idx,count;uint8_t bytes[1200];} p;
    p.magic=htonl(0x50414431);p.id=htonl(++l->seq);
    p.count=htons((size+1199)/1200);
    unsigned retries=0;
    for(unsigned i=0;i<size;i+=1200){
        if(pause && i && i%(16*1200)==0 && !pause(opaque))return 0;
        unsigned n=size-i>1200?1200:size-i;
        p.idx=htons(i/1200);
        memcpy(p.bytes,data+i,n);
        if(!emitBytes(l,&p,n+12)){
            if(!pause||retries++>=2||!pause(opaque)||!emitBytes(l,&p,n+12))return 0;
        }
    }
    return 1;
}
static inline int sendJPG(Link *l,const uint8_t *data,unsigned size){
    return sendJPGPaced(l,data,size,NULL,NULL);
}
static inline void endLink(Link *l){if(l->fd>=0)close(l->fd);l->fd=-1;}
