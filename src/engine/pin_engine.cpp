/*
 * RTX Analyzer - custom GPIO behaviours.
 *
 * SPDX-License-Identifier: MIT
 */

#include "pin_engine.h"

#include "live_hub.h"

#include "timing.h"

#include <algorithm>

namespace engine {

namespace {
constexpr uint64_t kMs = 1000000ULL;
constexpr uint64_t kPollNs = 1 * kMs;
constexpr const char* kOwner = "pin";
constexpr const char* kWatchOwner = "pin-watch";
} // namespace

const char* behaviour_name(Behaviour behaviour) {
    switch (behaviour) {
        case Behaviour::Free: return "FREE";
        case Behaviour::Input: return "INPUT";
        case Behaviour::Steady: return "STEADY";
        case Behaviour::Blink: return "BLINK";
        case Behaviour::Pwm: return "PWM";
        case Behaviour::Pulse: return "PULSE";
        case Behaviour::Follow: return "FOLLOW";
        case Behaviour::OnEdge: return "ON EDGE";
    }
    return "?";
}

const char* behaviour_title(Behaviour behaviour) {
    switch (behaviour) {
        case Behaviour::Free: return "Free - pin released";
        case Behaviour::Input: return "Input - watch level & edges";
        case Behaviour::Steady: return "Steady - hold one level";
        case Behaviour::Blink: return "Blink - toggle on a timer";
        case Behaviour::Pwm: return "PWM - fast pulses, set duty";
        case Behaviour::Pulse: return "Pulse - one shot, then rest";
        case Behaviour::Follow: return "Follow - copy another pin";
        case Behaviour::OnEdge: return "On edge - react to an input";
    }
    return "";
}

bool behaviour_is_output(Behaviour behaviour) {
    return behaviour != Behaviour::Free && behaviour != Behaviour::Input;
}

PinEngine& PinEngine::instance() {
    static PinEngine engine;
    return engine;
}

PinEngine::~PinEngine() {
    running_ = false;
    if (thread_.joinable()) {
        thread_.join();
    }
    stop_all();
}

void PinEngine::ensure_thread() {
    if (running_) {
        return;
    }
    running_ = true;
    thread_ = std::thread([this] { loop(); });
}

int PinEngine::read_source(int gpio) {
    return hw::Gpio::instance().read(gpio);
}

bool PinEngine::apply(const PinSetup& setup, std::string& error) {
    stop(setup.gpio);
    if (setup.behaviour == Behaviour::Free) {
        error.clear();
        return true;
    }

    auto& gpio = hw::Gpio::instance();
    Running pin;
    pin.setup = setup;
    hw::LineConfig line;
    line.bias = setup.pull;
    switch (setup.behaviour) {
        case Behaviour::Input:
            line.direction = hw::Direction::Input;
            break;
        case Behaviour::Steady:
        case Behaviour::Blink:
            line.direction = hw::Direction::Output;
            line.initial = setup.level ? 1 : 0;
            break;
        case Behaviour::Pwm:
            line.direction = hw::Direction::Output;
            line.initial = setup.pwm_duty > 0 ? 1 : 0;
            break;
        case Behaviour::Pulse:
        case Behaviour::OnEdge:
        case Behaviour::Follow:
            line.direction = hw::Direction::Output;
            line.initial = setup.level ? 0 : 1;
            break;
        case Behaviour::Free:
            break;
    }

    if ((setup.behaviour == Behaviour::Follow || setup.behaviour == Behaviour::OnEdge) &&
        setup.source_gpio == setup.gpio) {
        error = "source pin must be another GPIO";
        return false;
    }

    if (!gpio.claim(setup.gpio, line, kOwner, error)) {
        std::lock_guard<std::mutex> lock(mutex_);
        errors_[setup.gpio] = error;
        return false;
    }
    pin.level = line.initial;

    if (setup.behaviour == Behaviour::Follow || setup.behaviour == Behaviour::OnEdge) {
        if (!gpio.claimed(setup.source_gpio)) {
            hw::LineConfig watch{hw::Direction::Input, hw::Bias::Up, 0, hw::Edge::None};
            if (!gpio.claim(setup.source_gpio, watch, kWatchOwner, error)) {
                gpio.release(setup.gpio);
                std::lock_guard<std::mutex> lock(mutex_);
                errors_[setup.gpio] = error;
                return false;
            }
            pin.claimed_source = true;
        }
    }

    const uint64_t now = hw::now_ns();
    pin.next_ns = now;
    if (setup.behaviour == Behaviour::Pulse) {
        pin.phase = 0;  // 0: about to fire
    }
    if (setup.behaviour == Behaviour::Input) {
        pin.level = gpio.read(setup.gpio);
        pin.last_input = pin.level;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        errors_.erase(setup.gpio);
        pins_[setup.gpio] = pin;
    }
    ensure_thread();
    error.clear();
    return true;
}

void PinEngine::stop(int gpio_number) {
    auto& gpio = hw::Gpio::instance();
    std::lock_guard<std::mutex> lock(mutex_);
    errors_.erase(gpio_number);
    auto it = pins_.find(gpio_number);
    if (it == pins_.end()) {
        // A line can still be ours after a failed apply.
        if (gpio.owner(gpio_number) == kOwner) {
            gpio.release(gpio_number);
        }
        return;
    }
    const int source = it->second.setup.source_gpio;
    const bool claimed_source = it->second.claimed_source;
    if (gpio.owner(gpio_number) == kOwner) {
        gpio.release(gpio_number);
    }
    pins_.erase(it);
    if (claimed_source && gpio.owner(source) == kWatchOwner) {
        const bool still_used = std::any_of(pins_.begin(), pins_.end(), [&](const auto& entry) {
            return entry.second.claimed_source && entry.second.setup.source_gpio == source;
        });
        if (!still_used) {
            gpio.release(source);
        }
    }
}

bool PinEngine::apply_group(const std::vector<PinSetup>& setups, std::vector<std::string>& errors) {
    errors.clear();
    std::vector<int> started;
    for (const auto& setup : setups) {
        std::string error;
        if (!apply(setup, error)) {
            errors.push_back("G" + std::to_string(setup.gpio) + ": " + error);
        } else if (setup.behaviour != Behaviour::Free) {
            started.push_back(setup.gpio);
        }
    }
    // Restart every timer from one common instant.
    std::lock_guard<std::mutex> lock(mutex_);
    const uint64_t now = hw::now_ns();
    for (int g : started) {
        auto it = pins_.find(g);
        if (it != pins_.end()) {
            it->second.next_ns = now;
            it->second.phase = 0;
        }
    }
    return errors.empty();
}

bool PinEngine::free_pin(int gpio_number, std::string& error, std::string& note) {
    auto& gpio = hw::Gpio::instance();
    error.clear();
    note.clear();
    const std::string owner = gpio.owner(gpio_number);
    if (owner == "script") {
        error = "used by the running script - stop it first";
        return false;
    }
    if (!owner.empty() && owner != kOwner && owner != kWatchOwner) {
        error = "in use by " + owner + " - close that page first";
        return false;
    }
    // Pins that watch this one (follow / on-edge) cannot keep running.
    std::vector<int> dependents;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& [g, pin] : pins_) {
            const bool watches = pin.setup.behaviour == Behaviour::Follow || pin.setup.behaviour == Behaviour::OnEdge;
            if (g != gpio_number && watches && pin.setup.source_gpio == gpio_number) {
                dependents.push_back(g);
            }
        }
    }
    for (int g : dependents) {
        stop(g);
        note += (note.empty() ? "" : " ") + std::string("G") + std::to_string(g);
    }
    stop(gpio_number);
    if (gpio.owner(gpio_number) == kWatchOwner || gpio.owner(gpio_number) == kOwner) {
        gpio.release(gpio_number);
    }
    return true;
}

