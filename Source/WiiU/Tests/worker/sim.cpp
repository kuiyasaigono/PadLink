#include <atomic>
#include <vector>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <thread>
#include <cstdlib>
#include <cassert>
#include <algorithm>
#include <map>
#include <chrono>
#include <string>
#include <functional>
#include <sys/stat.h>
#include <netinet/in.h>
#include "video.hpp"
#include "clip.hpp"
#include "pad_audio.hpp"
#include "pattern.hpp"
using namespace std;
using OSTime=int64_t;
using BOOL=int;
struct OSThread { int(*fn)(int,const char**); thread t;};
struct OSCalendarTime{int tm_year,tm_mon,tm_mday,tm_hour,tm_min,tm_sec;};
#include "controls_mock.hpp"
#define WUPS_PLUGIN_NAME(x)
#define WUPS_PLUGIN_DESCRIPTION(x)
#define WUPS_PLUGIN_LICENSE(x)
#define WUPS_PLUGIN_AUTHOR(x)
#define WUPS_PLUGIN_VERSION(x)
#define WUPS_USE_WUT_DEVOPTAB()
#define INITIALIZE_PLUGIN() void init()
#define DEINITIALIZE_PLUGIN() void deinit()
#define ON_APPLICATION_START() void beginApp()
#define ON_RELEASE_FOREGROUND() void background()
#define ON_ACQUIRED_FOREGROUND() void foregroundApp()
#define ON_APPLICATION_REQUESTS_EXIT() void requestExit()
#define ON_APPLICATION_ENDS() void appEnds()
struct Sim{
 int now=0, sessions=0, audioOn=0,audioOff=0,drains=0;
 int frames=0, jpegCalls=0, jpgSent=0, statusCount=0, ac=0, conn=0, alloc=0, videoStarts=0, videoStops=0;
 int clipStarts=0,saves=0,clipFrames=0,clipReleases=0;
 int jpgSize=4200,failAlloc=0,failJPEG=false,failSend=false,readMode=1;
 bool compat=false,enabled=false,video=false,clips=false,noMem=false,noIp=false,patternOK=false,noClip=false;
 int nextFrame=0,sleeps=0;unsigned width=0,height=0,fps=0;int sub=-1;
 vector<pair<int,string>> messages, reports, switches;
 vector<int> qualities;
} sim;
static bool concurrent=false;
function<void(int,int)> onSleep;
int maxRun=55000;
int NotificationModule_AddInfoNotification(const char *s){if(!overlayVisible)return -1;sim.messages.emplace_back(sim.now,s);return 0;}
constexpr OSTime OSMillisecondsToTicks(int x){return x;}
constexpr OSTime OSSecondsToTicks(int x){return x*1000;}
OSTime OSGetTime(){return 100000+sim.now;}
void OSTicksToCalendarTime(OSTime,OSCalendarTime*t){*t={2026,0,1,12,0,0};}
void OSSleepTicks(OSTime n){
 ++sim.sleeps;
 sim.now+=int(n);
 if(concurrent){this_thread::sleep_for(chrono::milliseconds(n));return;}
 assert(sim.now<maxRun);
 if(onSleep)onSleep(sim.now,n);
}
uint64_t title=0x0005000010162b00ull;
uint64_t OSGetTitleID(){return title;}
int OSCreateThread(OSThread*t,int(*fn)(int,const char**),int,void*,void*,unsigned,unsigned,unsigned){t->fn=fn;return 1;}
void OSResumeThread(OSThread*t){if(concurrent)t->t=thread([t]{t->fn(0,nullptr);});}
void OSJoinThread(OSThread*t,void*){if(t->t.joinable())t->t.join();}
void OSSetThreadName(OSThread*,const char*){}
void OSSetThreadPriority(OSThread*,int){}
void *allocimpl(size_t n,int){if(sim.failAlloc){--sim.failAlloc;return nullptr;}++sim.alloc;return malloc(n);}
void freeimpl(void*p){--sim.alloc;free(p);}
auto MEMAllocFromMappedMemoryEx=&allocimpl;
auto MEMFreeToMappedMemory=&freeimpl;
auto MEMAllocFromMappedMemoryForGX2Ex=&allocimpl;
bool NNResult_IsSuccess(int v){return v==0;}
int ACInitialize(){++sim.ac;return 0;}
int notReady=0,socketDelay=0;
int ACIsApplicationConnected(int*b){*b=sim.now>=notReady;return 0;}
int ACConnectAsync(){return 0;}
int ACFinalize(){--sim.ac;return 0;}
struct Link{int fd;sockaddr_in to;};
bool lan(const unsigned *p){return p[0]==192 && p[1]==168 && p[2]<=255 && p[3] && p[3]<255;}
static unsigned pc=52;
bool readIP(unsigned*p){if(sim.noIp)return false;p[0]=192;p[1]=168;p[2]=68;p[3]=pc;return true;}
bool startLink(Link*l,const unsigned*){if(sim.now<socketDelay)return false;l->fd=42;++sim.conn;return true;}
void endLink(Link*l){if(l->fd>=0){--sim.conn;l->fd=-1;}}
bool statusMsg(Link*l,const char *s){if(l->fd<0)return false;++sim.statusCount;sim.reports.emplace_back(sim.now,s);return true;}
bool sendJPG(Link*l,const uint8_t*p,unsigned long n){assert(l->fd==42 && p && n);if(!sim.video)sim.patternOK=(n>100&&p[0]==255&&p[1]==216&&p[n-2]==255&&p[n-1]==217);++sim.jpgSent;return !sim.failSend;}
int sendJPGPaced(Link*l,const uint8_t*p,unsigned long n,int (*pause)(void*),void* opaque){
 for(unsigned i=19200;i<n;i+=19200)if(!pause(opaque))return 0;
 return sendJPG(l,p,n);
}
using tjhandle=void*;
constexpr int TJSAMP_420=0,TJSAMP_422=1,TJPF_RGBX=1,TJFLAG_NOREALLOC=2,TJFLAG_FASTDCT=4;
tjhandle tjInitCompress(){return (tjhandle)&sim;}
int tjDestroy(tjhandle h){assert(h==&sim);return 0;}
unsigned long tjBufSize(int w,int h,int sub){return (w+15)/16*16*((h+7)/8*8)*(sub==TJSAMP_422?4:3)+2048;}
int tjCompress2(tjhandle h,const unsigned char*in,int width,int pitch,int height,int pf,unsigned char**out,unsigned long*bytes,int sub,int quality,int){
 assert(h==&sim && unsigned(width)==sim.width && pitch==width*4 && unsigned(height)==sim.height && pf==TJPF_RGBX && *bytes==tjBufSize(width,height,sub) && *out);
 sim.sub=sub;++sim.jpegCalls;
 if(!sim.video){
     vector<uint8_t> img(480*270*4);pattern(img.data());
     sim.patternOK=memcmp(img.data(),in,img.size())==0 && in[0]==224 && in[(480*159+125)*4]==248 && in[(480*260+399)*4]==18;
 }
 sim.qualities.push_back(quality);
 *bytes=quality==40?32000:sim.jpgSize;
 return sim.failJPEG?-1:0;
}
void padAudioEnable(bool b){if(b)++sim.audioOn;else ++sim.audioOff;sim.enabled=b;}
void padAudioDrain(int,const sockaddr_in&,PadAudioSink){assert(sim.enabled);++sim.drains;}
bool clipInit(unsigned w,unsigned h,unsigned fps){assert(w==sim.width && h==sim.height && fps==sim.fps);++sim.clipStarts;sim.clips=!sim.noClip;return sim.clips;}
void clipFree(){if(sim.clips)++sim.clipReleases;sim.clips=false;}
void clipVideo(const uint8_t*,uint32_t,uint64_t){assert(sim.clips);++sim.clipFrames;}
void clipAudio(const int16_t*,uint32_t){}
bool clipSave(const char*){assert(sim.clips && !sim.video && !sim.enabled);++sim.saves;return true;}
bool drcVisible=false;
void videoResetTitle(){drcVisible=false;}
void videoResetSeen(){drcVisible=false;}
bool videoSeen(){return drcVisible;}
void videoStart(bool b,unsigned w,unsigned h,unsigned fps){assert(!sim.video);sim.width=w;sim.height=h;sim.fps=fps;sim.video=true;sim.compat=b;++sim.videoStarts;sim.nextFrame=sim.now;}
void videoStop(){sim.video=false;++sim.videoStops;}
bool videoRead(uint8_t*buf,uint64_t*t){
 assert(sim.video);
 if(sim.readMode==0||sim.now<sim.nextFrame)return false;
 ++sim.frames;sim.nextFrame=sim.now+(sim.compat?120:sim.fps==30?34:68);*t=sim.now;
 memset(buf,sim.readMode==2?0:128,sim.width*sim.height*4);
 return true;
}
bool videoIsBlack(){return sim.readMode==2;}
bool videoMemoryShort(){return sim.noMem;}
bool videoCompat(){return sim.compat;}
void videoSetCompat(bool a){sim.compat=a;sim.switches.emplace_back(sim.now,a?"B":"A");}
void videoReport(char (&msg)[65],unsigned sent,unsigned dropped,unsigned err){
 snprintf(msg,65,"%s %s sent%u d%u e%u",sim.compat?"B":"A",sim.readMode==0?"WAIT":(sim.readMode==2?"BLACK":"OK"),sent,dropped,err);
}
#include "worker.inc"
void reset(){
 sim={};onSleep=nullptr;beginApp();assert(created && foreground.load() && !stopFlag);
}
void cleanup(){
 requestExit();appEnds();
 assert(!sim.enabled && !sim.video&&!sim.clips && sim.ac==0 && sim.conn==0 && sim.alloc==0);
 assert(!created);
 wanted=0;lastIP=0; // individual test teardown, never a title switch
}
void session(int key,int dur, function<void(int)> action={}){
 press(key);assert(running());
 onSleep=[&](int now,int){
     if(action)action(now);
     if(now>=dur && running())press(TOGGLE);
 };
 runSession();onSleep=nullptr;cleanup();
}
void deterministic(){
 reset();session(TOGGLE,6100);
 assert(sim.frames>80 && sim.jpgSent==sim.frames && sim.clipFrames==sim.frames && sim.switches.empty());
 printf("A: %d JPEGs, audio drains %d, no fallback\n",sim.jpgSent,sim.drains);
 for(int mode:{0,2}){
   reset();sim.readMode=mode;session(TOGGLE,7100);
   assert(sim.switches.size()==1&&sim.switches[0].first==3000&&sim.switches[0].second=="B");
   if(!mode)assert(sim.clipStarts==0 && !sim.jpgSent);
   printf("%s: A -> B at %d ms, %d reports, frames %d\n",mode==2?"black":"no frames",sim.switches[0].first,sim.statusCount,sim.frames);
 }
 reset();sim.readMode=2;
 session(TOGGLE,9200,[](int now){if(now==1000||now==2800)press(X);});
 assert(sim.switches.size()==2&&sim.switches[0].second=="B"&&sim.switches[1].second=="A");
 printf("manual X: B at %d, A at %d, auto disabled\n",sim.switches[0].first,sim.switches[1].first);
 reset();session(B,5000);
 assert(sim.patternOK && sim.now==4000 && sim.jpegCalls==0 && sim.jpgSent==20 && !sim.drains && !sim.audioOn&&!sim.videoStarts&&!sim.clipStarts);
 printf("test: actual pattern correct, 20 sends in 4s, zero audio/GX2/clip calls\n");
 reset();session(Y,3300);
 assert(sim.audioOn==1&&sim.audioOff==1&&sim.drains>700&&!sim.videoStarts&&!sim.jpgSent);
 reset();sim.noIp=true;session(Y,3300);
 assert(!sim.audioOn&&!sim.videoStarts&&!sim.jpgSent);
 reset();sim.noIp=true;session(TOGGLE,1200,[](int now){if(now==600)press(MINUS);});
 assert(sim.saves==1 && sim.clipFrames>10&&!sim.jpgSent);
 reset();sim.failAlloc=2;session(TOGGLE,1000);
 assert(!sim.videoStarts&&!sim.audioOn&&!sim.jpgSent);
 reset();sim.failJPEG=true;session(TOGGLE,6100);
 assert(sim.switches.size()==1&&!sim.jpgSent);
 reset();sim.failSend=true;session(TOGGLE,6100);
 assert(sim.switches.size()==1&&sim.jpgSent>25);
 reset();sim.jpgSize=175000;session(TOGGLE,6100);
 assert(sim.qualities.size()==2*(unsigned)sim.frames&&sim.qualities[1]==40);
 reset();session(TOGGLE,1200,[](int now){if(now==100)sim.noMem=true;});
 assert(sim.clipReleases==1&&sim.clipStarts==1&&sim.jpgSent>10);
 reset();session(TOGGLE,5000,[](int now){if(now==100)background();});
 assert(sim.now==100);
 printf("audio-only, no IP, SD, alloc fail, JPEG/UDP failure, size cap, clip release, background passed\n");
}
void edgeCases(){
 reset();sim.readMode=2;session(TOGGLE,6100,[](int now){if(now==3200){sim.readMode=1;press(MINUS);}});
 assert(sim.saves==1&&sim.compat&&sim.videoStarts==2);
 reset();session(TOGGLE,1200,[](int now){if(now==100){press(TOGGLE);press(Y);}});
 assert(sim.jpgSent<8 && sim.now==100);puts("PASS rapid stop and Y");
 reset();session(B,5000,[](int now){if(now==200){press(TOGGLE);press(TOGGLE);}});
 assert(sim.now==200 && sim.jpgSent==1);puts("PASS rapid stop/start from test");
 reset();sim.noIp=true;sim.readMode=0;session(TOGGLE,8000);
 if(sim.now==8000)puts("EDGE: no IP and no frames waits for stop; expected for SD-only mode");
}
void threaded(){
 concurrent=true;
 for(int key:{int(TOGGLE),int(Y),int(B),0}){
   reset();
   if(key)press(key);
   this_thread::sleep_for(chrono::milliseconds(70));
   auto t=chrono::steady_clock::now();
   cleanup();
   auto dt=chrono::duration_cast<chrono::milliseconds>(chrono::steady_clock::now()-t).count();
   assert(dt<500);
   printf("real thread: shutdown key %d completed %ld ms, sends %d, drains %d\n",key,long(dt),sim.jpgSent,sim.drains);
 }
 concurrent=false;
}
void controlsTest(){
 reset();
 assert(binds.size()==5 && binds.count(TOGGLE) && !binds.count(OLD) && keyReady);
 press(OLD);press(0x230|0x80);press(0x30);press(0x200);press(0x98);
 assert(!running());
 press(TOGGLE);assert(wanted==1 && lastInput==StreamKey);
 rows.clear();assert(opened(1)==0);assert(rows.at(0).find("Last input: Start/Stop")!=string::npos);
 press(TOGGLE);assert(wanted==1);
 closed();assert(wanted==1);
 press(TOGGLE);assert(!running());
 background();press(TOGGLE);assert(!running());foregroundApp();
 assert(opened(1)==0);assert(onAction);onAction(nullptr,Start);assert(!running());closed();assert(wanted==1);
 opened(1);onAction(nullptr,Start);closed();assert(wanted==1);
 opened(1);onAction(nullptr,Stop);closed();assert(!running());
 opened(1);closed();assert(!running());
 opened(1);onAction(nullptr,Test);closed();assert(wanted==3);
 runSession();assert(!running() && sim.jpgSent==20 && sentFrames==20);
 // Native combo item updates its own handle before calling the storage callback.
 opened(1);ConfigItemButtonCombo item{"stream"};
 binds[0x2c0]=binds.at(TOGGLE);binds.erase(TOGGLE);
 setKey(&item,0x2c0);closed();assert(!defaultKeys && saved.at("stream")==0x2c0);
 cleanup();deinit();assert(binds.empty());init();reset();
 assert(!defaultKeys && binds.count(0x2c0) && !binds.count(TOGGLE));press(0x2c0);assert(wanted==1);
 cleanup();deinit();saved.clear();
 failKey=TOGGLE;init();reset();assert(!keyReady && !binds.count(TOGGLE));
 opened(1);onAction(nullptr,Start);closed();assert(wanted==1);
 onSleep=[](int n,int){if(n>=200){opened(1);onAction(nullptr,Stop);closed();}};
 runSession();assert(!running() && sim.jpgSent>0);cleanup();deinit();failKey=0;
 conflictKey=TOGGLE;init();reset();assert(!keyReady);
 press(TOGGLE);assert(!running());opened(1);onAction(nullptr,Test);closed();runSession();
 assert(sim.jpgSent==20);cleanup();deinit();conflictKey=0;
 init();title=0x0005001010047000ull;beginApp();assert(!created);onAction=nullptr;
 opened(1);assert(!onAction);closed();press(TOGGLE);assert(!running());
 title=0x0005000010162b00ull;reset();overlayVisible=false;
 onSleep=[](int n,int){if(n>1800)overlayVisible=true;if(n>5000)stopFlag=1;};
 run(0,nullptr);assert(sim.messages.size()==1 && sim.messages[0].second.find("L + R + Up")!=string::npos);
 cleanup();deinit();
 moduleAvailable=false;init();reset();session(TOGGLE,500);
 assert(sim.messages.empty() && sim.jpgSent>0);
 deinit();moduleAvailable=true;init();
 puts("PASS L+R+Up, old combo off, menu/game eligibility, input gating, menu Start/Stop/Test, restore, registration failure, conflict, delayed or missing overlay");
}

