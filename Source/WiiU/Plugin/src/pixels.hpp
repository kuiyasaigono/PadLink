// PadLink 0.7, GPL-3.0. GX2 linear surfaces use little-endian channel
// packing. Never rely on host word order (the Wii U CPU is big-endian).
#pragma once
#include <cstdint>
#include <cstring>
namespace pixels {
enum class Layout : unsigned {
    Unknown, RGBA8, RGB10, BGR10, RGB565, RGB5A1, RGBA4, A1BGR5, RGBA16, Half, R11G11B10
};
constexpr Layout layout(unsigned f) {
    switch(f) {
        case 0x01a: case 0x11a: case 0x41a: return Layout::RGBA8;
        case 0x019: case 0x119: case 0x419: return Layout::RGB10;
        case 0x01b: case 0x11b: return Layout::BGR10;
        case 0x008: return Layout::RGB565;
        case 0x00a: return Layout::RGB5A1;
        case 0x00b: return Layout::RGBA4;
        case 0x00c: return Layout::A1BGR5;
        case 0x01f: return Layout::RGBA16;
        case 0x820: return Layout::Half;
        case 0x816: return Layout::R11G11B10;
        default: return Layout::Unknown;
    }
}
constexpr unsigned bytes(Layout k) {
    switch(k) {
        case Layout::Unknown: return 0;
        case Layout::RGB565: case Layout::RGB5A1: case Layout::RGBA4: case Layout::A1BGR5: return 2;
        case Layout::RGBA16: case Layout::Half: return 8;
        default: return 4;
    }
}
inline unsigned le16(const uint8_t *p) { return unsigned(p[0]) | unsigned(p[1])<<8; }
inline unsigned le32(const uint8_t *p) { return le16(p) | le16(p+2)<<16; }
inline uint8_t five(unsigned x) { x &= 31; return uint8_t((x<<3)|(x>>2)); }
inline uint8_t six(unsigned x) { x &= 63; return uint8_t((x<<2)|(x>>4)); }
// 5-bit biased exponent, 10/6/5 fraction bits. Clamp to [0,1].
inline uint8_t normalized(unsigned v,unsigned n) {
    unsigned e=v>>n;
    if(!e || e>31 || (e==31 && (v&((1u<<n)-1))))return 0;
    if(e>=15)return 255;
    const unsigned shift=15+n-e;
    return uint8_t((((1u<<n)|(v&((1u<<n)-1)))*255+(1u<<(shift-1)))>>shift);
}
template<Layout K> inline void unpack(uint8_t *o,const uint8_t *p) {
    if constexpr(K==Layout::RGBA8) { std::memcpy(o,p,4); return; }
    else if constexpr(K==Layout::RGBA16) { o[0]=p[1];o[1]=p[3];o[2]=p[5]; }
    else if constexpr(K==Layout::Half) {
        for(unsigned i=0;i<3;i++)o[i]=normalized(le16(p+2*i),10);
    } else if constexpr(bytes(K)==2) {
        const unsigned v=le16(p);
        if constexpr(K==Layout::RGB565) {o[0]=five(v);o[1]=six(v>>5);o[2]=five(v>>11);}
        if constexpr(K==Layout::RGB5A1) {o[0]=five(v);o[1]=five(v>>5);o[2]=five(v>>10);}
        if constexpr(K==Layout::RGBA4) {o[0]=(v&15)*17;o[1]=((v>>4)&15)*17;o[2]=((v>>8)&15)*17;}
        if constexpr(K==Layout::A1BGR5) {o[0]=five(v>>11);o[1]=five(v>>6);o[2]=five(v>>1);}
    } else {
        const unsigned v=le32(p);
        if constexpr(K==Layout::RGB10) {o[0]=v>>2;o[1]=v>>12;o[2]=v>>22;}
        if constexpr(K==Layout::BGR10) {o[0]=v>>24;o[1]=v>>14;o[2]=v>>4;}
        if constexpr(K==Layout::R11G11B10) {
            o[0]=normalized(v&2047,6);o[1]=normalized((v>>11)&2047,6);o[2]=normalized(v>>22,5);
        }
    }
    o[3]=255;
}
// Native-size RGBA uses one visible-row memcpy. For non-native sizes,
// precompute bilinear coordinates once per source/target size change.
// Pixel centres are mapped in Q8. Both source taps are clamped to the
// visible image, excluding padding from every edge. The worker owns this
// scratch space, and no pointers to a previous title are retained.
struct ScalePlan {
    struct Taps { uint16_t a,b,k; };
    Taps xs[854],ys[480];
    alignas(32) uint8_t rows[2][1920*4];
    unsigned sw=0,sh=0,dw=0,dh=0;
    static Taps map(unsigned x,unsigned src,unsigned dst,unsigned stride) {
        unsigned center=((2*x+1)*src*128u+dst/2)/dst;
        unsigned q=center>128?center-128:0;
        unsigned lo=q>>8;
        if(lo>=src-1){
            const uint16_t end=uint16_t((src-1)*stride);
            return {end,end,0};
        }
        return {uint16_t(lo*stride),uint16_t((lo+1)*stride),uint16_t(q&255u)};
    }
    // Treat four bytes as two pairs of independent 16-bit lanes. Each
    // weighted sum including rounding is <= 65408. Works in either endian.
    static inline uint32_t mix(uint32_t a,uint32_t b,unsigned k){
        constexpr uint32_t mask=0x00ff00ffu,half=0x00800080u;
        uint32_t lo=(a&mask)*(256-k)+(b&mask)*k+half;
        uint32_t hi=((a>>8)&mask)*(256-k)+((b>>8)&mask)*k+half;
        return ((lo>>8)&mask)|(hi&~mask);
    }
    static inline uint32_t load(const uint8_t *p){
        uint32_t v;std::memcpy(&v,p,4);return v;
    }
    static inline uint32_t pair(const uint8_t *p,const Taps &t){
        return mix(load(p+t.a),load(p+t.b),t.k);
    }
    static inline void decode(Layout fmt,uint8_t *dst,const uint8_t *p,unsigned width){
        switch(fmt){
            case Layout::RGBA8:std::memcpy(dst,p,width*4);return;
#define ROW_CASE(K) case Layout::K: \
        for(unsigned x=0;x<width;x++)unpack<Layout::K>(dst+4*x,p+x*bytes(Layout::K)); \
        return;
            ROW_CASE(RGB10) ROW_CASE(BGR10) ROW_CASE(RGB565) ROW_CASE(RGB5A1)
            ROW_CASE(RGBA4) ROW_CASE(A1BGR5) ROW_CASE(RGBA16) ROW_CASE(Half)
            ROW_CASE(R11G11B10)
#undef ROW_CASE
            default:return;
        }
    }
    bool read(Layout fmt,uint8_t *out,const void *image,unsigned w,unsigned h,
              unsigned pitch,unsigned width,unsigned height){
        if(!image || !out || !bytes(fmt) || !w || !h || w>1920 || h>1080 ||
           pitch<w || pitch>16384 || !width || !height || width>854 || height>480)return false;
        const auto *src=static_cast<const uint8_t *>(image);
        const unsigned step=pitch*bytes(fmt);
        const bool exact=w==width && h==height;
        if(!exact && (sw!=w || sh!=h || dw!=width || dh!=height)){
            sw=w;sh=h;dw=width;dh=height;
            for(unsigned x=0;x<dw;++x)xs[x]=map(x,sw,dw,4);
            for(unsigned y=0;y<dh;++y)ys[y]=map(y,sh,dh,1);
        }
        unsigned cached[2]={~0u,~0u};
        auto row=[&](unsigned n)->const uint8_t*{
            const auto *p=src+n*step;
            if(fmt==Layout::RGBA8)return p;
            const unsigned slot=n&1u;
            if(cached[slot]!=n){
                decode(fmt,rows[slot],p,w);
                cached[slot]=n;
            }
            return rows[slot];
        };
        unsigned lit=0;
        for(unsigned y=0;y<height;++y,out+=width*4){
            if(exact)decode(fmt,out,src+y*step,width);
            else{
                const auto t=ys[y];
                const auto *a=row(t.a);
                if(!t.k){
                    for(unsigned x=0;x<width;++x){
                        uint32_t v=pair(a,xs[x]);
                        std::memcpy(out+4*x,&v,4);
                    }
                }else{
                    const auto *b=row(t.b);
                    for(unsigned x=0;x<width;++x){
                        uint32_t v=mix(pair(a,xs[x]),pair(b,xs[x]),t.k);
                        std::memcpy(out+4*x,&v,4);
                    }
                }
            }
            if(lit<4){
                for(unsigned x=0;x<width*4;x+=4){
                    if((out[x]|out[x+1]|out[x+2])>3 && ++lit==4)break;
                }
            }
        }
        return lit>=4;
    }
};
// Legacy nearest-neighbour reference, retained for the freestanding
// PowerPC decoder tests. The streaming worker uses ScalePlan above.
template<Layout K> inline bool sample(uint8_t *out,const uint8_t *base,unsigned w,unsigned h,unsigned pitch) {
    uint32_t xs[480];
    for(unsigned x=0;x<480;x++)xs[x]=bytes(K)*(x*w/480);
    unsigned lit=0;
    for(unsigned y=0;y<270;y++) {
        const uint8_t *row=base+bytes(K)*pitch*(y*h/270);
        for(unsigned x=0;x<480;x++,out+=4) {
            unpack<K>(out,row+xs[x]);
            lit+=unsigned((out[0]|out[1]|out[2])>3);
        }
    }
    return lit>=4;
}
inline bool read(Layout k,uint8_t *out,const void *base,unsigned w,unsigned h,unsigned pitch) {
    const auto *data=static_cast<const uint8_t *>(base);
    switch(k) {
#define LAYOUT_CASE(K) case Layout::K:return sample<Layout::K>(out,data,w,h,pitch);
        LAYOUT_CASE(RGBA8) LAYOUT_CASE(RGB10) LAYOUT_CASE(BGR10) LAYOUT_CASE(RGB565)
        LAYOUT_CASE(RGB5A1) LAYOUT_CASE(RGBA4) LAYOUT_CASE(A1BGR5) LAYOUT_CASE(RGBA16)
        LAYOUT_CASE(Half) LAYOUT_CASE(R11G11B10)
#undef LAYOUT_CASE
        default:return false;
    }
}
}
