#pragma once
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <vector>
#include <stdexcept>

using Microsoft::WRL::ComPtr;
using std::wstring;
using RGB24 = unsigned;
using Box = D2D1_RECT_F;
inline Box box(float x, float y, float w, float h) { return {x,y,x+w,y+h}; }
inline float midX(Box b) { return (b.left+b.right)*.5f; }
inline float midY(Box b) { return (b.top+b.bottom)*.5f; }
inline bool contains(Box b,float x,float y) {
    return x>=b.left && y>=b.top && x<b.right && y<b.bottom;
}
inline unsigned blend(unsigned a, unsigned b, float t) {
    auto ch = [&](int shift) {
        return unsigned(((a>>shift)&255)*(1-t)+((b>>shift)&255)*t+.5f)<<shift;
    };
    return ch(16)|ch(8)|ch(0);
}
namespace ink {
constexpr RGB24 base=0x191C25, panel=0x1D202A, line=0x393E4D, text=0xF2F5FF,
    dim=0xA5ADC2, pale=0xCCD2E3, hot=0x353B4C, teal=0x72E7D3, lilac=0xAB9DFF,
    red=0xFF6577, amber=0xFFCD7E, field=0x13161F, blue=0x86BAFF;
}

inline void ensure(HRESULT result) {
    if (FAILED(result)) throw std::runtime_error("graphics");
}

struct Graphics {
    ComPtr<ID2D1Factory> d2d;
    ComPtr<IDWriteFactory> fonts;
    ComPtr<ID2D1StrokeStyle> smooth;
    ComPtr<IDWriteInlineObject> ellipsis;
    std::map<std::pair<int,bool>,ComPtr<IDWriteTextFormat>> styles;
    Graphics() {
        ensure(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,d2d.GetAddressOf()));
        ensure(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(fonts.GetAddressOf())));
        auto cap = D2D1_CAP_STYLE_ROUND;
        ensure(d2d->CreateStrokeStyle(D2D1::StrokeStyleProperties(cap,cap,cap,D2D1_LINE_JOIN_ROUND),
            nullptr,0,&smooth));
    }
    IDWriteTextFormat* style(float size,bool bold) {
        auto& f = styles[{int(size*10),bold}];
        if (!f) {
            ensure(fonts->CreateTextFormat(L"Segoe UI",nullptr,
                bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,size,L"ru-ru",&f));
            f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};
            ComPtr<IDWriteInlineObject> dots;
            ensure(fonts->CreateEllipsisTrimmingSign(f.Get(),&dots));
            f->SetTrimming(&trim,dots.Get());
        }
        return f.Get();
    }
};

