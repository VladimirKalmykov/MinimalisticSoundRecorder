#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>

namespace audio {
using Frame = int64_t;
constexpr int rate = 48000;
constexpr int64_t ticks = 10000000; // WASAPI QPC positions, 100 ns
inline Frame frames(int64_t interval) {
    return static_cast<Frame>(std::llround(interval * (double(rate) / ticks)));
}
constexpr Frame maxFrames = (0xffffffffLL - 36) / 4; // Standard RIFF, 16-bit stereo

struct Stereo {
    float l = 0, r = 0;
    Stereo operator+(Stereo b) const { return {l + b.l, r + b.r}; }
    Stereo operator*(float w) const { return {l * w, r * w}; }
};

struct Format {
    unsigned hz = rate, channels = 2, bits = 32, mask = 0;
    bool floating = true;

    float decode(const uint8_t* p) const {
        if (floating) {
            float f;
            std::memcpy(&f, p, 4);
            return std::isfinite(f) ? std::clamp(f, -8.f, 8.f) : 0;
        }
        if (bits == 8) return (*p - 128) / 128.f;
        int32_t v = 0;
        // WAVEFORMATEXTENSIBLE stores valid bits left-aligned in the container.
        std::memcpy(reinterpret_cast<uint8_t*>(&v) + 4 - bits/8, p, bits/8);
        return v / 2147483648.f;
    }

    Stereo read(const uint8_t* p) const {
        if (channels == 1) { float s = decode(p); return {s, s}; }
        if (channels == 2) return {decode(p), decode(p + bits/8)};
        Stereo sum;
        unsigned spots = mask;
        for (unsigned c = 0; c < channels; ++c) {
            unsigned speaker = spots ? spots & (0u - spots) : (1u << c);
            spots &= spots - 1;
            float s = decode(p + c * (bits/8));
            // WAVEFORMATEXTENSIBLE speaker order. Fold centre and surrounds at -3 dB.
            switch (speaker) {
            case 1: sum.l += s; break;
            case 2: sum.r += s; break;
            case 8: break; // LFE
            case 16: case 64: case 512: case 4096: case 32768: sum.l += .707107f*s; break;
            case 32: case 128: case 1024: case 16384: case 131072: sum.r += .707107f*s; break;
            default: sum.l += .707107f*s; sum.r += .707107f*s;
            }
        }
        return sum;
    }
};

// Sources deposit frames on the same monotonic timeline. Missing packets, including
// completely idle loopback intervals, require no input callbacks to advance time.
class Timeline {
    std::deque<Stereo> pending;
    Frame cursor = 0;
public:
    Frame written() const { return cursor; }
    void put(Frame at, Stereo s) {
        if (at < cursor || at - cursor > rate * 6) return;
        auto offset = static_cast<size_t>(at - cursor);
        if (offset >= pending.size()) pending.resize(offset+1);
        pending[offset] = pending[offset] + s;
    }

    template<class Output> void flush(Frame until, Output&& write) {
        std::array<int16_t, 4096> block;
        auto pcm = [](float v) {
            // Preserve quiet material and compress only peaks near full scale.
            float a = std::abs(v);
            if (a > .94f) v = std::copysign(1.f - .0036f / (a - .88f), v);
            return static_cast<int16_t>(std::lround(v * 32767.f));
        };
        while (cursor < until) {
            int n = static_cast<int>(std::min<Frame>(until-cursor, block.size()/2));
            for (int i=0; i<n; ++i) {
                Stereo s;
                if (!pending.empty()) {
                    s = pending.front();
                    pending.pop_front();
                }
                block[2*i] = pcm(s.l);
                block[2*i+1] = pcm(s.r);
            }
            write(block.data(), n);
            cursor += n;
        }
    }
};

// Capture endpoints stream continuously. The device counts native samples, but
// QPC may advance in coarse bursts (Bluetooth hands-free, for example).
// All time arguments below are in output frames, except the device counter.
class MicrophoneClock {
    bool started = false, haveCounter = false, haveCandidate = false;
    uint64_t next = 0, candidate = 0;
    Frame previousStamp = 0, previousArrival = 0;
    unsigned previousCount = 0;

    // Estimate phase over half a second. Keep the first window's average
    // timestamp bias (first packet need not be at the centre of a jitter cycle).
    double window = 0, arrivals = 0, weight = 0, total = 0;
    double bias = 0, correction = 0;
    bool calibrated = false;

