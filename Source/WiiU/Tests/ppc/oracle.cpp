// freestanding PowerPC wrapper for the actual plugin header; raw bytes in/out
#include "pixels.hpp"
static_assert(__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__ && sizeof(void*)==4);
extern "C" void *memcpy(void *dst,const void *src,size_t n) {
  uint8_t *d=static_cast<uint8_t *>(dst);
  const uint8_t *s=static_cast<const uint8_t *>(src);
  while(n--)*d++=*s++;
  return dst;
}
static int systemIO(int op,int fd,void *p,int n) {
  register int r0 __asm__("r0") = op;
  register int r3 __asm__("r3") = fd;
  register void *r4 __asm__("r4") = p;
  register int r5 __asm__("r5") = n;
  __asm__ volatile("sc" : "+r"(r3) : "r"(r0),"r"(r4),"r"(r5) : "memory","cr0","r6","r7","r8","r9","r10","r11","r12");
  return r3;
}
[[noreturn]] static void halt(int code){
  systemIO(1,code,nullptr,0);
  __builtin_unreachable();
}
static void transfer(bool write,void* ptr,unsigned n){
  auto* p=static_cast<uint8_t*>(ptr);
  while(n){
    int count=systemIO(write?4:3,write?1:0,p,n);
    if(count<=0||unsigned(count)>n)halt(11);
    n-=count;p+=count;
  }
}
alignas(64) static uint8_t data[1344*720*8], out[480*270*4+64];
extern "C" [[noreturn]] void _start(){
  uint32_t args[4];
  transfer(false,args,sizeof args);
  const auto k=pixels::layout(args[0]);
  const unsigned w=args[1],h=args[2],pitch=args[3];
  if(!w||pitch<w||pitch>1344||!h||h>720)halt(12);
  transfer(false,data,pitch*h*pixels::bytes(k));
  for(unsigned i=0;i<32;i++){out[i]=0x32;out[32+480*270*4+i]=0x76;}
  bool lit=pixels::read(k,out+32,data,w,h,pitch);
  for(unsigned i=0;i<32;i++) if(out[i]!=0x32||out[32+480*270*4+i]!=0x76)halt(13);
  uint32_t status[3]={0x12345678, pixels::bytes(k),unsigned(lit)};
  transfer(true,status,sizeof status);
  transfer(true,out+32,480*270*4);
  halt(0);
}
