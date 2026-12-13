/*
 * RTX Analyzer - I2C: bus scan grid, setup and register read/write.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "board.h"
#include "gpio.h"
#include "i2c.h"

#include <algorithm>
#include <set>

namespace ui {
namespace {

enum class View {
    Scan,
    Setup,
    Access,
};

class I2cScreen final : public Screen {
public:
    using Screen::Screen;
    ~I2cScreen() override { close_bus(); }

    const char* tab_name() const override { return "I2C"; }

    void on_enter() override {
        if (!scanned_) {
            scan();
        }
    }

    void on_leave() override { close_bus(); }

    void build(lv_obj_t* root) override {
        const auto& c = ctx_.settings.i2c;
        const bool grove = c.port == hw::I2cPort::Grove;
        const int sda = c.port == hw::I2cPort::Soft ? c.sda_gpio : hw::kI2cSdaGpio;
        const int scl = c.port == hw::I2cPort::Soft ? c.scl_gpio : hw::kI2cSclGpio;
        if (grove) {
            text(root, 0, 23, "EXT 14P header not used (Grove, G4 HIGH)", theme().muted, theme().small, kScreenW,
                 LV_TEXT_ALIGN_CENTER);
        } else {
            draw_pin_strip(root, [&](int number) {
                const auto& pin = hw::ext_header()[static_cast<size_t>(number - 1)];
                if (pin.gpio == sda || pin.gpio == scl) {
                    return highlight_style();
                }
                return usage_style(number);
            });
        }
        draw_grove(root, ctx_.settings.grove_left, grove_cells(grove ? "i2c" : "", grove));
        switch (view_) {
            case View::Scan:
                build_scan(root);
                break;
            case View::Setup:
                build_setup(root);
                break;
            case View::Access:
                build_access(root);
                break;
        }
    }

    std::vector<Hint> hints() const override {
        switch (view_) {
            case View::Scan:
                return {{"R", "rescan"},
                        {LV_SYMBOL_NEW_LINE, "read/write", true},
                        {"S", "setup"},
                        {"Esc", "home"}};
            case View::Setup:
                return {{LV_SYMBOL_UP LV_SYMBOL_DOWN, "row"},
                        {LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, "change"},
                        {"R", "scan", true},
                        {"Esc", "back"}};
            case View::Access:
                return {{LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, "change"},
                        {LV_SYMBOL_NEW_LINE, "edit/run", true},
                        {"R", "read"},
                        {"W", "write"},
                        {"Esc", "back"}};
        }
        return {};
    }

    bool on_key(const Key& key) override {
        switch (view_) {
            case View::Scan:
                return scan_key(key);
            case View::Setup:
                return form_key(key, setup_fields(), true);
            case View::Access:
                if (key.is('r')) {
                    do_transfer(false);
                    return true;
                }
                if (key.is('w')) {
                    do_transfer(true);
                    return true;
                }
                return form_key(key, access_fields(), false);
        }
        return false;
    }

private:
    bool open_bus(std::string& error) {
        if (bus_) {
            return true;
        }
        auto& c = ctx_.settings.i2c;
        if (c.port == hw::I2cPort::Grove && !ctx_.simulate) {
            if (!set_grove_mux(ctx_, true, error)) {
                return false;
            }
        }
        bus_ = hw::make_i2c_for(c, ctx_.simulate);
        if (!bus_->open(c, error)) {
            bus_.reset();
            release_grove_mux();
            return false;
        }
        return true;
    }

    void close_bus() {
        if (bus_) {
            bus_->close();
            bus_.reset();
        }
        if (ctx_.settings.i2c.port == hw::I2cPort::Grove) {
            release_grove_mux();
        }
    }

    void scan() {
        close_bus();
        found_.clear();
        scanned_ = true;
        std::string error;
        if (!open_bus(error)) {
            status_ = error;
            return;
        }
        for (int address = 0x03; address <= 0x77; ++address) {
            if (bus_->probe(static_cast<uint8_t>(address))) {
                found_.insert(address);
            }
        }
        status_ = std::to_string(found_.size()) + " device" + (found_.size() == 1 ? "" : "s") + " on " +
                  bus_->describe();
        if (!found_.empty() && found_.count(cursor_) == 0) {
            cursor_ = *found_.begin();
        }
    }

    static bool internal(int address) {
        return address == 0x10 || address == 0x32 || address == 0x34 || address == 0x4F || address == 0x68;
    }

    void build_scan(lv_obj_t* root) {
        const auto& t = theme();
        const lv_font_t* f = t.small;
        const int left = ctx_.settings.grove_left ? 20 : 4;
        const int gx = left + 16;
        constexpr int kCellW = 12;
        constexpr int kCellH = 10;
        const int gy = 41;
        const int lh = line_height(f);
        for (int c = 0; c < 16; ++c) {
            text(root, gx + c * kCellW, gy, hex_byte(static_cast<unsigned>(c)).substr(1), t.muted, f, kCellW,
                 LV_TEXT_ALIGN_CENTER);
        }
        for (int r = 0; r < 8; ++r) {
            const int y = gy + 10 + r * kCellH;
            text(root, left, y + (kCellH - lh) / 2, hex_byte(static_cast<unsigned>(r * 16)), t.muted, f);
            for (int c = 0; c < 16; ++c) {
                const int address = r * 16 + c;
                const int x = gx + c * kCellW;
                const bool valid = address >= 0x03 && address <= 0x77;
                const bool found = found_.count(address) != 0;
                const bool on = address == cursor_;
                uint32_t bg = kNone;
                uint32_t fg = t.muted;
                std::string label = valid ? "--" : "";
                if (found) {
                    label = hex_byte(static_cast<unsigned>(address));
                    bg = internal(address) ? t.link : t.out;
                    fg = 0x000000;
                }
                if (on) {
                    bg = t.accent;
                    fg = t.accent_fg;
                    if (!found && valid) {
                        label = hex_byte(static_cast<unsigned>(address));
                    }
                }
                if (bg != kNone) {
                    box(root, x, y, kCellW - 1, kCellH - 1, bg, kNone, 1);
                }
                text(root, x, y + (kCellH - 1 - lh) / 2, label, fg, f, kCellW - 1, LV_TEXT_ALIGN_CENTER);
            }
        }

        const int px = gx + 16 * kCellW + 4;
        const int pw = (ctx_.settings.grove_left ? 318 : 302) - px;
        box(root, px, gy, pw, 98, kNone, t.border, 2);
        text(root, px + 4, gy + 3, "0x" + hex_byte(static_cast<unsigned>(cursor_)), t.accent, t.big);
        const bool found = found_.count(cursor_) != 0;
        text(root, px + 4, gy + 22, found ? hw::i2c_guess(static_cast<uint8_t>(cursor_)) : "no ACK", t.text, f, pw - 6);
        if (found) {
            chip(root, px + 4, gy + 34, internal(cursor_) ? "internal" : "external", internal(cursor_) ? t.link : t.out,
                 0x000000, f);
        }
        text(root, px + 4, gy + 50, "BUS", t.dim, f);
        text(root, px + 24, gy + 50, ctx_.settings.i2c.port == hw::I2cPort::Soft ? "soft" : ctx_.settings.i2c.device.substr(5),
             t.text, f, pw - 26);
        text(root, px + 4, gy + 61, "SPD", t.dim, f);
        text(root, px + 24, gy + 61,
             ctx_.settings.i2c.port == hw::I2cPort::Soft ? human_hz(ctx_.settings.i2c.speed_hz) : "kernel", t.text, f);
        text(root, px + 4, gy + 72, "FND", t.dim, f);
        text(root, px + 24, gy + 72, std::to_string(found_.size()) + " dev", t.text, f);
        if (!last_result_.empty() && last_address_ == cursor_) {
            text(root, px + 4, gy + 84, last_result_, t.out, f, pw - 6);
        }

        const bool shared = ctx_.settings.i2c.port != hw::I2cPort::Soft;
        text(root, left, 143, shared ? "! bus shared with keyboard, IMU, RTC, codec" : status_,
             shared ? t.warn : t.dim, f, 300);
        if (shared && !status_.empty()) {
            text(root, left, 132, status_, t.dim, f, 300);
        }
    }

    bool scan_key(const Key& key) {
        switch (key.code) {
            case kKeyLeft:
                cursor_ = std::max(0x03, cursor_ - 1);
                return true;
            case kKeyRight:
                cursor_ = std::min(0x77, cursor_ + 1);
                return true;
            case kKeyUp:
                cursor_ = std::max(0x03, cursor_ - 16);
                return true;
            case kKeyDown:
                cursor_ = std::min(0x77, cursor_ + 16);
                return true;
            case kKeyEnter:
                view_ = View::Access;
                focus_ = 0;
                return true;
            default:
                break;
        }
        if (key.is('r')) {
            scan();
            return true;
        }
        if (key.is('s')) {
            view_ = View::Setup;
            focus_ = 0;
            return true;
        }
        if (key.is('n')) {
            // Jump to the next found device.
            auto it = found_.upper_bound(cursor_);
            if (it == found_.end()) {
                it = found_.begin();
            }
            if (it != found_.end()) {
                cursor_ = *it;
            }
            return true;
        }
        return false;
    }

    std::vector<Field> setup_fields() {
        auto& c = ctx_.settings.i2c;
        std::vector<Field> list;
        Field port{"Port"};
        port.options = {"EXT", "GROVE", "SOFT"};
        port.selected = static_cast<int>(c.port);
        port.change = [this, &c](int d) {
            close_bus();
            c.port = static_cast<hw::I2cPort>((static_cast<int>(c.port) + d + 3) % 3);
            if (c.port == hw::I2cPort::Soft && (c.sda_gpio == 2 || c.scl_gpio == 3)) {
                c.sda_gpio = 22;
                c.scl_gpio = 23;
            }
            changed();
        };
        list.push_back(port);
        if (c.port == hw::I2cPort::Soft) {
            Field sda{"SDA pin", hw::gpio_with_pin(c.sda_gpio)};
            sda.change = [this, &c](int d) {
                c.sda_gpio = hw::cycle_gpio(c.sda_gpio, d);
                changed();
            };
            list.push_back(sda);
            Field scl{"SCL pin", hw::gpio_with_pin(c.scl_gpio)};
            scl.change = [this, &c](int d) {
                c.scl_gpio = hw::cycle_gpio(c.scl_gpio, d);
                changed();
            };
            list.push_back(scl);
            Field speed{"Speed", human_hz(c.speed_hz)};
            speed.change = [this, &c](int d) {
                c.speed_hz = cycle_preset(hw::i2c_speeds(), c.speed_hz, d);
                changed();
            };
            list.push_back(speed);
            Field pull{"Pull-ups"};
            pull.options = {"INTERNAL", "EXTERNAL"};
            pull.selected = c.internal_pullups ? 0 : 1;
            pull.note = "~50k inside";
            pull.change = [this, &c](int) {
                c.internal_pullups = !c.internal_pullups;
                changed();
            };
            list.push_back(pull);
        } else {
            const auto devices = hw::list_i2c_devices();
            Field dev{"Device", c.device};
            dev.note = devices.empty() ? "none found" : std::to_string(devices.size()) + " buses";
            dev.change = [this, &c, devices](int d) {
                if (devices.empty()) {
                    return;
                }
                auto it = std::find(devices.begin(), devices.end(), c.device);
                int i = it == devices.end() ? 0 : static_cast<int>(it - devices.begin()) + d;
                const int n = static_cast<int>(devices.size());
                c.device = devices[static_cast<size_t>((i % n + n) % n)];
                changed();
            };
            list.push_back(dev);
            Field speed{"Speed", "set by kernel"};
            speed.note = "dtparam=i2c_arm_baudrate";
            list.push_back(speed);
        }
        Field go{"", "Scan bus " LV_SYMBOL_RIGHT};
        go.activate = [this] {
            scan();
            view_ = View::Scan;
        };
        list.push_back(go);
        return list;
    }

    void changed() {
        close_bus();
        scanned_ = false;
        ctx_.save();
    }

    void build_setup(lv_obj_t* root) {
        const auto& t = theme();
        auto list = setup_fields();
        focus_ = std::clamp(focus_, 0, static_cast<int>(list.size()) - 1);
        const int fx = ctx_.settings.grove_left ? 22 : 6;
        draw_form(root, fx, 42, 292, 56, 7, list, focus_, 0, 14);
        std::string note;
        switch (ctx_.settings.i2c.port) {
            case hw::I2cPort::Header:
                note = "SDA pin 8 (G2)  SCL pin 10 (G3)  GND pin 4";
                break;
            case hw::I2cPort::Grove:
                note = "SDA yellow  SCL white  (G4 HIGH)";
                break;
            case hw::I2cPort::Soft:
                note = "Bit-banged open-drain, any free header GPIOs";
                break;
        }
        text(root, fx, 134, note, t.dim, t.small, 292);
        text(root, fx, 144, status_, t.muted, t.small, 292);
    }

    std::vector<Field> access_fields() {
        std::vector<Field> list;
        Field addr{"Address", "0x" + hex_byte(static_cast<unsigned>(cursor_))};
        addr.note = found_.count(cursor_) ? hw::i2c_guess(static_cast<uint8_t>(cursor_)) : "not found in scan";
        addr.change = [this](int d) { cursor_ = std::clamp(cursor_ + d, 0x03, 0x77); };
        list.push_back(addr);

        Field reg{"Register", has_reg_ ? "0x" + hex_byte(reg_) : "none"};
        reg.note = "Enter to set, Bksp none";
        reg.change = [this](int d) {
            has_reg_ = true;
            reg_ = static_cast<unsigned>((static_cast<int>(reg_) + d + 256) % 256);
        };
        reg.activate = [this] {
            ctx_.shell->prompt("Register (hex)", has_reg_ ? hex_byte(reg_) : "", "empty = raw read/write",
                               [this](const std::string& v) {
                                   std::vector<uint8_t> bytes;
                                   std::string error;
                                   if (v.empty()) {
                                       has_reg_ = false;
                                   } else if (parse_hex_bytes(v, bytes, error) && !bytes.empty()) {
                                       has_reg_ = true;
                                       reg_ = bytes[0];
                                   } else {
                                       toast("bad hex", Tone::Error);
                                   }
                               });
        };
        list.push_back(reg);

        Field count{"Read n", std::to_string(read_count_)};
        count.note = "bytes";
        count.change = [this](int d) { read_count_ = std::clamp(read_count_ + d, 1, 32); };
        list.push_back(count);

        Field data{"Write", write_hex_.empty() ? "(empty)" : write_hex_};
        data.activate = [this] {
            ctx_.shell->prompt("Bytes to write (hex)", write_hex_, "e.g. 00 AF or 0x01,0x02",
                               [this](const std::string& v) { write_hex_ = v; });
        };
        list.push_back(data);

        Field read{"", "Read " LV_SYMBOL_RIGHT};
        read.activate = [this] { do_transfer(false); };
        list.push_back(read);
        Field write{"", "Write " LV_SYMBOL_RIGHT};
        write.activate = [this] { do_transfer(true); };
        list.push_back(write);
        return list;
    }

    void build_access(lv_obj_t* root) {
        const auto& t = theme();
        auto list = access_fields();
        focus_ = std::clamp(focus_, 0, static_cast<int>(list.size()) - 1);
        const int fx = ctx_.settings.grove_left ? 22 : 6;
        draw_form(root, fx, 42, 292, 60, 6, list, focus_, 0, 14);
        const int y = 127;
        box(root, fx, y, 292, 27, t.code_bg, kNone, 3);
        for (size_t i = 0; i < results_.size() && i < 2; ++i) {
            const auto& line = results_[results_.size() - 1 - i];
            text(root, fx + 4, y + 3 + static_cast<int>(i) * 11, line, i == 0 ? t.text : t.muted, t.small, 284);
        }
    }

    void do_transfer(bool write) {
        std::string error;
        if (!open_bus(error)) {
            toast(error, Tone::Error);
            return;
        }
        std::vector<uint8_t> tx;
        if (has_reg_) {
            tx.push_back(static_cast<uint8_t>(reg_));
        }
        if (write) {
            std::vector<uint8_t> payload;
            if (!parse_hex_bytes(write_hex_, payload, error)) {
                toast(error, Tone::Error);
                return;
            }
            tx.insert(tx.end(), payload.begin(), payload.end());
            if (tx.empty()) {
                toast("nothing to write", Tone::Warn);
                return;
            }
        }
        std::vector<uint8_t> rx;
        const bool ok = bus_->transfer(static_cast<uint8_t>(cursor_), tx, rx, write ? 0 : static_cast<size_t>(read_count_),
                                       error);
        std::string line = "0x" + hex_byte(static_cast<unsigned>(cursor_)) + " ";
        if (!ok) {
            line += "ERR " + error;
        } else if (write) {
            line += "W " + hex_bytes(tx) + " ACK";
        } else {
            line += (has_reg_ ? "R[" + hex_byte(reg_) + "] " : std::string("R ")) + hex_bytes(rx);
            last_result_ = hex_bytes(rx, 6);
            last_address_ = cursor_;
        }
        results_.push_back(line);
        if (results_.size() > 20) {
            results_.erase(results_.begin());
        }
    }

    bool form_key(const Key& key, std::vector<Field> list, bool setup) {
        const int count = static_cast<int>(list.size());
        switch (key.code) {
            case kKeyEsc:
                view_ = View::Scan;
                return true;
            case kKeyUp:
                focus_ = (focus_ - 1 + count) % count;
                return true;
            case kKeyDown:
                focus_ = (focus_ + 1) % count;
                return true;
            case kKeyLeft:
            case kKeyRight: {
                auto& f = list[static_cast<size_t>(focus_)];
                if (f.change) {
                    f.change(key.code == kKeyRight ? 1 : -1);
                }
                return true;
            }
            case kKeyEnter: {
                auto& f = list[static_cast<size_t>(focus_)];
                if (f.activate) {
                    f.activate();
                }
                return true;
            }
            case kKeyBackspace:
                if (!setup && focus_ == 1) {
                    has_reg_ = false;
                }
                return true;
            default:
                break;
        }
        if (setup && key.is('r')) {
            scan();
            view_ = View::Scan;
            return true;
        }
        return false;
    }

    View view_{View::Scan};
    std::unique_ptr<hw::I2cBus> bus_;
    std::set<int> found_;
    bool scanned_{false};
    int cursor_{0x3C};
    int focus_{0};
    std::string status_;
    bool has_reg_{true};
    unsigned reg_{0};
    int read_count_{2};
    std::string write_hex_;
    std::vector<std::string> results_;
    std::string last_result_;
    int last_address_{-1};
};

} // namespace

std::unique_ptr<Screen> make_i2c_screen(AppContext& ctx) {
    return std::make_unique<I2cScreen>(ctx);
}

} // namespace ui
