#pragma once
#include "store.hpp"
#include <iomanip>

namespace traffic {
struct Amount {
    Number rx=0,tx=0;
    Number total() const { return rx+tx; }
    string fields() const {
        return "\"rx_bytes\":"+to_string(rx)+",\"tx_bytes\":"+to_string(tx)+
               ",\"total_bytes\":"+to_string(total());
    }
};

inline string readable(Number bytes) {
    static constexpr const char* labels[]={"B","KB","MB","GB","TB","PB"};
    double size=double(bytes);
    size_t scale=0;
    while (size>=1000 && scale<5) { size/=1000; ++scale; }
    ostringstream out;
    out<<fixed<<setprecision(scale?2:0)<<size<<' '<<labels[scale];
    return out.str();
}

inline string local_stamp(time_t stamp,const char* format) {
    tm local{};
    char buffer[48]{};
    localtime_r(&stamp,&local);
    strftime(buffer,sizeof buffer,format,&local);
    return buffer;
}
inline time_t month_start(time_t stamp) {
    tm local{};
    localtime_r(&stamp,&local);
    local.tm_mday=1;
    local.tm_hour=local.tm_min=local.tm_sec=0;
    local.tm_isdst=-1;
    return mktime(&local);
}

// Index zero is the physical device. A numbered port merges all transports and interfaces.
using Totals=vector<Amount>;
inline void add_minutes(Database& db,Totals& out,Number from,Number until) {
    if (from>=until) return;
    Statement read(db,"SELECT port,rx,tx FROM minutes WHERE t>=? AND t<?");
    read.bind(1,from);read.bind(2,until);
    while (read.next()) {
        auto& row=out.at(size_t(read.get(0)));
        row.rx+=read.get(1);
        row.tx+=read.get(2);
    }
}

inline string monthly_body(const Totals& sums,const Status& s,time_t start,size_t limit,size_t offset,bool plain) {
    vector<unsigned> keys;
    for (unsigned port=1;port<sums.size();++port)
        if (sums[port].total()) keys.push_back(port);
    auto count=keys.size();
    auto end=min(count,offset+limit);
    partial_sort(keys.begin(),keys.begin()+end,keys.end(),[&](unsigned a,unsigned b) {
        if (sums[a].total()!=sums[b].total()) return sums[a].total()>sums[b].total();
        return a<b;
    });
    const auto& device=sums.front();
    auto first=max<Number>(start,s.first);
    string title=local_stamp(start,"%Y 年 %m 月");
    const string line=plain?"\n":"\\n";
    string text=title+" · 设备流量";
    if (!s.fresh()) text+=line+"⚠ 采集已暂停或数据延迟";
    text+=line+"总计   "+readable(device.total())+
          line+"↑ 上传   "+readable(device.tx)+"     ↓ 下载   "+readable(device.rx);
    if (s.last>=first)
        text+=line+local_stamp(first,"%m/%d %H:%M")+" — "+local_stamp(s.last,"%m/%d %H:%M:%S");
    else text+=line+"本月暂无采样";
    if (s.gaps) text+=line+"采集历史中有间断";
    if (end>offset) text+=line+line+"端口排行 · 按收发总量";
    string ports;
    for (size_t i=offset;i<end;++i) {
        auto key=keys[i];
        const auto& a=sums[key];
        if (!plain) {
            if (!ports.empty()) ports+=',';
            ports+="{\"rank\":"+to_string(i+1)+",\"port\":"+to_string(key)+","+a.fields()+"}";
        }
        text+=line+to_string(i+1)+".  "+to_string(key)+"   ·   "+readable(a.total());
    }
    if (count>end) text+=line+"共 "+to_string(count)+" 个端口，显示第 "+to_string(offset+1)+"–"+to_string(end)+" 名";
    if (plain) return text;
    return "{"+s.fields()+",\"from\":"+to_string(first)+",\"to\":"+to_string(s.last+1)+
           ",\"month\":\""+local_stamp(start,"%Y-%m")+"\",\"device\":{"+device.fields()+
           "},\"port_count\":"+to_string(count)+",\"next_offset\":"+
           (end<count?to_string(end):"null")+",\"ports\":["+ports+"],\"summary\":\""+text+"\"}";
}

class Monthly {
    mutex guard;
    Number month=0,first=0,through=0;
    Totals completed;
public:
    string report(size_t limit,size_t offset,bool plain) {
        lock_guard hold(guard);
        Database db(SQLITE_OPEN_READONLY);
        db.exec("BEGIN");
        auto s=status(db);
        auto start=month_start(time(nullptr));
        if (month!=start || first!=s.first || through>s.last/60*60) {
            month=start;
            first=s.first;
            through=start;
            completed.assign(65536,{});
        }
        auto open_minute=s.last/60*60;
        // A successful commit closes every older minute. Re-read only the partial one.
        if (open_minute>through) {
            auto next=completed;
            add_minutes(db,next,through,open_minute);
            completed.swap(next);
            through=open_minute;
        }
        auto current=completed;
        if (open_minute>=start) add_minutes(db,current,open_minute,open_minute+60);
        db.exec("COMMIT");
        return monthly_body(current,s,start,limit,offset,plain);
    }
};
} // namespace traffic
