// PadLink 0.7 (GPL-3.0) - included in the worker's anonymous namespace.
// WUPS owns detection and conflict checks. No extra VPADRead hook.
enum Mode:unsigned { IdleMode, VideoMode, SoundMode, TestMode, AwaitVideo, AwaitAudio };
bool pendingMode(unsigned m){return m==AwaitVideo||m==AwaitAudio;}
enum Action:unsigned { Keep, Start, Stop, Test, Audio };
enum Input:unsigned { None, StreamKey, SaveKey, AudioKey, ModeKey, TestKey, Menu };
struct Binding {
    const char *id;
    const char *label;
    WUPSButtonCombo_Buttons initial;
    Input key;
    WUPSButtonCombo_ComboHandle handle{};
    unsigned current{};
};
constexpr auto secondary=WUPS_BUTTON_COMBO_BUTTON_L|WUPS_BUTTON_COMBO_BUTTON_ZR;
constexpr auto primary=WUPS_BUTTON_COMBO_BUTTON_L|WUPS_BUTTON_COMBO_BUTTON_R|WUPS_BUTTON_COMBO_BUTTON_UP;
static_assert(unsigned(primary)==0x230u);
Binding bindings[]={
    {"stream","Start / Stop",primary,StreamKey},
    {"test","Test (4 sec)",secondary|WUPS_BUTTON_COMBO_BUTTON_B,TestKey},
    {"clip","Save clip",secondary|WUPS_BUTTON_COMBO_BUTTON_MINUS,SaveKey},
    {"audio","Audio only",secondary|WUPS_BUTTON_COMBO_BUTTON_Y,AudioKey},
    {"mode","Video A / B",secondary|WUPS_BUTTON_COMBO_BUTTON_X,ModeKey}
};
std::atomic<unsigned> menuOpen{0},lastInput{None},sentFrames{0},overlayOK{0};
std::atomic<unsigned> defaultKeys{1},keyReady{0},threadError{0};
bool changed=false,storeError=false;
unsigned pendingAction=Keep;
#include "destination.inc"
#include "stream_profiles.inc"
bool usable(){
    return foreground.load() && !stopFlag.load();
}
void inputCallback(WUPSButtonCombo_ControllerTypes controller,WUPSButtonCombo_ComboHandle,void *ctx){
    if(controller!=WUPS_BUTTON_COMBO_CONTROLLER_VPAD_0 || !ctx || menuOpen.load() || !usable())return;
    const auto key=static_cast<Binding *>(ctx)->key;
    lastInput=key;
    const auto mode=wanted.load();
    switch(key){
        case StreamKey:wanted=mode?0:1;break;
        case AudioKey:wanted=mode?0:2;break;
        case SaveKey:if(mode==1)saveFlag=1;break;
        case ModeKey:if(mode==1)modeFlag=1;break;
        case TestKey:if(!mode)wanted=3;break;
        default:break;
    }
}
bool validKey(const Binding &k){
    WUPSButtonCombo_ComboStatus status=WUPS_BUTTON_COMBO_COMBO_STATUS_INVALID_STATUS;
    return k.handle.handle &&
           WUPSButtonComboAPI_GetButtonComboStatus(k.handle,&status)==WUPS_BUTTON_COMBO_ERROR_SUCCESS &&
           status==WUPS_BUTTON_COMBO_COMBO_STATUS_VALID;
}
void setupKeys(){
    for(auto &k:bindings){
        k.handle={};
        uint32_t restored=0;
        if(WUPSStorageAPI_GetU32(nullptr,k.id,&restored)!=WUPS_STORAGE_ERROR_SUCCESS ||
           !restored || (restored&~0x7fffcu))restored=unsigned(k.initial);
        k.current=restored;
        WUPSButtonCombo_ComboStatus status=WUPS_BUTTON_COMBO_COMBO_STATUS_INVALID_STATUS;
        auto err=WUPSButtonComboAPI_AddButtonComboPressDownEx(
            k.label,WUPS_BUTTON_COMBO_CONTROLLER_VPAD_0,WUPSButtonCombo_Buttons(k.current),
            inputCallback,&k,false,&k.handle,&status);
        if(err!=WUPS_BUTTON_COMBO_ERROR_SUCCESS)k.handle={};
    }
    keyReady=validKey(bindings[0]);
    defaultKeys=bindings[0].current==unsigned(primary);
}
void removeKeys(){
    for(auto &k:bindings){
        if(k.handle.handle)WUPSButtonComboAPI_RemoveButtonCombo(k.handle);
        k.handle={};
    }
}
void keyChanged(ConfigItemButtonCombo *item,uint32_t value){
    if(!item || !item->identifier || !value)return;
    // The native config item has already updated the live handle.
    for(auto &k:bindings)if(!strcmp(item->identifier,k.id)){
        k.current=value;
        changed=true;
        if(WUPSStorageAPI_StoreU32(nullptr,k.id,value)!=WUPS_STORAGE_ERROR_SUCCESS)storeError=true;
        break;
    }
}
void chooseAction(ConfigItemMultipleValues *,uint32_t value){
    if(value<=Audio)pendingAction=value;
}
WUPSConfigAPICallbackStatus openMenu(WUPSConfigCategoryHandle root){
    menuOpen=1;pendingAction=Keep;changed=false;newChoice=profileCount;
    static const char *const inputs[]={"none","Start/Stop","Save","Audio","A/B","Test","Menu"};
    static const char *const states[]={"Idle","Video + audio","Audio only","Testing","Resume video","Resume audio"};
    static char stateLine[110];
    const unsigned input=lastInput.load(),mode=wanted.load();
    const bool canRun=usable();
    if(canRun){
        ConfigItemMultipleValuesPair choices[]={
            {Keep,"No change"},{Start,"Start"},{Stop,"Stop"},{Test,"Test (4 sec)"},{Audio,"Audio only"}
        };
        if(WUPSConfigItemMultipleValues_AddToCategory(root,"action","Action on exit",0,0,choices,5,chooseAction)
                !=WUPSCONFIG_API_RESULT_SUCCESS)return WUPSCONFIG_API_CALLBACK_RESULT_ERROR;
        profileOptions(root);
        snprintf(stateLine,sizeof stateLine,"%s    Last input: %s    Frames sent: %u",
            (mode==1 && (linkState==MissingFile || linkState==SocketFailed || linkState==BadManual)?"SD only":states[mode<=5?mode:0]),inputs[input<=Menu?input:0],sentFrames.load());
        WUPSConfigItemStub_AddToCategory(root,stateLine);
        netRows(root);
    }else{
        WUPSConfigItemStub_AddToCategory(root,threadError.load()?"Worker failed - restart the game":"Open this menu in a Wii U game to stream");
    }
    if(storeError)WUPSConfigItemStub_AddToCategory(root,"Settings could not be saved to SD");
    if(canRun)WUPSConfigItemStub_AddToCategory(root,"Auto resume: games + Wii U Menu. Stop before private screens.");
    targetOptions(root);
    if(!validKey(bindings[0]))WUPSConfigItemStub_AddToCategory(root,
        bindings[0].handle.handle?"Key conflict - change Start / Stop":"No shortcut - use Action on exit");
    for(auto &k:bindings){
        if(k.handle.handle)
            WUPSConfigItemButtonCombo_AddToCategory(root,k.id,k.label,k.initial,k.handle,keyChanged);
    }
    if(canRun && !overlayOK.load())
        WUPSConfigItemStub_AddToCategory(root,"No notification confirmed - check PC log");
    return WUPSCONFIG_API_CALLBACK_RESULT_SUCCESS;
}
void closeMenu(){
    saveTarget();saveProfile();
    if(changed){
        if(WUPSStorageAPI_SaveStorage(false)!=WUPS_STORAGE_ERROR_SUCCESS)storeError=true;
        defaultKeys=bindings[0].current==unsigned(primary);
        keyReady=validKey(bindings[0]);
    }
    const unsigned cmd=pendingAction;pendingAction=Keep;
    if(cmd && usable()){
        lastInput=Menu;
        // Explicit actions are idempotent, never toggles. Do not persist
        // a request or start a stream from merely viewing a menu.
        if(cmd==Stop)wanted=0;
        else if(cmd==Start)wanted=1;
        else if(cmd==Audio)wanted=2;
        else if(cmd==Test)wanted=3;
    }
    menuOpen=0;
}
