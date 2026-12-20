#pragma once

#include "clip.h"
#include "time_control.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <thread>
#include <atomic>
#include <utility>

using Microsoft::WRL::ComPtr;
struct Device {
    wstring id, name;
};

inline int64_t clockTime() {
    static const auto freq = []{ LARGE_INTEGER t; QueryPerformanceFrequency(&t); return t.QuadPart; }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return now.QuadPart / freq * audio::ticks + (now.QuadPart % freq) * audio::ticks / freq;
}

inline void check(HRESULT hr) {
    if (FAILED(hr)) throw hr;
}

inline ComPtr<IMMDeviceEnumerator> enumerator() {
    ComPtr<IMMDeviceEnumerator> e;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&e)));
    return e;
}

inline ComPtr<IMMDevice> endpoint(EDataFlow flow, const wstring& id) {
    auto e = enumerator();
    ComPtr<IMMDevice> d;
    if (id.empty()) check(e->GetDefaultAudioEndpoint(flow,eConsole,&d));
    else check(e->GetDevice(id.c_str(), &d));
    ComPtr<IMMEndpoint> ep;
    check(d.As(&ep));
    EDataFlow actual;
    check(ep->GetDataFlow(&actual));
    if (actual != flow) throw E_INVALIDARG;
    return d;
}

inline std::vector<Device> devices(EDataFlow flow) {
    std::vector<Device> list{{L"",L"По умолчанию"}};
    try {
        ComPtr<IMMDeviceCollection> group;
        check(enumerator()->EnumAudioEndpoints(flow,DEVICE_STATE_ACTIVE,&group));
        UINT n = 0;
        check(group->GetCount(&n));
        for (UINT i=0; i<n; ++i) {
            ComPtr<IMMDevice> d;
            ComPtr<IPropertyStore> props;
            LPWSTR id = nullptr;
            if (FAILED(group->Item(i,&d)) || FAILED(d->OpenPropertyStore(STGM_READ,&props)) ||
                FAILED(d->GetId(&id))) continue;
            PROPVARIANT v{};
            if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName,&v)) && v.vt == VT_LPWSTR)
                list.push_back({id,v.pwszVal});
            PropVariantClear(&v);
            CoTaskMemFree(id);
        }
    } catch (HRESULT) {}
    return list;
}

class LevelMeter {
    ComPtr<IAudioMeterInformation> meter;
    ULONGLONG next = 0;
public:
    void reset() { meter.Reset(); next = 0; }
    float get(const wstring& id) {
        auto now = GetTickCount64();
        if (now >= next) {
            next = now + 3000;
            meter.Reset();
            try {
                check(endpoint(eRender,id)->Activate(__uuidof(IAudioMeterInformation),
                    CLSCTX_ALL,nullptr,reinterpret_cast<void**>(meter.GetAddressOf())));
            } catch (HRESULT) {}
        }
        float peak = 0;
        if (meter && FAILED(meter->GetPeakValue(&peak))) meter.Reset();
        return peak;
    }
};

class Stream {
    ComPtr<IAudioClient> client;
    ComPtr<IAudioCaptureClient> capture;
    audio::Input input;
    unsigned hz = 0;
    bool microphone = false;
public:
    void open(EDataFlow flow, const wstring& id) {
        auto d = endpoint(flow,id);
        check(d->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,
                           reinterpret_cast<void**>(client.ReleaseAndGetAddressOf())));
        WAVEFORMATEX* raw = nullptr;
        check(client->GetMixFormat(&raw));
        std::unique_ptr<WAVEFORMATEX,decltype(&CoTaskMemFree)> owner(raw,CoTaskMemFree);
        WORD tag = raw->wFormatTag;
        DWORD mask = 0;
        if (tag==WAVE_FORMAT_EXTENSIBLE && raw->cbSize >= 22) {
            auto ex = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(raw);
            mask = ex->dwChannelMask;
            if (ex->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) tag = WAVE_FORMAT_IEEE_FLOAT;
            if (ex->SubFormat == KSDATAFORMAT_SUBTYPE_PCM) tag = WAVE_FORMAT_PCM;
        }
        hz = raw->nSamplesPerSec;
        unsigned bits = raw->wBitsPerSample;
        if (!raw->nChannels || raw->nChannels > 32 || hz < 8000 || hz > 384000 ||
            raw->nBlockAlign != raw->nChannels * bits / 8 ||
            !((tag == WAVE_FORMAT_PCM && (bits==8 || bits==16 || bits==24 || bits==32)) ||
              (tag == WAVE_FORMAT_IEEE_FLOAT && bits==32)))
            throw AUDCLNT_E_UNSUPPORTED_FORMAT;
        input.setup({hz,raw->nChannels,bits,mask,tag==WAVE_FORMAT_IEEE_FLOAT});
        microphone = flow==eCapture;
        DWORD flags = flow==eRender ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0;
        check(client->Initialize(AUDCLNT_SHAREMODE_SHARED,flags,audio::ticks/5,0,raw,nullptr));
        check(client->GetService(IID_PPV_ARGS(&capture)));
    }
    void start() { check(client->Start()); }
    void halt() { if (client) client->Stop(); }

    void drain(audio::Timeline& timeline, int64_t start) {
        for (int i=0; i<128; ++i) {
            BYTE* data = nullptr;
            UINT32 count = 0;
            DWORD flags = 0;
            UINT64 stamp = 0, device = 0;
            HRESULT hr = capture->GetBuffer(&data,&count,&flags,microphone ? &device : nullptr,&stamp);
            check(hr);
            if (!count || hr == AUDCLNT_S_BUFFER_EMPTY) break;
            int64_t now = clockTime();
            bool estimated = (flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) ||
                !stamp || int64_t(stamp) > now+audio::ticks/4 || int64_t(stamp) < now-audio::ticks*2;
            const Frame arrival = audio::frames(now-start-count*audio::ticks/hz);
            const Frame at = estimated ? arrival : audio::frames(int64_t(stamp)-start);
            const bool discontinuity = (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY)!=0;
            const BYTE* samples = (flags & AUDCLNT_BUFFERFLAGS_SILENT) ? nullptr : data;
            if (microphone)
                input.pushMic(timeline,samples,count,at,device,discontinuity,estimated,arrival);
            else
                input.push(timeline,samples,count,at,discontinuity,estimated);
            check(capture->ReleaseBuffer(count));
        }
    }
    void close(audio::Timeline& timeline) {
        if (client) client->Stop();
        capture.Reset();
        client.Reset();
        input.finish(timeline);
    }
};

