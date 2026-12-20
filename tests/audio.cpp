#include "capture.h"
#include <cassert>
#include <iostream>
#include <filesystem>
#include <winioctl.h>

using namespace audio;
namespace fs = std::filesystem;

// The actual worker thread, segment joining and disk writer run unchanged.
// Only the two endpoint clients are replaced with known constant signals.
struct FakeSource {
    static inline std::atomic<int> live{0}, started{0};
    EDataFlow kind=eAll;
    bool running=false;
    bool filled=false;
    void open(EDataFlow flow,const wstring&) { kind=flow; }
    void start() { ++live; ++started; running=true; }
    void halt() { if (running) --live; running=false; }
    void drain(Timeline& t,int64_t) {
        if (!filled) {
            for (int i=0;i<rate;++i)
                t.put(i,kind==eRender?Stereo{.2f,0}:Stereo{0,.4f});
            filled=true;
        }
    }
    void close(Timeline&) { halt(); }
};
template<class F> static void waitFor(F condition) {
    auto until=GetTickCount64()+4000;
    while (!condition()) {
        assert(GetTickCount64()<until);
        Sleep(5);
    }
}
static void workerTest() {
    BasicRecorder<FakeSource> r;
    r.start(8,L"synthetic",L"synthetic",true);
    waitFor([&]{return FakeSource::live==2 && r.status().elapsed>=rate/4;});
    r.pause();
    auto paused=r.status().elapsed;
    waitFor([]{return FakeSource::live==0;});
    Sleep(140);
    assert(r.status().elapsed==paused && !r.finished());
    r.pause();
    waitFor([&]{return FakeSource::live==2 && r.status().elapsed>=paused+rate/4;});
    r.stop();
    auto end=r.status().elapsed;
    waitFor([&]{return r.finished();});
    wstring message;
    auto clip=r.collect(message);
    assert(clip && message.empty() && clip->length==end && clip->number==8);
    assert(!FakeSource::live && FakeSource::started==4);
    std::vector<int16_t> data(end*2);
    assert(clip->read(0,data.data(),DWORD(end)));
    for (Frame i=0;i<end;++i) {
        assert(data[2*i]==6553);
        assert(data[2*i+1]==13107);
    }
    wchar_t name[1024];
    assert(GetFinalPathNameByHandleW(clip->file.value,name,1024,0)>0);
    clip.reset();
    assert(GetFileAttributesW(name)==INVALID_FILE_ATTRIBUTES);
    std::cout<<"PASS threaded pause, both sources released, one continuous clip, delete on close\n";
}
static void timeTest() {
    RecordingTime c;
    c.reset();
    assert(c.beginSegment(0));
    c.toggle(10*ticks);
    assert(c.get(1000*ticks).elapsed==10*rate);
    c.toggle(1000*ticks);
    assert(c.beginSegment(1000*ticks));
    assert(c.get(1020*ticks).elapsed==30*rate);
    c.stop(1020*ticks);
    assert(c.get(2000*ticks).elapsed==30*rate);
    c.reset();
    c.beginSegment(0);
    for (int i=1; i<=3; ++i) {
        auto sec = (7200*i - 600)*ticks;
        assert(!c.extend(sec-ticks));
        assert(c.get(sec).canExtend());
        assert(c.extend(sec));
        assert(!c.extend(sec));
        assert(c.get(sec).elapsed==frames(sec));
        assert(c.get(sec).limit==RecordingTime::interval*(i+1));
    }
    assert(c.get(28800*ticks).atLimit() && !c.extend(28800*ticks));
    c.reset();
    c.beginSegment(0);
    c.toggle(6600*ticks);
    assert(c.get(7500*ticks).canExtend());
    c.toggle(7500*ticks);
    c.beginSegment(7500*ticks);
    assert(c.get(8200*ticks).state==RecordingTime::Stopped);
    assert(c.get(8200*ticks).elapsed==7200LL*rate);
    std::cout << "PASS pause, resume, stop, 110/120 min, repeat extensions, exact cap\n";
}

