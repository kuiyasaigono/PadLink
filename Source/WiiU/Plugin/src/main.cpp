// PadLink 0.7 - GPL-3.0. A single worker owns networking, compression and disk I/O.
#include <wups.h>
#include <wups/button_combo/api.h>
#include <wups/config_api.h>
#include <wups/config/WUPSConfigItemButtonCombo.h>
#include <wups/config/WUPSConfigItemMultipleValues.h>
#include <wups/config/WUPSConfigItemStub.h>
#include <wups/storage.h>
#include <notifications/notifications.h>
#include <coreinit/time.h>
#include <coreinit/title.h>
#include <coreinit/thread.h>
#include <memory/mappedmemory.h>
#include <nn/ac/ac_c.h>
#include <sys/stat.h>
#include <atomic>
#include <turbojpeg.h>
#include "netpad.h"
#include "pad_audio.hpp"
#include "clip.hpp"
#include "video.hpp"
#include "bars.inc"
#include <cerrno>
#include <wups/config/WUPSConfigItemIntegerRange.h>

WUPS_PLUGIN_NAME("PadLink");
WUPS_PLUGIN_DESCRIPTION("GamePad LAN video, stereo audio and SD clips");
WUPS_PLUGIN_LICENSE("GPL");
WUPS_PLUGIN_AUTHOR("PadLink");
WUPS_PLUGIN_VERSION("0.7");
WUPS_USE_WUT_DEVOPTAB();
WUPS_USE_STORAGE("padlink_keys");

