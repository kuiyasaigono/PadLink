// Only publish complete settings to the worker. 0 means read padlink.txt.
// No GamePad image is sent to an address synthesized from a prefix.
enum LinkState:unsigned { NotStarted, MissingFile, BadManual, Connecting, SocketFailed,
    OutputReady, UdpFailed, TestSent, TestPartial, NoRam, NoSoundTarget, MediaReady, SdOnly };
std::atomic<unsigned> linkState{NotStarted},lastErr{0},lastIP{0},fileIP{0};
std::atomic<unsigned> pendingIP{0},revision{0};
static constexpr unsigned invalidIP=~0u;
uint32_t packIP(const unsigned *v){
    return (v[0]<<24)|(v[1]<<16)|(v[2]<<8)|v[3];
}
void splitIP(unsigned ip,unsigned *v){
    for(unsigned i=0;i<4;i++)v[i]=(ip>>(24-8*i))&255;
}
unsigned fetchSD(){
    unsigned v[4]{};
    const unsigned value=readIP(v)&&lan(v)?packIP(v):0;
    fileIP=value;
    return value;
}
unsigned manualIP=0,editIP[4]{};
bool manual=false,ipChanged=false;
void loadTarget(){
    unsigned m=0,ip=0;
    WUPSStorageAPI_GetU32(nullptr,"manual_ip",&ip);
    WUPSStorageAPI_GetU32(nullptr,"use_manual",&m);
    manualIP=ip;
    manual=m==1;
    pendingIP=manual?(manualIP?manualIP:invalidIP):0;
}
void editMode(ConfigItemMultipleValues *,uint32_t v){
    if(v<=1){manual=(v==1);ipChanged=true;}
}
void editPart(ConfigItemIntegerRange *item,int32_t value){
    if(!item || !item->identifier || value<0 || value>255)return;
    const char *names[]={"ip1","ip2","ip3","ip4"};
    for(unsigned i=0;i<4;i++)if(!strcmp(names[i],item->identifier)){
        ipChanged=true;editIP[i]=value;return;
    }
}
void saveTarget(){
    if(!ipChanged)return;
    ipChanged=false;
    manualIP=packIP(editIP);
    const unsigned target=manual?(manualIP?manualIP:invalidIP):0;
    if(pendingIP.exchange(target)!=target){
        // Never move an existing stream to a changed address without an explicit command.
        wanted=0;++revision;
    }
    if(WUPSStorageAPI_StoreU32(nullptr,"manual_ip",manualIP)!=WUPS_STORAGE_ERROR_SUCCESS ||
       WUPSStorageAPI_StoreU32(nullptr,"use_manual",manual?1u:0u)!=WUPS_STORAGE_ERROR_SUCCESS)storeError=true;
    changed=true;
}
void targetOptions(WUPSConfigCategoryHandle root){
    ConfigItemMultipleValuesPair sources[]={{0,"padlink.txt"},{1,"Manual"}};
    WUPSConfigItemMultipleValues_AddToCategory(root,"source","PC address",0,manual?1:0,sources,2,editMode);
    const unsigned fromFile=fileIP.load();
    splitIP(manualIP?manualIP:(fromFile?fromFile:0xc0a80000u),editIP);
    const char *labels[]={"Manual IP 1  (L/R = 50)","Manual IP 2","Manual IP 3","Manual IP 4"};
    const char *names[]={"ip1","ip2","ip3","ip4"};
    for(unsigned i=0;i<4;i++)
        WUPSConfigItemIntegerRange_AddToCategory(root,names[i],labels[i],editIP[i],editIP[i],0,255,editPart);
}
// One writer (the worker), menu takes a bounded, nonblocking snapshot.
// Never wait on a gameplay thread while the config overlay is visible.
std::atomic<unsigned> stamp{0};
std::atomic<unsigned char> stats[65]{};
void rememberReport(const char *text){
    ++stamp;
    unsigned i=0;for(;i<64 && text[i];i++)stats[i]=(unsigned char)text[i];
    stats[i]=0;
    ++stamp;
}
void netRows(WUPSConfigCategoryHandle root){
    static char row[96],note[96],report[65];
    static const char *const labels[]={"Press Right for Start or Test","No valid wiiu/padlink.txt",
        "Manual IP invalid - check all 4 numbers","Waiting for LAN","Cannot open UDP socket",
        "Socket open - waiting for frames","UDP error","Test complete - check PC",
        "Test incomplete - UDP error","Video memory or JPEG init failed","Audio needs a PC address",
        "Video sent - check PC","SD only"};
    const unsigned current=linkState.load(),err=lastErr.load();
    const unsigned prev=lastIP.load(),sel=pendingIP.load();
    unsigned v[4];splitIP(sel?sel:fileIP.load(),v);
    if(!lan(v))snprintf(row,sizeof row,"PC: %s  -  check PC address below",sel?"invalid manual IP":"no IP from SD");
    else snprintf(row,sizeof row,"PC: %u.%u.%u.%u   UDP 32145   %s",v[0],v[1],v[2],v[3],sel?"Manual":"padlink.txt");
    WUPSConfigItemStub_AddToCategory(root,row);
    const auto label=current<=SdOnly?labels[current]:"Unknown";
    if(prev && prev!=packIP(v))snprintf(note,sizeof note,"Address changed - start again");
    else if(err)snprintf(note,sizeof note,"%s  (last errno %u)",label,err);
    else snprintf(note,sizeof note,"%s",label);
    WUPSConfigItemStub_AddToCategory(root,note);
    const unsigned s=stamp.load();
    if(!(s&1)){
        for(unsigned i=0;i<64;i++)report[i]=char(stats[i].load());
        report[64]=0;
        if(report[0] && stamp.load()==s)WUPSConfigItemStub_AddToCategory(root,report);
    }
}
