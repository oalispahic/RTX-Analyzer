/*
 * RTX Analyzer - signal builder: plays a sequence of timed steps on a GPIO.
 *
 * A sequence is a list of steps, played in order, once, N times or in a
 * loop:
 *
 *  - HIGH:   hold the pin high for a time
 *  - LOW:    hold the pin low for a time (a pause)
 *  - PULSES: N pulses of a width, with a low gap between them
 *  - CLOCK:  a 50 % square wave at a frequency, for a time
 *
 * e.g. "2 pulses of 25 ms, 100 ms pause, 500 ms high". A real-time thread
 * plays the edges on an absolute schedule, so the steps do not drift.
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace hw {

enum class SignalKind {
    High,
    Low,
    Pulses,
    Clock,
};

constexpr int kSignalKindCount = 4;
constexpr size_t kSignalMaxSteps = 32;
constexpr uint32_t kSignalMinUs = 20;
constexpr uint32_t kSignalMaxUs = 600000000;  // 10 min per step
constexpr uint32_t kSignalMaxCount = 10000;
constexpr uint32_t kSignalMaxHz = 20000;

const char* signal_kind_name(SignalKind kind);  // "HIGH"

struct SignalStep {
    SignalKind kind{SignalKind::High};
    uint32_t us{100000};     // HIGH / LOW / CLOCK: length; PULSES: pulse width
    uint32_t count{2};       // PULSES: how many
    uint32_t gap_us{25000};  // PULSES: low time between two pulses
    uint32_t hz{1000};       // CLOCK: frequency
};

struct SignalConfig {
    int gpio{26};
    uint32_t repeat{1};      // plays of the whole sequence; 0 = loop until stopped
    bool idle_high{false};   // level before, between runs and after
    std::vector<SignalStep> steps;
};

// "2 pulses of 25 ms, 100 ms low, 500 ms high": the example from the design.
std::vector<SignalStep> default_signal_steps();

// Length of a step / of one pass through the sequence, in nanoseconds.
uint64_t signal_step_ns(const SignalStep& step);
uint64_t signal_total_ns(const std::vector<SignalStep>& steps);
// Keeps values inside what the player can do.
void clamp_signal_step(SignalStep& step);

// Text form used by the settings file: "H500000;L100000;P2,25000,25000;C1000,500000".
std::string signal_steps_to_text(const std::vector<SignalStep>& steps);
std::vector<SignalStep> signal_steps_from_text(const std::string& text);

// "25 ms", "500 µs", "1.5 s".
std::string human_us(uint64_t us);
// Parses "25", "25ms", "500us", "1.5s", "2m" (minutes); a bare number is ms.
bool parse_duration_us(const std::string& text, uint32_t& us);

struct SignalStatus {
    bool running{false};       // thread is playing steps
    bool holding{false};       // finished, pin held at the idle level
    SignalConfig config;
    int step{-1};              // step being played
    uint32_t pass{0};          // 0-based pass through the sequence
    uint64_t step_started_ns{0};
    uint64_t started_ns{0};
    uint64_t late_ns{0};       // worst lateness of an edge
    std::string error;
};

class SignalOut {
public:
    static SignalOut& instance();

    bool start(const SignalConfig& config, std::string& error);
    // Stops playing and releases the pin.
    void stop();
    // True while playing or holding the pin after a run.
    bool active() const;
    bool running() const;
    SignalStatus status() const;

private:
    SignalOut() = default;
    ~SignalOut();
    struct Impl;
    Impl* impl();
    Impl* impl_{nullptr};
};

} // namespace hw
