// macOS host sensor. Only aggregate counters cross the process boundary.
#include <CoreFoundation/CoreFoundation.h>
#include <curl/curl.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <mach/mach_time.h>
#include <net/if.h>
#include <net/route.h>
#include <netinet/in.h>
#include <sys/sysctl.h>
#include <algorithm>
#include <chrono>
#include <csignal>
#include <deque>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <thread>
#include <vector>

namespace sensor {
using namespace std;
using namespace chrono;
using U64=uint64_t;
using Source=void*;
using Dict=CFDictionaryRef;
using OnSource=void(^)(Source);
using OnData=void(^)(Dict);
struct Bytes { U64 rx=0, tx=0; };
struct Interface { string name; Bytes bytes; };
using Interfaces=map<unsigned,Interface>;
struct Key {
    unsigned iface, proto, port;
    auto operator<=>(const Key&) const = default;
};
using Ports=map<Key,Bytes>;
static volatile sig_atomic_t stopping=0;

static Interfaces read_interfaces(const set<string>& wanted) {
    int mib[]={CTL_NET,PF_ROUTE,0,0,NET_RT_IFLIST2,0};
    size_t len=0;
    if (sysctl(mib,6,nullptr,&len,nullptr,0)) throw runtime_error("interface size unavailable");
    vector<char> data(len+16384);
    len=data.size();
    if (sysctl(mib,6,data.data(),&len,nullptr,0)) throw runtime_error("interface snapshot unavailable");
    Interfaces result;
    for (size_t pos=0;pos+4<=len;) {
        auto m=reinterpret_cast<const if_msghdr2*>(data.data()+pos);
        if (!m->ifm_msglen || pos+m->ifm_msglen>len) throw runtime_error("invalid interface record");
        pos+=m->ifm_msglen;
        if (m->ifm_type!=RTM_IFINFO2 || m->ifm_msglen<sizeof(*m)) continue;
        char name[IF_NAMESIZE]={};
        if (!if_indextoname(m->ifm_index,name)) continue;
        string_view iface(name);
        if (wanted.empty() ? (!iface.starts_with("en") || iface.size()<3 ||
            iface.find_first_not_of("0123456789",2)!=string_view::npos) : !wanted.contains(name)) continue;
        result[m->ifm_index]={name,{m->ifm_data.ifi_ibytes,m->ifm_data.ifi_obytes}};
    }
    if (result.empty()) throw runtime_error("no matching network interface");
    return result;
}

static U64 number(Dict dict,CFStringRef key) {
    auto value=static_cast<CFNumberRef>(CFDictionaryGetValue(dict,key));
    int64_t n=0;
    if (value && CFGetTypeID(value)==CFNumberGetTypeID())
        CFNumberGetValue(value,kCFNumberSInt64Type,&n);
    return n>0?U64(n):0;
}

struct Flow {
    unsigned iface=0,port=0;
    bool baseline=false;
    Bytes previous;
    void update(Dict d,unsigned proto,U64 began,Ports& totals) {
        if (!d) return;
        auto idx=number(d,CFSTR("interface"));
        if (idx) iface=unsigned(idx);
        auto addr=static_cast<CFDataRef>(CFDictionaryGetValue(d,CFSTR("localAddress")));
        if (addr && CFGetTypeID(addr)==CFDataGetTypeID() && CFDataGetLength(addr)>=4) {
            auto p=CFDataGetBytePtr(addr);
            if (p[1]==AF_INET || p[1]==AF_INET6) port=(unsigned(p[2])<<8)|p[3];
        }
        if (!iface || !port || !CFDictionaryContainsKey(d,CFSTR("rxBytes")) ||
            !CFDictionaryContainsKey(d,CFSTR("txBytes"))) return;
        Bytes now{number(d,CFSTR("rxBytes")),number(d,CFSTR("txBytes"))};
        // An initial description can have zero counters until the first update.
        if (!now.rx && !now.tx) return;
        if (!baseline && number(d,CFSTR("startAbsoluteTime")) < began) {
            previous=now;
            baseline=true;
            return;
        }
        baseline=true;
        U64 rx=max(now.rx,previous.rx)-previous.rx,tx=max(now.tx,previous.tx)-previous.tx;
        previous.rx+=rx;
        previous.tx+=tx;
        if (rx || tx) {
            auto& dest=totals[{iface,proto,port}];
            dest.rx+=rx;
            dest.tx+=tx;
        }
    }
};

// Resolve the OS-provided statistics API at runtime. Fail explicitly if its ABI is unavailable.
class Statistics {
    void* library=dlopen("/System/Library/PrivateFrameworks/NetworkStatistics.framework/NetworkStatistics",
                         RTLD_NOW|RTLD_LOCAL);
    template<class T> T symbol(const char* name) {
        void* p=library?dlsym(library,name):nullptr;
        if (!p) throw runtime_error(string("missing macOS statistics API: ")+name);
        return reinterpret_cast<T>(p);
    }
    using Create=Source(*)(CFAllocatorRef,dispatch_queue_t,OnSource);
    using Subscribe=void(*)(Source);
    using Callback=void(*)(Source,OnData);
    using Query=void(*)(Source,void(^)());
    Create create=symbol<Create>("NStatManagerCreate");
    Callback describe=symbol<Callback>("NStatSourceSetDescriptionBlock");
    Callback counts=symbol<Callback>("NStatSourceSetCountsBlock");
    Subscribe fetch=symbol<Subscribe>("NStatSourceQueryDescription");
    Query refresh=symbol<Query>("NStatManagerQueryAllSourcesUpdate");
    dispatch_queue_t queue=dispatch_queue_create("device.traffic",DISPATCH_QUEUE_SERIAL);
    U64 began=mach_absolute_time();
    Ports totals;
    bool ready=false;
    Source sources[2]{};

