#include "view.h"
#include <wincodec.h>
#include <cassert>
#include <iostream>

void png(Canvas& c, const wchar_t* path) {
    ComPtr<IWICImagingFactory> factory;
    ensure(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)));
    ComPtr<IWICStream> out;
    ensure(factory->CreateStream(&out));
    ensure(out->InitializeFromFilename(path,GENERIC_WRITE));
    ComPtr<IWICBitmapEncoder> encoder;
    ensure(factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder));
    ensure(encoder->Initialize(out.Get(),WICBitmapEncoderNoCache));
    ComPtr<IWICBitmapFrameEncode> frame;
    ensure(encoder->CreateNewFrame(&frame,nullptr));
    ensure(frame->Initialize(nullptr));
    ensure(frame->SetSize(c.width,c.height));
    WICPixelFormatGUID format=GUID_WICPixelFormat32bppBGRA;
    ensure(frame->SetPixelFormat(&format));
    ComPtr<IWICBitmap> surface;
    ensure(factory->CreateBitmapFromMemory(c.width,c.height,GUID_WICPixelFormat32bppPBGRA,
        c.width*4,c.width*c.height*4,(BYTE*)c.pixels,&surface));
    ensure(frame->WriteSource(surface.Get(),nullptr));
    ensure(frame->Commit());
    ensure(encoder->Commit());
}

void preview() {
    Graphics graphics;
    Canvas canvas(graphics);
    View v(canvas);
    assert(!v.mic && v.height()==32 && !v.warning());
    v.draw(1);
    png(canvas,L"build/idle.png");
    assert(v.hit(285,16).act==Act::Record && v.hit(319,16).act==Act::Mic);
    for (int i=0;i<46;++i) {
        float wave=float(std::sin(.234*i+.5)*std::cos(.091*i));
        v.addLevel(wave*wave*(.25f+.7f*float(std::pow(std::sin(11.*i),2))));
    }
    v.draw(1.25f);
    assert(canvas.width==485);
    v.draw(2);
    png(canvas,L"build/bar.png");
    v.busy=true;
    v.mic=true;
    v.time={RecordingTime::Running,83LL*audio::rate};
    v.draw(2);
    assert(v.hit(252,16).act==Act::Pause && v.hit(285,16).act==Act::Record);
    png(canvas,L"build/recording.png");
    v.time={RecordingTime::Paused,6724LL*audio::rate};
    v.draw(2);
    assert(v.hit(290,54).act==Act::Extend);
    png(canvas,L"build/limit.png");
    v.time={};
    v.mic=v.busy=false;
    v.panel=Panel::Settings;
    v.outputs={{L"",L"По умолчанию"},{L"speaker",L"Динамики (High Definition Audio Device)"},
        {L"usb",L"Наушники (USB Audio)"}};
    v.inputs={{L"",L"По умолчанию"},{L"in",L"Микрофон (USB Audio)"}};
    v.draw(2);
    assert(v.hit(75,113).act==Act::Output && v.hit(75,177).act==Act::Input);
    png(canvas,L"build/settings.png");
    v.dropdown=1;
    v.draw(2);
    png(canvas,L"build/devices.png");
    v.panel=Panel::Clips;
    v.dropdown=0;
    for (int n=2;n>0;--n) {
        auto item=std::make_shared<Clip>(n);
        item->length=(n==1?136LL:37LL)*audio::rate;
        for (int i=0;i<21;++i) item->envelope.push_back(float(std::pow(std::sin(.68*i+n)*std::cos(.16*i),2)));
        if (n==1) item->path=L"Музыка.wav";
        v.clips.push_back(item);
    }
    v.draw(2);
    assert(v.hit(291,61).act==Act::Save && v.hit(321,101).act==Act::Folder);
    png(canvas,L"build/session.png");
    v.panel=Panel::ConfirmExit;
    v.draw(2);
    png(canvas,L"build/confirm.png");
    v.panel=Panel::Error;
    v.error=L"Микрофон недоступен. Запись системного звука продолжается. Проверьте устройство и разрешения Windows.";
    v.draw(2);
    png(canvas,L"build/error.png");
    std::cout<<"PASS layout, controls, 100/125/200% previews\n";
}
int main() {
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    preview();
    auto out=devices(eRender),in=devices(eCapture);
    assert(!out[0].id.size() && !in[0].id.size());
    std::cout<<"Active outputs = "<<out.size()-1<<", inputs = "<<in.size()-1<<" (enumeration only)\n";
    for (size_t i=1;i<out.size();++i) {
        try {
            Stream stream;
            stream.open(eRender,out[i].id); // No Start, no GetBuffer. Never open an input.
            std::cout<<"PASS WASAPI loopback Initialize on output "<<i<<" (no capture)\n";
        } catch (HRESULT hr) {
            std::cerr<<"Output "<<i<<" initialization failed, HRESULT "<<std::hex<<unsigned(hr)<<"\n";
        }
    }
    CoUninitialize();
}
