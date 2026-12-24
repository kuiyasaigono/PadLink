// Build from Source: g++ -std=c++20 -O2 -pthread Tests/video_test.cpp -o /tmp/padcheck
#define PAD_VIDEO_HOST_TEST 1
#include "../Plugin/src/video.cpp"
#define PAD_AUDIO_HOST_TEST 1
#include "../Plugin/src/pad_audio.cpp"
#include "../Plugin/src/pattern.hpp"
#include <vector>
#include <string>
#include <iostream>
#include <fstream>
#include <cmath>
#include <algorithm>
static std::vector<uint8_t> src(4096*2160*4,0),out(480*270*4);
static uint64_t ts;
static unsigned checks=0;
static GX2ColorBuffer frame(unsigned f=0x01a,unsigned w=854,unsigned h=480){
    GX2ColorBuffer c{};
    auto &s=c.surface;
    s.dim=1;s.width=w;s.height=h;s.mipLevels=1;s.format=f;
    s.tileMode=4;s.pitch=(w+31u)&~31u;s.depth=1;
    s.image=src.data();s.imageSize=src.size();c.viewNumSlices=1;
    return c;
}
static std::string report(unsigned n=0){
    char text[65]{};videoReport(text,n,0,0);
    assert(strlen(text)<=64 && strstr(text,"07 "));
    return text;
}
static void reject(GX2ColorBuffer c,const char *reason) {
    clockMs+=600;const auto before=copyCount;
    my_PadScan(&c,4);
    assert(!videoRead(out.data(),&ts) && before==copyCount);
    auto detail=report();
    if(detail.find(reason)==std::string::npos){std::cerr<<detail<<" expected "<<reason<<std::endl;abort();}
    ++checks;
}
static void accept(const GX2ColorBuffer &c,unsigned mask=4) {
    clockMs+=600;
    unsigned before=passed;
    my_PadScan(&c,mask);
    assert(passed==before+1 && atCopy==before+unsigned(videoCompat()));
    assert(videoRead(out.data(),&ts) && ts==uint64_t(clockMs));
    assert(!videoRead(out.data(),&ts));++checks;
}
static void resumeTests(){
    auto c=frame(),bad=c;bad.surface.image=nullptr;
    const auto previousCopies=copyCount;
    videoResetTitle();
    assert(!videoSeen());
    my_PadScan(&c,1);my_PadScan(&bad,4);my_PadScan(nullptr,4);
    my_PadGet(1,&c);my_PadGet(4,&bad);my_PadMark(4);
    assert(!videoSeen() && copyCount==previousCopies && !liveAlloc);
    const unsigned old=seenGeneration;
    videoResetSeen();observe(old,&c);assert(!videoSeen());
    my_PadGet(4,&c);assert(videoSeen() && !current.surface.image);
    videoResetTitle();assert(!videoSeen());
    my_PadScan(&c,5);assert(videoSeen() && copyCount==previousCopies);
    my_PadSetDRC(src.data(),src.size(),1,0x1a,2);
    assert(!videoSeen());videoResetSeen();assert(drcFormat==0x1a);
    videoStart();my_PadGet(4,&c);assert(videoSeen() && current.surface.image);
    videoStop();videoResetTitle();
    assert(!videoSeen()&&!current.surface.image&&!currentTime&&!currentEpoch&&!timestamp&&!drcFormat);
    videoStart();my_PadMark(4);assert(!videoSeen()&&!videoRead(out.data(),&ts));
    videoStop();
    // A failed wait cannot release GPU memory until the next successful wait.
    syncGood=false;videoStart();clockMs+=600;my_PadScan(&c,4);
    videoStop();videoResetTitle();assert(liveAlloc==1&&waitForGPU);
    videoStart();clockMs+=600;my_PadScan(&c,4);
    assert(liveAlloc==1 && waitForGPU && !videoRead(out.data(),&ts));
    syncGood=true;clockMs+=600;my_PadScan(&c,4);
    assert(liveAlloc==1 && !waitForGPU && videoRead(out.data(),&ts));
    videoStop();assert(!liveAlloc);
    // Check stale queue rejection on both re-enable and stop + start.
    int16_t samples[kFrames*2]{};
    static unsigned received=0;
    auto sink=[](const int16_t *,uint32_t n){received+=n;};
    padAudioEnable(true);tap(samples,sizeof samples);
    padAudioEnable(true);padAudioDrain(-1,{},sink);assert(!received);
    tap(samples,sizeof samples);padAudioEnable(false);padAudioEnable(true);
    padAudioDrain(-1,{},sink);assert(!received);
    tap(samples,sizeof samples);padAudioDrain(-1,{},sink);assert(received==kFrames);
    padAudioEnable(false);
    std::cout<<"PASS fresh DRC, stale references, cross-title GPU fault, audio epochs"<<std::endl;
}
static int pixelExpected(unsigned x,unsigned w,unsigned dw){
    double pos=std::clamp((x+.5)*w/dw-.5,0.,double(w-1));
    const auto i=unsigned(pos);
    const double a=pos-i;
    return int(std::lround((i&255)*(1-a)+((i+1)&255)*a));
}
static void qualityTests(){
    // Float reference versus integer packed interpolation, including both
    // source edges and full-range transitions. Poison all stride padding.
    constexpr struct {unsigned w,h;} sizes[]={{480,270},{640,360},{854,480}};
    for(const auto [width,height]:sizes){
        for(unsigned w:{1u,480u,640u,848u,854u,864u,1280u,1920u}){
            unsigned h=w==1?1:w==480?270:w==640?360:w>1280?1080:w>864?720:480;
            auto c=frame(0x1a,w,h);
            const unsigned n=width*height*4;
            std::vector<uint8_t> b(n+64,0xa3);
            const unsigned step=c.surface.pitch;
            std::fill_n(src.data(),step*h*4,0xff);
            for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
                auto *p=src.data()+4*(y*step+x);
                p[0]=x;p[1]=y;p[2]=137;p[3]=83;
            }
            videoStart(false,width,height,30);clockMs+=200;
            my_PadScan(&c,4);
            assert(videoRead(b.data()+32,&ts) && ts==uint64_t(clockMs) && !videoIsBlack());
            for(unsigned i=0;i<32;++i)assert(b[i]==0xa3 && b[n+32+i]==0xa3);
            for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x){
                auto *p=b.data()+32+4*(y*width+x);
                assert(std::abs(int(p[0])-pixelExpected(x,w,width))<=1);
                assert(std::abs(int(p[1])-pixelExpected(y,h,height))<=1);
                assert(p[2]==137 && p[3]==83);
            }
            if(w==width && h==height){
                for(unsigned y=0;y<h;++y)
                    assert(!memcmp(b.data()+32+4*width*y,src.data()+step*4*y,width*4));
            }
            videoStop();
        }
    }
    uint8_t tiny[16]={255,0,133,0,0,0,36,255,0,0,28,0,255,0,77,255}, one[4];
    assert(!scaler.read(pixels::Layout::RGBA8,one,tiny,2,2,2,1,1));
    assert(one[0]==128 && one[1]==0 && one[2]==69 && one[3]==128);
    // Four lit pixels trigger the same black test even in the last row.
    auto c=frame();auto &s=c.surface;
    for(unsigned y=0;y<s.height;++y)memset(src.data()+s.pitch*y*4,0,s.width*4);
    std::vector<uint8_t> b(854*480*4);
    for(unsigned i=0;i<5;++i){
        if(i)src[(s.pitch*479+854-i)*4+1]=4;
        assert(scaler.read(pixels::Layout::RGBA8,b.data(),src.data(),854,480,s.pitch,854,480)==(i==4));
    }
    std::cout<<"PASS 24 image sizes, exact native rows, bilinear edges, RGBX padding and black level"<<std::endl;
}
static void timingTests(){
    for(unsigned fps:{30u,15u,8u}){
        for(unsigned refresh:{30u,60u,120u}){
            Cadence timer;
            unsigned count=0;
            for(unsigned i=0;i<refresh*60;++i){
                const int jitter=int((i*17+3)%5)-2;
                const OSTime t=1000+(1000*i+refresh/2)/refresh+jitter;
                if(!timer.due(t,fps))continue;
                timer.advance(t,fps);++count;
                assert(!timer.due(t,fps) && !timer.due(t+12,fps));
            }
            assert(count>=fps*60-1 && count<=fps*60+1);
            assert(timer.due(65000,fps));timer.advance(65000,fps);
            assert(!timer.due(65016,fps) && timer.due(65000+1000/fps,fps));
        }
    }
    auto c=frame(0x1a,480,270);
    for(unsigned fps:{15u,30u,8u}){
        unsigned count=0;
        videoStart(fps==8,480,270,fps==8?30:fps);
        const auto base=clockMs+200;
        for(unsigned i=0;i<120;++i){
            clockMs=base+(i*1000+30)/60+int(i*3%5)-2;
            my_PadScan(&c,4);
            if(videoRead(out.data(),&ts))++count;
            my_PadGet(4,&c);my_PadMark(4);
            assert(!videoRead(out.data(),&ts));
        }
        assert(count==fps*2);
        videoStop();
    }
    std::cout<<"PASS 60 s jittered 30/60/120 Hz scheduling, no duplicate delivery, 30/15/8 target"<<std::endl;
}
int main(int argc,char **argv){
    auto c=frame();
    my_PadScan(&c,4);assert(!copyCount && passed==1);
    videoStart();
    my_PadScan(&c,1);assert(!copyCount && passed==2);
    accept(c);assert(videoIsBlack());
    for(unsigned w:{848,854,864,1280,1920}){
        c=frame(0x1a,w,w>1280?1080:w>864?720:480);
        auto &s=c.surface;
        std::fill(src.begin(),src.end(),0xfe);
        for(unsigned y=0;y<s.height;y++)for(unsigned x=0;x<w;x++){
            unsigned k=(y*s.pitch+x)*4;
            src[k]=uint8_t(x);src[k+1]=uint8_t(y);src[k+2]=77;
        }
        accept(c,5);
        assert(!videoIsBlack());
        for(unsigned y=0;y<270;y++)for(unsigned x=0;x<480;x++){
            unsigned k=4*(480*y+x);
            assert(std::abs(int(out[k])-pixelExpected(x,w,480))<=1);
            assert(std::abs(int(out[k+1])-pixelExpected(y,s.height,270))<=1 && out[k+2]==77);
        }
    }
    for(unsigned f:{0x1a,0x11a,0x41a,0x19,0x119,0x419,0x1b,0x11b,8,10,11,12,31,0x820,0x816}){
        c=frame(f);accept(c);
        assert(lastDest==f);
    }
    c=frame();c.surface.depth=0;c.surface.mipLevels=0;c.viewNumSlices=0;accept(c);
    assert(c.surface.depth==0 && c.surface.mipLevels==0 && c.viewNumSlices==0);
    c=frame();c.surface.dim=5;c.surface.depth=2;c.viewFirstSlice=1;
    for(unsigned y=480;y<482;y++)for(unsigned x=0;x<2;++x)
        src[(c.surface.pitch*y+x)*4]=62;
    accept(c);assert(lastLayer==1 && out[0]==62);
    c.surface.dim=7;c.surface.aa=2;accept(c);
    c=frame();c.surface.aa=1;c.surface.dim=6;accept(c);assert(resolveCount==2);
    c=frame(0x1a,1708,960);c.surface.mipLevels=2;c.viewMip=1;
    c.surface.mipmaps=src.data();c.surface.mipmapSize=src.size();
    accept(c);assert(lastMip==1);std::cout<<report(1)<<std::endl;
    c.surface.mipmaps=nullptr;reject(c,"MIP");
    c=frame();c.surface.image=nullptr;reject(c,"IMAGE");
    c=frame();c.surface.format=0x31;reject(c,"FMT");
    c=frame();c.surface.dim=3;reject(c,"DIM");
    c=frame();c.viewFirstSlice=3;reject(c,"SLICE");
    c=frame();c.viewMip=1;reject(c,"MIP");
    c=frame();c.surface.aa=4;reject(c,"AA");
    c=frame();c.surface.imageSize=1;reject(c,"SIZE");
    c=frame();c.surface.tileMode=99;reject(c,"TILE");
    c=frame();c.surface.pitch=853;reject(c,"PITCH");
    c=frame();c.surface.width=0;reject(c,"SIZE");
    c=frame();c.surface.pitch=0;reject(c,"PITCH");
    c=frame();c.surface.imageSize=0;reject(c,"SIZE");
    c=frame();c.surface.imageSize=854*480*4;reject(c,"SIZE");
    c=frame();list=true;reject(c,"LIST");list=false;
    c=frame(0x01a,848);badPitch=true;reject(c,"PITCH");badPitch=false;
    oom=true;reject(c,"MEM");assert(videoMemoryShort());oom=false;
    accept(c);
    syncGood=false;clockMs+=600;my_PadScan(&c,4);
    assert(!videoRead(out.data(),&ts)&&report().find("SYNC")!=std::string::npos);
    const unsigned beforeRecovery=flushCount;
    videoStop();assert(liveAlloc==1);syncGood=true;videoStart();accept(c);
    assert(flushCount==beforeRecovery+2 && waitCount==flushCount);
    // First branch fails. A valid direct buffer at the same instant wins.
    c=frame();auto bad=c;bad.surface.format=0;
    clockMs+=600;my_PadScan(&bad,4);my_PadGet(4,&c);my_PadMark(4);
    assert(videoRead(out.data(),&ts));std::cout<<report(1)<<std::endl;
    clockMs+=600;my_PadMark(4);assert(!videoRead(out.data(),&ts));
    my_PadGet(4,&c);clockMs+=300;my_PadMark(4);assert(!videoRead(out.data(),&ts));
    my_PadGet(4,&c);videoStop();videoStart();my_PadMark(4);assert(!videoRead(out.data(),&ts));
    my_PadGet(4,&c);
    my_PadSetDRC(src.data(),src.size(),1,0x01a,2);clockMs+=600;
    my_PadMark(4);assert(!videoRead(out.data(),&ts));clockMs+=600;
    my_PadGet(4,&bad);my_PadMark(4);assert(videoRead(out.data(),&ts));
    my_PadScan(&c,4);assert(!videoRead(out.data(),&ts));
    videoStop();videoResetTitle();videoStart();
    clockMs+=600;my_PadGet(4,&bad);my_PadMark(4);assert(!videoRead(out.data(),&ts));
    videoSetCompat(true);
    c=frame(0x41a);c.surface.dim=0;c.viewMip=23;c.viewFirstSlice=999;
    accept(c);assert(lastDest==0x1a && lastMip==0 && lastLayer==0);
    std::cout<<report(1)<<std::endl;
    c=frame();c.surface.format=0;c.surface.pitch=0;
    c.regs[0]=(896/8-1)|((896*480/64-1)<<10);
    c.regs[1]=(0x1au<<2)|(6u<<12);
    accept(c);assert(lastDest==0x1a && c.surface.format==0 && c.surface.pitch==0);
    c.surface.imageSize=854*480*4;reject(c,"FMT");
    c=frame();c.surface.mipLevels=15;reject(c,"MIP");
    c=frame();c.surface.width=c.surface.height=65535;c.surface.format=65535;
    c.surface.aa=c.surface.dim=15;c.viewMip=c.viewFirstSlice=c.surface.depth=65535;
    clockMs+=600;my_PadScan(&c,4);char msg[65];videoReport(msg,99,99,99);
    assert(strstr(msg,"65535x65535"));std::cout<<msg<<std::endl;
    clockMs+=600;c=frame();blockCopy=true;enteredCopy=false;
    std::thread render([&](){my_PadScan(&c,4);});
    while(!enteredCopy.load())std::this_thread::yield();
    std::atomic<bool> done{false};
    std::thread stop([&](){videoStop();done=true;});
    OSSleepTicks(5);assert(!done.load());blockCopy=false;render.join();stop.join();
    assert(done.load() && liveAlloc==0 && !videoRead(out.data(),&ts));
    assert(flushCount==waitCount && flushCount==copyCount+1);
    resumeTests();
    qualityTests();timingTests();
    pattern(out.data());
    if(argc>1)std::ofstream(argv[1],std::ios::binary).write((const char*)out.data(),out.size());
    std::cout<<"PASS "<<checks<<" accept/reject cases plus routing, stale, stop, UAF guards and TEST"<<std::endl;
}