    Source subscribe(unsigned proto,const char* selector) {
        auto add=symbol<Subscribe>(selector);
        auto manager=create(nullptr,queue,^(Source src) {
            auto state=make_shared<Flow>();
            OnData update=^(Dict d) { state->update(d,proto,began,totals); };
            describe(src,update);
            counts(src,update);
            if (ready) fetch(src);
        });
        if (!manager) throw runtime_error("network statistics subscription unavailable");
        add(manager);
        return manager;
    }
public:
    Statistics() {
        sources[0]=subscribe(6,"NStatManagerAddAllTCP");
        sources[1]=subscribe(17,"NStatManagerAddAllUDP");
        sample();
        dispatch_sync(queue,^{began=mach_absolute_time(); ready=true;});
    }
    Ports sample() {
        auto group=dispatch_group_create();
        for (auto s:sources) {
            dispatch_group_enter(group);
            refresh(s,^{dispatch_group_leave(group);});
        }
        if (dispatch_group_wait(group,dispatch_time(DISPATCH_TIME_NOW,4*NSEC_PER_SEC)))
            throw runtime_error("network statistics timeout");
        dispatch_release(group);
        Ports result;
        auto output=&result;
        dispatch_sync(queue,^{output->swap(totals);});
        return result;
    }
};

static string encode(time_t ts,long ms,const Interfaces& before,const Interfaces& after,const Ports& ports) {
    ostringstream out;
    out<<ts<<' '<<ms<<'\n';
    for (auto& [idx,iface]:after) {
        auto it=before.find(idx);
        auto v=iface.bytes;
        Bytes prev=it==before.end() || it->second.name!=iface.name?v:it->second.bytes;
        out<<iface.name<<" 0 0 "<<v.rx-min(v.rx,prev.rx)<<' '<<v.tx-min(v.tx,prev.tx)<<'\n';
    }
    for (auto& [key,b]:ports) {
        auto it=after.find(key.iface);
        if (it!=after.end()) out<<it->second.name<<' '<<key.proto<<' '<<key.port<<' '<<b.rx<<' '<<b.tx<<'\n';
    }
    return out.str();
}

class Sender {
    CURL* client=nullptr;
    curl_slist* headers=nullptr;
    deque<pair<time_t,string>> pending;
    size_t bytes=0;
    static size_t discard(char*,size_t size,size_t n,void*) { return size*n; }
public:
    Sender(int port,const string& path) {
        if (!port) return;
        string key;
        ifstream(path)>>key;
        if (key.size()!=64 || key.find_first_not_of("0123456789abcdef")!=string::npos)
            throw runtime_error("missing local ingestion key");
        curl_global_init(CURL_GLOBAL_DEFAULT);
        client=curl_easy_init();
        if (!client) throw runtime_error("could not initialize local client");
        headers=curl_slist_append(nullptr,("Authorization: Bearer "+key).c_str());
        headers=curl_slist_append(headers,"Content-Type: text/plain");
        headers=curl_slist_append(headers,"Expect:");
        string url="http://127.0.0.1:"+to_string(port)+"/internal/sample";
        curl_easy_setopt(client,CURLOPT_URL,url.c_str());
        curl_easy_setopt(client,CURLOPT_PROXY,"");
        curl_easy_setopt(client,CURLOPT_HTTPHEADER,headers);
        curl_easy_setopt(client,CURLOPT_NOSIGNAL,1L);
        curl_easy_setopt(client,CURLOPT_CONNECTTIMEOUT_MS,250L);
        curl_easy_setopt(client,CURLOPT_TIMEOUT_MS,700L);
        curl_easy_setopt(client,CURLOPT_WRITEFUNCTION,discard);
    }
    ~Sender() {
        if (client) curl_easy_cleanup(client);
        curl_slist_free_all(headers);
    }
    void submit(time_t ts,string body) {
        if (!client) { cout<<body<<'\n'<<flush;return; }
        bytes+=body.size();
        pending.emplace_back(ts,std::move(body));
        auto until=steady_clock::now()+milliseconds(650);
        while (!pending.empty() && steady_clock::now()<until) {
            auto& [stamp,payload]=pending.front();
            if (stamp>=ts-570 && bytes<=16*1024*1024) {
                curl_easy_setopt(client,CURLOPT_POSTFIELDS,payload.data());
                curl_easy_setopt(client,CURLOPT_POSTFIELDSIZE,long(payload.size()));
                auto result=curl_easy_perform(client);
                long code=0;
                curl_easy_getinfo(client,CURLINFO_RESPONSE_CODE,&code);
                if (result!=CURLE_OK || code>=500 || code==401 || code==403) {
                    if (pending.size()==1 || pending.size()%60==0) cerr<<"local intake unavailable ("<<code<<")\n";
                    break;
                }
                if (code!=200) cerr<<"sample rejected ("<<code<<")\n";
            } else cerr<<"discarded expired sample\n";
            bytes-=payload.size();
            pending.pop_front();
        }
    }
};

static int run(int argc,char** argv) {
    bool print=argc>=2 && string_view(argv[1])=="--stdout";
    if (!print && argc<3) throw runtime_error("usage: collector PORT KEY_FILE [INTERFACE ...] or collector --stdout [INTERFACE ...]");
    int port=print?0:stoi(argv[1]);
    if (!print && (port<=0 || port>65535)) throw runtime_error("invalid port");
    set<string> ifaces(argv+(print?2:3),argv+argc);
    Sender sink(port,print?"":argv[2]);
    // Callbacks live on a serial queue for the process lifetime.
    static auto stats=new Statistics();
    auto before=read_interfaces(ifaces);
    auto previous=steady_clock::now();
    time_t last=time(nullptr);
    while (!stopping) {
        this_thread::sleep_until(system_clock::from_time_t(last+1)+milliseconds(100));
        if (stopping) break;
        auto flows=stats->sample();
        auto after=read_interfaces(ifaces);
        auto now=steady_clock::now();
        auto stamp=time(nullptr);
        auto ms=duration_cast<milliseconds>(now-previous).count();
        if (ms>=1 && ms<=600000 && stamp>last)
            sink.submit(stamp,encode(stamp,ms,before,after,flows));
        previous=now;
        before=std::move(after);
        last=stamp;
    }
    return 0;
}
} // namespace sensor

int main(int argc,char** argv) {
    signal(SIGPIPE,SIG_IGN);
    signal(SIGINT,[](int){sensor::stopping=1;});
    signal(SIGTERM,[](int){sensor::stopping=1;});
    try {return sensor::run(argc,argv);}
    catch (const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
