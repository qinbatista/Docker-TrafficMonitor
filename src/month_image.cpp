#include "month.hpp"
#include "glyphs.hpp"
#include <zlib.h>

namespace traffic {
namespace {
using namespace ink;
using Color=uint32_t;
constexpr Color paper=0x0d1624,panel=0x1b3451,stripe=0x132134,rule=0x304560;
constexpr Color white=0xf5f9ff,muted=0xaabcd2,up=0x6ae0c2,down=0x81baff,port=0xbdd6ff,warn=0xffc874;
constexpr int scale=3,width=390*scale;

void big_endian(string& s,uint32_t n) {
    for (int shift=24;shift>=0;shift-=8) s.push_back(char((n>>shift)&255));
}

void chunk(string& png,string_view kind,string_view data) {
    big_endian(png,data.size());
    auto begin=png.size();
    png+=kind;
    png+=data;
    big_endian(png,crc32(0,reinterpret_cast<const Bytef*>(png.data()+begin),png.size()-begin));
}

// RGB scanlines include the leading PNG filter byte. All data is request-local.
class Card {
    static constexpr int stride=width*3+1;
    int height;
    vector<Bytef> pixels;

    void mask(int x,int y,Glyph g,Color color) {
        x+=g.left;
        y-=g.top;
        if (x<0 || x+g.w>width || y<0 || y+g.h>height) throw runtime_error("report label out of bounds");
        for (int row=0;row<g.h;++row) {
            auto* dst=pixels.data()+(y+row)*stride+1+3*x;
            for (int j=0;j<g.w;++j) {
                unsigned alpha=static_cast<unsigned char>(g.mask[row*g.w+j]);
                for (int k=16;k>=0;k-=8,++dst)
                    *dst=(*dst*(255-alpha)+((color>>k)&255)*alpha+127)/255;
            }
        }
    }
public:
    explicit Card(int h):height(h*scale),pixels(height*stride) {
        rect(0,0,390,h,paper);
    }

    void rect(int x,int y,int w,int h,Color color) {
        if (min({x,y,w,h})<0 || x+w>390 || (y+h)*scale>height) throw runtime_error("report bounds");
        for (int row=y*scale;row<(y+h)*scale;++row) {
            auto* dst=pixels.data()+row*stride+1+x*scale*3;
            for (int i=0;i<w*scale;++i) {
                *dst++=Bytef(color>>16);
                *dst++=Bytef(color>>8);
                *dst++=Bytef(color);
            }
        }
    }

    template<class Text>
    requires (!is_array_v<Text>)
    int text(int x,int y,Font style,const Text& label,Color color,bool right=false) {
        int px=x*scale;
        if (right) for (auto c:label) px-=glyph(style,c).advance;
        for (auto c:label) {
            auto g=glyph(style,c);
            mask(px,y*scale,g,color);
            px+=g.advance;
        }
        return (px+1)/scale;
    }
    int text(int x,int y,Font style,const char32_t* label,Color color,bool right=false) {
        return text(x,y,style,u32string_view(label),color,right);
    }

