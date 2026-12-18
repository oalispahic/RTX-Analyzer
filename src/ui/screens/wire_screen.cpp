/*
 * RTX Analyzer - WIRE: jumper / cable checker.
 *
 *  UART  plug the wire from pin 12 (TX) to pin 14 (RX); random bytes go out
 *        on the hardware UART and must come back unchanged.
 *  GPIO  any two pins: A drives high and low, B must follow against its own
 *        pull-up / pull-down. Free neighbours are watched for shorts.
 *  FIND  scans the safe header pins and reports which ones a wire joins.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "board.h"
#include "gpio.h"
#include "power.h"
#include "serial.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>
#include <thread>

namespace ui {
namespace {

enum class Verdict {
    Idle,     // test not running
    Waiting,  // running, nothing connected yet
    Bad,      // something comes back, but wrong
    Pass,
};

// Pins that can be borrowed as GPIO without breaking the display, the
// expander bus, the UART or SPI until reboot.
const std::vector<int>& safe_find_pins() {
    static const std::vector<int> pins{26, 23, 22, 7};
    return pins;
}

bool alt_function_pin(int gpio) {
    return gpio == 14 || gpio == 15 || gpio == 9 || gpio == 10 || gpio == 11;
}

std::string pin_label(int gpio) {
    const auto* pin = hw::header_pin_for_gpio(gpio);
    return pin ? "pin " + std::to_string(pin->number) + " (" + hw::gpio_name(gpio) + ")" : hw::gpio_name(gpio);
}

void settle() {
    std::this_thread::sleep_for(std::chrono::microseconds(300));
}

class WireScreen final : public Screen {
public:
    using Screen::Screen;

    const char* tab_name() const override { return "WIRE"; }

    void on_leave() override {
        stop();
        verdict_ = Verdict::Idle;
        detail_.clear();
        found_.clear();
    }

    void build(lv_obj_t* root) override {
        const auto& t = theme();
        const auto targets = target_pins();
        draw_pin_strip(root, [&](int number) {
            const auto& pin = hw::ext_header()[static_cast<size_t>(number - 1)];
            if (std::find(targets.begin(), targets.end(), pin.gpio) != targets.end() && pin.gpio >= 0) {
                if (verdict_ == Verdict::Pass) {
                    return PinStyle{t.out, 0x000000};
                }
                return highlight_style();
            }
            return usage_style(number);
        });

        auto list = fields();
        focus_ = std::clamp(focus_, 0, static_cast<int>(list.size()) - 1);
        draw_form(root, 8, 44, 166, 46, 4, list, focus_, 0, 16);

        // Where to plug the wire.
        text(root, 8, 112, "Plug the wire:", t.dim, t.small, 166);
        text(root, 8, 124, plug_text(), t.accent, t.small, 166);

        // Result panel.
        const int px = 180;
        const int pw = 134;
        const uint32_t frame = verdict_ == Verdict::Pass  ? t.out
                               : verdict_ == Verdict::Bad ? t.warn
                                                          : t.border;
        box(root, px, 44, pw, 92, t.code_bg, frame, 4);
        const int cx = px + 26;
        const int cy = 66;
        switch (verdict_) {
            case Verdict::Pass: draw_check(root, cx, cy, t.out); break;
            case Verdict::Bad: draw_cross(root, cx, cy, t.warn); break;
            case Verdict::Waiting: draw_wait(root, cx, cy, t.accent); break;
            case Verdict::Idle: draw_wait(root, cx, cy, t.muted); break;
        }
        const char* title = verdict_ == Verdict::Pass      ? "WIRE OK"
                            : verdict_ == Verdict::Bad     ? "BAD WIRE"
                            : verdict_ == Verdict::Waiting ? "LISTENING"
                                                           : "READY";
        const uint32_t title_color = verdict_ == Verdict::Pass  ? t.out
                                     : verdict_ == Verdict::Bad ? t.warn
                                                                : t.text;
        text(root, px + 52, 52, title, title_color, t.big, pw - 56);
        text(root, px + 52, 72, running_ ? "testing" : "Space to test", t.dim, t.small, pw - 56);
        text(root, px + 6, 94, detail_, t.text, t.small, pw - 12);
        char counts[64];
        std::snprintf(counts, sizeof(counts), "pass %d  fail %d", passes_, fails_);
        text(root, px + 6, 120, counts, t.muted, t.small, pw - 12);

        std::string note = note_text();
        text(root, 8, 141, note, warn_note_ ? t.warn : t.muted, t.small, 306);
    }

    std::vector<Hint> hints() const override {
        return {{LV_SYMBOL_UP LV_SYMBOL_DOWN, "row"},
                {LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, "change"},
                {"Spc", running_ ? "stop" : "test", true},
                {"Esc", "home"}};
    }

    bool on_key(const Key& key) override {
        auto list = fields();
        const int count = static_cast<int>(list.size());
        if (key.code == ' ' || (key.code == kKeyEnter && !list[static_cast<size_t>(focus_)].activate)) {
            running_ ? stop() : start();
            invalidate();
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
                auto& f = list[static_cast<size_t>(focus_)];
                if (f.change && f.enabled) {
                    f.change(key.code == kKeyRight ? 1 : -1);
                }
                return true;
            }
            case kKeyEnter: {
                list[static_cast<size_t>(focus_)].activate();
                return true;
            }
            default:
                return false;
        }
    }

    void on_tick() override {
        if (!running_) {
            return;
        }
        if (++ticks_ % 6 != 0) {  // ~150 ms per round
            return;
        }
        const Verdict before = verdict_;
        const std::string before_detail = detail_;
        switch (ctx_.settings.wire_mode) {
            case 0: uart_round(); break;
            case 1: gpio_round(); break;
            default: find_round(); break;
        }
        if (verdict_ == Verdict::Pass && before != Verdict::Pass) {
            toast("wire OK", Tone::Good);
        }
        if (verdict_ != before || detail_ != before_detail || ticks_ % 24 == 0) {
            invalidate();
        }
    }

private:
    // ---- form ------------------------------------------------------------

    std::vector<Field> fields() {
        auto& s = ctx_.settings;
        std::vector<Field> list;
        Field mode{"Mode"};
        mode.options = {"UART", "GPIO", "FIND"};
        mode.selected = s.wire_mode;
        mode.change = [this, &s](int dir) {
            stop();
            s.wire_mode = (s.wire_mode + dir + 3) % 3;
            verdict_ = Verdict::Idle;
            detail_.clear();
            found_.clear();
            ctx_.save();
            invalidate();
        };
        list.push_back(mode);

        if (s.wire_mode == 0) {
            Field baud{"Baud", std::to_string(baud_)};
            baud.change = [this](int dir) {
                static const std::vector<uint32_t> rates{9600, 115200, 460800, 921600};
                baud_ = cycle_preset(rates, baud_, dir);
                if (running_) {
                    stop();
                    start();
                }
                invalidate();
            };
            list.push_back(baud);
            Field dev{"Port", uart_device()};
            dev.enabled = false;
            list.push_back(dev);
        } else if (s.wire_mode == 1) {
            Field a{"Pin A", hw::gpio_with_pin(s.wire_a)};
            a.change = [this, &s](int dir) { pick(s.wire_a, s.wire_b, dir); };
            list.push_back(a);
            Field b{"Pin B", hw::gpio_with_pin(s.wire_b)};
            b.change = [this, &s](int dir) { pick(s.wire_b, s.wire_a, dir); };
            list.push_back(b);
        } else {
            Field scan{"Scans", "pins 1 3 5 13"};
            scan.enabled = false;
            list.push_back(scan);
        }
        Field run{"Test", running_ ? "[ stop ]" : "[ start ]"};
        run.activate = [this] {
            running_ ? stop() : start();
            invalidate();
        };
        list.push_back(run);
        return list;
    }

    void pick(int& value, int other, int dir) {
        stop();
        do {
            value = hw::cycle_gpio(value, dir);
        } while (value == other);
        ctx_.save();
        invalidate();
    }

    std::vector<int> target_pins() const {
        const auto& s = ctx_.settings;
        if (s.wire_mode == 0) {
            return {hw::kUartTxGpio, hw::kUartRxGpio};
        }
        if (s.wire_mode == 1) {
            return {s.wire_a, s.wire_b};
        }
        return found_.empty() ? safe_find_pins() : found_;
    }

    std::string plug_text() const {
        const auto& s = ctx_.settings;
        if (s.wire_mode == 0) {
            return "pin 12 (TX)  to  pin 14 (RX)";
        }
        if (s.wire_mode == 1) {
            return pin_label(s.wire_a) + "  to  " + pin_label(s.wire_b);
        }
        return "between any two of pins 1 3 5 13";
    }

    std::string note_text() {
        const auto& s = ctx_.settings;
        warn_note_ = false;
        if (s.wire_mode == 0) {
            const auto st = hw::IoPower::instance().last();
            if (!ctx_.simulate && (!st.uart.device_ok || !st.uart.enabled || st.uart.console_on_uart)) {
                warn_note_ = true;
                return "! " + st.uart.summary + " (see PWR), or use GPIO mode";
            }
            return "Sends random bytes out of TX and checks they come back on RX";
        }
        if (s.wire_mode == 1 && (alt_function_pin(s.wire_a) || alt_function_pin(s.wire_b))) {
            warn_note_ = true;
            return "! G9-G11/G14/G15 lose their SPI/UART role until reboot";
        }
        if (s.wire_mode == 1) {
            return "A drives B high/low; free pins checked for shorts";
        }
        return "Tests every pair of the safe header pins";
    }

    std::string uart_device() const {
        const auto st = hw::IoPower::instance().last();
        if (!st.uart.device.empty()) {
            return st.uart.device;
        }
        return "/dev/serial0";
    }

    // ---- control -----------------------------------------------------------

    void start() {
        stop();
        passes_ = fails_ = streak_ = 0;
        found_.clear();
        detail_ = "";
        std::string error;
        if (ctx_.settings.wire_mode == 0 && !ctx_.simulate) {
            hw::SerialConfig c;
            c.port = hw::SerialPort::Header;
            c.device = "/dev/serial0";
            c.baud = baud_;
            link_ = hw::make_serial_for(c, ctx_.simulate);
            if (!link_ || !link_->open(c, error)) {
                link_.reset();
                toast(error.empty() ? "UART open failed" : error, Tone::Error);
                verdict_ = Verdict::Idle;
                detail_ = "UART did not open";
                return;
            }
            uint8_t junk[256];
            while (link_->read(junk, sizeof(junk)) > 0) {
            }
        }
        running_ = true;
        verdict_ = Verdict::Waiting;
        detail_ = "plug the wire in";
    }

    void stop() {
        if (link_) {
            link_->close();
            link_.reset();
        }
        hw::Gpio::instance().release_owner("wire");
        running_ = false;
        if (verdict_ == Verdict::Waiting) {
            verdict_ = Verdict::Idle;
        }
    }

    void record(bool ok, const std::string& detail, bool any_signal) {
        detail_ = detail;
        if (ok) {
            ++passes_;
            ++streak_;
            verdict_ = streak_ >= 2 ? Verdict::Pass : verdict_;
        } else {
            streak_ = 0;
            if (any_signal) {
                ++fails_;
                verdict_ = Verdict::Bad;
            } else {
                verdict_ = Verdict::Waiting;
            }
        }
    }

    // ---- UART loopback -------------------------------------------------------

    void uart_round() {
        std::vector<uint8_t> out(24);
        for (auto& b : out) {
            b = static_cast<uint8_t>(rng_());
        }
        if (!link_) {
            if (ctx_.simulate) {  // simulation: the wire is plugged in
                record(true, std::to_string(out.size()) + " bytes echoed OK", true);
            }
            return;
        }
        std::string error;
        if (!link_->write(out.data(), out.size(), error)) {
            record(false, "write failed: " + error, true);
            return;
        }
        std::vector<uint8_t> in;
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::milliseconds(20 + static_cast<int>(out.size() * 10000 / baud_));
        uint8_t buffer[128];
        while (in.size() < out.size() && std::chrono::steady_clock::now() < deadline) {
            const size_t n = link_->read(buffer, sizeof(buffer));
            if (n == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            in.insert(in.end(), buffer, buffer + n);
        }
        if (in.empty()) {
            record(false, "nothing back on RX", false);
            return;
        }
        int bit_errors = 0;
        for (size_t i = 0; i < out.size(); ++i) {
            const uint8_t got = i < in.size() ? in[i] : static_cast<uint8_t>(~out[i]);
            bit_errors += __builtin_popcount(static_cast<unsigned>(got ^ out[i]));
        }
        if (bit_errors == 0 && in.size() == out.size()) {
            record(true, std::to_string(out.size()) + " bytes echoed OK", true);
        } else {
            char msg[64];
            std::snprintf(msg, sizeof(msg), "%zu/%zu bytes, %d bad bits", in.size(), out.size(), bit_errors);
            record(false, msg, true);
        }
    }

    // ---- GPIO pair -------------------------------------------------------------

    // Returns 1 when `a` drives `b`, 0 when not, -1 on a claim error.
    int connected(int a, int b, std::string& error) {
        auto& gpio = hw::Gpio::instance();
        hw::LineConfig out{hw::Direction::Output, hw::Bias::Off, 0, hw::Edge::None};
        hw::LineConfig in_down{hw::Direction::Input, hw::Bias::Down, 0, hw::Edge::None};
        hw::LineConfig in_up{hw::Direction::Input, hw::Bias::Up, 0, hw::Edge::None};
        if (!gpio.claim(a, out, "wire", error) || !gpio.claim(b, in_down, "wire", error)) {
            return -1;
        }
        auto level = [&](int value) {
            gpio.write(a, value);
            if (ctx_.simulate) {
                gpio.sim_set_input(b, sim_wired(a, b) ? value : (gpio.config(b).bias == hw::Bias::Up ? 1 : 0));
            }
            settle();
            return gpio.read(b);
        };
        const int high = level(1);
        gpio.reconfigure(b, in_up, error);
        const int low = level(0);
        gpio.reconfigure(b, in_down, error);
        return (high == 1 && low == 0) ? 1 : 0;
    }

    bool sim_wired(int a, int b) const {
        // Simulation: pretend the suggested wire is plugged in.
        const auto& s = ctx_.settings;
        if (s.wire_mode == 1) {
            return (a == s.wire_a && b == s.wire_b) || (a == s.wire_b && b == s.wire_a);
        }
        return (a == 23 && b == 22) || (a == 22 && b == 23);
    }

    void gpio_round() {
        const auto& s = ctx_.settings;
        std::string error;
        const int c = connected(s.wire_a, s.wire_b, error);
        if (c < 0) {
            running_ = false;
            verdict_ = Verdict::Idle;
            detail_ = error;
            toast(error, Tone::Error);
            hw::Gpio::instance().release_owner("wire");
            return;
        }
        if (!c) {
            record(false, "no connection A to B", false);
            return;
        }
        // Look for shorts to the other free safe pins while A is high.
        auto& gpio = hw::Gpio::instance();
        std::string shorts;
        for (int p : safe_find_pins()) {
            if (p == s.wire_a || p == s.wire_b || (gpio.claimed(p) && gpio.owner(p) != "wire")) {
                continue;
            }
            hw::LineConfig in_down{hw::Direction::Input, hw::Bias::Down, 0, hw::Edge::None};
            std::string e;
            if (!gpio.claim(p, in_down, "wire", e)) {
                continue;
            }
            gpio.write(s.wire_a, 1);
            settle();
            if (!ctx_.simulate && gpio.read(p) == 1) {
                shorts += (shorts.empty() ? "" : ", ") + hw::gpio_name(p);
            }
            gpio.write(s.wire_a, 0);
            gpio.release(p);
        }
        if (!shorts.empty()) {
            record(false, "also touches " + shorts, true);
            return;
        }
        record(true, "A-B linked, no shorts", true);
    }

    // ---- find ------------------------------------------------------------------

    void find_round() {
        auto& gpio = hw::Gpio::instance();
        std::vector<int> usable;
        for (int p : safe_find_pins()) {
            if (!gpio.claimed(p) || gpio.owner(p) == "wire") {
                usable.push_back(p);
            }
        }
        std::vector<std::pair<int, int>> pairs;
        for (size_t i = 0; i < usable.size(); ++i) {
            for (size_t j = i + 1; j < usable.size(); ++j) {
                std::string error;
                // Every other pin floats as a pulled-down input meanwhile.
                for (int p : usable) {
                    if (p != usable[i] && p != usable[j]) {
                        gpio.release(p);
                    }
                }
                const int c = connected(usable[i], usable[j], error);
                if (c > 0) {
                    pairs.emplace_back(usable[i], usable[j]);
                }
                gpio.release(usable[i]);
                gpio.release(usable[j]);
            }
        }
        found_.clear();
        std::string detail;
        for (const auto& [a, b] : pairs) {
            found_.push_back(a);
            found_.push_back(b);
            const auto* pa = hw::header_pin_for_gpio(a);
            const auto* pb = hw::header_pin_for_gpio(b);
            if (!detail.empty()) {
                detail += ", ";
            }
            detail += "pin " + std::to_string(pa ? pa->number : a) + "-" +
                      std::to_string(pb ? pb->number : b);
        }
        if (pairs.empty()) {
            record(false, "no wire found", false);
        } else {
            record(true, "found: " + detail, true);
            if (pairs.size() > 1) {
                verdict_ = Verdict::Bad;
                detail_ = "several links: " + detail;
            }
        }
    }

    // ---- drawing ---------------------------------------------------------------

    static void draw_check(lv_obj_t* root, int cx, int cy, uint32_t color) {
        auto* ring = box(root, cx - 20, cy - 20, 40, 40, kNone, color, 20);
        lv_obj_set_style_border_width(ring, 3, 0);
        polyline(root,
                 {{static_cast<lv_value_precise_t>(cx - 10), static_cast<lv_value_precise_t>(cy + 1)},
                  {static_cast<lv_value_precise_t>(cx - 3), static_cast<lv_value_precise_t>(cy + 8)},
                  {static_cast<lv_value_precise_t>(cx + 11), static_cast<lv_value_precise_t>(cy - 8)}},
                 color, 5);
    }

    static void draw_cross(lv_obj_t* root, int cx, int cy, uint32_t color) {
        auto* ring = box(root, cx - 20, cy - 20, 40, 40, kNone, color, 20);
        lv_obj_set_style_border_width(ring, 3, 0);
        polyline(root,
                 {{static_cast<lv_value_precise_t>(cx - 8), static_cast<lv_value_precise_t>(cy - 8)},
                  {static_cast<lv_value_precise_t>(cx + 8), static_cast<lv_value_precise_t>(cy + 8)}},
                 color, 4);
        polyline(root,
                 {{static_cast<lv_value_precise_t>(cx + 8), static_cast<lv_value_precise_t>(cy - 8)},
                  {static_cast<lv_value_precise_t>(cx - 8), static_cast<lv_value_precise_t>(cy + 8)}},
                 color, 4);
    }

    void draw_wait(lv_obj_t* root, int cx, int cy, uint32_t color) const {
        auto* ring = box(root, cx - 20, cy - 20, 40, 40, kNone, color, 20);
        lv_obj_set_style_border_width(ring, 2, 0);
        const int lit = running_ ? (ticks_ / 8) % 3 : -1;
        for (int i = 0; i < 3; ++i) {
            box(root, cx - 11 + i * 9, cy - 2, 5, 5, i == lit ? color : theme().muted, kNone, 2);
        }
    }

    std::unique_ptr<hw::SerialLink> link_;
    std::mt19937 rng_{std::random_device{}()};
    uint32_t baud_{115200};
    bool running_{false};
    bool warn_note_{false};
    Verdict verdict_{Verdict::Idle};
    std::string detail_;
    std::vector<int> found_;
    int passes_{0};
    int fails_{0};
    int streak_{0};
    int focus_{0};
    int ticks_{0};
};

} // namespace

std::unique_ptr<Screen> make_wire_screen(AppContext& ctx) {
    return std::make_unique<WireScreen>(ctx);
}

} // namespace ui
