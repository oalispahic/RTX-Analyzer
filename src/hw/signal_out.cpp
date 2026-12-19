/*
 * RTX Analyzer - signal builder player (see signal.h).
 *
 * SPDX-License-Identifier: MIT
 */

#include "signal_out.h"

#include "gpio.h"
#include "timing.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <sstream>
#include <thread>

#if !USE_DESKTOP
#include <pthread.h>
#include <sched.h>
#endif

namespace hw {

namespace {
constexpr const char* kOwner = "sig";  // pin map roles show 5 letters
constexpr uint64_t kUs = 1000ULL;
}  // namespace

const char* signal_kind_name(SignalKind kind) {
    switch (kind) {
        case SignalKind::High: return "HIGH";
        case SignalKind::Low: return "LOW";
        case SignalKind::Pulses: return "PULSES";
        case SignalKind::Clock: return "CLOCK";
    }
    return "?";
}

std::vector<SignalStep> default_signal_steps() {
    SignalStep pulses;
    pulses.kind = SignalKind::Pulses;
    pulses.count = 2;
    pulses.us = 25000;
    pulses.gap_us = 25000;
    SignalStep pause;
    pause.kind = SignalKind::Low;
    pause.us = 100000;
    SignalStep high;
    high.kind = SignalKind::High;
    high.us = 500000;
    return {pulses, pause, high};
}

void clamp_signal_step(SignalStep& s) {
    s.us = std::clamp(s.us, kSignalMinUs, kSignalMaxUs);
    s.count = std::clamp<uint32_t>(s.count, 1, kSignalMaxCount);
    s.gap_us = std::clamp(s.gap_us, kSignalMinUs, kSignalMaxUs);
    s.hz = std::clamp<uint32_t>(s.hz, 1, kSignalMaxHz);
}

uint64_t signal_step_ns(const SignalStep& s) {
    switch (s.kind) {
        case SignalKind::High:
        case SignalKind::Low:
        case SignalKind::Clock:
            return s.us * kUs;
        case SignalKind::Pulses:
            return s.count * static_cast<uint64_t>(s.us) * kUs +
                   (s.count > 0 ? s.count - 1 : 0) * static_cast<uint64_t>(s.gap_us) * kUs;
    }
    return 0;
}

uint64_t signal_total_ns(const std::vector<SignalStep>& steps) {
    uint64_t total = 0;
    for (const auto& s : steps) {
        total += signal_step_ns(s);
    }
    return total;
}

std::string signal_steps_to_text(const std::vector<SignalStep>& steps) {
    std::ostringstream out;
    for (size_t i = 0; i < steps.size(); ++i) {
        const auto& s = steps[i];
        if (i) {
            out << ';';
        }
        switch (s.kind) {
            case SignalKind::High: out << 'H' << s.us; break;
            case SignalKind::Low: out << 'L' << s.us; break;
            case SignalKind::Pulses: out << 'P' << s.count << ',' << s.us << ',' << s.gap_us; break;
            case SignalKind::Clock: out << 'C' << s.hz << ',' << s.us; break;
        }
    }
    return out.str();
}

std::vector<SignalStep> signal_steps_from_text(const std::string& text) {
    std::vector<SignalStep> steps;
    std::stringstream in(text);
    std::string item;
    while (std::getline(in, item, ';') && steps.size() < kSignalMaxSteps) {
        if (item.empty()) {
            continue;
        }
        std::vector<uint32_t> n;
        std::stringstream fields(item.substr(1));
        std::string f;
        while (std::getline(fields, f, ',')) {
            n.push_back(static_cast<uint32_t>(std::strtoul(f.c_str(), nullptr, 10)));
        }
        SignalStep s;
        switch (item[0]) {
            case 'H':
            case 'L':
                if (n.size() < 1) continue;
                s.kind = item[0] == 'H' ? SignalKind::High : SignalKind::Low;
                s.us = n[0];
                break;
            case 'P':
                if (n.size() < 3) continue;
                s.kind = SignalKind::Pulses;
                s.count = n[0];
                s.us = n[1];
                s.gap_us = n[2];
                break;
            case 'C':
                if (n.size() < 2) continue;
                s.kind = SignalKind::Clock;
                s.hz = n[0];
                s.us = n[1];
                break;
            default:
                continue;
        }
        clamp_signal_step(s);
        steps.push_back(s);
    }
    return steps;
}

std::string human_us(uint64_t us) {
    char buffer[32];
    auto trim = [](double v) {
        char b[24];
        std::snprintf(b, sizeof(b), "%.3g", v);
        return std::string(b);
    };
    if (us >= 60000000ULL && us % 60000000ULL == 0) {
        std::snprintf(buffer, sizeof(buffer), "%llu min", static_cast<unsigned long long>(us / 60000000ULL));
    } else if (us >= 1000000ULL) {
        std::snprintf(buffer, sizeof(buffer), "%s s", trim(us / 1e6).c_str());
    } else if (us >= 1000ULL) {
        std::snprintf(buffer, sizeof(buffer), "%s ms", trim(us / 1e3).c_str());
    } else {
        std::snprintf(buffer, sizeof(buffer), "%llu \xC2\xB5s", static_cast<unsigned long long>(us));
    }
    return buffer;
}

bool parse_duration_us(const std::string& text, uint32_t& us) {
    std::string s;
    for (char c : text) {
        if (c != ' ') {
            s += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
    }
    if (s.empty()) {
        return false;
    }
    char* end = nullptr;
    const double value = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || value < 0) {
        return false;
    }
    const std::string unit(end);
    double scale = 1000.0;  // bare number: ms
    if (unit.empty() || unit == "ms") {
        scale = 1000.0;
    } else if (unit == "us" || unit == "\xC2\xB5s" || unit == "u") {
        scale = 1.0;
    } else if (unit == "s") {
        scale = 1e6;
    } else if (unit == "m" || unit == "min") {
        scale = 60e6;
    } else {
        return false;
    }
    const double result = std::round(value * scale);
    if (result > kSignalMaxUs) {
        us = kSignalMaxUs;
    } else {
        us = std::max<uint32_t>(kSignalMinUs, static_cast<uint32_t>(result));
    }
    return true;
}

struct SignalOut::Impl {
    mutable std::mutex mutex;
    std::thread thread;
    std::atomic<bool> stop{false};
    SignalStatus status;

