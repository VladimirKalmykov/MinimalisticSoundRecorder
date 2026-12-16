#pragma once

#include "mix.h"
#include <windows.h>
#include <mmsystem.h>
#include <string>
#include <memory>
#include <mutex>
#include <stdexcept>

using std::wstring;
using audio::Frame;

struct FileHandle {
    HANDLE value = INVALID_HANDLE_VALUE;
    FileHandle() = default;
    FileHandle(const FileHandle&) = delete;
    ~FileHandle() { close(); }
    void close() {
        if (value != INVALID_HANDLE_VALUE) CloseHandle(value);
        value = INVALID_HANDLE_VALUE;
    }
};

inline wstring uniqueName() {
    GUID id{};
    wchar_t name[48];
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, name, 48))
        throw std::runtime_error("guid");
    return wstring(L"SSR-") + name + L".tmp";
}

struct WaveHeader {
    char riff[4] = {'R','I','F','F'};
    DWORD length = 36;
    char wave[8] = {'W','A','V','E','f','m','t',' '};
    DWORD formatSize = 16;
    WORD pcm = 1, channels = 2;
    DWORD hz = audio::rate, bytesPerSec = audio::rate * 4;
    WORD alignment = 4, bits = 16;
    char data[4] = {'d','a','t','a'};
    DWORD bytes = 0;
};
static_assert(sizeof(WaveHeader) == 44);

// RF64 keeps the same .wav extension and stereo PCM layout. ds64 holds the
// lengths that do not fit in RIFF's 32-bit fields, including the sample count.
#pragma pack(push,1)
struct LargeWaveHeader {
    char magic[4] = {'R','F','6','4'};
    DWORD size = 0xffffffff;
    char wave[8] = {'W','A','V','E','d','s','6','4'};
    DWORD chunkSize = 28;
    uint64_t riffSize, dataSize, sampleCount;
    DWORD tableLength = 0;
    char format[4] = {'f','m','t',' '};
    DWORD formatSize = 16;
    WORD pcm = 1, channels = 2;
    DWORD hz = audio::rate, bytesPerSec = audio::rate * 4;
    WORD alignment = 4, bits = 16;
    char data[4] = {'d','a','t','a'};
    DWORD bytes = 0xffffffff;
};
#pragma pack(pop)
static_assert(sizeof(LargeWaveHeader) == 80);

template<class Writer> bool writeHeader(Frame length, Writer&& write) {
    if (length > audio::maxFrames) {
        LargeWaveHeader h;
        h.sampleCount = length;
        h.dataSize = length*4;
        h.riffSize = h.dataSize + sizeof(h)-8;
        return write(&h,sizeof(h));
    }
    WaveHeader h;
    h.bytes = DWORD(length*4);
    h.length += h.bytes;
    return write(&h,sizeof(h));
}

struct Clip {
    FileHandle file;
    std::mutex io;
    Frame length = 0;
    SYSTEMTIME created{};
    int number;
    wstring path;
    std::vector<float> envelope;
    unsigned window = 480, inWindow = 0;