template<class AudioSource>
class BasicRecorder {
    std::thread thread;
    RecordingTime clock;
    std::atomic<float> peak{0};
    std::atomic_bool done{false};
    ClipPtr work;
    wstring error;

    void segment(const wstring& output, const wstring& input, Frame base) {
        audio::Timeline timeline;
        AudioSource system, microphone;
        bool micOpen = false;
        auto toggle = [&] {
            bool enabled = mic.load();
            if (enabled == micOpen) return;
            try {
                if (enabled) {
                    microphone.open(eCapture,input);
                    microphone.start();
                } else microphone.close(timeline);
                micOpen = enabled;
            } catch (HRESULT) {
                microphone.close(timeline);
                mic = false;
                micFailed = true;
            }
        };
        auto write = [&](const int16_t* samples, int n) {
            float p = work->append(samples,n);
            float before = peak.load();
            while (p > before && !peak.compare_exchange_weak(before,p)) {}
        };
        system.open(eRender,output);
        if (clock.get(clockTime()).state != RecordingTime::Preparing) return;
        int64_t start = clockTime();
        system.start();
        if (!clock.beginSegment(start)) return;
        toggle();
        Frame duration = 0;
        try {
            for (;;) {
                auto s = clock.get(clockTime());
                bool ending = s.state != RecordingTime::Running;
                duration = s.elapsed - base;
                if (ending) {
                    system.halt();
                    microphone.halt();
                } else toggle();
                system.drain(timeline,start);
                if (micOpen) {
                    try { microphone.drain(timeline,start); }
                    catch (HRESULT) {
                        microphone.close(timeline);
                        micOpen = false;
                        mic = false;
                        micFailed = true;
                    }
                }
                // A short delay lets the two sources arrive in either order.
                // Each manual pause ends this local timeline at the exact click frame.
                timeline.flush(duration-audio::rate/5,write);
                if (ending) break;
                Sleep(6);
            }
        } catch (HRESULT) {
            error = L"Потеряна связь с устройством воспроизведения. Проверьте выбор в настройках.";
        }
        system.close(timeline);
        microphone.close(timeline);
        timeline.flush(duration,write);
    }

    void record(const wstring& output, const wstring& input) {
        for (;;) {
            auto s = clock.get(clockTime());
            if (s.state == RecordingTime::Stopped || !error.empty()) return;
            if (s.state == RecordingTime::Paused) { Sleep(12); continue; }
            segment(output,input,s.elapsed);
        }
    }
public:
    std::atomic_bool mic{false}, micFailed{false};
    ~BasicRecorder() { stop(); if (thread.joinable()) thread.join(); }
    bool busy() const { return thread.joinable(); }
    RecordingTime::Status status() { return clock.get(clockTime()); }
    void pause() { clock.toggle(clockTime()); }
    bool extend() { return clock.extend(clockTime()); }
    bool finished() const { return done.load() && busy(); }
    float level() { return peak.exchange(0); }
    void start(int num, wstring output, wstring input, bool withMic) {
        done = false;
        clock.reset();
        peak = 0;
        mic = withMic;
        micFailed = false;
        error.clear();
        work = std::make_shared<Clip>(num);
        thread = std::thread([this,output,input]{
            HRESULT init = CoInitializeEx(nullptr,COINIT_MULTITHREADED);
            try {
                check(init);
                record(output,input);
            } catch (HRESULT hr) {
                wchar_t message[256];
                swprintf_s(message,L"Не удалось начать запись системного звука (0x%08X). Выберите доступный выход в настройках.",unsigned(hr));
                error = message;
            } catch (...) {
                error = L"Запись прервана. Проверьте свободное место и доступ к временной папке.";
            }
            if (SUCCEEDED(init)) CoUninitialize();
            done = true;
        });
    }
    void stop() {
        if (busy()) clock.stop(clockTime());
    }
    ClipPtr collect(wstring& message) {
        thread.join();
        message = error;
        if (!work->length) work.reset();
        return std::move(work);
    }
};

using Recorder = BasicRecorder<Stream>;
