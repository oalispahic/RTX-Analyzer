/*
 * RTX Analyzer - I2C: bus scan grid, setup and register read/write.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "live_hub.h"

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

    std::string title() const override {
        switch (view_) {
            case View::Scan: return "I2C scan";
            case View::Setup: return "I2C setup";
            case View::Access: return "0x" + hex_byte(static_cast<unsigned>(cursor_));
        }
        return "I2C";
    }
    std::string subtitle() const override {
        const auto& c = ctx_.settings.i2c;
        const std::string bus = c.port == hw::I2cPort::Soft
                                    ? "soft " + hw::gpio_name(c.sda_gpio) + "/" + hw::gpio_name(c.scl_gpio)
                                    : (c.device.rfind("/dev/", 0) == 0 ? c.device.substr(5) : c.device);
        if (view_ == View::Access) {
            return found_.count(cursor_) ? hw::i2c_guess(static_cast<uint8_t>(cursor_)) : "read · write";
        }
        if (!scanned_) {
            return bus;
        }
        return bus + " · " + std::to_string(found_.size()) + " device" + (found_.size() == 1 ? "" : "s");
    }
    uint32_t pad_color(int number) const override {
        const auto& c = ctx_.settings.i2c;
        if (c.port == hw::I2cPort::Header) {
            return pads_with(number, {8, 10});
        }
        if (c.port == hw::I2cPort::Soft) {
            const int g = hw::ext_header()[static_cast<size_t>(number - 1)].gpio;
            if (g == c.sda_gpio || g == c.scl_gpio) return theme().accent;
        }
        return usage_color(number);
    }
    PinMapMode pin_map_mode() const override { return PinMapMode::I2c; }

    void build(lv_obj_t* root) override {
        switch (view_) {
            case View::Scan: build_scan(root); break;
            case View::Setup: build_setup(root); break;
            case View::Access: build_access(root); break;
        }
    }

    std::vector<Hint> hints() const override {
        switch (view_) {
            case View::Scan:
                return {{"↑↓", "Device"}, {"↵", "Read", true}, {"R", "Rescan"}, {"S", "Setup"}, {"Esc", "Home"}};
            case View::Setup:
                return {{"↑↓", "Row"}, {"‹ ›", "Change"}, {"R", "Scan", true}, {"Esc", "Back"}};
            case View::Access:
                return {{"↑↓", "Row"}, {"‹ ›", "Change"}, {"R", "Read", true}, {"W", "Write"}, {"Esc", "Back"}};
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
        std::string line = status_ + (found_.empty() ? "" : ":");
        for (int address : found_) {
            line += " 0x" + hex_byte(static_cast<unsigned>(address));
        }
        live::Hub::instance().line(live::Channel::I2c, line);
        if (!found_.empty() && found_.count(cursor_) == 0) {
            cursor_ = *found_.begin();
        }
    }

    static bool internal(int address) {
        return address == 0x10 || address == 0x32 || address == 0x34 || address == 0x4F || address == 0x68;
    }

    std::vector<int> devices() const { return std::vector<int>(found_.begin(), found_.end()); }

    void build_scan(lv_obj_t* root) {
        const auto& t = theme();
        const auto list = devices();
        const int count = static_cast<int>(list.size());
        const int top = kContentY + 1;
        if (count == 0) {
            card(root, 8, top, 186, 100, false, 8);
            text(root, 18, top + 12, status_.empty() ? "No devices" : "Bus error", t.text, t.strong);
            text(root, 18, top + 34, status_.empty() ? "Nothing answered on the bus." : status_, t.dim, t.font, 168);
            text(root, 18, top + 74, "R to rescan · S for setup", t.dim, t.font, 168);
        }
        int sel = 0;
        for (int i = 0; i < count; ++i) {
            if (list[static_cast<size_t>(i)] == cursor_) sel = i;
        }
        constexpr int kVisible = 4;
        list_top_ = clamp_scroll(sel, list_top_, kVisible, count);
        for (int i = 0; i < kVisible && list_top_ + i < count; ++i) {
            const int index = list_top_ + i;
            const int a = list[static_cast<size_t>(index)];
            const bool on = a == cursor_;
            const int y = top + i * 25;
            card(root, 8, y, 172, 23, on, 6);
            text_mid(root, 16, y, 23, "0x" + hex_byte(static_cast<unsigned>(a)), on ? t.accent : t.text, t.mono);
            const bool in = internal(a);
            const std::string tag = in ? "INT" : "EXT";
            const int tw = text_width(tag, t.mono_s) + 8;
            chip(root, 174 - tw, y + 5, tag, in ? t.link : t.accent, t.accent_fg, t.mono_s, 4, 14);
            text_dots(root, 58, y + (23 - line_height(t.value)) / 2, short_name(a), t.text, t.value, 174 - tw - 62);
        }
        if (count > kVisible) {
            scroll_bar(root, 184, top, 98, list_top_, kVisible, count);
        }

        // Detail panel.
        const int px = 200;
        const int pw = 112;
        box(root, px, top, pw, 100, t.field, kNone, 8);
        text(root, px + 8, top + 6, "0x" + hex_byte(static_cast<unsigned>(cursor_)), t.accent, t.mono_xl);
        const bool found = found_.count(cursor_) != 0;
        text_dots(root, px + 8, top + 31, found ? short_name(cursor_) : "no ACK", t.text, t.value, pw - 14);
        if (found) {
            const bool in = internal(cursor_);
            chip(root, px + 8, top + 50, in ? "internal" : "external", in ? t.link : t.accent, t.accent_fg, t.value, 5,
                 17, 0, 4);
        }
        if (!last_result_.empty() && last_address_ == cursor_) {
            text(root, px + 8, top + 72, last_result_, t.out, t.mono_s, pw - 14);
        } else {
            text(root, px + 8, top + 70, "Enter to read or write", t.dim, t.font, pw - 14);
            lv_label_set_long_mode(lv_obj_get_child(root, -1), LV_LABEL_LONG_MODE_WRAP);
        }
    }

    // Device name without the bus notes ("SSD1306 OLED").
    std::string short_name(int a) const {
        std::string name = hw::i2c_guess(static_cast<uint8_t>(a));
        const auto cut = name.find(" (");
        if (cut != std::string::npos) {
            name = name.substr(0, cut);
        }
        return name.empty() ? "device" : name;
    }

    void step_device(int dir) {
        const auto list = devices();
        if (list.empty()) {
            return;
        }
        auto it = std::find(list.begin(), list.end(), cursor_);
        int i = it == list.end() ? 0 : static_cast<int>(it - list.begin()) + dir;
        const int n = static_cast<int>(list.size());
        cursor_ = list[static_cast<size_t>((i % n + n) % n)];
    }

    bool scan_key(const Key& key) {
        switch (key.code) {
            case kKeyUp:
            case kKeyLeft:
                step_device(-1);
                return true;
            case kKeyDown:
            case kKeyRight:
                step_device(1);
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
            step_device(1);
            return true;
        }
        return false;
    }

    std::vector<Field> setup_fields() {
        auto& c = ctx_.settings.i2c;
        std::vector<Field> list;
        Field port{"Port"};
        port.options = {"Header", "Grove", "Soft"};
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
            pull.options = {"Internal", "External"};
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
        Field go{"", "Scan bus"};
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
        constexpr int kVisible = 3;
        setup_scroll_ = clamp_scroll(focus_, setup_scroll_, kVisible, static_cast<int>(list.size()));
        draw_form(root, 8, kContentY + 1, 302, 72, kVisible, list, focus_, setup_scroll_, 25);
        std::string note;
        switch (ctx_.settings.i2c.port) {
            case hw::I2cPort::Header: note = "SDA 8 · SCL 10 · GND 4 · shared with keyboard"; break;
            case hw::I2cPort::Grove: note = "SDA yellow · SCL white · G4 high"; break;
            case hw::I2cPort::Soft: note = "Bit-banged on any free header pins"; break;
        }
        text_dots(root, 8, kContentY + 82, note, t.dim, t.font, 302);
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

        Field read{"", "Read"};
        read.activate = [this] { do_transfer(false); };
        list.push_back(read);
        Field write{"", "Write"};
        write.activate = [this] { do_transfer(true); };
        list.push_back(write);
        return list;
    }

    void build_access(lv_obj_t* root) {
        const auto& t = theme();
        auto list = access_fields();
        focus_ = std::clamp(focus_, 0, static_cast<int>(list.size()) - 1);
        constexpr int kVisible = 3;
        access_scroll_ = clamp_scroll(focus_, access_scroll_, kVisible, static_cast<int>(list.size()));
        draw_form(root, 8, kContentY + 1, 302, 72, kVisible, list, focus_, access_scroll_, 25);
        const int y = kContentY + 77;
        box(root, 8, y, 304, 25, t.code_bg, kNone, 6);
        if (results_.empty()) {
            text_mid(root, 16, y, 25, "R reads, W writes", t.dim, t.font);
        } else {
            const auto& line = results_.back();
            text_dots(root, 16, y + (25 - line_height(t.mono)) / 2, line,
                      line.find("ERR") != std::string::npos ? t.error : t.out, t.mono, 290);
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
        live::Hub::instance().line(live::Channel::I2c, line);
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
    int list_top_{0};
    int setup_scroll_{0};
    int access_scroll_{0};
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