    explicit Clip(int num): number(num) {
        GetLocalTime(&created);
        wchar_t dir[MAX_PATH+1];
        DWORD n = GetTempPathW(MAX_PATH+1,dir);
        if (!n || n > MAX_PATH) throw std::runtime_error("temp path");
        wstring name = wstring(dir) + uniqueName();
        file.value = CreateFileW(name.c_str(), GENERIC_READ|GENERIC_WRITE, 0, nullptr,
            CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY|FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (file.value == INVALID_HANDLE_VALUE) throw std::runtime_error("temp file");
        envelope.reserve(4096);
    }

    float append(const int16_t* samples, unsigned count) {
        DWORD bytes = 0;
        if (!WriteFile(file.value, samples, count*4, &bytes, nullptr) || bytes != count*4)
            throw std::runtime_error("disk full");
        length += count;
        float peak = 0;
        for (unsigned i=0; i<count; ++i) {
            if (!inWindow) {
                if (envelope.size() >= 4096) {
                    for (int j=0; j<2048; ++j)
                        envelope[j] = std::max(envelope[j*2], envelope[j*2+1]);
                    envelope.resize(2048);
                    window *= 2;
                }
                envelope.push_back(0);
            }
            float v = std::max(std::abs(int(samples[2*i])),std::abs(int(samples[2*i+1]))) / 32768.f;
            envelope.back() = std::max(v, envelope.back());
            peak = std::max(peak, v);
            if (++inWindow == window) inWindow = 0;
        }
        return peak;
    }

    wstring suggested() const {
        if (!path.empty()) return path.substr(path.find_last_of(L'\\')+1);
        wchar_t name[100];
        swprintf_s(name,L"Запись %04u-%02u-%02u %02u-%02u-%02u.wav",
            created.wYear, created.wMonth, created.wDay, created.wHour, created.wMinute, created.wSecond);
        return name;
    }

    bool read(Frame start, void* buffer, DWORD count) {
        std::lock_guard<std::mutex> lock(io);
        LARGE_INTEGER pos;
        pos.QuadPart = start * 4;
        DWORD got = 0;
        return SetFilePointerEx(file.value,pos,nullptr,FILE_BEGIN) &&
            ReadFile(file.value, buffer,count*4,&got,nullptr) && got == count*4;
    }

    bool save(const wstring& destination) {
        if (destination.empty()) return false;
        // Write beside the destination. Commit only a complete file, so a failed
        // overwrite or an interrupted save cannot truncate the user's old WAV.
        auto dir = destination.substr(0, destination.find_last_of(L'\\') + 1);
        auto temp = dir + uniqueName();
        FileHandle out;
        std::vector<uint8_t> block(1024*1024);
        out.value = CreateFileW(temp.c_str(), GENERIC_WRITE | DELETE, 0, nullptr,
            CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (out.value == INVALID_HANDLE_VALUE) return false;
        FILE_DISPOSITION_INFO discard{TRUE};
        if (!SetFileInformationByHandle(out.value,FileDispositionInfo,&discard,sizeof(discard))) {
            out.close();
            DeleteFileW(temp.c_str());
            return false;
        }
        auto write = [&](const void* bytes, DWORD size) {
            DWORD n = 0;
            return WriteFile(out.value,bytes,size,&n,nullptr) && n==size;
        };
        if (!writeHeader(length,write)) return false;
        for (Frame at=0; at<length; ) {
            DWORD n = DWORD(std::min<Frame>(length-at, block.size()/4));
            if (!read(at,block.data(),n) || !write(block.data(),n*4)) return false;
            at += n;
        }
        if (!FlushFileBuffers(out.value)) return false;
        FILE_DISPOSITION_INFO keep{FALSE};
        if (!SetFileInformationByHandle(out.value,FileDispositionInfo,&keep,sizeof(keep))) return false;
        out.close();
        if (MoveFileExW(temp.c_str(),destination.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
            return true;
        DeleteFileW(temp.c_str());
        return false;
    }
};
using ClipPtr = std::shared_ptr<Clip>;

class Player {
    static constexpr unsigned batch = 4800;
    struct Chunk {
        WAVEHDR header{};
        std::array<int16_t, batch*2> pcm;
    };
    std::array<Chunk,4> chunks{};
    HWAVEOUT out{};
    Frame queued = 0;
public:
    ClipPtr clip;
    ~Player() { stop(); }
    void stop() {
        if (out) {
            waveOutReset(out);
            for (auto& c:chunks) if (c.header.dwFlags & WHDR_PREPARED)
                waveOutUnprepareHeader(out,&c.header,sizeof(WAVEHDR));
            waveOutClose(out);
        }
        out = nullptr;
        clip.reset();
        queued = 0;
    }
    bool play(const ClipPtr& source) {
        stop();
        WAVEFORMATEX format{WAVE_FORMAT_PCM,2,audio::rate,audio::rate*4,4,16,0};
        if (waveOutOpen(&out,WAVE_MAPPER,&format,0,0,CALLBACK_NULL)) {
            out = nullptr;
            return false;
        }
        clip = source;
        for (auto& c:chunks) {
            c.header = {};
            c.header.lpData = reinterpret_cast<char*>(c.pcm.data());
            c.header.dwBufferLength = batch*4;
            if (waveOutPrepareHeader(out,&c.header,sizeof(WAVEHDR))) { stop(); return false; }
        }
        return pump();
    }
    bool pump() {
        if (!out) return true;
        bool busy = false;
        for (auto& c:chunks) {
            auto& h = c.header;
            if (h.dwFlags & WHDR_INQUEUE) { busy = true; continue; }
            if (queued >= clip->length) continue;
            DWORD n = DWORD(std::min<Frame>(batch, clip->length-queued));
            h.dwBufferLength = n*4;
            if (!clip->read(queued,c.pcm.data(),n) || waveOutWrite(out,&h,sizeof(h))) {
                stop();
                return false;
            }
            queued += n;
            busy = true;
        }
        if (!busy) stop();
        return true;
    }
    double progress() const {
        MMTIME time{};
        time.wType = TIME_SAMPLES;
        if (out && clip->length && !waveOutGetPosition(out,&time,sizeof(time)) && time.wType==TIME_SAMPLES)
            return double(time.u.sample)/clip->length;
        return 0;
    }
};
