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

constexpr int title_height=30,header_height=22,summary_height=22,row_height=18;
constexpr int summary_y=title_height+header_height,rows_y=summary_y+summary_height;
constexpr int upload_edge=187,download_edge=284,total_edge=382;

void traffic_row(Card& card,int y,const Amount& a,bool summary) {
    const Font face=summary?Strong:Cell;
    amount(card,upload_edge,y,a.tx,face,summary?up:white);
    amount(card,download_edge,y,a.rx,face,summary?down:white);
    amount(card,total_edge,y,a.total(),Strong,white);
}

void headings(Card& card,size_t offset,size_t rows,size_t count,Number first,const Status& s) {
    card.text(8,21,Title,U"本月流量",white);
    if (s.last<first) card.text(84,20,Small,U"本月暂无采样",muted);
    else if (!s.fresh()) card.text(84,20,Small,U"采集延迟",warn);
    else if (s.gaps) card.text(84,20,Small,U"采集有间断",warn);
    if (count && !rows) card.text(382,20,Small,U"本页无端口数据",muted,true);
    else {
        string range;
        if (rows<count) range=to_string(offset+1)+"-"+to_string(offset+rows)+" / ";
        card.text(342,20,Note,range+to_string(count),muted,true);
        card.text(382,20,Small,U"个端口",muted,true);
    }
    card.rect(0,title_height,390,1,rule);
    int y=title_height+16;
    card.text(38,y,Label,U"排名",muted,true);
    card.text(92,y,Label,U"端口",port,true);
    card.text(upload_edge-4,y,Label,U"上传",up,true);
    card.text(download_edge-4,y,Label,U"下载",down,true);
    card.text(total_edge-4,y,Label,U"合计",white,true);
}

void port_row(Card& card,int i,size_t rank,unsigned key,const Amount& a) {
    int top=rows_y+i*row_height,y=top+14;
    if (i%2) card.rect(0,top,390,row_height,stripe);
    card.text(38,y,Note,to_string(rank),muted,true);
    card.text(92,y,Cell,to_string(key),port,true);
    traffic_row(card,y,a,false);
}
} // namespace

string month_image(const Totals& sums,span<const unsigned> page,size_t count,size_t offset,
                   Number first,const Status& status) {
    Card card(rows_y+int(page.size())*row_height);
    headings(card,offset,page.size(),count,first,status);
    card.rect(0,summary_y,390,summary_height,panel);
    card.text(8,summary_y+16,Label,U"设备总计",white);
    traffic_row(card,summary_y+16,sums.front(),true);
    for (size_t i=0;i<page.size();++i)
        port_row(card,int(i),offset+i+1,page[i],sums[page[i]]);
    return card.png();
}
} // namespace traffic
