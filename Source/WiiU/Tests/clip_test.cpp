// GPL-3.0. See clip_test.sh for host build, ffprobe and decoding tests.
#define PAD_CLIP_HOST_TEST 1
#include "../Plugin/src/clip.cpp"
#include <cassert>
#include <vector>
#include <fstream>
#include <iterator>
#include <string>

using Bytes=std::vector<uint8_t>;
static Bytes readFile(const char *name){
    std::ifstream file(name,std::ios::binary);
    assert(file);
    return Bytes(std::istreambuf_iterator<char>(file),{});
}
static uint32_t word(const Bytes &b,size_t at){
    uint32_t v=0;
    for(unsigned i=0;i<4;i++)v|=uint32_t(b.at(at+i))<<(8*i);
    return v;
}
static void tag(const Bytes &b,size_t at,const char *str){
    assert(at+4<=b.size() && !memcmp(&b[at],str,4));
}
// Validate every chunk, index, word boundary and header length.
static Bytes check(const char *path,unsigned w,unsigned h,unsigned rate,unsigned n,bool audio){
    const auto b=readFile(path);
    tag(b,0,"RIFF");tag(b,8,"AVI ");tag(b,24,"avih");assert(word(b,4)+8==b.size());
    assert(word(b,32)==(1000000+rate/2)/rate && word(b,48)==n);
    assert(word(b,56)==(audio?2:1) && word(b,64)==w && word(b,68)==h);
    tag(b,108,"vids");tag(b,112,"MJPG");
    assert(word(b,128)==1 && word(b,132)==rate && word(b,140)==n);
    assert(word(b,160)==(w|(h<<16)) && word(b,176)==w && word(b,180)==h);
    if(audio){
        tag(b,232,"auds");
        assert(word(b,256)==48000 && word(b,264)==n*48000/rate && word(b,300)==48000);
    }
    const size_t start=12+8+word(b,16);
    tag(b,start,"LIST");tag(b,start+8,"movi");
    const size_t idx=start+8+word(b,start+4);
    tag(b,idx,"idx1");assert(word(b,idx+4)==n*(audio?32:16));
    size_t index=idx+8,pos=start+12;
    Bytes stamps;
    for(unsigned i=0;i<n;i++){
        for(unsigned j=0;j<(audio?2u:1u);j++){
            const char *type=j?"01wb":"00dc";
            tag(b,pos,type);tag(b,index,type);
            unsigned len=word(b,pos+4);
            assert(word(b,index+8)==pos-(start+8) && word(b,index+12)==len);
            if(j)assert(len==48000*4/rate);
            else stamps.push_back(b.at(pos+8));
            if(len&1)assert(b.at(pos+8+len)==0);
            pos+=8+len+(len&1);index+=16;
        }
    }
    assert(pos==idx && index==b.size());
    return stamps;
}
static int16_t silence[2*48000]{};
static void test(const char *path){
    assert(!clipInit(854,480,60) && !clipInit(480,271,15));
    assert(clipInit() && clipInit(480,270,15) && !clipInit(480,270,30));
    assert(!clipSave(path));clipFree();
    for(unsigned rate:{15,30}){
        assert(clipInit(854,480,rate));
        assert(!clipInit(640,360,rate)); // no format changes in a session
        for(unsigned i=0;i<17;i++)clipAudio(silence,48000);
        assert(ring.audioUsed==audioBytes);
        const uint64_t t=1ull<<44;
        Bytes sample(201,0);
        for(unsigned i=0;i<rate*17;i++){
            sample[0]=uint8_t(i);clipVideo(sample.data(),sample.size(),t+(i*1000+rate/2)/rate);
        }
        assert(clipSave(path));
        auto markers=check(path,854,480,rate,15*rate,true);
        for(unsigned i=0;i<markers.size();i++)assert(markers[i]==uint8_t(i+2*rate));
        // Two frames, a one-second gap, then 200ms of processing delay.
        sample[0]=1;clipVideo(sample.data(),sample.size(),t);
        sample[0]=2;clipVideo(sample.data(),sample.size(),t+1000);
        clipAudio(silence,144);
        assert(save(path,t+1200));
        markers=check(path,854,480,rate,rate*6/5,true);
        for(unsigned i=0;i<markers.size();i++)assert(markers[i]==(i<rate?1:2));
        assert(!save(path,t+16000));
        // An earlier timestamp drops all previous history, including audio.
        clipVideo(sample.data(),sample.size(),42);
        assert(clipSave(path));
        check(path,854,480,rate,1,false);
        // Verify circular byte wrap, a full 153600-byte frame, and oversize rejection.
        sample.resize(153601);
        for(unsigned i=0;i<100;i++){
            sample[0]=uint8_t(i);
            clipVideo(sample.data(),153600,t+(i*1000+rate/2)/rate);
        }
        clipVideo(sample.data(),153601,t+8000);
        assert(ring.count==34 && ring.used<=5*1024*1024);
        assert(clipSave(path));
        markers=check(path,854,480,rate,34,false);
        for(unsigned i=0;i<34;i++)assert(markers[i]==i+66);
        clipFree();
    }
    puts("PASS clip cap, timing, interleaving, headers, index, timestamp rollback and ring wrap");
}
int main(int argc,char **argv){
    assert(argc==2 || argc==6);
    if(argc==2){test(argv[1]);return 0;}
    unsigned w=unsigned(atoi(argv[3])),h=unsigned(atoi(argv[4])),rate=unsigned(atoi(argv[5]));
    const auto jpeg=readFile(argv[2]);
    assert(clipInit(w,h,rate));
    for(unsigned i=0;i<rate*2;i++){
        if(i%3==1)continue;
        clipVideo(jpeg.data(),jpeg.size(),(i*1000+rate/2)/rate);
    }
    clipAudio(silence,48000);clipAudio(silence,48000);
    assert(clipSave(argv[1]));
    check(argv[1],w,h,rate,rate*2,true);
    clipFree();
}
