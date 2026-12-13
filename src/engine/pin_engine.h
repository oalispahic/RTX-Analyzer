/*
 * RTX Analyzer - custom GPIO behaviours (steady, blink, soft PWM, pulse,
 * follow another pin, react to an edge) driven by one real-time worker.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "gpio.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <thread>

namespace engine {

enum class Behaviour {
    Free,
    Input,
    Steady,
    Blink,
    Pwm,
    Pulse,
    Follow,
    OnEdge,
};

constexpr int kBehaviourCount = 8;
const char* behaviour_name(Behaviour behaviour);   // "BLINK"
const char* behaviour_title(Behaviour behaviour);  // "Blink - toggle on a timer"
bool behaviour_is_output(Behaviour behaviour);

struct PinSetup {
    int gpio{22};
    Behaviour behaviour{Behaviour::Free};
    hw::Bias pull{hw::Bias::Off};
    int level{1};                 // steady level, pulse active level, blink start level
    uint32_t period_ms{500};      // blink period
    int duty{50};                 // blink duty %
    uint32_t pwm_hz{1000};
    int pwm_duty{60};
    uint32_t pulse_ms{100};
    bool pulse_repeat{false};
    uint32_t pulse_every_ms{1000};
    int source_gpio{23};          // follow / on-edge watched pin
    bool invert{false};
    uint32_t delay_ms{0};
    hw::Edge edge{hw::Edge::Falling};
    uint32_t debounce_ms{20};
    uint32_t action_ms{200};      // on-edge pulse width
};

struct PinStatus {
    bool active{false};
    int level{-1};
    uint32_t edges{0};
    std::string error;
};

class PinEngine {
public:
    static PinEngine& instance();

    bool apply(const PinSetup& setup, std::string& error);
    void stop(int gpio);
    void stop_all();
    bool active(int gpio) const;
    PinStatus status(int gpio) const;
    PinSetup setup(int gpio) const;

    // Quick manual control used by the pin list (space bar).
    bool toggle_output(int gpio, std::string& error);

private:
    PinEngine() = default;
    ~PinEngine();

    struct Running {
        PinSetup setup;
        int level{0};
        uint64_t next_ns{0};
        int phase{0};
        int last_input{-1};
        uint64_t stable_since{0};
        int debounced{-1};
        uint64_t restore_at{0};
        uint32_t edges{0};
        std::map<uint64_t, int> delayed;  // follow with delay: time -> level
        bool claimed_source{false};
    };

    void ensure_thread();
    void loop();
    uint64_t step(Running& pin, uint64_t now);
    int read_source(int gpio);

    mutable std::mutex mutex_;
    std::map<int, Running> pins_;
    std::map<int, std::string> errors_;
    std::atomic<bool> running_{false};
    std::thread thread_;
};

} // namespace engine