    void track(double phase, double late, double duration, bool estimated) {
        // Prefer hardware timestamps. If there are none for an entire window,
        // use averaged delivery times rather than hold a stale rate indefinitely.
        arrivals += std::clamp(late, -rate*.025, rate*.025) * duration;
        window += duration;
        if (!estimated) {
            total += std::clamp(phase, -rate*.025, rate*.025) * duration;
            weight += duration;
        }
        if (window < rate*.5) return;
        double mean = weight ? total/weight : arrivals/window;
        total = weight = window = arrivals = 0;
        if (!calibrated) {
            bias = std::clamp(mean, -rate*.012, rate*.012);
            calibrated = true;
        }
        // A two-second phase servo, capped at 2000 ppm. The dead band filters
        // residual sampling noise, not packet placement or lost-frame detection.
        double err = mean - bias;
        correction = std::abs(err) < rate*.0004 ? 0 : std::clamp(err/(2*rate), -.002, .002);
    }
public:
    struct Plan { bool duplicate; Frame gap; double adjust; };

    Plan observe(unsigned hz, unsigned count, uint64_t device, Frame at,
                 Frame arrival, double expected, bool discontinuity, bool estimated) {
        const double scale = double(rate)/hz;
        const double duration = count*scale;
        const double phase = at-expected;
        const double late = arrival-expected;
        const bool validPosition = device <= uint64_t(INT64_MAX);
        const bool usable = !estimated && validPosition;
        const bool aligned = usable && haveCounter && device==next;
        // Do not lose fresh samples when a driver sticks at position zero or
        // repeats a timestamp. A replay must repeat both coordinates, immediately.
        if (usable && haveCounter && !discontinuity && count==previousCount &&
            device+count==next && at==previousStamp && arrival-previousArrival<duration*.5)
            return {true,0,0};

        Frame gap = 0;
        if (started) {
            // Only believe a forward jump when it fits the time observations.
            // Subtraction is unsigned and bounded before converting to frames.
            if (validPosition && haveCounter && device>next && device-next<=uint64_t(hz)*6) {
                double missing = (device-next)*scale;
                bool supported = estimated
                    ? discontinuity && late>=missing*.5 && std::abs(late-missing)<=rate*.015
                    : std::abs(phase-missing)<=rate*.015 &&
                      (discontinuity || phase>=missing*.5 || late>=missing);
                if (supported)
                    gap = Frame(std::llround(missing));
            }
            // A reset/flag can destroy the device delta. Require independent
            // wall-clock evidence before inserting silence based on QPC alone.
            // With intact positions only a sustained outage warrants a new anchor.
            const double threshold = (discontinuity || !aligned) ? rate*.008 : rate*.050;
            if (!gap && !estimated && phase>=threshold && late>=threshold &&
                phase<=late+rate*.015)
                gap = Frame(std::llround(phase));
            if (!gap && estimated && late >= (discontinuity ? rate*.050 : rate*.200))
                gap = Frame(std::llround(late));
        }

        // Advance the predicted counter even for a corrupt packet. Accept a
        // reset to another origin after two consecutive positions agree.
        if (usable && (!haveCounter || aligned || gap || (haveCandidate && device==candidate))) {
            next = device+count;
            haveCounter = true;
            haveCandidate = false;
        } else {
            if (gap) haveCounter = false;
            if (haveCounter) next += count;
            haveCandidate = usable;
            if (usable) candidate = device+count;
        }
        previousStamp = at;
        previousCount = usable ? count : 0;
        previousArrival = arrival;
        started = true;
        if (gap) weight = total = window = arrivals = 0;
        track(phase-gap,late-gap,duration,estimated);
        return {false,gap,correction};
    }
};

// Streaming polyphase windowed sinc. Lookahead crosses packet boundaries, but
// never a gap. Each endpoint has its own clock and filter state.
class Input {
    static constexpr int wing = 16, phases = 256;
    using Kernel = std::array<float, 2*wing>;
    std::vector<Kernel> table;
    std::vector<Stereo> samples;
    Format fmt;
    Frame index = 0;
    double position = 0, step = 1;
    bool active = false;
    MicrophoneClock mic;