    void join() {
        stop = true;
        if (thread.joinable()) {
            thread.join();
        }
        stop = false;
        Gpio::instance().release_owner(kOwner);
    }

    static void try_realtime() {
#if !USE_DESKTOP
        sched_param param{};
        param.sched_priority = 50;
        pthread_setschedparam(pthread_self(), SCHED_FIFO, &param);  // needs CAP_SYS_NICE; best effort
#endif
    }

    // Sleeps in slices so a long step still stops promptly. False when stopped.
    bool wait_until(uint64_t t) {
        while (!stop) {
            const uint64_t now = now_ns();
            if (now >= t) {
                return true;
            }
            sleep_until_ns(std::min<uint64_t>(t, now + 50000000ULL));
        }
        return false;
    }

    void play(SignalConfig cfg) {
        try_realtime();
        auto& io = Gpio::instance();
        const int idle = cfg.idle_high ? 1 : 0;
        uint64_t worst = 0;
        auto edge = [&](uint64_t t, int level) {
            if (!wait_until(t)) {
                return false;
            }
            io.write(cfg.gpio, level);
            const uint64_t late = now_ns() - t;
            worst = std::max(worst, late);
            return true;
        };

        uint64_t t = now_ns() + 2000000ULL;  // 2 ms to settle
        {
            std::lock_guard<std::mutex> lock(mutex);
            status.started_ns = t;
        }
        bool ok = true;
        for (uint32_t pass = 0; ok && (cfg.repeat == 0 || pass < cfg.repeat); ++pass) {
            for (size_t i = 0; ok && i < cfg.steps.size(); ++i) {
                const auto& s = cfg.steps[i];
                if (!(ok = wait_until(t))) {
                    break;
                }
                {
                    std::lock_guard<std::mutex> lock(mutex);
                    status.step = static_cast<int>(i);
                    status.pass = pass;
                    status.step_started_ns = t;
                    status.late_ns = worst;
                }
                switch (s.kind) {
                    case SignalKind::High:
                    case SignalKind::Low:
                        ok = edge(t, s.kind == SignalKind::High ? 1 : 0);
                        t += s.us * kUs;
                        break;
                    case SignalKind::Pulses:
                        for (uint32_t k = 0; ok && k < s.count; ++k) {
                            ok = edge(t, 1);
                            t += s.us * kUs;
                            ok = ok && edge(t, 0);
                            if (k + 1 < s.count) {
                                t += s.gap_us * kUs;
                            }
                        }
                        break;
                    case SignalKind::Clock: {
                        const uint64_t end = t + s.us * kUs;
                        const uint64_t period = static_cast<uint64_t>(1e9 / std::max<uint32_t>(1, s.hz));
                        const uint64_t half = std::max<uint64_t>(1, period / 2);
                        while (ok && t + period <= end) {
                            ok = edge(t, 1);
                            t += half;
                            ok = ok && edge(t, 0);
                            t += period - half;
                        }
                        if (ok && t < end) {
                            ok = edge(t, 0);
                        }
                        t = end;
                        break;
                    }
                }
            }
        }
        if (ok && wait_until(t)) {
            io.write(cfg.gpio, idle);
        }
        std::lock_guard<std::mutex> lock(mutex);
        status.late_ns = worst;
        status.running = false;
        status.holding = !stop;
        status.step = -1;
    }
};

SignalOut& SignalOut::instance() {
    static SignalOut out;
    return out;
}

SignalOut::~SignalOut() {
    if (impl_) {
        impl_->join();
        delete impl_;
    }
}

SignalOut::Impl* SignalOut::impl() {
    if (!impl_) {
        impl_ = new Impl;
    }
    return impl_;
}

bool SignalOut::start(const SignalConfig& config, std::string& error) {
    auto* d = impl();
    stop();
    SignalConfig c = config;
    for (auto& s : c.steps) {
        clamp_signal_step(s);
    }
    if (c.steps.empty()) {
        error = "add a step first";
        return false;
    }
    if (signal_total_ns(c.steps) == 0) {
        error = "the sequence has no length";
        return false;
    }
    LineConfig line;
    line.direction = Direction::Output;
    line.initial = c.idle_high ? 1 : 0;
    if (!Gpio::instance().claim(c.gpio, line, kOwner, error)) {
        std::lock_guard<std::mutex> lock(d->mutex);
        d->status = SignalStatus{};
        d->status.config = c;
        d->status.error = error;
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(d->mutex);
        d->status = SignalStatus{};
        d->status.config = c;
        d->status.running = true;
    }
    d->thread = std::thread([d, c] { d->play(c); });
    error.clear();
    return true;
}

void SignalOut::stop() {
    if (!impl_) {
        return;
    }
    impl_->join();
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->status.running = false;
    impl_->status.holding = false;
    impl_->status.step = -1;
}

bool SignalOut::active() const {
    if (!impl_) {
        return false;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->status.running || impl_->status.holding;
}

bool SignalOut::running() const {
    if (!impl_) {
        return false;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->status.running;
}

SignalStatus SignalOut::status() const {
    if (!impl_) {
        return {};
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->status;
}

}  // namespace hw
