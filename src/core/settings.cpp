/*
 * RTX Analyzer - persisted settings.
 *
 * SPDX-License-Identifier: MIT
 */

#include "settings.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#ifndef APP_CONFIG_FILE
#define APP_CONFIG_FILE "rtx-analyzer.conf"
#endif

namespace core {

const char* line_ending_name(LineEnding eol) {
    switch (eol) {
        case LineEnding::None: return "none";
        case LineEnding::Cr: return "CR";
        case LineEnding::Lf: return "LF";
        case LineEnding::CrLf: return "CRLF";
    }
    return "?";
}

std::string config_dir() {
    namespace fs = std::filesystem;
    // spkg sandbox: persistent per-app storage (storage.app permission).
    if (const char* data = std::getenv("SPKG_DATA_DIR"); data && data[0] == '/') {
        return data;
    }
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && xdg[0] == '/') {
        return (fs::path(xdg) / "rtx-analyzer").string();
    }
    if (const char* home = std::getenv("HOME"); home && home[0] == '/') {
        return (fs::path(home) / ".config" / "rtx-analyzer").string();
    }
    return "/tmp/rtx-analyzer";
}

std::string config_file() {
    return (std::filesystem::path(config_dir()) / "rtx-analyzer.conf").string();
}

std::string scripts_dir() {
    return (std::filesystem::path(config_dir()) / "scripts").string();
}

std::string system_config_file() {
    return APP_CONFIG_FILE;
}

namespace {

std::string trim(const std::string& value) {
    const auto start = value.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) {
        return "";
    }
    const auto end = value.find_last_not_of(" \t\r\n");
    return value.substr(start, end - start + 1);
}

int to_int(const std::string& value, int fallback) {
    char* end = nullptr;
    const long parsed = std::strtol(value.c_str(), &end, 10);
    return end == value.c_str() ? fallback : static_cast<int>(parsed);
}

bool to_bool(const std::string& value) {
    return value == "yes" || value == "true" || value == "1" || value == "on";
}

const char* yes(bool value) {
    return value ? "yes" : "no";
}

} // namespace

engine::PinSetup& pin_draft(Settings& settings, int gpio) {
    for (auto& pin : settings.pins) {
        if (pin.gpio == gpio) {
            return pin;
        }
    }
    engine::PinSetup setup;
    setup.gpio = gpio;
    settings.pins.push_back(setup);
    return settings.pins.back();
}

