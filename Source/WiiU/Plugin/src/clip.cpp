// PadLink 0.7, GPL-3.0
#include "clip.hpp"
#include <stdio.h>
#include <string.h>
#ifdef PAD_CLIP_HOST_TEST
#include <stdlib.h>
#else
#include <coreinit/time.h>
#include <memory/mappedmemory.h>
#endif

namespace {
constexpr uint32_t maxFps=30, seconds=15, slots=maxFps*seconds, hz=48000;
constexpr uint32_t audioBytes=hz*4*seconds, maxJpeg=153600;
constexpr uint32_t videoBytes=5*1024*1024;
static_assert(hz%maxFps==0 && slots<=UINT16_MAX);
// Keep the session format separate from the replaceable rolling history.
struct Format { uint32_t width,height,fps,audioStep; };
Format format{};
constexpr uint32_t allocBytes=videoBytes+audioBytes;
static_assert(allocBytes<=8*1024*1024);
struct Frame { uint64_t ms; uint32_t pos, size; };
struct State {
    Frame images[slots];
    uint32_t first,count,used,write,audioWrite,audioUsed;
    Frame& at(uint32_t index) { return images[(first+index)%slots]; }
};
State ring;
uint8_t *pool;
uint32_t smaller(uint32_t a,uint32_t b) { return a<b ? a:b; }
void reset() { memset(&ring,0,sizeof(ring)); }

// Sizes are calculated up front so there is no seeking or dynamic index.
struct Writer {
    FILE *fp;
    bool ok=true;
    void raw(const void* data,uint32_t n) {
        if(ok && n && fwrite(data,1,n,fp)!=n) ok=false;
    }
    void word(uint32_t v){
        uint8_t b[]={uint8_t(v),uint8_t(v>>8),uint8_t(v>>16),uint8_t(v>>24)};
        raw(b,4);
    }
    void tag(const char *s){raw(s,4);}
    void chunk(const char *s,uint32_t n){tag(s);word(n);}
    void list(const char *s,uint32_t n){chunk("LIST",n);tag(s);}
    void circular(const uint8_t* base,uint32_t capacity,uint32_t pos,uint32_t n){
        uint32_t a=smaller(n,capacity-pos);
        raw(base+pos,a); raw(base,n-a);
    }
    void header(uint32_t n,uint32_t largest,uint32_t media,uint32_t idx,bool audio) {
        const auto [width,height,fps,audioStep]=format;
        uint32_t hdrl=192+(audio?100:0);
        chunk("RIFF",4+8+hdrl+12+media+8+idx);
        tag("AVI ");
        list("hdrl",hdrl);
        chunk("avih",56);
        word((1000000+fps/2)/fps); word(largest*fps+(audio?hz*4:0)); word(0);
        word(audio?0x110:0x10); word(n); word(0); word(audio?2:1);
        word(largest); word(width); word(height);
        for(int i=0;i<4;i++) word(0);
        list("strl",116); chunk("strh",56); tag("vids"); tag("MJPG");
        word(0); word(0); word(0); word(1); word(fps); word(0);
        word(n); word(largest); word(~0u); word(0); word(0); word(width|(height<<16));
        chunk("strf",40); word(40); word(width); word(height); word(1+(24<<16));
        tag("MJPG"); word(largest);
        for(int i=0;i<4;i++) word(0);
        if(audio) {
            list("strl",92); chunk("strh",56); tag("auds"); word(0);
            word(0); word(0); word(0); word(1); word(hz); word(0);
            word(n*(hz/fps)); word(audioStep); word(~0u); word(4); word(0); word(0);
            chunk("strf",16); word(1+(2<<16)); word(hz); word(hz*4); word(4+(16<<16));
        }
        list("movi",4+media);
    }
    void index(const char* name,uint32_t &offset,uint32_t size){
        tag(name); word(0x10); word(offset); word(size);
        offset+=8+size+(size&1);
    }
};

bool save(const char *path,uint64_t now){
    if(!pool || !path || !*path || !ring.count) return false;
    const uint32_t fps=format.fps,audioStep=format.audioStep;
    const uint64_t first=ring.at(0).ms,last=ring.at(ring.count-1).ms;
    if(now<last) now=last;
    if(now-last>=seconds*1000) return false;
    // Time is measured in thousandths of an AVI frame, relative to first.
    // End on or after the latest acquisition; allow for encoding delay and
    // missed frames up to the last audio drain. Never exceed 15 seconds.
    const uint64_t latest=(last-first)*fps, elapsed=(now-first)*fps;
    const uint64_t end=elapsed>latest+1000 ? elapsed-1000 : latest;
    const uint32_t n=smaller(seconds*fps,1+uint32_t((end+500)/1000));
    const bool audio=ring.audioUsed>0;
    const uint32_t idx=n*(audio?32:16);
    uint32_t largest=0, media=0;
    uint16_t select[slots];
    // A skipped acquisition holds the preceding image. Selection by time
    // keeps video and audio at the same speed even below the target fps.
    for(uint32_t i=0,j=0;i<n;i++){
        uint64_t ago=uint64_t(n-1-i)*1000;
        while(j+1<ring.count && (ring.at(j+1).ms-first)*fps+ago<=end+500) ++j;
        select[i]=uint16_t(j);
        uint32_t sz=ring.at(j).size;
        if(sz>largest) largest=sz;
        media+=8+sz+(sz&1)+(audio?8+audioStep:0);
    }
    FILE *fp=fopen(path,"wb");
    if(!fp) return false;
    Writer w{fp};
    w.header(n,largest,media,idx,audio);
    const uint32_t available=smaller(n*audioStep,ring.audioUsed);
    uint32_t silence=n*audioStep-available;
    uint32_t pos=(ring.audioWrite+audioBytes-available)%audioBytes;
    static const uint8_t zero[512]={};
    for(uint32_t i=0;i<n && w.ok;i++){
        const Frame &f=ring.at(select[i]);
        w.chunk("00dc",f.size);
        w.circular(pool,videoBytes,f.pos,f.size);
        if(f.size&1) w.raw(zero,1);
        if(audio){
            w.chunk("01wb",audioStep);
            uint32_t needed=audioStep;
            while(needed && silence){
                const uint32_t amount=smaller(smaller(needed,silence),sizeof(zero));
                w.raw(zero,amount); needed-=amount; silence-=amount;
            }
            w.circular(pool+videoBytes,audioBytes,pos,needed);
            pos=(pos+needed)%audioBytes;
        }
    }
    w.chunk("idx1",idx);
    uint32_t offset=4;
    for(uint32_t i=0;i<n && w.ok;i++){
        w.index("00dc",offset,ring.at(select[i]).size);
        if(audio) w.index("01wb",offset,audioStep);
    }
    const bool flushed=fclose(fp)==0;
    return w.ok && flushed;
}
}

