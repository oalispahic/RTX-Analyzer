/*
 * RTX Analyzer - shared screen helpers.
 *
 * SPDX-License-Identifier: MIT
 */

#include "screens.h"

#include "board.h"
#include "gpio.h"
#include "pin_engine.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>

namespace ui {

uint32_t usage_color(int header_number) {
    const auto& t = theme();
    const auto& pin = hw::ext_header()[static_cast<size_t>(header_number - 1)];
    if (pin.kind != hw::PinKind::Gpio) {
        return kNone;
    }
    auto& gpio = hw::Gpio::instance();
    const std::string owner = gpio.owner(pin.gpio);
    if (owner.empty()) {
        return kNone;
    }
    if (owner == "pin" || owner == "script" || owner == "pin-watch") {
        auto& engine = engine::PinEngine::instance();
        if (engine.active(pin.gpio) && engine.setup(pin.gpio).behaviour == engine::Behaviour::Pwm) {
            return t.pwm;
        }
        return gpio.config(pin.gpio).direction == hw::Direction::Input ? t.in : t.out;
    }
    return t.accent;
}

uint32_t pads_with(int header_number, std::initializer_list<int> numbers) {
    for (int n : numbers) {
        if (n == header_number) {
            return theme().accent;
        }
    }
    return usage_color(header_number);
}

std::string behaviour_summary(const engine::PinSetup& s) {
    using engine::Behaviour;
    char buffer[64];
    switch (s.behaviour) {
        case Behaviour::Free:
            return "free";
        case Behaviour::Input:
            return std::string("input · pull ") + hw::bias_name(s.pull);
        case Behaviour::Steady:
            return s.level ? "steady HIGH 3.3 V" : "steady LOW 0 V";
        case Behaviour::Blink:
            std::snprintf(buffer, sizeof(buffer), "blink %u ms %d %%", s.period_ms, s.duty);
            return buffer;
        case Behaviour::Pwm:
            std::snprintf(buffer, sizeof(buffer), "pwm %s %d %%", human_hz(s.pwm_hz).c_str(), s.pwm_duty);
            return buffer;
        case Behaviour::Pulse:
            std::snprintf(buffer, sizeof(buffer), "pulse %s %u ms%s", s.level ? "HIGH" : "LOW", s.pulse_ms,
                          s.pulse_repeat ? " rpt" : "");
            return buffer;
        case Behaviour::Follow:
            return std::string("follow ") + hw::gpio_name(s.source_gpio) + (s.invert ? " inv" : "");
        case Behaviour::OnEdge:
            std::snprintf(buffer, sizeof(buffer), "on %s %s: pulse %u ms", hw::gpio_name(s.source_gpio).c_str(),
                          s.edge == hw::Edge::Rising ? "rise" : (s.edge == hw::Edge::Falling ? "fall" : "edge"),
                          s.action_ms);
            return buffer;
    }
    return "";
}

std::string behaviour_role(const engine::PinSetup& s) {
    using engine::Behaviour;
    switch (s.behaviour) {
        case Behaviour::Free: return "free";
        case Behaviour::Input: return "input";
        case Behaviour::Steady: return s.level ? "high" : "low";
        case Behaviour::Blink: return "blink";
        case Behaviour::Pwm: return "pwm";
        case Behaviour::Pulse: return "pulse";
        case Behaviour::Follow: return "follow";
        case Behaviour::OnEdge: return "edge";
    }
    return "";
}

namespace {

std::string capital(std::string s) {
    if (!s.empty()) {
        s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
    }
    return s;
}

PinCell power_cell(int number) {
    PinCell c;
    c.state = PinCellState::Power;
    switch (number) {
        case 2: c.big = "5V"; c.role = "in"; c.info = "Pin 2 · 5 V input (5VIN)"; break;
        case 4: c.big = "GND"; c.role = "gnd"; c.info = "Pin 4 · ground"; break;
        default: c.big = "5V"; c.role = "out"; c.info = "Pin 6 · 5 V output (switched)"; break;
    }
    return c;
}

} // namespace

PinCell pin_map_cell(const AppContext& ctx, PinMapMode mode, int number) {
    const auto& pin = hw::ext_header()[static_cast<size_t>(number - 1)];
    const std::string head = "Pin " + std::to_string(number) + " · ";
    if (pin.kind != hw::PinKind::Gpio) {
        PinCell c = power_cell(number);
        if (number == 4 && mode == PinMapMode::Uart) {
            c.state = PinCellState::InUse;
            c.role = "GND";
            c.info = "Pin 4 · GND · wire to the target's GND";
        }
        return c;
    }
    const int g = pin.gpio;
    PinCell c;
    c.big = hw::gpio_name(g);
    auto in_mode = [&](const char* role, const std::string& info) {
        c.state = PinCellState::InUse;
        c.role = role;
        c.info = head + c.big + " " + info;
    };
    auto not_in_mode = [&] {
        c.state = PinCellState::NotInMode;
        c.role = "—";
        c.info = head + c.big + (pin.alt[0] ? std::string(" · ") + pin.alt : std::string()) + " · not used here";
    };
    switch (mode) {
        case PinMapMode::Uart:
            if (g == hw::kUartTxGpio) in_mode("TX", "UART TX · wire to RX");
            else if (g == hw::kUartRxGpio) in_mode("RX", "UART RX · wire to TX");
            else not_in_mode();
            return c;
        case PinMapMode::I2c:
            if (g == hw::kI2cSdaGpio) in_mode("SDA", "I2C1 data");
            else if (g == hw::kI2cSclGpio) in_mode("SCL", "I2C1 clock");
            else not_in_mode();
            return c;
        case PinMapMode::Spi:
            if (g == hw::kSpiSclkGpio) in_mode("CLK", "SPI0 clock");
            else if (g == hw::kSpiMosiGpio) in_mode("MOSI", "SPI0 MOSI");
            else if (g == hw::kSpiMisoGpio) in_mode("MISO", "SPI0 MISO");
            else if (g == hw::kSpiCe1Gpio) in_mode("CS1", "SPI0 chip select 1");
            else not_in_mode();
            return c;
        case PinMapMode::Gpio:
            break;
    }
    if (g == hw::kI2cSdaGpio || g == hw::kI2cSclGpio) {
        c.state = PinCellState::Locked;
        c.role = "lock";
        c.info = head + c.big + " · internal I2C1, locked";
        return c;
    }
    auto& engine = engine::PinEngine::instance();
    const std::string owner = hw::Gpio::instance().owner(g);
    if (engine.active(g)) {
        const auto& s = engine.setup(g);
        c.state = PinCellState::InUse;
        c.role = behaviour_role(s);
        const bool input = s.behaviour == engine::Behaviour::Input;
        c.info = head + c.big + " " + capital(behaviour_summary(s)) + (input ? " · IN" : " · OUT");
        return c;
    }
    if (owner == "script") {
        c.state = PinCellState::InUse;
        c.role = "script";
        c.info = head + c.big + " · used by the running script";
        return c;
    }
    if (!owner.empty() && owner != "pin" && owner != "pin-watch") {
        c.state = PinCellState::InUse;
        c.role = owner.size() > 5 ? owner.substr(0, 5) : owner;
        c.info = head + c.big + " · in use: " + owner;
        return c;
    }
    (void)ctx;
    c.state = PinCellState::Free;
    c.role = "free";
    c.info = head + c.big + " · free" + (pin.alt[0] ? std::string(" (") + pin.alt + " off)" : std::string());
    return c;
}

PinCell grove_cell(const AppContext& ctx, PinMapMode mode, int index) {
    PinCell c;
    if (index == 0) {
        c.big = "GND";
        c.state = PinCellState::Power;
        return c;
    }
    if (index == 1) {
        c.big = "5V";
        c.state = PinCellState::Power;
        return c;
    }
    switch (mode) {
        case PinMapMode::Uart: c.big = index == 2 ? "TX" : "RX"; c.state = PinCellState::Free; break;
        case PinMapMode::I2c: c.big = index == 2 ? "SDA" : "SCL"; c.state = PinCellState::Free; break;
        case PinMapMode::Gpio: {
            // The Grove signals are the header's G14/G15 (pins 12 and 14).
            const PinCell header = pin_map_cell(ctx, mode, index == 2 ? 12 : 14);
            c.big = index == 2 ? "G14" : "G15";
            c.state = header.state;
            break;
        }
        case PinMapMode::Spi: c.big = "—"; c.state = PinCellState::NotInMode; break;
    }
    return c;
}

bool set_grove_mux(AppContext& ctx, bool i2c, std::string& error) {
    if (!ctx.settings.drive_grove_mux) {
        return true;
    }
    // On the stock image G4 belongs to the "grove_fun" gpio-led; use its
    // sysfs node when it is visible (not inside spkg's sandbox).
    {
        std::ofstream led("/sys/class/leds/grove_fun/brightness");
        if (led) {
            led << (i2c ? 1 : 0);
            led.flush();
            if (led) {
                return true;
            }
        }
    }
    hw::LineConfig line{hw::Direction::Output, hw::Bias::Off, i2c ? 1 : 0, hw::Edge::None};
    if (!hw::Gpio::instance().claim(hw::kGroveMuxGpio, line, "grove-mux", error)) {
        if (!i2c) {
            error.clear();  // grove_fun boots as 0 = UART already
            return true;
        }
        error = "Grove I2C needs grove_fun=1 (owned by the kernel LED driver)";
        return false;
    }
    hw::Gpio::instance().write(hw::kGroveMuxGpio, i2c ? 1 : 0);
    return true;
}

void release_grove_mux() {
    if (hw::Gpio::instance().owner(hw::kGroveMuxGpio) == "grove-mux") {
        hw::Gpio::instance().release(hw::kGroveMuxGpio);
    }
}

uint32_t parse_number(const std::string& input, uint32_t fallback) {
    std::string text;
    for (char c : input) {
        if (c != ' ' && c != '_') {
            text += c;
        }
    }
    if (text.empty()) {
        return fallback;
    }
    char* end = nullptr;
    double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str()) {
        return fallback;
    }
    std::string unit(end);
    for (auto& c : unit) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (unit == "k" || unit == "khz") {
        value *= 1e3;
    } else if (unit == "m" || unit == "mhz") {
        value *= 1e6;
    } else if (!unit.empty() && unit != "hz" && unit != "ms" && unit != "%" && unit != "bd") {
        return fallback;
    }
    if (value < 0) {
        return fallback;
    }
    return static_cast<uint32_t>(value);
}

} // namespace ui