bool load_settings(const std::string& path, Settings& s, std::string& error) {
    std::ifstream input(path);
    if (!input) {
        error = "could not open " + path;
        return false;
    }
    std::string section;
    std::string line;
    std::map<std::string, std::string> kv;
    while (std::getline(input, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') {
            continue;
        }
        if (line.front() == '[' && line.back() == ']') {
            section = trim(line.substr(1, line.size() - 2));
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        kv[section + "." + trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }

    auto get = [&](const std::string& key, const std::string& fallback = "") {
        auto it = kv.find(key);
        return it == kv.end() ? fallback : it->second;
    };
    auto has = [&](const std::string& key) { return kv.count(key) != 0; };

    // [application] dark_mode is kept from the template config for compatibility.
    // Configs written before the Modern redesign (no ui_version) switch to Modern.
    if (has("application.theme") && has("application.ui_version")) {
        const std::string theme = get("application.theme");
        s.theme = theme == "phosphor" ? ThemeId::Phosphor : (theme == "turbo" ? ThemeId::Turbo : ThemeId::Modern);
    }
    if (has("application.text_size")) {
        const std::string size = get("application.text_size");
        s.text_size = size == "S" ? 0 : (size == "L" ? 2 : 1);
    }
    if (has("application.grove_side")) {
        s.grove_left = get("application.grove_side") == "left";
    }
    if (has("application.drive_grove_mux")) {
        s.drive_grove_mux = to_bool(get("application.drive_grove_mux"));
    }
    if (has("application.simulate")) {
        s.simulate = to_bool(get("application.simulate"));
    }
    if (has("application.gpio_chip")) {
        s.gpio_chip = get("application.gpio_chip");
    }
    if (has("application.release_on_exit")) {
        s.release_on_exit = to_bool(get("application.release_on_exit"));
    }
    if (has("application.open_to_ssh")) {
        s.live_share = to_bool(get("application.open_to_ssh"));
    }
    s.last_script = get("application.last_script", s.last_script);

    if (has("uart.port")) {
        s.uart.port = static_cast<hw::SerialPort>(std::clamp(to_int(get("uart.port"), 0), 0, 3));
    }
    s.uart.device = get("uart.device", s.uart.device);
    s.uart.baud = static_cast<uint32_t>(to_int(get("uart.baud"), static_cast<int>(s.uart.baud)));
    s.uart.data_bits = std::clamp(to_int(get("uart.data_bits"), s.uart.data_bits), 5, 8);
    s.uart.parity = static_cast<hw::Parity>(std::clamp(to_int(get("uart.parity"), 0), 0, 2));
    s.uart.stop_bits = std::clamp(to_int(get("uart.stop_bits"), s.uart.stop_bits), 1, 2);
    s.uart.flow = static_cast<hw::FlowControl>(std::clamp(to_int(get("uart.flow"), 0), 0, 2));
    s.uart.tx_gpio = to_int(get("uart.tx_gpio"), s.uart.tx_gpio);
    s.uart.rx_gpio = to_int(get("uart.rx_gpio"), s.uart.rx_gpio);
    s.uart_options.eol = static_cast<LineEnding>(std::clamp(to_int(get("uart.eol"), 3), 0, 3));
    if (has("uart.echo")) s.uart_options.echo = to_bool(get("uart.echo"));
    if (has("uart.hex_view")) s.uart_options.hex_view = to_bool(get("uart.hex_view"));
    if (has("uart.hex_send")) s.uart_options.hex_send = to_bool(get("uart.hex_send"));
    if (has("uart.timestamps")) s.uart_options.timestamps = to_bool(get("uart.timestamps"));

    if (has("i2c.port")) {
        s.i2c.port = static_cast<hw::I2cPort>(std::clamp(to_int(get("i2c.port"), 0), 0, 2));
    }
    s.i2c.device = get("i2c.device", s.i2c.device);
    s.i2c.sda_gpio = to_int(get("i2c.sda_gpio"), s.i2c.sda_gpio);
    s.i2c.scl_gpio = to_int(get("i2c.scl_gpio"), s.i2c.scl_gpio);
    s.i2c.speed_hz = static_cast<uint32_t>(to_int(get("i2c.speed_hz"), static_cast<int>(s.i2c.speed_hz)));
    if (has("i2c.pullups")) s.i2c.internal_pullups = to_bool(get("i2c.pullups"));

    if (has("spi.port")) {
        s.spi.port = static_cast<hw::SpiPort>(std::clamp(to_int(get("spi.port"), 0), 0, 1));
    }
    s.spi.device = get("spi.device", s.spi.device);
    s.spi.mode = std::clamp(to_int(get("spi.mode"), s.spi.mode), 0, 3);
    s.spi.speed_hz = static_cast<uint32_t>(to_int(get("spi.speed_hz"), static_cast<int>(s.spi.speed_hz)));
    if (has("spi.lsb_first")) s.spi.lsb_first = to_bool(get("spi.lsb_first"));
    s.spi.bits = std::clamp(to_int(get("spi.bits"), s.spi.bits), 1, 8);
    s.spi.sclk_gpio = to_int(get("spi.sclk_gpio"), s.spi.sclk_gpio);
    s.spi.mosi_gpio = to_int(get("spi.mosi_gpio"), s.spi.mosi_gpio);
    s.spi.miso_gpio = to_int(get("spi.miso_gpio"), s.spi.miso_gpio);
    s.spi.cs_gpio = to_int(get("spi.cs_gpio"), s.spi.cs_gpio);
    if (has("spi.cs_active_high")) s.spi.cs_active_high = to_bool(get("spi.cs_active_high"));
    s.spi_tx = get("spi.tx", s.spi_tx);
    s.clock.gpio = to_int(get("clock.gpio"), s.clock.gpio);
    s.clock.method = static_cast<hw::ClockMethod>(std::clamp(to_int(get("clock.method"), 0), 0, 2));
    s.clock.hz = static_cast<uint32_t>(std::max(1, to_int(get("clock.hz"), static_cast<int>(s.clock.hz))));
    s.clock.duty = std::clamp(to_int(get("clock.duty"), s.clock.duty), 1, 99);
    s.signal.gpio = to_int(get("signal.gpio"), s.signal.gpio);
    s.signal.repeat = static_cast<uint32_t>(std::max(0, to_int(get("signal.repeat"), static_cast<int>(s.signal.repeat))));
    if (has("signal.idle_high")) s.signal.idle_high = to_bool(get("signal.idle_high"));
    if (has("signal.steps")) s.signal.steps = hw::signal_steps_from_text(get("signal.steps"));

    if (has("power.on_start")) s.power_on_start = to_bool(get("power.on_start"));
    if (has("power.ext_5v")) s.power.ext_5v = to_bool(get("power.ext_5v"));
    if (has("power.grove_5v")) s.power.grove_5v = to_bool(get("power.grove_5v"));
    if (has("power.ext_gpio")) s.power.ext_gpio = to_bool(get("power.ext_gpio"));
    s.wire_mode = std::clamp(to_int(get("wire.mode"), s.wire_mode), 0, 2);
    s.wire_a = to_int(get("wire.a"), s.wire_a);
    s.wire_b = to_int(get("wire.b"), s.wire_b);

    for (int gpio = 0; gpio < 28; ++gpio) {
        const std::string p = "pin" + std::to_string(gpio) + ".";
        if (!has(p + "behaviour")) {
            continue;
        }
        auto& pin = pin_draft(s, gpio);
        pin.behaviour = static_cast<engine::Behaviour>(
            std::clamp(to_int(get(p + "behaviour"), 0), 0, engine::kBehaviourCount - 1));
        pin.pull = static_cast<hw::Bias>(std::clamp(to_int(get(p + "pull"), 0), 0, 2));
        pin.level = to_int(get(p + "level"), pin.level);
        pin.period_ms = static_cast<uint32_t>(to_int(get(p + "period_ms"), static_cast<int>(pin.period_ms)));
        pin.duty = to_int(get(p + "duty"), pin.duty);
        pin.pwm_hz = static_cast<uint32_t>(to_int(get(p + "pwm_hz"), static_cast<int>(pin.pwm_hz)));
        pin.pwm_duty = to_int(get(p + "pwm_duty"), pin.pwm_duty);
        pin.pulse_ms = static_cast<uint32_t>(to_int(get(p + "pulse_ms"), static_cast<int>(pin.pulse_ms)));
        pin.pulse_repeat = to_bool(get(p + "pulse_repeat", "no"));
        pin.pulse_every_ms =
            static_cast<uint32_t>(to_int(get(p + "pulse_every_ms"), static_cast<int>(pin.pulse_every_ms)));
        pin.source_gpio = to_int(get(p + "source_gpio"), pin.source_gpio);
        pin.invert = to_bool(get(p + "invert", "no"));
        pin.delay_ms = static_cast<uint32_t>(to_int(get(p + "delay_ms"), static_cast<int>(pin.delay_ms)));
        pin.edge = static_cast<hw::Edge>(std::clamp(to_int(get(p + "edge"), 2), 0, 3));
        pin.debounce_ms = static_cast<uint32_t>(to_int(get(p + "debounce_ms"), static_cast<int>(pin.debounce_ms)));
        pin.action_ms = static_cast<uint32_t>(to_int(get(p + "action_ms"), static_cast<int>(pin.action_ms)));
    }
    error.clear();
    return true;
}

bool save_settings(const std::string& path, const Settings& s, std::string& error) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::ostringstream out;
    out << "# RTX Analyzer settings (written by the app)\n";
    out << "[application]\n";
    out << "ui_version=2\n";
    out << "theme="
        << (s.theme == ThemeId::Phosphor ? "phosphor" : (s.theme == ThemeId::Turbo ? "turbo" : "modern")) << "\n";
    out << "text_size=" << (s.text_size == 0 ? "S" : (s.text_size == 2 ? "L" : "M")) << "\n";
    out << "grove_side=" << (s.grove_left ? "left" : "right") << "\n";
    out << "drive_grove_mux=" << yes(s.drive_grove_mux) << "\n";
    out << "simulate=" << yes(s.simulate) << "\n";
    out << "gpio_chip=" << s.gpio_chip << "\n";
    out << "release_on_exit=" << yes(s.release_on_exit) << "\n";
    out << "open_to_ssh=" << yes(s.live_share) << "\n";
    out << "last_script=" << s.last_script << "\n\n";

    out << "[uart]\n";
    out << "port=" << static_cast<int>(s.uart.port) << "\ndevice=" << s.uart.device << "\nbaud=" << s.uart.baud
        << "\ndata_bits=" << s.uart.data_bits << "\nparity=" << static_cast<int>(s.uart.parity)
        << "\nstop_bits=" << s.uart.stop_bits << "\nflow=" << static_cast<int>(s.uart.flow)
        << "\ntx_gpio=" << s.uart.tx_gpio << "\nrx_gpio=" << s.uart.rx_gpio
        << "\neol=" << static_cast<int>(s.uart_options.eol) << "\necho=" << yes(s.uart_options.echo)
        << "\nhex_view=" << yes(s.uart_options.hex_view) << "\nhex_send=" << yes(s.uart_options.hex_send)
        << "\ntimestamps=" << yes(s.uart_options.timestamps) << "\n\n";

    out << "[i2c]\n";
    out << "port=" << static_cast<int>(s.i2c.port) << "\ndevice=" << s.i2c.device << "\nsda_gpio=" << s.i2c.sda_gpio
        << "\nscl_gpio=" << s.i2c.scl_gpio << "\nspeed_hz=" << s.i2c.speed_hz
        << "\npullups=" << yes(s.i2c.internal_pullups) << "\n\n";

    out << "[spi]\n";
    out << "port=" << static_cast<int>(s.spi.port) << "\ndevice=" << s.spi.device << "\nmode=" << s.spi.mode
        << "\nspeed_hz=" << s.spi.speed_hz << "\nlsb_first=" << yes(s.spi.lsb_first) << "\nbits=" << s.spi.bits
        << "\nsclk_gpio=" << s.spi.sclk_gpio << "\nmosi_gpio=" << s.spi.mosi_gpio
        << "\nmiso_gpio=" << s.spi.miso_gpio << "\ncs_gpio=" << s.spi.cs_gpio
        << "\ncs_active_high=" << yes(s.spi.cs_active_high) << "\ntx=" << s.spi_tx << "\n";
    out << "\n[clock]\ngpio=" << s.clock.gpio << "\nmethod=" << static_cast<int>(s.clock.method)
        << "\nhz=" << s.clock.hz << "\nduty=" << s.clock.duty << "\n";
    out << "\n[signal]\ngpio=" << s.signal.gpio << "\nrepeat=" << s.signal.repeat
        << "\nidle_high=" << yes(s.signal.idle_high) << "\nsteps=" << hw::signal_steps_to_text(s.signal.steps) << "\n";
    out << "\n[power]\non_start=" << yes(s.power_on_start) << "\next_5v=" << yes(s.power.ext_5v)
        << "\ngrove_5v=" << yes(s.power.grove_5v) << "\next_gpio=" << yes(s.power.ext_gpio) << "\n";
    out << "\n[wire]\nmode=" << s.wire_mode << "\na=" << s.wire_a << "\nb=" << s.wire_b << "\n";

    for (const auto& pin : s.pins) {
        out << "\n[pin" << pin.gpio << "]\n";
        out << "behaviour=" << static_cast<int>(pin.behaviour) << "\npull=" << static_cast<int>(pin.pull)
            << "\nlevel=" << pin.level << "\nperiod_ms=" << pin.period_ms << "\nduty=" << pin.duty
            << "\npwm_hz=" << pin.pwm_hz << "\npwm_duty=" << pin.pwm_duty << "\npulse_ms=" << pin.pulse_ms
            << "\npulse_repeat=" << yes(pin.pulse_repeat) << "\npulse_every_ms=" << pin.pulse_every_ms
            << "\nsource_gpio=" << pin.source_gpio << "\ninvert=" << yes(pin.invert)
            << "\ndelay_ms=" << pin.delay_ms << "\nedge=" << static_cast<int>(pin.edge)
            << "\ndebounce_ms=" << pin.debounce_ms << "\naction_ms=" << pin.action_ms << "\n";
    }

    // Stored as [pinN] sections; the loader reads them back as pinN.key.
    std::string text = out.str();
    std::ofstream file(path, std::ios::trunc);
    if (!file) {
        error = "could not write " + path;
        return false;
    }
    file << text;
    error.clear();
    return static_cast<bool>(file);
}

} // namespace core