void PinEngine::stop_all() {
    std::vector<int> gpios;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& [gpio, pin] : pins_) {
            gpios.push_back(gpio);
        }
    }
    for (int gpio : gpios) {
        stop(gpio);
    }
    hw::Gpio::instance().release_owner(kWatchOwner);
}

bool PinEngine::active(int gpio) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pins_.count(gpio) != 0;
}

PinStatus PinEngine::status(int gpio) const {
    std::lock_guard<std::mutex> lock(mutex_);
    PinStatus status;
    auto it = pins_.find(gpio);
    if (it != pins_.end()) {
        status.active = true;
        status.level = it->second.level;
        status.edges = it->second.edges;
    }
    auto err = errors_.find(gpio);
    if (err != errors_.end()) {
        status.error = err->second;
    }
    return status;
}

PinSetup PinEngine::setup(int gpio) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = pins_.find(gpio);
    if (it != pins_.end()) {
        return it->second.setup;
    }
    PinSetup setup;
    setup.gpio = gpio;
    return setup;
}

bool PinEngine::toggle_output(int gpio, std::string& error) {
    PinSetup current;
    bool exists = false;
    int level = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = pins_.find(gpio);
        if (it != pins_.end()) {
            exists = true;
            current = it->second.setup;
            level = it->second.level;
        }
    }
    if (!exists || current.behaviour == Behaviour::Input || current.behaviour == Behaviour::Free) {
        current = PinSetup{};
        current.gpio = gpio;
        current.behaviour = Behaviour::Steady;
        current.level = exists ? 1 : 1;
        return apply(current, error);
    }
    current.behaviour = Behaviour::Steady;
    current.level = level ? 0 : 1;
    return apply(current, error);
}