    string png() const {
        string result="\x89PNG\r\n\x1a\n",header;
        big_endian(header,width);
        big_endian(header,height);
        header.append("\x08\x02\0\0\0",5);
        chunk(result,"IHDR",header);
        uLongf length=compressBound(pixels.size());
        string compressed(length,'\0');
        if (compress2(reinterpret_cast<Bytef*>(compressed.data()),&length,pixels.data(),pixels.size(),2)!=Z_OK)
            throw runtime_error("PNG compression failed");
        chunk(result,"IDAT",string_view(compressed.data(),length));
        chunk(result,"IEND",{});
        return result;
    }
};

struct Quantity { string number,unit; };
Quantity size_label(Number bytes) {
    static constexpr const char* units[]={"B","KB","MB","GB","TB","PB","EB"};
    double n=double(bytes);
    size_t index=0;
    while (n>=999.95 && index<6) { n/=1000; ++index; }
    char out[24];
    auto [end,err]=to_chars(out,out+sizeof out,n,chars_format::fixed,!index?0:n<100?2:1);
    if (err!=errc()) throw runtime_error("report number");
    return {string(out,end),units[index]};
}

void amount(Card& card,int x,int y,Number bytes,Font face,Color color) {
    auto [number,unit]=size_label(bytes);
    card.text(x-20,y,face,number,bytes?color:muted,true);
    card.text(x-17,y,Unit,unit,muted);
}

void overview(Card& card,const Amount& device,Number first,const Status& s) {
    card.rect(0,0,390,145,panel);
    card.text(16,30,Title,U"本月流量",white);
    if (s.last>=first) {
        card.text(374,29,Note,local_stamp(s.last,"%Y/%m/%d  %H:%M:%S"),muted,true);
    }
    card.text(16,57,Label,U"设备总计",muted);
    auto [number,unit]=size_label(device.total());
    int edge=card.text(14,97,Big,number,white);
    card.text(edge+6,96,Metric,unit,white);
    for (bool upload:{true,false}) {
        int y=upload?66:96;
        Color tint=upload?up:down;
        card.text(214,y,Icon,upload?U"↑":U"↓",tint);
        card.text(232,y,Label,upload?U"上传":U"下载",tint);
        amount(card,374,y,upload?device.tx:device.rx,Metric,tint);
    }
    int sent=device.total()?int(358.0*device.tx/device.total()+0.5):0;
    card.rect(16,109,358,5,device.total()?down:rule);
    card.rect(16,109,sent,5,up);
    if (s.last<first) card.text(16,134,Small,U"本月暂无采样",muted);
    else {
        card.text(16,134,Small,U"统计开始",muted);
        card.text(66,134,Note,local_stamp(first,"%m/%d %H:%M"),white);
        if (!s.fresh()) card.text(374,134,Small,U"采集延迟",warn,true);
        else if (s.gaps) card.text(374,134,Small,U"采集有间断",warn,true);
    }
}

void headings(Card& card,size_t offset,size_t rows,size_t count) {
    card.text(16,176,Title,U"端口排行",white);
    if (rows) {
        string range=to_string(offset+1)+"-"+to_string(offset+rows)+"  /  "+to_string(count);
        card.text(374,175,Note,range,muted,true);
    }
    card.rect(16,190,358,1,rule);
    card.text(22,211,Note,string("#"),muted);
    card.text(83,211,Label,U"端口",muted,true);
    card.text(176,211,Label,U"上传",up,true);
    card.text(273,211,Label,U"下载",down,true);
    card.text(373,211,Label,U"合计",white,true);
}

void port_row(Card& card,int i,size_t rank,unsigned key,const Amount& a,Number maximum) {
    int top=222+i*37,y=top+21;
    if (i%2) card.rect(0,top,390,37,stripe);
    card.text(rank>9999?36:31,y,Note,to_string(rank),rank==1?up:muted,true);
    card.text(83,y,Strong,to_string(key),port,true);
    amount(card,177,y,a.tx,Cell,up);
    amount(card,274,y,a.rx,Cell,down);
    amount(card,374,y,a.total(),Strong,white);
    // The longest bar is the largest port on this page. Hue shows direction.
    int length=max(1,int(358.0*a.total()/maximum+0.5));
    int sent=int(double(length)*a.tx/a.total()+0.5);
    card.rect(16,top+29,358,2,rule);
    card.rect(16,top+29,length,2,down);
    card.rect(16,top+29,sent,2,up);
}
} // namespace

string month_image(const Totals& sums,span<const unsigned> page,size_t count,size_t offset,
                   Number first,const Status& status) {
    int bottom=222+max(1,int(page.size()))*37;
    Card card(bottom+39);
    overview(card,sums.front(),first,status);
    headings(card,offset,page.size(),count);
    if (page.empty()) card.text(16,245,Small,U"本页无端口数据",muted);
    for (size_t i=0;i<page.size();++i)
        port_row(card,int(i),offset+i+1,page[i],sums[page[i]],sums[page.front()].total());
    card.rect(16,bottom+4,358,1,rule);
    card.text(16,bottom+26,Small,U"设备总量按网卡统计",muted);
    card.text(374,bottom+26,Small,U"端口按收发合计降序",muted,true);
    return card.png();
}
} // namespace traffic