void releaseTitle(){
 requestExit();appEnds();
 assert(!sim.enabled && !sim.video && !sim.clips && sim.ac==0 && sim.conn==0 && sim.alloc==0 && !created);
}
void crossTitleTests(){
 const uint64_t game=0x0005000010162b00ull,menu=0x0005001010040000ull;
 title=game;reset();press(TOGGLE);
 onSleep=[](int now,int){if(now>=120)background();};
 runSession();
 assert(wanted==AwaitVideo&&sim.jpgSent>0&&sim.reports.back().second=="07 SWITCH");
 releaseTitle();
 uint64_t titles[]={menu,0x000500001010eb00ull,menu+0x100,game,menu+0x200,game,0x0005000212345678ull};
 for(auto id:titles){
   title=id;reset();assert(wanted==AwaitVideo && !videoSeen());
   onSleep=[](int n,int){
    if(n<800)assert(!sim.jpgSent&&!sim.audioOn);
    if(n==800)drcVisible=true;
    if(n>=1200)background();
   };
   waitToResume();assert(wanted==AwaitVideo&&sim.jpgSent>0&&sim.audioOn==1);
   releaseTitle();
 }
 title=game;reset();assert(wanted==AwaitVideo);
 press(TOGGLE);assert(!wanted);releaseTitle();
 title=menu;reset();assert(!wanted);releaseTitle();
 puts("PASS game > menus (J/U/E) > game/demo, no frames or audio before fresh DRC, manual stop stays stopped");
 auto pending=[&](unsigned key=TOGGLE){
   title=game;reset();press(key);
   onSleep=[](int now,int){if(now>=120)background();};
   runSession();releaseTitle();
 };
 pending();title=menu;reset();waitToResume();assert(sim.now==30000&&!wanted&&!sim.conn);releaseTitle();
 pending();title=menu;reset();pc=53;drcVisible=true;waitToResume();assert(!wanted&&!sim.jpgSent&&!sim.conn);pc=52;releaseTitle();
 pending();title=menu;reset();sim.noIp=true;drcVisible=true;waitToResume();assert(!wanted&&!sim.jpgSent&&!sim.conn);releaseTitle();
 pending();title=0x0005001010047000ull;beginApp();assert(!wanted&&!created);
 pending();title=0x0005000013374842ull;beginApp();assert(!wanted&&!created);
 pending(B);assert(!wanted);
 pending(Y);assert(wanted==AwaitAudio);title=menu;reset();drcVisible=true;
 onSleep=[](int n,int){if(n>=100)press(TOGGLE);};waitToResume();
 assert(!sim.videoStarts&&sim.audioOn==1 && !wanted);releaseTitle();
 pending();deinit();assert(!wanted);init();title=game;reset();assert(!wanted);cleanup();
 puts("PASS 30s timeout, IP change/loss, excluded apps, no test resume, audio-only, reload");
 title=game;reset();press(TOGGLE);
 onSleep=[](int n,int){if(n>=120)background();};runSession();
 drcVisible=true;foregroundApp();assert(!videoSeen());
 const int frames=sim.jpgSent;
 onSleep=[frames](int n,int){
  if(n<=400)assert(sim.jpgSent==frames);
  if(n>=400)drcVisible=true;
  if(n>=800)press(TOGGLE);
 };
 waitToResume();assert(!wanted && sim.jpgSent>frames);cleanup();
 // Exit without any prior foreground callbacks, then re-enter the outer run loop.
 title=game;reset();press(TOGGLE);
 onSleep=[](int n,int){if(n>=100)stopFlag=1;};runSession();releaseTitle();
 title=menu;reset();assert(wanted==AwaitVideo);
 onSleep=[](int n,int){if(n>=200)drcVisible=true;if(n>=500)press(TOGGLE);if(n>=530)stopFlag=1;};
 run(0,nullptr);assert(sim.jpgSent>0);cleanup();
 puts("PASS foreground loss/reacquire, no stale signal, direct exit with no release event");
 reset();notReady=700;socketDelay=1100;session(TOGGLE,1500);assert(sim.jpgSent>0);notReady=socketDelay=0;
 reset();sim.failAlloc=1;session(B,5000);assert(sim.jpgSent==20&&sim.alloc==0);
 reset();sim.failSend=true;session(B,5000);assert(sim.jpgSent==20&&sentFrames==0&&linkState==TestPartial);
 reset();sim.noIp=true;opened(1);editMode(nullptr,1);
 unsigned v[]={192,168,1,42};memcpy(editIP,v,sizeof v);onAction(nullptr,Test);closed();
 runSession();assert(sim.jpgSent==20&&lastIP==0xc0a8012au);cleanup();
 deinit();init();assert(pendingIP==0xc0a8012au);reset();opened(1);editMode(nullptr,0);closed();assert(!pendingIP);
 cleanup();puts("PASS delayed AC/socket, TEST without GX2 or JPEG init, UDP failures, manual IP store/restore");
}
void profileTest(){
 assert(profileID==0);
 for(unsigned i=0;i<profileCount;i++){
  reset();opened(1);assert(onProfile);onProfile(nullptr,i);closed();
  assert(!wanted && profileID==i);
  sim.jpgSize=32000;session(TOGGLE,1000);
  const Profile &p=profiles[i];
  assert(sim.width==p.w&&sim.height==p.h&&sim.fps==p.fps&&sim.sub==p.sampling);
  assert(sim.qualities.at(0)==p.quality && sim.jpgSent>=int(p.fps)-2);
  printf("PASS profile %s, initial Q%d, %d frames (mock 1s)\n",p.name,p.quality,sim.jpgSent);
 }
 deinit();init();assert(profileID==lite);
 reset();opened(1);onProfile(nullptr,0);closed();assert(!wanted);
 sim.failAlloc=1;session(TOGGLE,1500);assert(sim.width==480&&sim.fps==15&&profileID==0);
 reset();press(TOGGLE);onSleep=[](int n,int){if(n==100){opened(1);onProfile(nullptr,2);closed();}};
 runSession();assert(sim.width==854&&wanted==VideoMode&&!sim.alloc&&!sim.clips&&!sim.conn);
 onSleep=[](int n,int){if(n>=320)press(TOGGLE);};runSession();assert(sim.width==640 && !wanted);cleanup();
 reset();opened(1);onProfile(nullptr,0);closed();sim.jpgSize=128*1200;session(TOGGLE,8000);
 assert(sim.jpgSent>40 && sim.jpgSent<99 && sim.qualities.back()==profiles[0].minQuality);
 assert(sim.jpgSent*128<=8*1200+128);
 cleanup();
 for(unsigned n:{1u,4u,16u,31u,40u,60u,80u,120u,128u}){
  sim.now=0; TransportBudget b;unsigned total=0;
  for(int i=0;i<6000;i++) {sim.now=i;if(b.take(n*1200))total+=n;}
  assert(total<=128+1200*6 && !b.take(153601));
 }
 puts("PASS memory fallback, live restart, stored profile, bandwidth limit, high entropy");
}
int main(){
 init();controlsTest();deterministic();edgeCases();crossTitleTests();profileTest();threaded();deinit();assert(binds.empty());
 printf("ALL DONE\n");
}
