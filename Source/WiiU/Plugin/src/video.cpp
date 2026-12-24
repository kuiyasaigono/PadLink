// PadLink 0.7, GPL-3.0. Only the render callbacks issue GX2 commands.
// No game surface is held for CPU processing. One output frame in flight.
#include "video.hpp"
#include "pixels.hpp"
#include <atomic>
#include <cstdio>
#ifndef PAD_VIDEO_HOST_TEST
#include <coreinit/cache.h>
#include <coreinit/time.h>
#include <coreinit/thread.h>
#include <gx2/surface.h>
#include <gx2/swap.h>
#include <gx2/displaylist.h>
#include <gx2/event.h>
#include <gx2/mem.h>
#include <gx2/state.h>
#include <gx2/display.h>
#include <memory/mappedmemory.h>
#include <wups.h>
static_assert(sizeof(GX2ColorBuffer)==0x9c);
#else
#include "../../Tests/mock_gx2.hpp"
#endif
namespace {
enum State : unsigned { Off, Empty, Copying, Ready };
enum Status : unsigned { Waiting, OK, Image, Format, Dim, Slice, Mip, AA, Size, Tile,
                          Memory, Pitch, List, Sync, NoGet, Stale };
constexpr const char *names[]={"WAIT","OK","IMAGE","FMT","DIM","SLICE","MIP","AA",
                              "SIZE","TILE","MEM","PITCH","LIST","SYNC","NOGET","STALE"};
static_assert(std::atomic<unsigned>::is_always_lock_free);
std::atomic<unsigned> state{Off}, session{0}, compat{0}, drcFormat{0};
// Low bit signals a valid draw. The other bits identify the foreground:
// a callback begun before a reset cannot publish readiness into a new one.
std::atomic<unsigned> seenGeneration{0};
std::atomic<unsigned> status{Waiting}, original{0}, dimensions{0}, view{0}, calls{0};
GX2ColorBuffer dst{}, resolve{};
pixels::Layout outputLayout{};
unsigned outputW=480,outputH=270,outputFps=15;
pixels::ScalePlan scaler{};
OSTime retry[2]{};
// Advance only on successful copies. Scaled ticks avoid rounding a 30 Hz
// period down to 33 ms and hitting 31 fps on a fast source. A small
// tolerance absorbs jitter around alternating VSyncs. Never catch up by
// taking adjacent draws after a blocked worker, pause or mode switch.
struct Cadence {
    OSTime last=0,carry=0;
    unsigned rate=0;
    bool due(OSTime now,unsigned fps)const{
        const OSTime second=OSMillisecondsToTicks(1000);
        if(!rate || now<last || now-last>=second)return true;
        const OSTime elapsed=(now-last)*fps;
        const OSTime phase=fps==rate?carry:0;
        const OSTime slack=OSMillisecondsToTicks(5);
        return elapsed>=second*3/4 && elapsed+phase+slack*fps>=second;
    }
    void advance(OSTime now,unsigned fps){
        const OSTime second=OSMillisecondsToTicks(1000);
        if(rate==fps && now>=last && now-last<second){
            carry+=(now-last)*fps-second;
            if(carry>second/2)carry=0;
        }else carry=0;
        last=now;rate=fps;
    }
} cadence;
uint64_t timestamp=0;
bool isBlack=false;
unsigned prevCalls=0;
bool waitForGPU=false;
constexpr unsigned cap(unsigned v,unsigned hi){return v<hi?v:hi;}
constexpr bool drc(GX2ScanTarget t){return (unsigned(t)&unsigned(GX2_SCAN_TARGET_DRC0))!=0;}
void observe(unsigned generation,const GX2ColorBuffer *cb){
    if((generation&1u) || !cb || !cb->surface.image ||
       !cb->surface.width || !cb->surface.height)return;
    seenGeneration.compare_exchange_strong(generation,generation|1u);
}
void detail(const GX2ColorBuffer *cb,char route,Status result){
    if(cb){
        const auto &s=cb->surface;
        original=(unsigned(s.format)&0xffff)|(cap(unsigned(s.dim),15)<<16)|
                 (cap(unsigned(s.aa),15)<<20)|(unsigned(route)<<24);
        dimensions=cap(s.width,65535)|(cap(s.height,65535)<<16);
        view=cap(s.depth,4095)|(cap(cb->viewMip,255)<<12)|(cap(cb->viewFirstSlice,4095)<<20);
    }else{
        original=unsigned(route)<<24;dimensions=0;view=0;
    }
    status=result;
    ++calls;
}
void release(GX2ColorBuffer &c){
    if(c.surface.image)MEMFreeToMappedMemory(c.surface.image);
    c={};
}
Status prepare(GX2ColorBuffer &c,unsigned w,unsigned h,GX2SurfaceFormat format,bool linear){
    auto &s=c.surface;
    if(s.image && s.width==w && s.height==h && s.format==format)return OK;
    release(c);
    s.use=(GX2SurfaceUse)(GX2_SURFACE_USE_COLOR_BUFFER|GX2_SURFACE_USE_TEXTURE);
    s.dim=GX2_SURFACE_DIM_TEXTURE_2D;
    s.width=w;s.height=h;s.depth=1;s.mipLevels=1;
    s.format=format;s.aa=GX2_AA_MODE1X;
    s.tileMode=linear?GX2_TILE_MODE_LINEAR_ALIGNED:GX2_TILE_MODE_DEFAULT;
    c.viewNumSlices=1;
    GX2CalcSurfaceSizeAndAlignment(&s);
    if(!s.imageSize || s.imageSize>9u*1024*1024 || !s.alignment ||
        (s.alignment&(s.alignment-1)) || s.alignment>1048576u)return Size;
    const unsigned b=pixels::bytes(pixels::layout(unsigned(format)));
    if(!b || s.pitch<w || s.pitch>4096 || uint64_t(s.pitch)*h*b>s.imageSize ||
       (linear && s.tileMode!=GX2_TILE_MODE_LINEAR_ALIGNED))return Pitch;
    GX2InitColorBufferRegs(&c);
    s.image=MEMAllocFromMappedMemoryForGX2Ex(s.imageSize,s.alignment);
    if(!s.image)return Memory;
    // A silent no-op copy must never expose an allocator's previous contents.
    std::memset(s.image,0,s.imageSize);
    DCFlushRange(s.image,s.imageSize);
    return OK;
}
// Some wrappers populate the cached CB_COLOR_SIZE / CB_COLOR_INFO words
// but omit one of the corresponding descriptor fields. Read ONLY the
// title-supplied struct, not hardware registers. Limit recovery to plain
// single-layer 32-bit color images, and require independent bounds evidence.
void checkCachedLayout(GX2ColorBuffer &c){
    auto &s=c.surface;
    if((s.format && s.pitch) || (unsigned(s.dim)!=0 && unsigned(s.dim)!=1) ||
       s.depth>1 || s.mipLevels>1 || s.mipmaps || unsigned(s.aa) || !s.imageSize)return;
    const unsigned size=c.regs[0],info=c.regs[1];
    const unsigned hw=(info>>2)&63, number=(info>>12)&7;
    const unsigned row=8u*((size&1023)+1);
    const uint64_t pixels=(uint64_t(size>>10)+1)*64;
    if((hw!=0x19 && hw!=0x1a && hw!=0x1b) || (number!=0 && number!=6 && number!=4) ||
       (number==6 && hw!=0x1a) || (s.pitch && s.pitch!=row) || row<s.width ||
       pixels%row || pixels<row*s.height || pixels*4>s.imageSize)return;
    unsigned f=hw | (number==6?0x400u:number==4?0x100u:0u);
    if(s.format && unsigned(s.format)!=f)return;
    s.format=GX2SurfaceFormat(f);
    s.pitch=row;
}
// Validate the selected subresource. Only modify a private descriptor.
// A normal non-array 2D target has one layer even if depth is omitted.
Status selectView(GX2ColorBuffer &c,bool direct,bool alt,unsigned &w,unsigned &h){
    auto &s=c.surface;
    if(!s.image)return Image;
    if(!s.width || !s.height || s.width>8192 || s.height>8192)return Size;
    if(s.mipLevels>14)return Mip;
    if(unsigned(s.aa)>3)return AA;
    if(unsigned(s.tileMode)>16)return Tile;
    if(alt)checkCachedLayout(c);
    if(!unsigned(s.format) && direct)s.format=GX2SurfaceFormat(drcFormat.load());
    const auto layout=pixels::layout(unsigned(s.format));
    const unsigned b=pixels::bytes(layout);
    if(!b)return Format;
    const bool array=unsigned(s.dim)==5 || unsigned(s.dim)==7;
    if(!array && unsigned(s.dim)!=1 && unsigned(s.dim)!=6){
        // Some descriptors omit a dimension. Only a complete, bounded
        // single-image allocation is eligible for this compatibility path.
        if(!alt || unsigned(s.dim)!=0 || s.height<2 || s.depth>1 || s.aa!=GX2_AA_MODE1X ||
           s.mipLevels>1 || s.pitch<s.width || uint64_t(s.pitch)*s.height*b>s.imageSize)return Dim;
        s.dim=GX2_SURFACE_DIM_TEXTURE_2D;
    }
    if(!s.depth || !array)s.depth=1;
    if(!s.mipLevels)s.mipLevels=1;
    if(alt && s.depth==1 && !array && !unsigned(s.aa))c.viewFirstSlice=0;
    if(alt && s.mipLevels==1 && !s.mipmaps && !unsigned(s.aa))c.viewMip=0;
    if(c.viewFirstSlice>=s.depth || s.depth>2048)return Slice;
    if(c.viewMip>=s.mipLevels || c.viewMip>13 ||
       (c.viewMip && (!s.mipmaps || unsigned(s.aa))))return Mip;
    w=s.width>>c.viewMip; h=s.height>>c.viewMip;
    if(!w || !h || w>1920 || h>1080)return Size;
    if(s.pitch<s.width || s.pitch>16384)return Pitch;
    // Compute the padded mip footprint independently. The pitch stored in
    // the descriptor describes the top level, not a selected lower level.
    unsigned row=s.pitch, rows=h;
    if(c.viewMip){
        GX2Surface probe{};
        probe.dim=GX2_SURFACE_DIM_TEXTURE_2D;
        probe.width=w;probe.height=h;probe.depth=probe.mipLevels=1;
        probe.format=s.format;probe.tileMode=s.tileMode;probe.use=GX2_SURFACE_USE_TEXTURE;
        GX2CalcSurfaceSizeAndAlignment(&probe);
        if(probe.pitch<w || probe.pitch>16384)return Pitch;
        row=probe.pitch;
    }
    const uint64_t need=uint64_t(row)*rows*b*(c.viewFirstSlice+1)*(1u<<unsigned(s.aa));
    if(c.viewMip){
        uint64_t off=c.viewMip==1 ? 0 : s.mipLevelOffset[c.viewMip-1];
        if(!s.mipmapSize || off+need>s.mipmapSize)return Mip;
    }else if(!s.imageSize || need>s.imageSize)return Size;
    if(!c.viewNumSlices)c.viewNumSlices=1;
    if(unsigned(s.aa) && c.viewNumSlices!=1)return AA;
    return OK;
}
Status capture(const GX2ColorBuffer *cb,bool direct,bool alt){
    if(!cb)return Image;
    GX2ColorBuffer local=*cb;
    unsigned w,h;
    Status r=selectView(local,direct,alt,w,h);
    if(r!=OK)return r;
    if(GX2GetDisplayListWriteStatus())return List;
    // If a previous GPU wait failed, never free or reuse that memory until
    // the render thread confirms that the work is retired.
    if(waitForGPU){
        GX2Flush();
        if(!GX2DrawDone())return Sync;
        waitForGPU=false;
        // Quarantined surfaces can outlive a title. Retire them first;
        // never expose an earlier session's pixels to the next session.
        release(dst);release(resolve);
    }
    auto &s=local.surface;
    const auto native=pixels::layout(unsigned(s.format));
    GX2SurfaceFormat target=s.format;
    if(alt && native==pixels::Layout::RGBA8)target=GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
    if(s.aa==GX2_AA_MODE1X && resolve.surface.image)release(resolve);
    r=prepare(dst,w,h,target,true);
    if(r!=OK)return r;
    if(s.aa!=GX2_AA_MODE1X){
        r=prepare(resolve,w,h,s.format,false);
        if(r!=OK)return r;
    }
    auto &d=dst.surface;
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU,d.image,d.imageSize);
    if(s.aa!=GX2_AA_MODE1X){
        auto &tmp=resolve.surface;
        GX2Invalidate(GX2_INVALIDATE_MODE_CPU,tmp.image,tmp.imageSize);
        GX2ResolveAAColorBuffer(&local,&tmp,0,0);
        GX2Invalidate(GX2_INVALIDATE_MODE_COLOR_BUFFER,tmp.image,tmp.imageSize);
        GX2CopySurface(&tmp,0,0,&d,0,0);
    }else{
        GX2CopySurface(&s,local.viewMip,local.viewFirstSlice,&d,0,0);
    }
    GX2Invalidate(GX2_INVALIDATE_MODE_COLOR_BUFFER,d.image,d.imageSize);
    GX2Flush();
    if(!GX2DrawDone()){waitForGPU=true;return Sync;}
    DCInvalidateRange(d.image,d.imageSize);
    outputLayout=native;
    return OK;
}
// Throttle failed attempts per route, not globally. A rejected copy must
// not starve a valid Get/Mark in the same frame (or the other way round).
void submit(const GX2ColorBuffer *cb,bool direct,bool alt,unsigned epoch){
    unsigned expected=Empty;
    if(!state.compare_exchange_strong(expected,Copying))return;
    const OSTime now=OSGetTime();
    const unsigned idx=direct?1:0;
    const unsigned fps=alt?8:outputFps;
    if(epoch!=session.load() || !cadence.due(now,fps) || now<retry[idx]){
        state=Empty;return;
    }
    Status r=(direct && !cb)?NoGet:capture(cb,direct,alt);
    detail(cb,direct?'D':'C',r);
    if(r==OK){
        cadence.advance(now,fps);timestamp=OSTicksToMilliseconds(now);state=Ready;
    }else{
        retry[idx]=now+OSMillisecondsToTicks((r==Memory || r==Sync)?500:32);
        state=Empty;
    }
}
GX2ColorBuffer current{};
std::atomic_flag directLock=ATOMIC_FLAG_INIT;
unsigned currentEpoch=0;
OSTime currentTime=0;
void forgetDirect(){
    current={};currentEpoch=0;currentTime=0;
}
}
bool videoSeen(){return (seenGeneration.load()&1u)!=0;}
void videoResetSeen(){
    unsigned old=seenGeneration.load();
    while(!seenGeneration.compare_exchange_weak(old,(old+2u)&~1u)){}
}
void videoResetTitle(){
    // Called after the previous worker has joined. No stale GPU resource,
    // game descriptor, timestamp or status should enter the new session.
    videoResetSeen();
    drcFormat=0;
    ++session;
    if(!directLock.test_and_set()){forgetDirect();directLock.clear();}
    timestamp=0;cadence={};retry[0]=retry[1]=0;
    outputLayout={};isBlack=false;compat=0;
    status=Waiting;original=0;dimensions=0;view=0;prevCalls=calls;
}
void videoStart(bool alt,unsigned w,unsigned h,unsigned fps){
    if(!((w==480 && h==270)||(w==640 && h==360)||(w==854 && h==480)))return;
    outputW=w;outputH=h;outputFps=fps==30?30:15;
    cadence={};retry[0]=retry[1]=0;
    compat=alt;isBlack=false;status=Waiting;original=0;dimensions=0;view=0;prevCalls=calls;
    ++session;state=Empty;
}
void videoStop(){
    for(;;){
        unsigned s=state.load();
        if(s==Copying){OSSleepTicks(OSMillisecondsToTicks(1));continue;}
        if(state.compare_exchange_strong(s,Off))break;
    }
    ++session;
    if(!directLock.test_and_set()){forgetDirect();directLock.clear();}
    if(!waitForGPU){release(dst);release(resolve);}
    timestamp=0;
}
bool videoRead(uint8_t *out,uint64_t *ms){
    if(state.load()!=Ready)return false;
    const auto &s=dst.surface;
    isBlack=!scaler.read(outputLayout,out,s.image,s.width,s.height,s.pitch,outputW,outputH);
    *ms=timestamp;
    state=Empty;
    return true;
}
bool videoIsBlack(){return isBlack;}
bool videoMemoryShort(){return status==Memory;}
bool videoCompat(){return compat!=0;}
void videoSetCompat(bool useCompat){compat=useCompat;}
void videoReport(char (&msg)[65],unsigned sent,unsigned dropped,unsigned errors){
    const unsigned a=original, wh=dimensions, v=view, n=calls;
    unsigned r=status;
    if(n==prevCalls && r!=Waiting && !sent && !dropped && !errors)r=Stale;
    prevCalls=n;
    const char *label=r==OK && isBlack?"BLACK":names[r];
    // PLT1 is ASCII and capped at 64. Keep the status, counters and raw
    // input fields together so a PC screenshot suffices for diagnosis.
    snprintf(msg,sizeof msg,"07 %c%c %.5s sent%u d%ue%u F%03X D%uZ%uM%uS%uA%u %ux%u",
             videoCompat()?'B':'A',a>>24?int(a>>24):'-',label,
             cap(sent,99),cap(dropped,99),cap(errors,99),
             a&65535,(a>>16)&15,v&4095,(v>>12)&255,v>>20,(a>>20)&15,
             wh&65535,wh>>16);
}
DECL_FUNCTION(void,PadSetDRC,void *buf,uint32_t size,GX2DrcRenderMode mode,
              GX2SurfaceFormat f,GX2BufferingMode count){
    ++session;drcFormat=0;videoResetSeen();
    real_PadSetDRC(buf,size,mode,f,count);
    ++session;
    drcFormat=(buf && size)?unsigned(f):0;
}
DECL_FUNCTION(void,PadScan,const GX2ColorBuffer *cb,GX2ScanTarget target){
    if(drc(target))observe(seenGeneration.load(),cb);
    const bool use=drc(target) && state.load()==Empty;
    const unsigned epoch=session;
    const bool alt=videoCompat();
    if(use && !alt)submit(cb,false,false,epoch);
    real_PadScan(cb,target);
    // Mode B runs later in this same callback while the calling title
    // still owns its input. No manual swaps or display mode changes.
    if(use && alt)submit(cb,false,true,epoch);
}
DECL_FUNCTION(void,PadGet,GX2ScanTarget target,GX2ColorBuffer *cb){
    const unsigned epoch=session;
    const unsigned generation=seenGeneration.load();
    real_PadGet(target,cb);
    if(!drc(target))return;
    observe(generation,cb);
    if(state.load()==Off || directLock.test_and_set())return;
    if(epoch==session.load() && state.load()!=Off && cb){
        currentEpoch=epoch;current=*cb;currentTime=OSGetTime();
    }else forgetDirect();
    directLock.clear();
}
DECL_FUNCTION(void,PadMark,GX2ScanTarget target){
    if(drc(target) && state.load()!=Off && !directLock.test_and_set()){
        GX2ColorBuffer local{};
        const unsigned epoch=session;
        const OSTime now=OSGetTime();
        const bool valid=currentEpoch==epoch && current.surface.image && now>=currentTime &&
                         now-currentTime<(OSTime)OSMillisecondsToTicks(250);
        if(valid)local=current;
        forgetDirect();
        directLock.clear();
        if(state.load()==Empty)submit(valid?&local:nullptr,true,videoCompat(),epoch);
    }
    real_PadMark(target);
}
WUPS_MUST_REPLACE_FOR_PROCESS(PadScan,WUPS_LOADER_LIBRARY_GX2,GX2CopyColorBufferToScanBuffer,WUPS_FP_TARGET_PROCESS_GAME_AND_MENU);
WUPS_MUST_REPLACE_FOR_PROCESS(PadGet,WUPS_LOADER_LIBRARY_GX2,GX2GetCurrentScanBuffer,WUPS_FP_TARGET_PROCESS_GAME_AND_MENU);
WUPS_MUST_REPLACE_FOR_PROCESS(PadMark,WUPS_LOADER_LIBRARY_GX2,GX2MarkScanBufferCopied,WUPS_FP_TARGET_PROCESS_GAME_AND_MENU);
WUPS_MUST_REPLACE_FOR_PROCESS(PadSetDRC,WUPS_LOADER_LIBRARY_GX2,GX2SetDRCBuffer,WUPS_FP_TARGET_PROCESS_GAME_AND_MENU);
