// g++ -std=c++20 -Wall -Wextra ip_test.cpp -o /tmp/ip_test && /tmp/ip_test
#include "../netpad.h"
#include <cassert>
#include <string>

static void check(const std::string &s,const std::string &expected=""){
    FILE *f=tmpfile();
    assert(f && fwrite(s.data(),1,s.size(),f)==s.size());
    rewind(f);
    unsigned p[4]={444,444,444,444};
    const int result=readPadIPStream(f,p);
    fclose(f);
    assert(result==int(!expected.empty()));
    if(!result){
        for(auto v:p)assert(v==444);
    }else{
        char ip[16];
        snprintf(ip,sizeof ip,"%u.%u.%u.%u",p[0],p[1],p[2],p[3]);
        assert(ip==expected);
    }
}
int main(){
    for(auto s:{"10.0.0.1","10.255.255.254","172.16.0.1","172.31.255.254","192.168.1.42"}){
        check(s,s);
        check(std::string("\xef\xbb\xbf \t")+s+"\r\n",s);
        check(std::string(s).append(128-strlen(s),' '),s);
        check(std::string(s).append(129-strlen(s),' '));
        check(std::string(s)+std::string(1,'\0')+"x");
    }
    for(auto s:{""," \r\n","\xef\xbb","\xef\xbb\xbf","192.168.1.","192.168.1","192..1.1",
                "192.168.1.256","192.168.1.1234","192.168.1.+1","192.168.1.-1","192.168.1.01",
                "192. 168.1.2","192.168.1.2:32145","10.0.0.1\n10.0.0.2","10.0.0.1#comment",
                "10.0.0.0","10.0.0.255","172.15.1.1","172.32.1.1","192.169.1.1","8.8.8.8",
                "127.0.0.1","169.254.1.1","::1","localhost","pc.local"})check(s);
    puts("PASS private IPv4 settings, BOM/CRLF, length, malformed data and rejection cases");
}