// Input edges on the live stream, at most kMaxEdgeLines a second: a floating
// or fast input must not drown everything else. Engine thread only.
static void publish_edge(int gpio, int level, uint64_t now) {
    constexpr int kMaxEdgeLines = 100;
    static uint64_t window = 0;
    static int lines = 0;
    if (now - window >= 1000 * kMs) {
        if (lines > kMaxEdgeLines) {
            live::Hub::instance().line(live::Channel::Gpio,
                                       "… " + std::to_string(lines - kMaxEdgeLines) + " more edges");
        }
        window = now;
        lines = 0;
    }
    if (++lines <= kMaxEdgeLines) {
        live::Hub::instance().line(live::Channel::Gpio,
                                   "G" + std::to_string(gpio) + (level ? " rise 1" : " fall 0"));
    }
}

uint64_t PinEngine::step(Running& pin, uint64_t now) {
    auto& gpio = hw::Gpio::instance();
    const auto& s = pin.setup;
    auto set = [&](int level) {
        if (level != pin.level) {
            pin.level = level;
            gpio.write(s.gpio, level);
        }
    };

    switch (s.behaviour) {
        case Behaviour::Free:
            return now + 100 * kMs;
        case Behaviour::Input: {
            const int value = gpio.read(s.gpio);
            if (value >= 0 && pin.last_input >= 0 && value != pin.last_input) {
                ++pin.edges;
                publish_edge(s.gpio, value, now);
            }
            pin.last_input = value;
            pin.level = value;
            return now + kPollNs;
        }
        case Behaviour::Steady:
            set(s.level ? 1 : 0);
            return now + 50 * kMs;
        case Behaviour::Blink: {
            if (now < pin.next_ns) {
                return pin.next_ns;
            }
            const uint64_t period = std::max<uint64_t>(s.period_ms, 2) * kMs;
            const int duty = std::clamp(s.duty, 1, 99);
            const int start_level = s.level ? 1 : 0;
            const int next_level = pin.phase == 0 ? start_level : !start_level;
            set(next_level);
            const uint64_t span = pin.phase == 0 ? period * static_cast<uint64_t>(duty) / 100
                                                 : period * static_cast<uint64_t>(100 - duty) / 100;
            pin.phase ^= 1;
            pin.next_ns = std::max(pin.next_ns + span, now);
            return pin.next_ns;
        }
        case Behaviour::Pwm: {
            if (s.pwm_duty <= 0) {
                set(0);
                return now + 20 * kMs;
            }
            if (s.pwm_duty >= 100) {
                set(1);
                return now + 20 * kMs;
            }
            if (now < pin.next_ns) {
                return pin.next_ns;
            }
            const uint64_t period = 1000000000ULL / std::clamp<uint32_t>(s.pwm_hz, 1, 5000);
            const uint64_t high = period * static_cast<uint64_t>(s.pwm_duty) / 100;
            const int next_level = pin.phase == 0 ? 1 : 0;
            set(next_level);
            pin.next_ns += pin.phase == 0 ? high : period - high;
            if (pin.next_ns + period < now) {
                pin.next_ns = now;  // fell behind (scheduler hiccup): resync
            }
            pin.phase ^= 1;
            return pin.next_ns;
        }
        case Behaviour::Pulse: {
            if (now < pin.next_ns) {
                return pin.next_ns;
            }
            const int active = s.level ? 1 : 0;
            if (pin.phase == 0) {
                set(active);
                pin.phase = 1;
                pin.next_ns = now + std::max<uint64_t>(s.pulse_ms, 1) * kMs;
                return pin.next_ns;
            }
            if (pin.phase == 1) {
                set(!active);
                if (s.pulse_repeat) {
                    pin.phase = 0;
                    const uint64_t every = std::max<uint64_t>(s.pulse_every_ms, s.pulse_ms + 1) * kMs;
                    pin.next_ns = pin.next_ns - s.pulse_ms * kMs + every;
                    return pin.next_ns;
                }
                pin.phase = 2;
            }
            return now + 50 * kMs;
        }
        case Behaviour::Follow: {
            const int source = read_source(s.source_gpio);
            if (source >= 0) {
                const int target = s.invert ? !source : source;
                if (s.delay_ms == 0) {
                    set(target);
                } else if (pin.last_input != target) {
                    pin.delayed[now + s.delay_ms * kMs] = target;
                }
                pin.last_input = target;
            }
            while (!pin.delayed.empty() && pin.delayed.begin()->first <= now) {
                set(pin.delayed.begin()->second);
                pin.delayed.erase(pin.delayed.begin());
            }
            return now + kPollNs;
        }
        case Behaviour::OnEdge: {
            const int active = s.level ? 1 : 0;
            if (pin.restore_at && now >= pin.restore_at) {
                set(!active);
                pin.restore_at = 0;
            }
            const int source = read_source(s.source_gpio);
            if (source >= 0) {
                if (source != pin.last_input) {
                    pin.last_input = source;
                    pin.stable_since = now;
                }
                if (now - pin.stable_since >= s.debounce_ms * kMs && pin.debounced != source) {
                    const int previous = pin.debounced;
                    pin.debounced = source;
                    if (previous >= 0) {
                        const bool rising = source == 1;
                        const bool fire = s.edge == hw::Edge::Both || (s.edge == hw::Edge::Rising && rising) ||
                                          (s.edge == hw::Edge::Falling && !rising);
                        if (fire) {
                            ++pin.edges;
                            publish_edge(s.source_gpio, source, now);
                            set(active);
                            pin.restore_at = now + std::max<uint64_t>(s.action_ms, 1) * kMs;
                        }
                    }
                }
            }
            return now + kPollNs;
        }
    }
    return now + kPollNs;
}

void PinEngine::loop() {
    while (running_) {
        uint64_t now = hw::now_ns();
        uint64_t next = now + 20 * kMs;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (auto& [gpio, pin] : pins_) {
                next = std::min(next, step(pin, now));
            }
        }
        if (next > now) {
            hw::sleep_until_ns(std::min(next, hw::now_ns() + 20 * kMs));
        }
    }
}

} // namespace engine
