// Mock sendto only. Verify the exact wire header, bounded retry/abort,
// fragment count, and lossless packetization without using any network.
#include <sys/socket.h>
#include <cstring>
#include <cassert>
#include <vector>
#include <cstdint>
#include <arpa/inet.h>
using Data=std::vector<uint8_t>;
static std::vector<Data> packets;
static int failures=0,calls=0,pauses=0;
static ssize_t stubSend(int,const void* b,size_t n,int flags,const sockaddr*,socklen_t){
    ++calls;assert(n>12 && n<=1212 && flags==MSG_DONTWAIT);
    if(failures>0){--failures;return -1;}
    auto p=static_cast<const uint8_t*>(b);packets.emplace_back(p,p+n);
    return (ssize_t)n;
}
#define sendto stubSend
#include "../netpad.h"
#undef sendto
int pauseTest(void *state){++pauses;return state==nullptr;}
int main(){
    Link l{};l.fd=3;
    for(unsigned n:{1u,1199u,1200u,1201u,19199u,19200u,19201u,48000u,153600u}){
        Data body(n);for(unsigned i=0;i<n;i++)body[i]=uint8_t(i*13);
        for(bool retry:{false,true}){
            packets.clear();pauses=0;failures=retry;calls=0;
            unsigned seq=l.seq+1;
            assert(sendJPGPaced(&l,body.data(),n,pauseTest,nullptr));
            assert(packets.size()==(n+1199)/1200 && calls==int(packets.size())+retry);
            assert(pauses==int((n-1)/19200)+retry);
            unsigned i=0,pos=0;
            for(const auto &p:packets){
                assert(!memcmp(p.data(),"PAD1",4));
                uint32_t sid;uint16_t k,total;
                memcpy(&sid,p.data()+4,4);memcpy(&k,p.data()+8,2);memcpy(&total,p.data()+10,2);
                assert(ntohl(sid)==seq && ntohs(k)==i++ && ntohs(total)==packets.size());
                assert(p.size()-12<=n-pos && !memcmp(p.data()+12,body.data()+pos,p.size()-12));
                pos+=p.size()-12;
            }
            assert(pos==n);
        }
    }
    Data body(153600,1);pauses=calls=0;
    assert(!sendJPGPaced(&l,body.data(),body.size(),pauseTest,&l)&&calls==16&&pauses==1);
    failures=5;calls=0;
    assert(!sendJPGPaced(&l,body.data(),body.size(),pauseTest,nullptr)&&calls==2);
    puts("PASS bounded retry, cancel, large/padded/chunked frame reassembly, network byte order");
}
