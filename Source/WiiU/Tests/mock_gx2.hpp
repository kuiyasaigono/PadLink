// Host-only test double. No hardware, no tiling emulation and no live data.
#pragma once
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <chrono>
#include <thread>
using GX2ScanTarget=unsigned;
using GX2DrcRenderMode=unsigned;
using GX2SurfaceFormat=unsigned;
using GX2SurfaceUse=unsigned;
using GX2BufferingMode=unsigned;
using OSTime=int64_t;
constexpr unsigned GX2_SCAN_TARGET_DRC0=4,GX2_SURFACE_USE_COLOR_BUFFER=2,
    GX2_SURFACE_USE_TEXTURE=1,GX2_SURFACE_DIM_TEXTURE_2D=1,GX2_AA_MODE1X=0,
    GX2_TILE_MODE_LINEAR_ALIGNED=1,GX2_TILE_MODE_DEFAULT=0,
    GX2_INVALIDATE_MODE_CPU=64,GX2_INVALIDATE_MODE_COLOR_BUFFER=16,
    GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8=0x1a;
struct GX2Surface{
    unsigned dim,width,height,depth,mipLevels,format,aa,use,imageSize;
    void *image;
    unsigned mipmapSize;
    void *mipmaps;
    unsigned tileMode,swizzle,alignment,pitch,mipLevelOffset[13];
};
struct GX2ColorBuffer{
    GX2Surface surface;
    unsigned viewMip,viewFirstSlice,viewNumSlices;
    void *aaBuffer;
    unsigned aaSize,regs[5];
};
static OSTime clockMs=1;
static unsigned passed=0,marks=0,gets=0,drcSets=0,resolveCount=0,copyCount=0,liveAlloc=0;
static unsigned lastMip=0,lastLayer=0,lastDest=0,atCopy=0;
static bool oom=false,badPitch=false,list=false,syncGood=true;
static std::atomic<bool> blockCopy{false},enteredCopy{false};
inline OSTime OSGetTime(){return clockMs;}
inline OSTime OSMillisecondsToTicks(OSTime ms){return ms;}
inline uint64_t OSTicksToMilliseconds(OSTime ms){return ms;}
inline void OSSleepTicks(OSTime n){std::this_thread::sleep_for(std::chrono::milliseconds(n));}
inline void *MEMAllocFromMappedMemoryForGX2Ex(unsigned size,unsigned){
    if(oom)return nullptr;
    ++liveAlloc;
    auto *p=std::calloc(1,size);assert(p);return p;
}
inline void MEMFreeToMappedMemory(void *p){assert(liveAlloc);--liveAlloc;std::free(p);}
inline bool GX2GetDisplayListWriteStatus(){return list;}
inline void GX2CalcSurfaceSizeAndAlignment(GX2Surface *s){
    s->alignment=256;
    s->pitch=badPitch?s->width-1:(s->width+63u)&~63u;
    s->imageSize=s->pitch*s->height*pixels::bytes(pixels::layout(s->format));
}
inline void GX2InitColorBufferRegs(GX2ColorBuffer *c){assert(c->viewNumSlices==1);}
inline void GX2Invalidate(unsigned,void *p,unsigned n){assert(p && n);}
inline void DCFlushRange(void *p,unsigned n){assert(p && n);}
inline void DCInvalidateRange(void *p,unsigned n){assert(p && n);}
static unsigned flushCount=0,waitCount=0;
inline void GX2Flush(){assert(!list && flushCount==waitCount);++flushCount;}
inline bool GX2DrawDone(){++waitCount;assert(flushCount==waitCount);return syncGood;}
inline void GX2ResolveAAColorBuffer(const GX2ColorBuffer *c,GX2Surface *t,unsigned,unsigned){
    ++resolveCount;
    assert(c->surface.aa && !t->aa && c->surface.format==t->format);
    std::memset(t->image,0x80,t->imageSize);
}
inline void GX2CopySurface(const GX2Surface *s,unsigned mip,unsigned layer,GX2Surface *t,unsigned,unsigned){
    ++copyCount;
    lastMip=mip;lastLayer=layer;lastDest=t->format;atCopy=passed;
    const unsigned b=pixels::bytes(pixels::layout(s->format));
    assert(s->image && s->depth>layer && s->mipLevels>mip && !s->aa);
    assert((s->width>>mip)==t->width && (s->height>>mip)==t->height);
    assert(b==pixels::bytes(pixels::layout(t->format)));
    const auto *p=static_cast<const uint8_t *>(mip?s->mipmaps:s->image);
    if(mip>1)p+=s->mipLevelOffset[mip-1];
    const unsigned pitch=mip?t->width:s->pitch;
    p+=layer*pitch*t->height*b;
    enteredCopy=true;
    while(blockCopy.load())std::this_thread::yield();
    for(unsigned y=0;y<t->height;y++)
        std::memcpy(static_cast<uint8_t *>(t->image)+y*t->pitch*b,p+y*pitch*b,t->width*b);
}
inline void real_PadGet(GX2ScanTarget,GX2ColorBuffer*){++gets;}
inline void real_PadMark(GX2ScanTarget){++marks;}
inline void real_PadScan(const GX2ColorBuffer*,GX2ScanTarget){++passed;}
inline void real_PadSetDRC(void*,uint32_t,GX2DrcRenderMode,GX2SurfaceFormat,GX2BufferingMode){++drcSets;}
#define DECL_FUNCTION(r,n,...) r my_##n(__VA_ARGS__)
#define WUPS_MUST_REPLACE_FOR_PROCESS(...)