static void soundTest() {
    Timeline t;
    Input loop,mic;
    loop.setup({44100,2,32,0,true});
    mic.setup({16000,1,16,0,false});
    Clip clip(1);
    auto write = [&](const int16_t* s,int n){ clip.append(s,n); };
    for (int k=0;k<300;++k) {
        std::array<float,882> left{};
        std::array<int16_t,160> voice{};
        for (int i=0;i<441;++i) left[2*i] = float(.3*std::sin(2*3.141592653589793*440*(441*k+i)/44100));
        for (int i=0;i<160;++i) voice[i]=int16_t(8000*std::sin(2*3.141592653589793*700*(160*k+i)/16000));
        if ((k>=25 && k<130) || (k>=200 && k<240))
            loop.push(t,reinterpret_cast<uint8_t*>(left.data()),441,k*480);
        if (k>=80 && k<175)
            mic.pushMic(t,k<170 ? reinterpret_cast<uint8_t*>(voice.data()) : nullptr,
                        160,k*480,(k-80)*160,false,false,k*480);
        t.flush(k*480-9600,write);
    }
    loop.finish(t); mic.finish(t);
    t.flush(3*rate,write);
    assert(clip.length==3*rate);
    std::vector<int16_t> data(6*rate);
    assert(clip.read(0,data.data(),3*rate));
    for (int i=0;i<3*rate;++i) {
        if ((i%480)<80 || (i%480)>400) continue;
        int k=i/480;
        double m = k>=80 && k<170 ? 8000*std::sin(2*3.141592653589793*700*i/rate) : 0;
        double l = (k>=25 && k<130) || (k>=200 && k<240) ?
            32767*.3*std::sin(2*3.141592653589793*440*i/rate) : 0;
        if (std::abs(data[2*i] - (m+l)) >=8) std::cerr << "mismatch " << i << " actual " << data[2*i] << " expected " << m+l << " right " << data[2*i+1] << " expected " << m << "\n";
        assert(std::abs(data[2*i] - (m+l)) < 8);
        assert(std::abs(data[2*i+1] - m) < 8);
    }
    auto wav = fs::absolute(L"build/synthetic.wav").wstring();
    assert(clip.save(wav) && clip.save(wav));
    assert(fs::file_size(wav)==44+3*rate*4);
    assert(!clip.save(fs::absolute(L"build/missing-dir/test.wav").wstring()));
    assert(clip.read(0,data.data(),3*rate));
    std::cout << "PASS 44.1 kHz stereo float + 16 kHz mono PCM, delays, gaps, silence, WAV, retry\n";
}

// Reconstructed timing, not a device trace. 160 samples of uninterrupted
// 16 kHz mono per packet, but Bluetooth timestamps arrive on an 8 ms grid.
static Frame jitteredTime(int k) {
    constexpr int offsets[]={0,8,16,24,32,40,56,64,72,88,96,104};
    return (120LL*(k/12)+offsets[k%12])*48;
}

static void micTimingTest() {
    enum Scenario { Regular, Bluetooth, BadMetadata, Missing, Disconnected };
    auto run=[](Scenario scenario) {
        Timeline t;
        Input mic;
        Format format{16000,1,16,0,false};
        mic.setup(format);
        std::vector<int16_t> pcm;
        auto write=[&](const int16_t* p,int n) { pcm.insert(pcm.end(),p,p+2*n); };
        for (int k=0;k<345;++k) {
            std::array<int16_t,160> data;
            for (int i=0;i<160;++i)
                data[i]=int16_t(std::lround(7500*std::sin(2*3.141592653589793*500*(160*k+i)/16000+.37)));
            const auto* p=reinterpret_cast<const uint8_t*>(data.data());
            Frame arrival=k*480, at=scenario==Bluetooth ? jitteredTime(k) : arrival;
            uint64_t pos=k*160;
            bool flag=false, estimated=false;
            if (scenario==BadMetadata) {
                if (k==0 || k==13) { estimated=true; at=0; pos=UINT64_MAX; }
                if (k==23) pos-=160;                    // repeated counter, new audio
                if (k==31) at-=480;                     // repeated QPC, new audio
                if (k==37) pos+=16000;                  // corrupt forward leap
                if (k==38) pos=UINT64_MAX;
                if (k>=42 && k<55) pos=0;               // stuck counter
                if (k>=55) pos=(k-55)*160;              // reset to a new origin
                if (k==55 || k==120) flag=true;
                if (k>=180 && k<240) estimated=true;
            }
            if (scenario==Missing) {
                if (k>=100 && k<103) continue;          // unflagged loss
                if (k==170) continue;                   // flagged loss
                if (k==171) flag=true;
                if (k>=220 && k<225) p=nullptr;         // actual SILENT packets
                if (k>=260 && k<262) continue;
                if (k==262) { estimated=flag=true; at=0; } // flagged loss, no QPC
            }
            if (scenario==Disconnected) {
                if (k==80) mic.finish(t);               // microphone switched off
                if (k>=80 && k<150) continue;
                if (k==150) mic.setup(format);
                if (k>=150) pos=(k-150)*160;
                if (k>=270 && k<277) continue;
                if (k>=277) pos=(k-277)*160;            // dropout plus counter reset
                if (k==277) flag=true;
            }
            mic.pushMic(t,p,160,at,pos,flag,estimated,arrival);
            if (scenario==BadMetadata && k==17)
                mic.pushMic(t,p,160,at,pos,false,false,arrival+1); // same packet twice
            t.flush(arrival+480-rate/5,write);
        }
        mic.finish(t);
        t.flush(345*480,write);
        assert(pcm.size()==345*480*2);
        return pcm;
    };
    const auto regular=run(Regular);
    assert(run(Bluetooth)==regular);
    assert(run(BadMetadata)==regular);
    const auto missing=run(Missing), switched=run(Disconnected);
    for (int k=0;k<345;++k) {
        bool lost=(k>=100 && k<103) || k==170 || (k>=220 && k<225) || (k>=260 && k<262);
        bool off=(k>=80 && k<150) || (k>=270 && k<277);
        // Ignore the finite impulse response at the true silence boundaries.
        for (int i=60;i<420;++i) {
            int j=2*(480*k+i);
            assert(missing[j]==(lost?0:regular[j]));
            assert(switched[j]==(off?0:regular[j]));
        }
    }
    std::cout<<"PASS microphone jitter identical to regular PCM, replay, bad clocks, gaps, mute and reopen\n";
}

