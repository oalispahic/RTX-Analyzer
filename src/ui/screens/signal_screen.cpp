/*
 * RTX Analyzer - SIGNAL BUILDER (CLK page, S): compose a pulse sequence
 * from steps (high, low, N pulses, clock burst) and play it on a GPIO.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "board.h"
#include "gpio.h"
#include "signal_out.h"
#include "timing.h"

#include <algorithm>
#include <cstdio>

namespace ui {
namespace {

using hw::SignalKind;
using hw::SignalStep;

const std::vector<uint32_t>& duration_presets() {
    static const std::vector<uint32_t> list{20,     50,     100,    200,    500,     1000,    2000,    5000,
                                            10000,  20000,  25000,  50000,  100000,  200000,  250000,  500000,
                                            1000000, 2000000, 5000000, 10000000, 30000000, 60000000};
    return list;
}

const std::vector<uint32_t>& count_presets() {
    static const std::vector<uint32_t> list{1, 2, 3, 4, 5, 6, 8, 10, 16, 20, 32, 50, 64, 100, 128, 256, 500, 1000};
    return list;
}

const std::vector<uint32_t>& hz_presets() {
    static const std::vector<uint32_t> list{1, 2, 5, 10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000};
    return list;
}

// Plays of the sequence; 0 = loop until stopped.
const std::vector<uint32_t>& repeat_presets() {
    static const std::vector<uint32_t> list{1, 2, 3, 4, 5, 10, 20, 50, 100, 0};
    return list;
}

std::string repeat_label(uint32_t repeat) {
    return repeat == 0 ? "Loop" : (repeat == 1 ? "Once" : std::to_string(repeat) + " \xC3\x97");
}

uint32_t cycle_repeat(uint32_t value, int dir) {
    const auto& list = repeat_presets();
    auto it = std::find(list.begin(), list.end(), value);
    int i = it == list.end() ? 0 : static_cast<int>(it - list.begin());
    const int n = static_cast<int>(list.size());
    i = ((i + dir) % n + n) % n;
    return list[static_cast<size_t>(i)];
}

// What a step does, in a few words: "2 × 25 ms, gap 25 ms".
std::string step_text(const SignalStep& s) {
    switch (s.kind) {
        case SignalKind::High:
        case SignalKind::Low:
            return hw::human_us(s.us);
        case SignalKind::Pulses:
            return std::to_string(s.count) + " \xC3\x97 " + hw::human_us(s.us) +
                   (s.count > 1 ? ", gap " + hw::human_us(s.gap_us) : std::string());
        case SignalKind::Clock:
            return human_hz(s.hz) + " for " + hw::human_us(s.us);
    }
    return "";
}

class SignalScreen final : public Screen {
public:
    SignalScreen(AppContext& ctx, std::function<void()> on_exit) : Screen(ctx), on_exit_(std::move(on_exit)) {}

    const char* tab_name() const override { return "CLK"; }

    std::string title() const override { return editing_ >= 0 ? "Step " + std::to_string(editing_ + 1) : "Signal"; }

    std::string subtitle() const override {
        const auto st = hw::SignalOut::instance().status();
        if (st.running) {
            const std::string of = st.config.repeat == 0 ? "\xE2\x88\x9E" : std::to_string(st.config.repeat);
            std::string line = "\xE2\x97\x8F step " + std::to_string(st.step + 1) + "/" +
                               std::to_string(st.config.steps.size());
            if (st.config.repeat != 1) {
                line += " \xC2\xB7 run " + std::to_string(st.pass + 1) + "/" + of;
            }
            return line;
        }
        if (st.holding) {
            return "done \xC2\xB7 " + hw::gpio_name(st.config.gpio) + " held " + (st.config.idle_high ? "HIGH" : "LOW");
        }
        const auto& sig = ctx_.settings.signal;
        std::string line = hw::gpio_name(sig.gpio) + " \xC2\xB7 " + hw::human_us(hw::signal_total_ns(sig.steps) / 1000);
        if (sig.repeat != 1) {
            line += " \xC2\xB7 " + repeat_label(sig.repeat);
        }
        return line;
    }

    uint32_t subtitle_color() const override {
        const auto st = hw::SignalOut::instance().status();
        return st.running ? theme().out : kNone;
    }

    uint32_t pad_color(int number) const override {
        const auto st = hw::SignalOut::instance().status();
        const bool live = st.running || st.holding;
        const int g = live ? st.config.gpio : ctx_.settings.signal.gpio;
        if (hw::ext_header()[static_cast<size_t>(number - 1)].gpio == g) {
            return live ? theme().out : theme().accent;
        }
        return usage_color(number);
    }

    bool focus_gpio(int gpio) override {
        if (hw::header_pin_for_gpio(gpio)) {
            ctx_.settings.signal.gpio = gpio;
            ctx_.save();
            return true;
        }
        return false;
    }

    void on_enter() override {
        if (steps().empty()) {
            focus_ = 0;
        }
    }

    void build(lv_obj_t* root) override {
        if (editing_ >= 0) {
            build_step(root);
        } else {
            build_list(root);
        }
    }

    std::vector<Hint> hints() const override {
        const auto st = hw::SignalOut::instance().status();
        const std::string play = st.running ? "Stop" : (st.holding ? "Again" : "Play");
        if (editing_ >= 0) {
            return {{"\xE2\x80\xB9 \xE2\x80\xBA", "Set"},
                    {"E", "Type"},
                    {"Spc", play, true},
                    {"Esc", "Done"}};
        }
        return {{"\xE2\x86\xB5", "Edit"}, {"Spc", play, true}, {"A", "Add"}, {"D", "Del"}, {"Esc", "Clock"}};
    }

    bool on_key(const Key& key) override {
        if (key.code == ' ') {
            play_or_stop();
            return true;
        }
        if (key.is('r')) {
            if (hw::SignalOut::instance().active()) {
                hw::SignalOut::instance().stop();
                toast("pin released", Tone::Info);
            }
            return true;
        }
        return editing_ >= 0 ? step_key(key) : list_key(key);
    }

    void on_tick() override {
        if (hw::SignalOut::instance().running()) {
            invalidate();
            was_running_ = true;
        } else if (was_running_) {
            was_running_ = false;
            invalidate();
        }
    }

private:
    std::vector<SignalStep>& steps() { return ctx_.settings.signal.steps; }
    const std::vector<SignalStep>& steps() const { return ctx_.settings.signal.steps; }

    // List rows: steps, "+ Add step", Pin, Repeat, Idle.
    int step_count() const { return static_cast<int>(steps().size()); }
    int add_row() const { return step_count(); }
    int row_count() const { return step_count() + 4; }

    void changed() {
        ctx_.save();
        invalidate();
    }

    // ------------------------------------------------------------ waveform
    static uint32_t kind_color(SignalKind kind) {
        const auto& t = theme();
        switch (kind) {
            case SignalKind::High: return t.out;
            case SignalKind::Low: return t.dim;
            case SignalKind::Pulses: return t.pwm;
            case SignalKind::Clock: return t.link;
        }
        return t.text;
    }

    // Draws one step's shape from x over w px. `pts` continues the line.
    static void step_shape(std::vector<lv_point_precise_t>& pts, const SignalStep& s, int x, int w, int y_hi,
                           int y_lo) {
        auto level = [&](int px, bool high) {
            const int y = high ? y_hi : y_lo;
            if (!pts.empty() && pts.back().y != y) {
                pts.push_back({static_cast<lv_value_precise_t>(px), pts.back().y});
            }
            pts.push_back({static_cast<lv_value_precise_t>(px), static_cast<lv_value_precise_t>(y)});
        };
        switch (s.kind) {
            case SignalKind::High:
            case SignalKind::Low:
                level(x, s.kind == SignalKind::High);
                level(x + w, s.kind == SignalKind::High);
                break;
            case SignalKind::Pulses: {
                const double total = static_cast<double>(hw::signal_step_ns(s));
                const int shown = static_cast<int>(std::min<uint32_t>(s.count, std::max(1, w / 3)));
                // Too many pulses to draw: draw `shown` evenly spaced ones.
                const double on = shown == static_cast<int>(s.count) ? s.us * 1000.0 / total * w
                                                                     : w / (2.0 * shown);
                const double pitch = shown == static_cast<int>(s.count)
                                         ? (s.us + s.gap_us) * 1000.0 / total * w
                                         : w / static_cast<double>(shown);
                for (int k = 0; k < shown; ++k) {
                    const int a = x + static_cast<int>(k * pitch);
                    const int b = std::max(a + 1, x + static_cast<int>(k * pitch + on));
                    level(a, true);
                    level(std::min(b, x + w), true);
                    level(std::min(b, x + w), false);
                }
                level(x + w, false);
                break;
            }
            case SignalKind::Clock: {
                const int half = 2;
                for (int px = x; px + half <= x + w; px += half * 2) {
                    level(px, true);
                    level(px + half, true);
                    level(px + half, false);
                    level(std::min(px + half * 2, x + w), false);
                }
                level(x + w, false);
                break;
            }
        }
    }

    // Step x positions: every step gets a few pixels, the rest by length.
    std::vector<int> step_edges(int x0, int w) const {
        const int n = step_count();
        std::vector<int> xs(static_cast<size_t>(n + 1), x0);
        if (n == 0) {
            return xs;
        }
        const int min_px = std::min(10, w / n);
        const int spare = w - min_px * n;
        const double total = static_cast<double>(std::max<uint64_t>(1, hw::signal_total_ns(steps())));
        double acc = 0;
        for (int i = 0; i < n; ++i) {
            acc += hw::signal_step_ns(steps()[static_cast<size_t>(i)]) / total;
            xs[static_cast<size_t>(i + 1)] = x0 + min_px * (i + 1) + static_cast<int>(acc * spare);
        }
        xs.back() = x0 + w;
        return xs;
    }

    void draw_sequence(lv_obj_t* root, int x, int y, int w, int h, int highlight) {
        const auto& t = theme();
        box(root, x, y, w, h, t.code_bg, t.border, 5);
        const int ix = x + 5;
        const int iw = w - 10;
        const int y_hi = y + 5;
        const int y_lo = y + h - 6;
        if (steps().empty()) {
            text_mid(root, x, y, h, "empty: press A to add a step", t.dim, t.small, w, LV_TEXT_ALIGN_CENTER);
            return;
        }
        const auto xs = step_edges(ix, iw);
        const auto st = hw::SignalOut::instance().status();
        if (highlight >= 0 && highlight < step_count()) {
            const int a = xs[static_cast<size_t>(highlight)];
            const int b = xs[static_cast<size_t>(highlight + 1)];
            box(root, a, y + 2, std::max(2, b - a), h - 4, t.field_hi, kNone, 2);
        }
        const bool idle_high = ctx_.settings.signal.idle_high;
        for (int i = 0; i < step_count(); ++i) {
            std::vector<lv_point_precise_t> pts;
            const int a = xs[static_cast<size_t>(i)];
            const int b = xs[static_cast<size_t>(i + 1)];
            // Join from the previous step's end level.
            if (i == 0) {
                pts.push_back({static_cast<lv_value_precise_t>(a), static_cast<lv_value_precise_t>(idle_high ? y_hi : y_lo)});
            } else {
                const auto& prev = steps()[static_cast<size_t>(i - 1)];
                pts.push_back({static_cast<lv_value_precise_t>(a),
                               static_cast<lv_value_precise_t>(prev.kind == SignalKind::High ? y_hi : y_lo)});
            }
            step_shape(pts, steps()[static_cast<size_t>(i)], a, b - a, y_hi, y_lo);
            const bool live = st.running && st.step == i;
            polyline(root, pts, live || i == highlight ? kind_color(steps()[static_cast<size_t>(i)].kind)
                                                       : t.soft,
                     live ? 2 : (i == highlight ? 2 : 1));
            if (i > 0) {
                box(root, a, y + h - 4, 1, 3, t.border);
            }
        }
        // Playhead.
        if (st.running && st.step >= 0 && st.step < step_count() &&
            st.config.steps.size() == steps().size()) {
            const uint64_t now = hw::now_ns();
            const uint64_t into = now > st.step_started_ns ? now - st.step_started_ns : 0;
            const uint64_t len = std::max<uint64_t>(1, hw::signal_step_ns(st.config.steps[static_cast<size_t>(st.step)]));
            const double f = std::min(1.0, static_cast<double>(into) / static_cast<double>(len));
            const int a = xs[static_cast<size_t>(st.step)];
            const int b = xs[static_cast<size_t>(st.step + 1)];
            const int px = a + static_cast<int>(f * (b - a));
            box(root, px, y + 1, 2, h - 2, t.accent, kNone, 1);
        }
    }

    // --------------------------------------------------------------- list
    void build_list(lv_obj_t* root) {
        const auto& t = theme();
        focus_ = std::clamp(focus_, 0, row_count() - 1);
        draw_sequence(root, 8, kContentY + 1, 304, 26, focus_ < step_count() ? focus_ : -1);

        constexpr int kRowH = 24;
        constexpr int kVisible = 3;
        const int y0 = kContentY + 31;
        scroll_ = clamp_scroll(focus_, scroll_, kVisible, row_count());
        const auto st = hw::SignalOut::instance().status();
        const int w = 298;

        const auto settings = setting_fields();
        for (int row = 0; row < kVisible && scroll_ + row < row_count(); ++row) {
            const int index = scroll_ + row;
            const int ry = y0 + row * kRowH;
            const bool on = index == focus_;
            if (index < step_count()) {
                const auto& s = steps()[static_cast<size_t>(index)];
                card(root, 8, ry, w, kRowH - 2, on, 5);
                const bool live = st.running && st.step == index;
                text_mid(root, 13, ry, kRowH - 2, live ? "\xE2\x96\xB6" : std::to_string(index + 1),
                         live ? t.out : t.faint, t.mono_s, 14, LV_TEXT_ALIGN_CENTER);
                chip(root, 30, ry + 4, hw::signal_kind_name(s.kind), t.key_bg, kind_color(s.kind), t.mono_s, 4, 14,
                     54);
                const std::string total = hw::human_us(hw::signal_step_ns(s) / 1000);
                const int tw = s.kind == SignalKind::Pulses || s.kind == SignalKind::Clock ? 54 : 0;
                text_dots(root, 90, ry + (kRowH - 2 - line_height(t.value)) / 2, step_text(s), on ? t.text : t.soft,
                          t.value, w - 90 - tw);
                if (tw) {
                    text_mid(root, 8 + w - tw - 6, ry, kRowH - 2, "= " + total, t.dim, t.small, tw,
                             LV_TEXT_ALIGN_RIGHT);
                }
            } else if (index == add_row()) {
                card(root, 8, ry, w, kRowH - 2, on, 5);
                const bool full = steps().size() >= hw::kSignalMaxSteps;
                text_mid(root, 16, ry, kRowH - 2, full ? "32 steps max" : "+  Add step", on ? t.accent : t.dim,
                         t.value);
                if (on && !full) {
                    text_mid(root, 8, ry, kRowH - 2, "\xE2\x86\xB5", t.accent, t.value, w - 8, LV_TEXT_ALIGN_RIGHT);
                }
            } else {
                const int si = index - add_row() - 1;
                draw_form(root, 14, ry, w - 8, 70, 1, settings, focus_ - add_row() - 1, si, kRowH);
            }
        }
        scroll_thumb(root, 309, y0, kVisible * kRowH - 2, scroll_, kVisible, row_count());
    }

    std::vector<Field> setting_fields() {
        auto& sig = ctx_.settings.signal;
        std::vector<Field> list;
        const auto* pin = hw::header_pin_for_gpio(sig.gpio);
        Field p{"Pin", hw::gpio_name(sig.gpio) + (pin ? " \xC2\xB7 " + std::to_string(pin->number) : std::string())};
        p.change = [this, &sig](int dir) {
            if (hw::SignalOut::instance().active()) {
                hw::SignalOut::instance().stop();
            }
            sig.gpio = hw::cycle_gpio(sig.gpio, dir);
            changed();
        };
        list.push_back(p);

        Field r{"Repeat", repeat_label(sig.repeat)};
        r.note = sig.repeat == 0 ? "until Space" : "";
        r.change = [this, &sig](int dir) {
            sig.repeat = cycle_repeat(sig.repeat, dir);
            changed();
        };
        r.activate = [this, &sig] {
            ctx_.shell->prompt("Repeat", sig.repeat ? std::to_string(sig.repeat) : "0",
                               "times to play the sequence, 0 = loop", [this, &sig](const std::string& v) {
                                   sig.repeat = std::min<uint32_t>(parse_number(v, sig.repeat), 100000);
                                   changed();
                               });
        };
        list.push_back(r);

        Field idle{"Idle", "", {"Low", "High"}, sig.idle_high ? 1 : 0};
        idle.note = "before & after";
        idle.change = [this, &sig](int) {
            sig.idle_high = !sig.idle_high;
            changed();
        };
        list.push_back(idle);
        return list;
    }

    void add_step() {
        if (steps().size() >= hw::kSignalMaxSteps) {
            toast("32 steps max", Tone::Warn);
            return;
        }
        SignalStep s;
        s.kind = SignalKind::Low;
        s.us = 100000;
        int at = step_count();
        if (focus_ < step_count()) {
            s = steps()[static_cast<size_t>(focus_)];  // copy the focused step
            at = focus_ + 1;
        } else if (!steps().empty()) {
            // Alternate with the last step so the new one shows up.
            s.kind = steps().back().kind == SignalKind::Low ? SignalKind::High : SignalKind::Low;
        }
        steps().insert(steps().begin() + at, s);
        focus_ = at;
        editing_ = at;
        step_focus_ = 0;
        step_scroll_ = 0;
        changed();
    }

    void delete_step() {
        if (focus_ >= step_count()) {
            return;
        }
        steps().erase(steps().begin() + focus_);
        focus_ = std::min(focus_, std::max(0, step_count() - 1));
        toast("step deleted", Tone::Info);
        changed();
    }

    void move_step(int dir) {
        const int to = focus_ + dir;
        if (focus_ >= step_count() || to < 0 || to >= step_count()) {
            return;
        }
        std::swap(steps()[static_cast<size_t>(focus_)], steps()[static_cast<size_t>(to)]);
        focus_ = to;
        changed();
    }

    // The value ‹ › changes on a step row: its length (pulse count for PULSES).
    void nudge_step(SignalStep& s, int dir) {
        if (s.kind == SignalKind::Pulses) {
            s.count = cycle_preset(count_presets(), s.count, dir);
        } else {
            s.us = cycle_preset(duration_presets(), s.us, dir);
        }
        hw::clamp_signal_step(s);
    }

    bool list_key(const Key& key) {
        const int count = row_count();
        if (key.is('a')) {
            add_step();
            return true;
        }
        if (key.is('d')) {
            delete_step();
            return true;
        }
        if (key.code == '[' || key.code == ']') {
            move_step(key.code == '[' ? -1 : 1);
            return true;
        }
        if (key.is('e')) {
            if (focus_ < step_count()) {
                prompt_main(focus_);
            } else if (focus_ > add_row()) {
                auto list = setting_fields();
                auto& f = list[static_cast<size_t>(focus_ - add_row() - 1)];
                if (f.activate) f.activate();
            }
            return true;
        }
        switch (key.code) {
            case kKeyUp:
                focus_ = (focus_ - 1 + count) % count;
                return true;
            case kKeyDown:
                focus_ = (focus_ + 1) % count;
                return true;
            case kKeyLeft:
            case kKeyRight: {
                const int dir = key.code == kKeyRight ? 1 : -1;
                if (focus_ < step_count()) {
                    nudge_step(steps()[static_cast<size_t>(focus_)], dir);
                    changed();
                } else if (focus_ > add_row()) {
                    auto list = setting_fields();
                    auto& f = list[static_cast<size_t>(focus_ - add_row() - 1)];
                    if (f.change) f.change(dir);
                }
                return true;
            }
            case kKeyEnter:
                if (focus_ < step_count()) {
                    editing_ = focus_;
                    step_focus_ = 0;
                    step_scroll_ = 0;
                } else if (focus_ == add_row()) {
                    add_step();
                } else {
                    auto list = setting_fields();
                    auto& f = list[static_cast<size_t>(focus_ - add_row() - 1)];
                    if (f.activate) f.activate();
                }
                return true;
            case kKeyEsc:
            case kKeyBackspace:
                if (on_exit_) on_exit_();
                return true;
            default:
                return false;
        }
    }

    // --------------------------------------------------------- step editor
    void prompt_duration(const std::string& title, uint32_t& value) {
        char initial[24];
        if (value < 1000) {
            std::snprintf(initial, sizeof(initial), "%uus", value);
        } else {
            std::snprintf(initial, sizeof(initial), "%g", value / 1000.0);
        }
        ctx_.shell->prompt(title, initial,
                           "ms, or with us / s, e.g. 25, 1.5s, 500us",
                           [this, &value](const std::string& v) {
                               uint32_t us = value;
                               if (hw::parse_duration_us(v, us)) {
                                   value = us;
                                   changed();
                               } else {
                                   toast("not a time: " + v, Tone::Error);
                               }
                           });
    }

    void prompt_main(int index) {
        auto& s = steps()[static_cast<size_t>(index)];
        if (s.kind == SignalKind::Pulses) {
            ctx_.shell->prompt("Pulses", std::to_string(s.count), "how many pulses (1 - 10000)",
                               [this, &s](const std::string& v) {
                                   s.count = parse_number(v, s.count);
                                   hw::clamp_signal_step(s);
                                   changed();
                               });
        } else {
            prompt_duration(s.kind == SignalKind::Clock ? "Clock length" : "Length", s.us);
        }
    }

    std::vector<Field> step_fields(SignalStep& s) {
        std::vector<Field> list;
        Field type{"Type", "", {"High", "Low", "Pulses", "Clock"}, static_cast<int>(s.kind)};
        type.change = [this, &s](int dir) {
            s.kind = static_cast<SignalKind>((static_cast<int>(s.kind) + dir + hw::kSignalKindCount) %
                                             hw::kSignalKindCount);
            changed();
        };
        list.push_back(type);

        auto duration = [this](const char* label, uint32_t& value) {
            Field f{label, hw::human_us(value)};
            f.change = [this, &value](int dir) {
                value = std::clamp(cycle_preset(duration_presets(), value, dir), hw::kSignalMinUs, hw::kSignalMaxUs);
                changed();
            };
            f.activate = [this, label, &value] { prompt_duration(label, value); };
            return f;
        };

        switch (s.kind) {
            case SignalKind::High:
            case SignalKind::Low:
                list.push_back(duration("Length", s.us));
                break;
            case SignalKind::Pulses: {
                Field count{"Count", std::to_string(s.count)};
                count.change = [this, &s](int dir) {
                    s.count = static_cast<uint32_t>(
                        std::clamp<int64_t>(static_cast<int64_t>(s.count) + dir, 1, hw::kSignalMaxCount));
                    changed();
                };
                count.activate = [this, &s] {
                    ctx_.shell->prompt("Pulses", std::to_string(s.count), "how many pulses (1 - 10000)",
                                       [this, &s](const std::string& v) {
                                           s.count = parse_number(v, s.count);
                                           hw::clamp_signal_step(s);
                                           changed();
                                       });
                };
                list.push_back(count);
                Field width = duration("Width", s.us);
                width.note = "high";
                list.push_back(width);
                Field gap = duration("Gap", s.gap_us);
                gap.note = "low, between";
                gap.enabled = s.count > 1;
                list.push_back(gap);
                break;
            }
            case SignalKind::Clock: {
                Field freq{"Freq", human_hz(s.hz)};
                freq.note = "50 % duty";
                freq.change = [this, &s](int dir) {
                    s.hz = cycle_preset(hz_presets(), s.hz, dir);
                    hw::clamp_signal_step(s);
                    changed();
                };
                freq.activate = [this, &s] {
                    ctx_.shell->prompt("Clock frequency", std::to_string(s.hz), "Hz, or with k, max 20k",
                                       [this, &s](const std::string& v) {
                                           s.hz = parse_number(v, s.hz);
                                           hw::clamp_signal_step(s);
                                           changed();
                                       });
                };
                list.push_back(freq);
                list.push_back(duration("Length", s.us));
                break;
            }
        }
        return list;
    }

    void build_step(lv_obj_t* root) {
        const auto& t = theme();
        if (editing_ >= step_count()) {
            editing_ = -1;
            build_list(root);
            return;
        }
        auto& s = steps()[static_cast<size_t>(editing_)];
        auto list = step_fields(s);
        step_focus_ = std::clamp(step_focus_, 0, static_cast<int>(list.size()) - 1);
        constexpr int kVisible = 3;
        step_scroll_ = clamp_scroll(step_focus_, step_scroll_, kVisible, static_cast<int>(list.size()));
        draw_form(root, 8, kContentY + 1, 302, 64, kVisible, list, step_focus_, step_scroll_, 25);

        // The whole sequence, this step lit.
        const int y = kContentY + 78;
        draw_sequence(root, 8, y, 230, 24, editing_);
        text_mid(root, 244, y, 24, "= " + hw::human_us(hw::signal_step_ns(s) / 1000), t.text, t.mono, 68,
                 LV_TEXT_ALIGN_RIGHT);
    }

    bool step_key(const Key& key) {
        auto& s = steps()[static_cast<size_t>(editing_)];
        auto list = step_fields(s);
        const int count = static_cast<int>(list.size());
        if (key.is('e')) {
            auto& f = list[static_cast<size_t>(step_focus_)];
            if (f.activate) f.activate();
            return true;
        }
        switch (key.code) {
            case kKeyUp:
                step_focus_ = (step_focus_ - 1 + count) % count;
                return true;
            case kKeyDown:
                step_focus_ = (step_focus_ + 1) % count;
                return true;
            case kKeyLeft:
            case kKeyRight: {
                auto& f = list[static_cast<size_t>(step_focus_)];
                if (f.change && f.enabled) f.change(key.code == kKeyRight ? 1 : -1);
                return true;
            }
            case kKeyEnter: {
                auto& f = list[static_cast<size_t>(step_focus_)];
                if (f.activate) {
                    f.activate();
                } else {
                    editing_ = -1;
                }
                return true;
            }
            case kKeyEsc:
            case kKeyBackspace:
                editing_ = -1;
                return true;
            default:
                return false;
        }
    }

    // ------------------------------------------------------------- playing
    void play_or_stop() {
        auto& out = hw::SignalOut::instance();
        if (out.running()) {
            out.stop();
            toast("signal stopped, pin released", Tone::Info);
            invalidate();
            return;
        }
        std::string error;
        if (!out.start(ctx_.settings.signal, error)) {
            toast(error, Tone::Error);
        } else {
            const auto& sig = ctx_.settings.signal;
            toast("playing on " + hw::gpio_name(sig.gpio), Tone::Good);
        }
        invalidate();
    }

    std::function<void()> on_exit_;
    int focus_{0};
    int scroll_{0};
    int editing_{-1};
    int step_focus_{0};
    int step_scroll_{0};
    bool was_running_{false};
};

} // namespace

std::unique_ptr<Screen> make_signal_screen(AppContext& ctx, std::function<void()> on_exit) {
    return std::make_unique<SignalScreen>(ctx, std::move(on_exit));
}

} // namespace ui
