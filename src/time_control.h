#pragma once

#include "mix.h"
#include <mutex>

class RecordingTime {
public:
    using Frame = audio::Frame;
    static constexpr Frame interval = 120LL * 60 * audio::rate;
    static constexpr Frame warning = 10LL * 60 * audio::rate;
    enum State { Preparing, Running, Paused, Stopped };
    struct Status {
        State state = Stopped;
        Frame elapsed = 0, limit = interval;
        bool atLimit() const { return elapsed >= limit; }
        bool canExtend() const {
            return state != Stopped && limit-elapsed <= warning && !atLimit();
        }
    };
private:
    std::mutex mutex;
    Status base;
    int64_t start = 0;
    Status sample(int64_t now) const {
        Status s = base;
        if (s.state == Running)
            s.elapsed = std::min(s.limit,s.elapsed+audio::frames(std::max<int64_t>(0,now-start)));
        if (s.atLimit()) s.state = Stopped;
        return s;
    }
public:
    Status get(int64_t now) {
        std::lock_guard<std::mutex> lock(mutex);
        return sample(now);
    }
    void reset() {
        std::lock_guard<std::mutex> lock(mutex);
        base = {Preparing,0,interval};
    }
    bool beginSegment(int64_t now) {
        std::lock_guard<std::mutex> lock(mutex);
        if (base.state != Preparing) return false;
        start = now;
        base.state = Running;
        return true;
    }
    void toggle(int64_t now) {
        std::lock_guard<std::mutex> lock(mutex);
        auto s = sample(now);
        if (s.state == Running) {
            base = s;
            base.state = Paused;
        } else if (s.state == Paused) base.state = Preparing;
    }
    bool extend(int64_t now) {
        std::lock_guard<std::mutex> lock(mutex);
        if (!sample(now).canExtend()) return false;
        base.limit += interval;
        return true;
    }
    void stop(int64_t now) {
        std::lock_guard<std::mutex> lock(mutex);
        base = sample(now);
        base.state = Stopped;
    }
};
