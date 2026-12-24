#pragma once
static constexpr int NOTIFICATION_MODULE_RESULT_SUCCESS=0, FALSE=0,
 OS_THREAD_ATTRIB_AFFINITY_ANY=0, WUPS_BUTTON_COMBO_CONTROLLER_VPAD_0=1,
 WUPS_BUTTON_COMBO_BUTTON_UP=0x200,WUPS_BUTTON_COMBO_BUTTON_L=0x20,
 WUPS_BUTTON_COMBO_BUTTON_R=0x10,WUPS_BUTTON_COMBO_BUTTON_ZR=0x40,
 WUPS_BUTTON_COMBO_BUTTON_PLUS=8,WUPS_BUTTON_COMBO_BUTTON_MINUS=4,
 WUPS_BUTTON_COMBO_BUTTON_Y=0x1000,WUPS_BUTTON_COMBO_BUTTON_X=0x2000,
 WUPS_BUTTON_COMBO_BUTTON_B=0x4000;
enum {TOGGLE=0x230, MINUS=0x64, Y=0x1060, X=0x2060, B=0x4060, OLD=0x68};
using WUPSButtonCombo_ControllerTypes=int;
using WUPSButtonCombo_Buttons=unsigned;
using WUPSButtonCombo_ComboStatus=int;
struct WUPSButtonCombo_ComboHandle{unsigned handle;};
using Func=void(*)(int,WUPSButtonCombo_ComboHandle,void*);
struct Slot{Func fn;void *ctx;unsigned id;};
map<unsigned,Slot> binds;
map<string,uint32_t> saved;
static unsigned serial=0,failKey=0,conflictKey=0;
static bool failStore=false;
enum {WUPS_BUTTON_COMBO_ERROR_SUCCESS=0,WUPS_BUTTON_COMBO_COMBO_STATUS_INVALID_STATUS=0,
 WUPS_BUTTON_COMBO_COMBO_STATUS_VALID=1, WUPS_STORAGE_ERROR_SUCCESS=0,
 WUPSCONFIG_API_RESULT_SUCCESS=0,WUPSCONFIG_API_CALLBACK_RESULT_SUCCESS=0,
 WUPSCONFIG_API_CALLBACK_RESULT_ERROR=-1};
int WUPSButtonComboAPI_AddButtonComboPressDownEx(const char*,int controller,unsigned key,Func fn,void *ctx,bool observer,WUPSButtonCombo_ComboHandle*p,int *status){
 assert(controller==1 && !observer && ctx && status);
 if(failKey==key)return -1;
 *status=key==conflictKey?2:1;
 p->handle=++serial;binds[key]={fn,ctx,p->handle};return 0;
}
int WUPSButtonComboAPI_GetButtonComboStatus(WUPSButtonCombo_ComboHandle h,int*s){
 for(const auto &[k,v]:binds)if(v.id==h.handle){*s=k==conflictKey?2:1;return 0;}
 return -3;
}
void WUPSButtonComboAPI_RemoveButtonCombo(WUPSButtonCombo_ComboHandle h){
 for(auto i=binds.begin();i!=binds.end();++i)if(i->second.id==h.handle){binds.erase(i);return;}
 assert(false);
}
void press(unsigned k){
 if(k!=conflictKey && binds.count(k)){auto b=binds.at(k);b.fn(1,{b.id},b.ctx);}
}
static bool moduleAvailable=true,overlayVisible=true;
int NotificationModule_InitLibrary(){return moduleAvailable?0:-1;}
void NotificationModule_DeInitLibrary(){}
int NotificationModule_IsOverlayReady(bool *ready){*ready=overlayVisible;return 0;}
#define WUPS_USE_STORAGE(x)
using WUPSConfigAPICallbackStatus=int;
using WUPSConfigCategoryHandle=int;
struct WUPSConfigAPIOptionsV1{const char *name;};
struct ConfigItemButtonCombo{const char*identifier;};
struct ConfigItemMultipleValues{};
struct ConfigItemMultipleValuesPair{unsigned value;const char*name;};
using Multi=void(*)(ConfigItemMultipleValues*,uint32_t);
using KeySetter=void(*)(ConfigItemButtonCombo*,uint32_t);
Multi onProfile=nullptr;Multi onAction=nullptr;KeySetter setKey=nullptr;
int (*opened)(int);void (*closed)();
vector<string> rows;
int WUPSConfigAPI_Init(WUPSConfigAPIOptionsV1 opt,int(*o)(int),void(*c)()){
 assert(!strcmp(opt.name,"PadLink"));opened=o;closed=c;return 0;
}
int WUPSStorageAPI_GetU32(void*,const char*id,uint32_t*v){
 if(!saved.count(id))return -1;
 *v=saved.at(id);return 0;
}
int WUPSStorageAPI_StoreU32(void*,const char*id,uint32_t v){saved[id]=v;return 0;}
int WUPSStorageAPI_SaveStorage(bool){return failStore?-1:0;}
struct ConfigItemIntegerRange{const char *identifier;};
using NumberChanged=void(*)(ConfigItemIntegerRange *,int);
int WUPSConfigItemIntegerRange_AddToCategory(int,const char*,const char*,int,int,int,int,NumberChanged){return 0;}
int WUPSConfigItemMultipleValues_AddToCategory(int,const char*name,const char*,int def,int cur,ConfigItemMultipleValuesPair*vals,int n,Multi m){
 if(!strcmp(name,"video_profile")){assert(n==5 && cur>=0 && cur<n);onProfile=m;return 0;}
 if(!strcmp(name,"source")){assert(n==2);return 0;}
 assert(def==0&&cur==0&&n==5&&vals[1].value==1&&!strcmp(vals[3].name,"Test (4 sec)"));
 onAction=m;return 0;
}
int WUPSConfigItemStub_AddToCategory(int,const char*label){rows.emplace_back(label);return 0;}
int WUPSConfigItemButtonCombo_AddToCategory(int,const char*,const char*,unsigned,WUPSButtonCombo_ComboHandle h,KeySetter setter){
 assert(h.handle);setKey=setter;return 0;
}
