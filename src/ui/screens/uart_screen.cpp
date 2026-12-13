/*
 * RTX Analyzer - UART: setup form and terminal.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "board.h"
#include "gpio.h"
#include "serial.h"
#include "timing.h"

#include <algorithm>
#include <cstdio>
#include <deque>

namespace ui {
namespace {

struct LogEntry {
    uint64_t at_ms;
    bool rx;
    std::vector<uint8_t> data;
    bool info{false};
};

class UartScreen final : public Screen {
public:
    using Screen::Screen;
    ~UartScreen() override { close_link(); }

    const char* tab_name() const override { return "UART"; }

    // The terminal's TX line takes typed text, so F/X/Z/C stay letters.
    bool captures_keys() const override { return terminal_; }

    void build(lv_obj_t* root) override {
        if (terminal_) {
            build_terminal(root);
        } else {
            build_setup(root);
        }
    }

    std::vector<Hint> hints() const override {
        if (terminal_) {
            return {{LV_SYMBOL_NEW_LINE, "send", true},
                    {LV_SYMBOL_UP LV_SYMBOL_DOWN, "scroll"},
                    {"/", "cmds"},
                    {"Esc", "setup"}};
        }
        return {{LV_SYMBOL_UP LV_SYMBOL_DOWN, "row"},
                {LV_SYMBOL_LEFT LV_SYMBOL_RIGHT, "change"},
                {"O", "open", true},
                {"Esc", "home"}};
    }

    bool on_key(const Key& key) override {
        return terminal_ ? terminal_key(key) : setup_key(key);
    }

    void on_tick() override {
        if (!link_ || !link_->is_open()) {
            return;
        }
        uint8_t buffer[512];
        bool got_any = false;
        while (true) {
            const size_t n = link_->read(buffer, sizeof(buffer));
            if (n == 0) {
                break;
            }
            got_any = true;
            rx_bytes_ += n;
            for (size_t i = 0; i < n; ++i) {
                pending_.push_back(buffer[i]);
                if (buffer[i] == '\n' && !ctx_.settings.uart_options.hex_view) {
                    flush_pending();
                }
            }
            if (pending_.size() >= 48) {
                flush_pending();
            }
        }
        const uint64_t now = hw::now_ms();
        if (got_any) {
            last_rx_ = now;
        }
        if (!pending_.empty() && now - last_rx_ > 80) {
            flush_pending();
        }
        if (got_any || dirty_log_) {
            dirty_log_ = false;
            invalidate();
        }
    }

private:
    // ------------------------------------------------------------------ setup
    std::vector<Field> fields() {
        auto& c = ctx_.settings.uart;
        auto& o = ctx_.settings.uart_options;
        std::vector<Field> list;

        Field port{"Port"};
        port.options = {"EXT", "GROVE", "USB", "SOFT"};
        port.selected = static_cast<int>(c.port);
        port.change = [this, &c](int d) {
            c.port = static_cast<hw::SerialPort>((static_cast<int>(c.port) + d + 4) % 4);
            const auto devices = hw::list_serial_devices(c.port);
            if (c.port == hw::SerialPort::Usb) {
                c.device = devices.empty() ? "/dev/ttyUSB0" : devices.front();
            } else if (c.port != hw::SerialPort::Soft) {
                c.device = devices.empty() ? "/dev/serial0" : devices.front();
            }
            save_soon();
        };
        list.push_back(port);

        if (c.port == hw::SerialPort::Soft) {
            Field tx{"TX pin", hw::gpio_with_pin(c.tx_gpio)};
            tx.change = [this, &c](int d) {
                c.tx_gpio = hw::cycle_gpio(c.tx_gpio, d);
                save_soon();
            };
            list.push_back(tx);
            Field rx{"RX pin", hw::gpio_with_pin(c.rx_gpio)};
            rx.change = [this, &c](int d) {
                c.rx_gpio = hw::cycle_gpio(c.rx_gpio, d);
                save_soon();
            };
            list.push_back(rx);
        } else {
            const auto devices = hw::list_serial_devices(c.port);
            Field dev{"Device", c.device};
            dev.note = devices.empty() ? "none found" : std::to_string(devices.size()) + " found";
            dev.change = [this, &c, devices](int d) {
                if (devices.empty()) {
                    return;
                }
                auto it = std::find(devices.begin(), devices.end(), c.device);
                int index = it == devices.end() ? 0 : static_cast<int>(it - devices.begin()) + d;
                index = (index % static_cast<int>(devices.size()) + static_cast<int>(devices.size())) %
                        static_cast<int>(devices.size());
                c.device = devices[static_cast<size_t>(index)];
                save_soon();
            };
            dev.activate = [this, &c] {
                ctx_.shell->prompt("Serial device path", c.device, "e.g. /dev/ttyACM0", [this, &c](const std::string& v) {
                    if (!v.empty()) {
                        c.device = v;
                        save_soon();
                    }
                });
            };
            list.push_back(dev);
        }

        Field baud{"Baud", std::to_string(c.baud)};
        baud.note = c.port == hw::SerialPort::Soft ? "max " + std::to_string(hw::soft_uart_max_baud()) : "";
        baud.change = [this, &c](int d) {
            c.baud = cycle_preset(hw::standard_bauds(), c.baud, d);
            save_soon();
        };
        baud.activate = [this, &c] {
            ctx_.shell->prompt("Custom baud rate", std::to_string(c.baud), "any integer, e.g. 31250 or 250k",
                               [this, &c](const std::string& v) {
                                   const uint32_t value = parse_number(v, 0);
                                   if (value >= 50 && value <= 4000000) {
                                       c.baud = value;
                                       save_soon();
                                   } else {
                                       toast("baud must be 50..4000000", Tone::Error);
                                   }
                               });
        };
        list.push_back(baud);

        Field bits{"Data"};
        bits.options = {"5", "6", "7", "8"};
        bits.selected = c.data_bits - 5;
        bits.change = [this, &c](int d) {
            c.data_bits = std::clamp(c.data_bits + d, 5, 8);
            save_soon();
        };
        list.push_back(bits);

        Field parity{"Parity"};
        parity.options = {"NONE", "EVEN", "ODD"};
        parity.selected = static_cast<int>(c.parity);
        parity.change = [this, &c](int d) {
            c.parity = static_cast<hw::Parity>((static_cast<int>(c.parity) + d + 3) % 3);
            save_soon();
        };
        list.push_back(parity);

        Field stop{"Stop"};
        stop.options = {"1", "2"};
        stop.selected = c.stop_bits - 1;
        stop.change = [this, &c](int) {
            c.stop_bits = c.stop_bits == 1 ? 2 : 1;
            save_soon();
        };
        list.push_back(stop);

        Field flow{"Flow"};
        flow.options = {"NONE", "RTS/CTS", "XON"};
        flow.selected = static_cast<int>(c.flow);
        flow.enabled = c.port != hw::SerialPort::Soft;
        flow.change = [this, &c](int d) {
            c.flow = static_cast<hw::FlowControl>((static_cast<int>(c.flow) + d + 3) % 3);
            save_soon();
        };
        list.push_back(flow);

        Field eol{"TX end"};
        eol.options = {"none", "CR", "LF", "CRLF"};
        eol.selected = static_cast<int>(o.eol);
        eol.change = [this, &o](int d) {
            o.eol = static_cast<core::LineEnding>((static_cast<int>(o.eol) + d + 4) % 4);
            save_soon();
        };
        list.push_back(eol);

        Field view{"View"};
        view.options = {"ASCII", "HEX"};
        view.selected = o.hex_view ? 1 : 0;
        view.change = [this, &o](int) {
            o.hex_view = !o.hex_view;
            save_soon();
        };
        list.push_back(view);

        Field send{"Send as"};
        send.options = {"TEXT", "HEX"};
        send.selected = o.hex_send ? 1 : 0;
        send.change = [this, &o](int) {
            o.hex_send = !o.hex_send;
            save_soon();
        };
        list.push_back(send);

        Field echo{"Echo TX"};
        echo.options = {"ON", "OFF"};
        echo.selected = o.echo ? 0 : 1;
        echo.change = [this, &o](int) {
            o.echo = !o.echo;
            save_soon();
        };
        list.push_back(echo);

        Field open{"", "Open terminal " LV_SYMBOL_RIGHT};
        open.activate = [this] { open_terminal(); };
        list.push_back(open);
        return list;
    }

    void build_setup(lv_obj_t* root) {
        const auto& t = theme();
        const auto& c = ctx_.settings.uart;
        const bool side = c.port == hw::SerialPort::Grove;
        const bool usb = c.port == hw::SerialPort::Usb;
        const int tx = c.port == hw::SerialPort::Soft ? c.tx_gpio : hw::kUartTxGpio;
        const int rx = c.port == hw::SerialPort::Soft ? c.rx_gpio : hw::kUartRxGpio;

        if (side || usb) {
            text(root, 0, 23, side ? "EXT 14P header not used" : "USB serial - no header pins used", t.muted,
                 t.small, kScreenW, LV_TEXT_ALIGN_CENTER);
        } else {
            draw_pin_strip(root, [&](int number) {
                const auto& pin = hw::ext_header()[static_cast<size_t>(number - 1)];
                if (pin.gpio == tx || pin.gpio == rx) {
                    return highlight_style();
                }
                if (number == 4) {
                    return PinStyle{t.in, 0x000000};
                }
                return usage_style(number);
            });
            text(root, 289, 22, LV_SYMBOL_UP " in", t.accent, t.small);
        }
        draw_grove(root, ctx_.settings.grove_left, grove_cells(side ? "uart" : "", side));

        auto list = fields();
        focus_ = std::clamp(focus_, 0, static_cast<int>(list.size()) - 1);
        constexpr int kVisible = 6;
        scroll_ = clamp_scroll(focus_, scroll_, kVisible, static_cast<int>(list.size()));
        const int fx = ctx_.settings.grove_left ? 22 : 6;
        draw_form(root, fx, 42, 292, 56, kVisible, list, focus_, scroll_, 15);

        std::string wiring;
        switch (c.port) {
            case hw::SerialPort::Header:
                wiring = "TX pin 12 (G14)  RX pin 14 (G15)  GND pin 4";
                break;
            case hw::SerialPort::Grove:
                wiring = "TX yellow  RX white  GND black  (G4 LOW)";
                break;
            case hw::SerialPort::Usb:
                wiring = "USB-serial adapter or USB gadget (ttyGS0)";
                break;
            case hw::SerialPort::Soft:
                wiring = "TX " + hw::gpio_with_pin(c.tx_gpio) + "  RX " + hw::gpio_with_pin(c.rx_gpio);
                break;
        }
        text(root, fx, 134, "Wire: " + wiring, t.dim, t.small, 292);
        text(root, fx, 144, status_.empty() ? "3V3 logic only - never 5 V on RX" : status_,
             status_.empty() ? t.muted : t.warn, t.small, 292);
    }

    bool setup_key(const Key& key) {
        auto list = fields();
        const int count = static_cast<int>(list.size());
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
                auto& f = list[static_cast<size_t>(focus_)];
                if (f.activate) {
                    f.activate();
                } else {
                    open_terminal();
                }
                return true;
            }
            default:
                break;
        }
        if (key.is('o')) {
            open_terminal();
            return true;
        }
        return false;
    }

    void save_soon() {
        status_.clear();
        ctx_.save();
    }

    // --------------------------------------------------------------- terminal
    void open_terminal() {
        close_link();
        auto& c = ctx_.settings.uart;
        std::string error;
        if (c.port == hw::SerialPort::Grove && !ctx_.simulate) {
            if (!set_grove_mux(ctx_, false, error)) {
                status_ = "Grove mux: " + error;
                toast(status_, Tone::Error);
                return;
            }
        }
        link_ = hw::make_serial_for(c, ctx_.simulate);
        if (!link_->open(c, error)) {
            status_ = error;
            toast(error, Tone::Error);
            link_.reset();
            release_grove_mux();
            return;
        }
        terminal_ = true;
        log_.clear();
        rx_bytes_ = tx_bytes_ = 0;
        scroll_back_ = 0;
        opened_at_ = hw::now_ms();
        add_info("open " + link_->describe() + " " + std::to_string(c.baud) + " " + hw::serial_format(c));
        toast("UART open", Tone::Good);
    }

    void close_link() {
        if (link_) {
            flush_pending();
            link_->close();
            link_.reset();
        }
        release_grove_mux();
    }

    void add_info(const std::string& message) {
        LogEntry entry{hw::now_ms(), false, std::vector<uint8_t>(message.begin(), message.end()), true};
        push(entry);
    }

    void push(const LogEntry& entry) {
        log_.push_back(entry);
        while (log_.size() > 400) {
            log_.pop_front();
        }
        dirty_log_ = true;
    }

    void flush_pending() {
        if (pending_.empty()) {
            return;
        }
        push({hw::now_ms(), true, pending_, false});
        pending_.clear();
    }

    std::string render_entry(const LogEntry& e) const {
        if (e.info) {
            return std::string(e.data.begin(), e.data.end());
        }
        if (ctx_.settings.uart_options.hex_view) {
            return hex_bytes(e.data, 40);
        }
        std::string out;
        for (uint8_t b : e.data) {
            if (b == '\r' || b == '\n') {
                continue;
            }
            if (b >= 32 && b < 127) {
                out += static_cast<char>(b);
            } else {
                out += "\\x" + hex_byte(b);
            }
        }
        return out;
    }

    void build_terminal(lv_obj_t* root) {
        const auto& t = theme();
        const auto& c = ctx_.settings.uart;
        const std::string head = (link_ ? link_->describe() : std::string("closed")) + " " +
                                 std::to_string(c.baud) + " " + hw::serial_format(c);
        box(root, 0, 15, kScreenW, 12, t.field);
        text(root, 4, 15 + (12 - line_height(t.small)) / 2, head, t.text, t.small, 200);
        const std::string counters = "RX " + std::to_string(rx_bytes_) + "  TX " + std::to_string(tx_bytes_) +
                                     (ctx_.settings.uart_options.hex_view ? "  HEX" : "  ASCII");
        text(root, 204, 15 + (12 - line_height(t.small)) / 2, counters, t.dim, t.small, 112, LV_TEXT_ALIGN_RIGHT);

        const lv_font_t* f = t.small;
        const int lh = std::max(9, line_height(f) - 1);
        const int top = 29;
        const int bottom = 138;
        const int lines = (bottom - top) / lh;
        const int count = static_cast<int>(log_.size());
        scroll_back_ = std::clamp(scroll_back_, 0, std::max(0, count - lines));
        const int start = std::max(0, count - lines - scroll_back_);
        for (int i = 0; i < lines && start + i < count; ++i) {
            const auto& e = log_[static_cast<size_t>(start + i)];
            const int y = top + i * lh;
            int x = 4;
            if (ctx_.settings.uart_options.timestamps) {
                const uint64_t rel = e.at_ms - opened_at_;
                char stamp[16];
                std::snprintf(stamp, sizeof(stamp), "%02u:%02u.%u", static_cast<unsigned>(rel / 60000 % 100),
                              static_cast<unsigned>(rel / 1000 % 60), static_cast<unsigned>(rel / 100 % 10));
                text(root, x, y, stamp, t.muted, f);
                x += 40;
            }
            const uint32_t color = e.info ? t.muted : (e.rx ? t.text : t.accent);
            text(root, x, y, e.info ? "#" : (e.rx ? LV_SYMBOL_LEFT : LV_SYMBOL_RIGHT), e.info ? t.muted : (e.rx ? t.out : t.accent), f);
            text(root, x + 10, y, render_entry(e), color, f, kScreenW - x - 14);
        }
        if (scroll_back_ > 0) {
            chip(root, 250, top, "-" + std::to_string(scroll_back_) + " lines", t.accent, t.accent_fg, f);
        }

        box(root, 0, 140, kScreenW, 15, t.field);
        box(root, 0, 140, kScreenW, 1, t.border);
        const std::string prompt = ctx_.settings.uart_options.hex_send ? "HEX> " : "TX> ";
        text(root, 4, 141 + (14 - line_height(t.font)) / 2, prompt, t.accent, t.font);
        const int px = 4 + text_width(prompt, t.font);
        std::string shown = input_ + "_";
        while (text_width(shown, t.font) > kScreenW - px - 56 && shown.size() > 1) {
            shown.erase(0, 1);
        }
        text(root, px, 141 + (14 - line_height(t.font)) / 2, shown, t.text, t.font);
        text(root, 268, 141 + (14 - line_height(t.small)) / 2,
             std::string("[") + core::line_ending_name(ctx_.settings.uart_options.eol) + "]", t.muted, t.small);
    }

    bool terminal_key(const Key& key) {
        switch (key.code) {
            case kKeyEsc:
                close_link();
                terminal_ = false;
                return true;
            case kKeyEnter:
                send_input();
                return true;
            case kKeyBackspace:
            case kKeyDelete:
                if (!input_.empty()) {
                    input_.pop_back();
                }
                return true;
            case kKeyUp:
                ++scroll_back_;
                return true;
            case kKeyDown:
                scroll_back_ = std::max(0, scroll_back_ - 1);
                return true;
            case kKeyHome:
                scroll_back_ = 1 << 20;
                return true;
            case kKeyEnd:
                scroll_back_ = 0;
                return true;
            default:
                break;
        }
        if (key.is_char() && input_.size() < 200) {
            input_ += key.ch();
            return true;
        }
        return false;
    }

    void send_input() {
        auto& o = ctx_.settings.uart_options;
        if (!input_.empty() && input_[0] == '/') {
            command(input_);
            input_.clear();
            return;
        }
        std::vector<uint8_t> data;
        if (o.hex_send) {
            std::string error;
            if (!parse_hex_bytes(input_, data, error)) {
                toast(error, Tone::Error);
                return;
            }
        } else {
            data.assign(input_.begin(), input_.end());
            switch (o.eol) {
                case core::LineEnding::Cr: data.push_back('\r'); break;
                case core::LineEnding::Lf: data.push_back('\n'); break;
                case core::LineEnding::CrLf: data.push_back('\r'); data.push_back('\n'); break;
                case core::LineEnding::None: break;
            }
        }
        if (!link_) {
            toast("port closed", Tone::Error);
            return;
        }
        std::string error;
        if (!link_->write(data.data(), data.size(), error)) {
            toast("TX: " + error, Tone::Error);
            return;
        }
        tx_bytes_ += data.size();
        if (o.echo) {
            flush_pending();
            push({hw::now_ms(), false, data, false});
        }
        input_.clear();
        scroll_back_ = 0;
    }

    void command(const std::string& line) {
        auto& o = ctx_.settings.uart_options;
        if (line == "/hex") {
            o.hex_view = true;
        } else if (line == "/ascii") {
            o.hex_view = false;
        } else if (line == "/clear" || line == "/clr") {
            log_.clear();
        } else if (line == "/time") {
            o.timestamps = !o.timestamps;
        } else if (line == "/echo") {
            o.echo = !o.echo;
        } else if (line == "/send hex" || line == "/hexsend") {
            o.hex_send = !o.hex_send;
        } else if (line.rfind("/eol", 0) == 0) {
            const std::string v = line.size() > 5 ? line.substr(5) : "";
            if (v == "none") o.eol = core::LineEnding::None;
            else if (v == "cr") o.eol = core::LineEnding::Cr;
            else if (v == "lf") o.eol = core::LineEnding::Lf;
            else o.eol = core::LineEnding::CrLf;
        } else if (line.rfind("/baud ", 0) == 0) {
            const uint32_t baud = parse_number(line.substr(6), 0);
            if (baud >= 50) {
                ctx_.settings.uart.baud = baud;
                open_terminal();
            }
        } else {
            add_info("cmds: /hex /ascii /clear /time /echo /hexsend /eol cr|lf|crlf|none /baud N");
            return;
        }
        ctx_.save();
        add_info("ok " + line);
    }

    bool terminal_{false};
    int focus_{0};
    int scroll_{0};
    std::string status_;
    std::unique_ptr<hw::SerialLink> link_;
    std::deque<LogEntry> log_;
    std::vector<uint8_t> pending_;
    uint64_t last_rx_{0};
    uint64_t opened_at_{0};
    size_t rx_bytes_{0};
    size_t tx_bytes_{0};
    int scroll_back_{0};
    bool dirty_log_{false};
    std::string input_;
};

} // namespace

std::unique_ptr<Screen> make_uart_screen(AppContext& ctx) {
    return std::make_unique<UartScreen>(ctx);
}

} // namespace ui