static void micDriftTest(double skew, bool noQpc=false) {
    // 90 s of native samples with one level marker per device second.
    // Compare actual output transitions with the reference (system) clock.
    Input mic;
    mic.setup({16000,1,16,0,false});
    Timeline t;
    Frame out=0;
    int markers=0;
    bool high=false;
    double worst=0, last=0;
    auto write=[&](const int16_t* data,int n) {
        for (int i=0;i<n;++i,++out) {
            assert(data[i*2]>1500); // no hole within this continuous signal
            bool raised=data[i*2]>9000;
            if (raised && !high) {
                last=out-markers*double(rate)*(1+skew);
                worst=std::max(worst,std::abs(last));
                ++markers;
            }
            high=raised;
        }
    };
    for (int k=0;k<9000;++k) {
        std::array<int16_t,160> data;
        data.fill(k%100?5000:13000);
        Frame drift=Frame(std::llround(k*480*skew));
        Frame arrival=k*480+drift;
        mic.pushMic(t,reinterpret_cast<const uint8_t*>(data.data()),160,
                    noQpc ? 0 : jitteredTime(k)+drift,k*160,false,noQpc,arrival);
        t.flush(arrival-rate/5,write);
    }
    mic.finish(t);
    t.flush(Frame(std::llround(89.5*rate*(1+skew))),write);
    std::cout<<(noQpc?"No QPC, drift ":"Drift ")<<skew*1e6<<" ppm: "<<markers<<" markers, worst "<<worst/48
             <<" ms, final "<<last/48<<" ms\n";
    assert(markers==90 && worst<rate*.0025);
}

static void extraTest() {
    Format f{96000,1,24,0,false};
    const uint8_t neg[]={0,0,128};
    assert(f.read(neg).r==-1);
    Timeline t;
    Input a,b;
    a.setup({96000,1,32,0,true});
    b.setup({48000,1,32,0,true});
    std::vector<float> samples(960,.9f);
    const uint8_t* p = reinterpret_cast<uint8_t*>(samples.data());
    a.push(t,p,960,0);
    b.push(t,p,480,0);
    a.finish(t); b.finish(t);
    t.flush(480,[](const int16_t* data,int n){
        for (int i=30;i<n-30;++i) assert(data[2*i]>32000);
    });
    std::cout << "PASS 24-bit PCM, 96 kHz conversion, peak protection\n";
}

static void longFile() {
    auto bytes = [](Frame n){
        std::vector<uint8_t> buf;
        writeHeader(n,[&](const void* src,DWORD size){
            const auto* p = static_cast<const uint8_t*>(src);
            buf.assign(p,p+size);
            return true;
        });
        return buf;
    };
    assert(bytes(maxFrames).size()==44);
    assert(bytes(maxFrames+1).size()==80);
    const Frame n = RecordingTime::interval*4;
    auto buf = bytes(n);
    assert(!memcmp(buf.data(),"RF64",4) && !memcmp(buf.data()+12,"ds64",4));
    LargeWaveHeader header;
    memcpy(&header,buf.data(),80);
    assert(header.sampleCount==uint64_t(n) && header.riffSize==uint64_t(4*n+72));
    assert(header.dataSize==uint64_t(4*n));
    std::cout << "PASS RIFF boundary and RF64 8 h header, bytes = " << header.dataSize << "\n";
    // Sparse test file exercises real 64-bit seeking, without filling the disk.
    auto file=fs::absolute(L"build/sparse-rf64.wav");
    FileHandle large;
    large.value=CreateFileW(file.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    assert(large.value!=INVALID_HANDLE_VALUE);
    DWORD nbytes=0;
    if (!DeviceIoControl(large.value,FSCTL_SET_SPARSE,nullptr,0,nullptr,0,&nbytes,nullptr)) {
        large.close();
        fs::remove(file);
        std::cout<<"SKIP filesystem lacks sparse files\n";
        return;
    }
    assert(WriteFile(large.value,buf.data(),DWORD(buf.size()),&nbytes,nullptr));
    LARGE_INTEGER pos;
    pos.QuadPart=4*n+80;
    assert(SetFilePointerEx(large.value,pos,nullptr,FILE_BEGIN) && SetEndOfFile(large.value));
    large.close();
    assert(fs::file_size(file)==uint64_t(4*n+80));
    std::cout<<"PASS sparse RF64 seek past 4 GiB\n";
}

int main() {
    timeTest();
    workerTest();
    soundTest();
    micTimingTest();
    micDriftTest(.0005);
    micDriftTest(-.0005);
    micDriftTest(.0005,true);
    extraTest();
    longFile();
    return 0;
}
