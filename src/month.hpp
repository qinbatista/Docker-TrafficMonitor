#pragma once
#include "store.hpp"
#include <span>

namespace traffic {
struct Amount {
    Number rx=0,tx=0;
    Number total() const { return rx+tx; }
    string fields() const {
        return "\"rx_bytes\":"+to_string(rx)+",\"tx_bytes\":"+to_string(tx)+
               ",\"total_bytes\":"+to_string(total());
    }
};

// The phone displays proportional system text. Measure the small table alphabet
// in thousandths of an em and pad to absolute column edges, including the rank.
inline constexpr int cell_width(string_view cell) {
    constexpr int digits[]={604,438,578,602,618,593,611,544,613,611};
    if (cell=="—") return 849;
    if (cell=="<1") return 604+digits[1];
    if (cell.ends_with('B')) {
        switch (cell.front()) {
            case 'B': return 632;
            case 'K': return 648+632;
            case 'M': return 849+632;
            case 'G': return 721+632;
            case 'T': return 610+632;
            case 'P': return 656+632;
            case 'E': return 570+632;
        }
    }
    int width=0;
    for (char c:cell) {
        if (c<'0' || c>'9') return 1982; // All Chinese headers contain two characters.
        width+=digits[c-'0'];
    }
    return width;
}

inline string phone_row(const array<string,5>& cells) {
    constexpr int edges[]={2000,5300,8600,11900,15800};
    string line;
    int cursor=0;
    for (size_t i=0;i<cells.size();++i) {
        if (cells[i].empty()) continue;
        int width=cell_width(cells[i]);
        int gap=max(i?500:0,edges[i]-cursor-width);
        int whole=gap/973,thin=gap%973/115,hairs=(gap%973%115+22)/45;
        for (int n=whole;n>0;--n) line+="\u2003";
        for (int n=thin;n>0;--n) line+="\u2009";
        for (int n=hairs;n>0;--n) line+="\u200a";
        cursor+=whole*973+thin*115+hairs*45+width;
        line+=cells[i];
    }
    return line;
}

inline constexpr Number rounded(Number bytes,Number scale) {
    return bytes/scale+(bytes%scale>=(scale+1)/2);
}

struct DisplayUnit {
    Number scale;
    string label;
    string heading() const { return phone_row({"单位",label,label,label,""}); }
    string value(Number bytes) const {
        if (bytes && bytes<scale) return "<1";
        return to_string(rounded(bytes,scale));
    }
};

inline DisplayUnit display_unit(Number largest) {
    // Four digits keep small ports readable when the device already counts GB.
    static constexpr const char* units[]={"B","KB","MB","GB","TB","PB","EB"};
    Number scale=1;
    size_t i=0;
    while (rounded(largest,scale)>=10000) {
        scale*=1000;
        ++i;
    }
    return {scale,units[i]};
}

inline string usage_row(string rank,const Amount& a,const DisplayUnit& unit,string port) {
    string up=unit.value(a.tx),down=unit.value(a.rx),total=unit.value(a.total());
    // Let the larger remainder take the spare unit, preserving a rounded row sum.
    Number scale=unit.scale;
    if (min(a.tx,a.rx)>=scale && rounded(a.total(),scale)==a.tx/scale+a.rx/scale+1) {
        bool extra_up=a.tx%scale>=a.rx%scale;
        up=to_string(a.tx/scale+extra_up);
        down=to_string(a.rx/scale+!extra_up);
    }
    return phone_row({rank,up,down,total,port});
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

string month_image(const Totals& sums,span<const unsigned> page,size_t count,size_t offset,
                   Number first,const Status& status);

inline string monthly_body(const Totals& sums,const Status& s,time_t start,size_t limit,size_t offset,string_view format) {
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
    if (format=="png") {
        auto begin=min(count,offset);
        return month_image(sums,span<const unsigned>(keys).subspan(begin,end-begin),count,offset,first,s);
    }
    bool plain=format=="text";
    const string line=plain?"\n":"\\n";
    auto device_unit=display_unit(device.total());
    string text=phone_row({"本月","上传","下载","合计","端口"})+line+device_unit.heading()+
                line+usage_row("总计",device,device_unit,"—");
    auto port_unit=device_unit;
    if (end>offset) {
        text+=line+"────────────────";
        port_unit=display_unit(sums[keys[offset]].total());
        if (port_unit.scale!=device_unit.scale) text+=line+port_unit.heading();
    }
    string ports;
    for (size_t i=offset;i<end;++i) {
        auto key=keys[i];
        const auto& a=sums[key];
        if (!plain) {
            if (!ports.empty()) ports+=',';
            ports+="{\"rank\":"+to_string(i+1)+",\"port\":"+to_string(key)+","+a.fields()+"}";
        }
        text+=line+usage_row(to_string(i+1),a,port_unit,to_string(key));
    }
    if (count && end<=offset) text+=line+"本页无端口数据";
    if (end>offset && (offset || count>end))
        text+=line+"第 "+to_string(offset+1)+"–"+to_string(end)+" 名 · 共 "+to_string(count)+" 个端口";
    if (s.last>=first) {
        text+=line+local_stamp(first,"%m/%d %H:%M")+" – "+local_stamp(s.last,"%m/%d %H:%M:%S");
        if (!s.fresh()) text+=line+"⚠ 采集已暂停或数据延迟";
        if (s.gaps) text+=line+"采集历史中有间断";
    } else text+=line+"本月暂无采样";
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
    string report(size_t limit,size_t offset,string_view format) {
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
        return monthly_body(current,s,start,limit,offset,format);
    }
};
} // namespace traffic