bool clipInit(unsigned width,unsigned height,unsigned fps){
    if((fps!=15 && fps!=30) ||
       !((width==480 && height==270) || (width==640 && height==360) ||
         (width==854 && height==480))) return false;
    if(pool) return format.width==width && format.height==height && format.fps==fps;
    reset();
    format={width,height,fps,hz*4/fps};
#ifdef PAD_CLIP_HOST_TEST
    pool=static_cast<uint8_t*>(malloc(allocBytes));
#else
    if(!MEMAllocFromMappedMemoryEx || !MEMFreeToMappedMemory) return false;
    pool=static_cast<uint8_t*>(MEMAllocFromMappedMemoryEx(allocBytes,64));
#endif
    return pool!=nullptr;
}
void clipFree(){
    if(!pool) return;
#ifdef PAD_CLIP_HOST_TEST
    free(pool);
#else
    MEMFreeToMappedMemory(pool);
#endif
    pool=nullptr;
    reset();
}
void clipAudio(const int16_t *samples,uint32_t frames){
    if(!pool || !samples || !frames || frames>hz*seconds) return;
    uint8_t* dst=pool+videoBytes;
    uint32_t p=ring.audioWrite;
    for(uint32_t i=0;i<frames*2;i++){
        uint16_t v=uint16_t(samples[i]);
        dst[p++]=uint8_t(v);
        dst[p++]=uint8_t(v>>8);
        if(p==audioBytes) p=0;
    }
    ring.audioWrite=p;
    ring.audioUsed=smaller(audioBytes,ring.audioUsed+frames*4);
}
void clipVideo(const uint8_t *jpeg,uint32_t bytes,uint64_t ms){
    if(!pool || !jpeg || !bytes || bytes>maxJpeg) return;
    if(ring.count && ms<ring.at(ring.count-1).ms) reset();
    while(ring.count && (ring.count==slots || ring.used+bytes>videoBytes ||
                         ms-ring.at(0).ms>=seconds*1000)){
        ring.used-=ring.at(0).size;
        ring.first=(ring.first+1)%slots;
        ring.count--;
    }
    ring.at(ring.count)={ms,ring.write,bytes};
    uint32_t a=smaller(bytes,videoBytes-ring.write);
    memcpy(pool+ring.write,jpeg,a);
    if(bytes>a) memcpy(pool,jpeg+a,bytes-a);
    ring.write=(ring.write+bytes)%videoBytes;
    ring.used+=bytes;
    ring.count++;
}
bool clipSave(const char *path){
#ifdef PAD_CLIP_HOST_TEST
    const uint64_t now=ring.count ? ring.at(ring.count-1).ms : 0;
#else
    const uint64_t now=OSTicksToMilliseconds(OSGetTime());
#endif
    const bool ok=save(path,now);
    reset();
    return ok;
}