    void render(Timeline& dst, bool tail) {
        int end = static_cast<int>(samples.size());
        if (tail) samples.resize(end + wing);
        else end -= wing;
        while (position < end) {
            int base = static_cast<int>(position);
            double phase = (position-base)*phases;
            int slot = static_cast<int>(phase);
            float mix = float(phase-slot);
            auto& k = table[slot];
            auto& next = table[slot+1];
            Stereo s;
            if (step == 1. && position == base) s = samples[base];
            else for (int i=0; i<2*wing; ++i)
                s = s + samples[base-wing+1+i] * (k[i]+mix*(next[i]-k[i]));
            dst.put(index++, s);
            position += step;
        }
        if (!tail) {
            int used = static_cast<int>(position) - wing;
            if (used > 0) {
                samples.erase(samples.begin(), samples.begin()+used);
                position -= used;
            }
        }
    }
    double nextFrame() const {
        return index + (samples.size() - position) / (double(fmt.hz)/rate);
    }
    void begin(Frame at) {
        active = true;
        index = at;
        samples.assign(wing, {});
        position = wing;
        step = double(fmt.hz)/rate;
    }
    void append(Timeline& dst, const uint8_t* bytes, unsigned count) {
        auto stride = fmt.channels * (fmt.bits/8);
        if (bytes) for (unsigned i=0; i<count; ++i)
            samples.push_back(fmt.read(bytes + i*stride));
        else samples.resize(samples.size()+count);
        render(dst, false);
    }
public:
    void setup(Format f) {
        fmt = f;
        active = false;
        mic = {};
        table.resize(phases+1);
        const double cutoff = std::min(1., double(rate)/f.hz);
        constexpr double pi = 3.141592653589793;
        for (int phase=0; phase<=phases; ++phase) {
            double sum = 0;
            for (int i=0; i<2*wing; ++i) {
                double x = (i-wing+1) - double(phase)/phases;
                double a = pi*x*cutoff;
                double w = .42 + .5*std::cos(pi*x/wing) + .08*std::cos(2*pi*x/wing);
                double v = w * (a == 0 ? 1 : std::sin(a)/a);
                table[phase][i] = float(v);
                sum += v;
            }
            for (auto& k:table[phase]) k /= float(sum);
        }
    }

    void finish(Timeline& dst) {
        if (active) render(dst, true);
        active = false;
        samples.clear();
        mic = {};
    }

    // For microphones, keep one continuous filter and output cursor until a
    // confirmed loss. Never rewind the cursor to a jittery packet timestamp.
    void pushMic(Timeline& dst, const uint8_t* bytes, unsigned count, Frame at,
                 uint64_t device, bool discontinuity, bool estimated, Frame arrival) {
        if (!count) return;
        if (!active) begin(estimated ? arrival : at);
        const double expected = nextFrame();
        auto plan = mic.observe(fmt.hz,count,device,at,arrival,expected,discontinuity,estimated);
        if (plan.duplicate) return;
        if (plan.gap) {
            render(dst,true);
            begin(std::max(index,Frame(std::llround(expected))+plan.gap));
        }
        const double nominal = double(fmt.hz)/rate;
        const double alpha = 1.-std::exp(-double(count)/(.25*fmt.hz));
        step += alpha*(nominal*(1.-plan.adjust)-step);
        append(dst,bytes,count);
    }

    // Loopback may produce no packets at all during idle intervals.
    // 'at' is the first sample in output frames, relative to the record click.
    // Null bytes are an explicit silent packet. Timestamps that a driver flags
    // unreliable may be estimated from arrival time on the first packet.
    void push(Timeline& dst, const uint8_t* bytes, unsigned count, Frame at,
              bool discontinuity=false, bool estimated=false) {
        if (!count) return;
        const double nominal = double(fmt.hz) / rate;
        double error = at - nextFrame();
        if (active && (discontinuity || std::abs(error) > (estimated ? 2400 : 120))) finish(dst);
        if (!active) {
            begin(at);
        } else if (!estimated) {
            // Correct small clock drift gradually instead of inserting clicks.
            double adjust = std::abs(error)<2 ? 0 : std::clamp(error / rate, -.001, .001);
            step = .97*step + .03*nominal*(1-adjust);
        }
        append(dst,bytes,count);
    }
};
} // namespace audio
