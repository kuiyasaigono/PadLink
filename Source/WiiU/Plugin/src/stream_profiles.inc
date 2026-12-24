// One immutable choice per session. A profile switch ends that session cleanly.
struct Profile {
    unsigned w,h,fps;
    int sampling,quality,minQuality;
    const char *name;
};
static constexpr Profile profiles[]={
    {854,480,30,TJSAMP_422,85,68,"HQ 854x480 / 30"},
    {854,480,15,TJSAMP_422,85,80,"HQ 854x480 / 15"},
    {640,360,30,TJSAMP_422,82,66,"640x360 / 30"},
    {480,270,30,TJSAMP_420,75,56,"Fast 480x270 / 30"},
    {480,270,15,TJSAMP_420,48,40,"Lite 480x270 / 15"}
};
constexpr unsigned profileCount=sizeof profiles/sizeof profiles[0];
constexpr unsigned lite=profileCount-1;
std::atomic<unsigned> profileID{0},runningProfile{profileCount};
unsigned newChoice=profileCount;
void loadProfile(){
    uint32_t v=0;
    if(WUPSStorageAPI_GetU32(nullptr,"video_profile",&v)!=WUPS_STORAGE_ERROR_SUCCESS||v>=profileCount)v=0;
    profileID=v;
}
void chooseProfile(ConfigItemMultipleValues *,uint32_t value){
    if(value<profileCount)newChoice=value;
}
void profileOptions(WUPSConfigCategoryHandle root){
    ConfigItemMultipleValuesPair vals[profileCount];
    for(unsigned i=0;i<profileCount;i++)vals[i]={i,profiles[i].name};
    WUPSConfigItemMultipleValues_AddToCategory(root,"video_profile","Video quality",0,profileID.load(),
                                             vals,profileCount,chooseProfile);
    if(runningProfile==lite && profileID!=lite)
        WUPSConfigItemStub_AddToCategory(root,"Low memory: using Lite this session");
}
void saveProfile(){
    if(newChoice>=profileCount || newChoice==profileID)return;
    profileID=newChoice;changed=true;
    if(WUPSStorageAPI_StoreU32(nullptr,"video_profile",newChoice)!=WUPS_STORAGE_ERROR_SUCCESS)storeError=true;
    // Restart the live video session (never create a request on its own).
    if(wanted==VideoMode)++revision;
}

// Limit transport work regardless of JPEG complexity. 1200 fragments/s,
// 128 initial tokens, leaves room for audio, diagnostics and the receiver guard.
struct TransportBudget {
    static constexpr unsigned maxBytes=128*1200, perSecond=1200;
    const OSTime sec=OSSecondsToTicks(1);
    OSTime last=OSGetTime(),credit=128*sec;
    bool take(unsigned long bytes){
        if(!bytes || bytes>maxBytes)return false;
        const OSTime now=OSGetTime();
        if(now>last){
            const OSTime dt=now-last;
            last=now;
            credit+= (dt>sec?sec:dt)*perSecond;
            if(credit>128*sec)credit=128*sec;
        }
        const OSTime cost=OSTime((bytes+1199)/1200)*sec;
        if(cost>credit)return false;
        credit-=cost;return true;
    }
};
struct StreamQuality{
    const Profile &p;
    int current;
    unsigned light=0;
    explicit StreamQuality(const Profile &v):p(v),current(v.quality){}
    // Reduce load on complex scenes. Never spend extra CPU re-encoding
    // routine frames just to satisfy a moving target.
    void update(unsigned long bytes,bool congested){
        const unsigned target=TransportBudget::perSecond*1200/p.fps;
        if(congested || bytes>target){
            light=0;
            current-=congested?6:3;
            if(current<p.minQuality)current=p.minQuality;
        }else if(bytes<target*9/10){
            if(++light>=4){light=0;if(current<p.quality)++current;}
        }else light=0;
    }
};