namespace {
std::atomic<unsigned> stopFlag{1},foreground{0},wanted{0},saveFlag{0},modeFlag{0};
alignas(64) OSThread worker;
alignas(64) unsigned char stack[128*1024];
bool created,notifications;
#include "controls.inc"
bool notice(const char *msg){
    if(!notifications || !foreground.load())return false;
    const bool success=NotificationModule_AddInfoNotification(msg)==NOTIFICATION_MODULE_RESULT_SUCCESS;
    overlayOK=success;
    return success;
}
bool running(){return !stopFlag.load() && wanted.load() && foreground.load();}
bool saveToSD(){
    const char* dir="fs:/vol/external01/wiiu/screencaptures";
    mkdir(dir,0777);
    OSCalendarTime t;
    OSTicksToCalendarTime(OSGetTime(),&t);
    char path[160];
    struct stat st;
    for(unsigned i=0;i<100;i++){
        snprintf(path,sizeof path,"%s/PadLink-%04d%02d%02d-%02d%02d%02d-%02u.avi",dir,
            t.tm_year,t.tm_mon+1,t.tm_mday,t.tm_hour,t.tm_min,t.tm_sec,i);
        if(stat(path,&st)!=0)return clipSave(path);
    }
    return false;
}
// Only the pending request and its expected destination cross a title boundary.
// Never carry over sockets, a texture, a clip or a previous title's audio.
void pauseForSwitch(){
    foreground=0;
    ++revision;
    unsigned mode=wanted.load();
    while(mode && !pendingMode(mode)){
        const unsigned next=lastIP.load()?(mode==VideoMode?AwaitVideo:mode==SoundMode?AwaitAudio:0u):0u;
        if(wanted.compare_exchange_weak(mode,next))break;
    }
    saveFlag=0;modeFlag=0;
}
void runSession(bool automatic=false){
    const unsigned rev=revision.load(), mode=wanted.load();
    if(mode==0||pendingMode(mode)||!running())return;
    const bool onlyAudio=mode==SoundMode;
    const bool test=mode==TestMode;
    auto stillActive=[mode,rev](){return running() && wanted.load()==mode && revision.load()==rev;};
    auto endMode=[mode,rev](){if(revision.load()==rev){unsigned old=mode;wanted.compare_exchange_strong(old,0u);}};
    auto closeMessage=[](){return pendingMode(wanted.load())?"07 SWITCH":"STOP";};
    sentFrames=0;lastErr=0;rememberReport("");
    Link link{};link.fd=-1;
    unsigned ip[4]={};
    const unsigned custom=pendingIP.load();
    const unsigned ipval=custom?custom:fetchSD();
    splitIP(ipval,ip);
    const bool valid=lan(ip);
    if(!stillActive())return;
    if(automatic && (!valid || ipval!=lastIP.load())){
        endMode();rememberReport("Resume cancelled: PC address changed");
        notice("PadLink: check PC address and start again");return;
    }
    lastIP=valid?ipval:0;
    linkState=valid?Connecting:(custom?BadManual:MissingFile);
    const bool ac=valid && NNResult_IsSuccess(ACInitialize());
    if(ac){
        BOOL connected=FALSE;
        if(NNResult_IsSuccess(ACIsApplicationConnected(&connected)) && !connected){
            ACConnectAsync();
            for(unsigned i=0;i<40 && stillActive();i++){
                OSSleepTicks(OSMillisecondsToTicks(100));
                if(!NNResult_IsSuccess(ACIsApplicationConnected(&connected)) || connected)break;
            }
        }
    }
    // Brief bounded retries during a title switch, never on a render callback.
    if(valid){
        for(unsigned i=0;i<12 && stillActive();i++){
            if(startLink(&link,ip)){lastErr=0;break;}
            lastErr=unsigned(errno);linkState=SocketFailed;
            OSSleepTicks(OSMillisecondsToTicks(100));
        }
    }
    if(!stillActive()){endLink(&link);if(ac)ACFinalize();return;}
    if(link.fd>=0){
        linkState=OutputReady;
        statusMsg(&link,"07 START");
        notice(test?"PadLink 0.7: TEST 4s":onlyAudio?"PadLink: audio only":
               automatic?"PadLink: resuming PC stream":"PadLink: PC stream ON (games + menu)");
    }else{
        if(valid)linkState=SocketFailed;
        if(automatic||test||onlyAudio){
            endMode();lastIP=0;
            notice(valid?"PadLink: socket failed":"PadLink: check PC address");
            if(ac)ACFinalize();
            return;
        }
        lastIP=0;
        notice(valid?"PadLink: socket failed, SD only":"PadLink: no PC IP, SD only");
    }
    if(test){
        // Already encoded; this still works without frame buffers or a GPU.
        for(unsigned i=0;i<20 && stillActive();++i){
            if(i%5==0)statusMsg(&link,"07 TEST ONLY - no game video");
            if(sendJPG(&link,barsJpeg,sizeof barsJpeg))++sentFrames;
            else lastErr=unsigned(errno);
            OSSleepTicks(OSMillisecondsToTicks(200));
        }
        linkState=sentFrames==20?TestSent:TestPartial;
        statusMsg(&link,closeMessage());endLink(&link);
        endMode();if(ac)ACFinalize();
        if(!stopFlag.load())notice(sentFrames==20?"PadLink: test sent":"PadLink: test incomplete");
        return;
    }
    if(onlyAudio){
        if(link.fd>=0){
            padAudioEnable(true);
            OSTime tick=0;
            while(stillActive()){
                padAudioDrain(link.fd,link.to);
                if(OSGetTime()-tick>(OSTime)OSSecondsToTicks(1)){
                    statusMsg(&link,"AUDIO ONLY");tick=OSGetTime();
                }
                OSSleepTicks(OSMillisecondsToTicks(4));
            }
            padAudioEnable(false);
            statusMsg(&link,closeMessage());endLink(&link);
        }else{endMode();notice("PadLink: audio needs a PC IP");}
        if(ac)ACFinalize();
        if(!stopFlag.load() && !wanted.load())notice("PadLink: stopped");
        return;
    }
    tjhandle tj=tjInitCompress();
    unsigned long capacity=0;
    uint8_t *buf=nullptr,*rgb=nullptr;
    auto allocate=[&](const Profile &p){
        capacity=tjBufSize(p.w,p.h,p.sampling);
        if(!MEMAllocFromMappedMemoryEx || !MEMFreeToMappedMemory || !capacity || capacity>2000000)return false;
        buf=(uint8_t*)MEMAllocFromMappedMemoryEx(capacity,64);
        if(!buf)return false;
        rgb=(uint8_t*)MEMAllocFromMappedMemoryEx(p.w*p.h*4u,64);
        if(!rgb){MEMFreeToMappedMemory(buf);buf=nullptr;return false;}
        return true;
    };
    unsigned selected=profileID.load();
    if(!allocate(profiles[selected]) && selected!=lite){
        selected=lite;
        if(allocate(profiles[lite]))notice("PadLink: low memory, using Lite");
    }
    const Profile &p=profiles[selected];
    if(!tj || !buf || !rgb || !MEMAllocFromMappedMemoryForGX2Ex){
        linkState=NoRam;notice("PadLink: cannot allocate video memory");
        statusMsg(&link,"VIDEO INIT FAILED");
        endMode();
    }else{
        // Allocate the SD ring only after the first successful readback.
        // The first GX2 image always takes precedence over clip history.
        bool clips=false,triedClips=false,manual=false,gotPicture=false;
        unsigned ok=0,fail=0,encfail=0,intervalFrames=0,badSeconds=0;
        OSTime then=OSGetTime();
        runningProfile=selected;
        TransportBudget budget;
        StreamQuality quality(p);
        struct Pump {Link *link;bool *clips;unsigned rev;};
        Pump pump{&link,&clips,rev};
        auto pause=[](void *opaque)->int{
            auto &st=*static_cast<Pump*>(opaque);
            OSSleepTicks(OSMillisecondsToTicks(1));
            if(!running()||wanted!=VideoMode||revision!=st.rev)return 0;
            padAudioDrain(st.link->fd,st.link->to,*st.clips?clipAudio:nullptr);
            return 1;
        };
        videoStart(false,p.w,p.h,p.fps);
        padAudioEnable(true);
        while(stillActive()){
            padAudioDrain(link.fd,link.to,clips?clipAudio:nullptr);
            if(modeFlag.exchange(0)){
                manual=true;
                videoSetCompat(!videoCompat());
                notice(videoCompat()?"PadLink: B (compatibility)":"PadLink: A (normal)");
                badSeconds=0;
            }
            if(clips && link.fd>=0 && videoMemoryShort()){
                clipFree();clips=false;
                notice("PadLink: low memory, LAN only");
            }
            uint64_t ts;
            if(videoRead(rgb,&ts) && stillActive()){
                ++intervalFrames;
                if(!videoIsBlack())gotPicture=true;
                if(!triedClips){
                    triedClips=true; clips=clipInit(p.w,p.h,p.fps);
                    if(!clips){
                        notice("PadLink: no clip memory");
                        if(link.fd<0)endMode();
                    }
                }
                unsigned long bytes=capacity;
                unsigned char *out=buf;
                auto encode=[&](int q){
                    bytes=capacity;out=buf;
                    return tjCompress2(tj,rgb,p.w,p.w*4,p.h,TJPF_RGBX,&out,&bytes,p.sampling,q,
                                       TJFLAG_NOREALLOC|TJFLAG_FASTDCT)==0 && bytes && bytes<=capacity;
                };
                bool encoded=encode(quality.current);
                if(encoded && bytes>TransportBudget::maxBytes){
                    // One bounded retry for an unusually large frame.
                    padAudioDrain(link.fd,link.to,clips?clipAudio:nullptr);
                    if(!stillActive())break;
                    encoded=encode(40);
                }
                if(encoded && bytes<=TransportBudget::maxBytes){
                    bool congested=false;
                    if(link.fd>=0){
                        if(!stillActive())break;
                        if(!budget.take(bytes)){
                            ++fail;congested=true;
                        }else if(sendJPGPaced(&link,out,bytes,pause,&pump)){
                            ++ok;linkState=MediaReady;lastErr=0;
                            if(++sentFrames==1)notice(p.name);
                        }else{
                            ++fail;congested=true;linkState=UdpFailed;lastErr=unsigned(errno);
                        }
                        quality.update(bytes,congested);
                    }
                    if(clips)clipVideo(out,bytes,ts);
                }else {++encfail;quality.update(bytes,true);}
            }
            if(saveFlag.exchange(0)){
                if(clips){
                    padAudioDrain(link.fd,link.to,clipAudio);
                    padAudioEnable(false);videoStop();
                    notice("PadLink: saving to SD");
                    statusMsg(&link,"SAVING");
                    bool saved=saveToSD();
                    notice(saved?"PadLink: AVI saved":"PadLink: no frames or SD write failed");
                    if(!stillActive())break;
                    videoStart(videoCompat(),p.w,p.h,p.fps);padAudioEnable(true);
                    then=OSGetTime();badSeconds=0;
                }else notice("PadLink: no frames or no clip memory");
            }
            if(OSGetTime()-then>=(OSTime)OSSecondsToTicks(1)){
                then=OSGetTime();
                char msg[65];
                videoReport(msg,ok,fail,encfail);
                rememberReport(msg);
                const bool delivered=link.fd<0 || statusMsg(&link,msg);
                if(!gotPicture || !intervalFrames || (link.fd>=0 && !ok))++badSeconds;
                else badSeconds=0;
                if(!manual && !videoCompat() && badSeconds==3){
                    videoSetCompat(true);
                    notice("PadLink: trying B (compatibility)");
                }
                if(badSeconds==6){
                    if(!delivered||fail)notice("PadLink: UDP error, check Wi-Fi");
                    else if(encfail)notice("PadLink: JPEG error");
                    else notice(msg);
                }
                intervalFrames=ok=fail=encfail=0;gotPicture=false;
            }
            OSSleepTicks(OSMillisecondsToTicks(p.fps==30?2:4));
        }
        padAudioEnable(false);
        videoStop();
        clipFree();
    }
    runningProfile=profileCount;
    if(tj)tjDestroy(tj);
    if(buf)MEMFreeToMappedMemory(buf);
    if(rgb)MEMFreeToMappedMemory(rgb);
    statusMsg(&link,closeMessage());endLink(&link);
    if(ac)ACFinalize();
    saveFlag=0;modeFlag=0;
    if(!stopFlag.load() && !wanted.load())notice("PadLink: stopped");
}
void waitToResume(){
    const unsigned request=wanted.load();
    if(!pendingMode(request))return;
    const unsigned rev=revision.load();
    const OSTime start=OSGetTime();
    if(!menuOpen.load())notice("PadLink: waiting for GamePad");
    while(!stopFlag.load() && foreground.load() && wanted.load()==request && revision.load()==rev){
        if(menuOpen.load()){OSSleepTicks(OSMillisecondsToTicks(40));continue;}
        const bool ready=videoSeen();
        if(ready || OSGetTime()-start>=(OSTime)OSSecondsToTicks(30)){
            unsigned expected=request;
            const unsigned mode=request==AwaitVideo?VideoMode:SoundMode;
            if(!wanted.compare_exchange_strong(expected,ready?mode:0u))return;
            if(!ready){rememberReport("Resume timed out - press Start");notice("PadLink: resume timed out");return;}
            if(!foreground.load() || stopFlag.load() || revision.load()!=rev){
                expected=mode;
                wanted.compare_exchange_strong(expected,request);
                return;
            }
            if(!menuOpen.load())runSession(true);
            else { expected=mode;wanted.compare_exchange_strong(expected,request); }
            return;
        }
        OSSleepTicks(OSMillisecondsToTicks(40));
    }
}
int run(int,const char**){
    if(!pendingIP.load())fetchSD();
    unsigned attempts=0;
    OSTime retry=OSGetTime()+OSMillisecondsToTicks(1200);
    while(!stopFlag.load()){
        if(running() && !menuOpen.load()){
            attempts=8;
            if(pendingMode(wanted.load()))waitToResume();
            else runSession();
        }else{
            if(attempts<8 && foreground.load() && !menuOpen.load() && OSGetTime()>=retry){
                bool ready=false;
                ++attempts;
                if(!notifications)notifications=NotificationModule_InitLibrary()==NOTIFICATION_MODULE_RESULT_SUCCESS;
                if(notifications && (attempts==8 ||
                   (NotificationModule_IsOverlayReady(&ready)==NOTIFICATION_MODULE_RESULT_SUCCESS && ready))){
                    const char *hint=!keyReady.load()?"PadLink 0.7: use Aroma menu":
                        defaultKeys.load()?"PadLink 0.7 ready: L + R + Up":"PadLink 0.7 ready: custom buttons";
                    if(notice(hint))attempts=8;
                }
                retry=OSGetTime()+OSMillisecondsToTicks(900);
            }
            OSSleepTicks(OSMillisecondsToTicks(45));
        }
    }
    return 0;
}
void shutdownWorker(){
    stopFlag=1;pauseForSwitch();
    if(created){
        OSSetThreadPriority(&worker,10);
        OSJoinThread(&worker,nullptr);
        created=false;
    }
}
}
INITIALIZE_PLUGIN(){
    notifications=NotificationModule_InitLibrary()==NOTIFICATION_MODULE_RESULT_SUCCESS;
    wanted=0;lastIP=0;loadTarget();loadProfile();setupKeys();
    WUPSConfigAPIOptionsV1 options={.name="PadLink"};
    WUPSConfigAPI_Init(options,openMenu,closeMenu);
}
DEINITIALIZE_PLUGIN(){
    shutdownWorker();wanted=0;lastIP=0;
    removeKeys();
    if(notifications)NotificationModule_DeInitLibrary();
}
ON_APPLICATION_START(){
    if(created)return;
    stopFlag=1;saveFlag=0;modeFlag=0;foreground=0;
    if(!pendingMode(wanted.load())){wanted=0;lastIP=0;}
    linkState=NotStarted;fileIP=0;lastErr=0;rememberReport("");
    menuOpen=0;pendingAction=Keep;threadError=0;overlayOK=0;lastInput=None;sentFrames=0;
    videoResetTitle();
    const uint64_t id=OSGetTitleID();
    const uint32_t kind=id>>32;
    const uint32_t lo=uint32_t(id);
    const bool isMenu=kind==0x00050010 && (lo==0x10040000 || lo==0x10040100 || lo==0x10040200);
    if((kind!=0x00050000 && kind!=0x00050002 && !isMenu)||id==0x0005000013374842ull){
        wanted=0;lastIP=0;return;
    }
    foreground=1;
    keyReady=validKey(bindings[0]);
    if(!OSCreateThread(&worker,run,0,nullptr,stack+sizeof stack,sizeof stack,18,OS_THREAD_ATTRIB_AFFINITY_ANY)){
        wanted=0;lastIP=0;threadError=1;notice("PadLink: cannot start worker");return;
    }
    created=true;stopFlag=0;
    OSSetThreadName(&worker,"PadLink");
    OSResumeThread(&worker);
}
ON_RELEASE_FOREGROUND(){pauseForSwitch();}
ON_ACQUIRED_FOREGROUND(){if(!stopFlag.load()&&!foreground.load()){videoResetSeen();foreground=1;}}
ON_APPLICATION_REQUESTS_EXIT(){shutdownWorker();}
ON_APPLICATION_ENDS(){shutdownWorker();}
