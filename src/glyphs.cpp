// Build-time only. Keep a small set of antialiased masks in the static service.
#include <ft2build.h>
#include FT_FREETYPE_H
#include <iostream>
#include <string>

using namespace std;

static void face(FT_Library library, const char* file, int index, const char* style,
                 unsigned size, u32string chars) {
    FT_Face font{};
    if (FT_New_Face(library,file,index,&font) || FT_Set_Pixel_Sizes(font,0,size*3))
        throw runtime_error(file);
    cout<<"case "<<style<<": switch(c) {\n";
    u32string seen;
    for (auto ch:chars) {
        if (seen.find(ch)!=u32string::npos) continue;
        seen+=ch;
        if (!FT_Get_Char_Index(font,ch) || FT_Load_Char(font,ch,FT_LOAD_RENDER))
            throw runtime_error("Missing report glyph " + to_string(unsigned(ch)));
        auto g=font->glyph;
        auto& b=g->bitmap;
        cout<<"case "<<unsigned(ch)<<": return {"<<b.width<<','<<b.rows<<','
            <<g->bitmap_left<<','<<g->bitmap_top<<','<<(g->advance.x>>6)<<",\"";
        for (unsigned y=0;y<b.rows;++y) {
            for (unsigned x=0;x<b.width;++x) {
                int v=b.buffer[y*b.pitch+x];
                cout<<'\\'<<v/64<<(v/8)%8<<v%8;
            }
            cout<<"\"\n\"";
        }
        cout<<"\"};\n";
    }
    cout<<"} break;\n";
    FT_Done_Face(font);
}

int main() {
    FT_Library library{};
    if (FT_Init_FreeType(&library)) return 1;
    const char* regular="/usr/share/fonts/truetype/liberation2/LiberationSans-Regular.ttf";
    const char* bold="/usr/share/fonts/truetype/liberation2/LiberationSans-Bold.ttf";
    const char* han="/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc";
    const char* heavy="/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc";
    const u32string numbers=U"0123456789.";
    const u32string units=U"BKMGTPE";
    cout<<R"(#pragma once
#include <stdexcept>
namespace traffic::ink {
enum Font {Title, Label, Small, Cell, Strong, Unit, Note};
struct Glyph { int w,h,left,top,advance; const char* mask; };
inline Glyph glyph(Font style,char32_t c) {
    switch(style) {
)";
    face(library,heavy,2,"Title",16,U"本月流量");
    face(library,heavy,2,"Label",12,U"上传下载合计端口设备总排名");
    face(library,han,2,"Small",12,U"本月暂无采样集延迟有间断页端口数据个");
    face(library,regular,0,"Cell",13,numbers);
    face(library,bold,0,"Strong",13,numbers);
    face(library,regular,0,"Unit",10,units);
    face(library,regular,0,"Note",12,numbers+U"/- ");
    cout<<"} throw std::runtime_error(\"Unknown report glyph\");\n}\n}\n";
    FT_Done_FreeType(library);
}