class Canvas {
    Graphics& g;
    ComPtr<ID2D1DCRenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;
    HBITMAP bm{};
    HGDIOBJ old{};
public:
    HDC dc{};
    void* pixels{};
    int width=0,height=0;
    float scale=1;
    explicit Canvas(Graphics& gr):g(gr) { dc=CreateCompatibleDC(nullptr); }
    ~Canvas() { clear(); DeleteDC(dc); }
    Canvas(const Canvas&)=delete;
    void clear() {
        brush.Reset();
        rt.Reset();
        if (bm) {
            SelectObject(dc,old);
            DeleteObject(bm);
            bm=nullptr;
        }
    }
    void begin(int w,int h,float dpiScale) {
        int px=int(std::lround(w*dpiScale)),py=int(std::lround(h*dpiScale));
        if (!rt || px!=width || py!=height || scale!=dpiScale) {
            clear();
            width=px; height=py; scale=dpiScale;
            BITMAPINFO info{};
            auto& b=info.bmiHeader;
            b.biSize=sizeof(b); b.biWidth=px; b.biHeight=-py;
            b.biPlanes=1; b.biBitCount=32; b.biCompression=BI_RGB;
            bm=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
            if (!bm) throw std::runtime_error("DIB");
            old=SelectObject(dc,bm);
            auto props=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),
                96*scale,96*scale);
            ensure(g.d2d->CreateDCRenderTarget(&props,&rt));
            RECT bounds{0,0,px,py};
            ensure(rt->BindDC(dc,&bounds));
            rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            ensure(rt->CreateSolidColorBrush(D2D1::ColorF(0u),&brush));
        }
        rt->BeginDraw();
        rt->SetTransform(D2D1::Matrix3x2F::Identity());
        rt->Clear(D2D1::ColorF(0,0.f));
    }
    void origin(float x,float y) { rt->SetTransform(D2D1::Matrix3x2F::Translation(x,y)); }
    void finish() { ensure(rt->EndDraw()); GdiFlush(); }
    bool apply(HWND hwnd,int x,int y) {
        SIZE size{width,height};
        POINT zero{},dest{x,y};
        BLENDFUNCTION alpha{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        return UpdateLayeredWindow(hwnd,nullptr,&dest,&size,dc,&zero,0,&alpha,ULW_ALPHA)!=FALSE;
    }
    ID2D1Brush* color(unsigned c,float opacity=1) {
        brush->SetColor(D2D1::ColorF(c,opacity));
        return brush.Get();
    }
    void rect(Box b,float r,unsigned c,float opacity=1) {
        rt->FillRoundedRectangle({b,r,r},color(c,opacity));
    }
    void edge(Box b,float r,unsigned c,float stroke=1,float opacity=1) {
        rt->DrawRoundedRectangle({b,r,r},color(c,opacity),stroke);
    }
    void line(float x,float y,float u,float v,unsigned c,float w=1.5f) {
        rt->DrawLine({x,y},{u,v},color(c),w,g.smooth.Get());
    }
    void dot(float x,float y,float r,unsigned c,float opacity=1) {
        rt->FillEllipse({{x,y},r,r},color(c,opacity));
    }
    void ring(float x,float y,float r,unsigned c,float w=1.5f) {
        rt->DrawEllipse({{x,y},r,r},color(c),w);
    }
    void path(std::initializer_list<D2D1_POINT_2F> pts, unsigned c,float w=1.55f,bool fill=false) {
        ComPtr<ID2D1PathGeometry> shape;
        ComPtr<ID2D1GeometrySink> sink;
        ensure(g.d2d->CreatePathGeometry(&shape));
        ensure(shape->Open(&sink));
        sink->BeginFigure(*pts.begin(),fill?D2D1_FIGURE_BEGIN_FILLED:D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddLines(pts.begin()+1,UINT32(pts.size()-1));
        sink->EndFigure(fill?D2D1_FIGURE_END_CLOSED:D2D1_FIGURE_END_OPEN);
        ensure(sink->Close());
        if (fill) rt->FillGeometry(shape.Get(),color(c));
        else rt->DrawGeometry(shape.Get(),color(c),w,g.smooth.Get());
    }
    IDWriteTextFormat* format(float size) { return g.style(size,false); }
    void text(const wstring& s, Box b, float size,unsigned c,bool bold=false,bool center=false) {
        auto f=g.style(size,bold);
        f->SetTextAlignment(center?DWRITE_TEXT_ALIGNMENT_CENTER:DWRITE_TEXT_ALIGNMENT_LEADING);
        rt->DrawText(s.c_str(),UINT32(s.size()),f,b,color(c),D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    void surface(Box b,unsigned bg=ink::base,float radius=10) {
        for (int i=6;i>0;--i) {
            float d=i*.95f;
            rect({b.left-d,b.top-d+2,b.right+d,b.bottom+d+2},radius+d,0,.013f*(7-i));
        }
        rect(b,radius,bg);
        edge({b.left+.5f,b.top+.5f,b.right-.5f,b.bottom-.5f},radius-.5f,ink::line);
    }
    void mark() {
        rect(box(1,1,30,30),8,ink::base);
        edge(box(1,1,30,30),8,ink::line,1.2f);
        constexpr float heights[5]={7,14,22,12,6};
        for (int i=0;i<5;++i) {
            float h=heights[i];
            rect(box(5.5f+4.5f*i,16-h*.5f,3,h),1.5f,blend(ink::teal,ink::lilac,i/4.f));
        }
        dot(25,7,3.75f,ink::base);
        dot(25,7,2.55f,ink::red);
    }
};
