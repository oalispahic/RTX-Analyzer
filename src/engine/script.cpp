/*
 * RTX Analyzer - pin scripts (.pcs interpreter and Python runner).
 *
 * SPDX-License-Identifier: MIT
 */

#include "script.h"

#include "live_hub.h"

#include "gpio.h"
#include "pin_engine.h"
#include "timing.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <sstream>

#if defined(__unix__) || defined(__APPLE__)
#define RTX_HAVE_POSIX_SPAWN 1
#include <csignal>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace engine {

namespace {

constexpr uint64_t kMs = 1000000ULL;
constexpr const char* kOwner = "script";

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return text;
}

// ---------------------------------------------------------------------------
// Lexing
// ---------------------------------------------------------------------------
struct Line {
    int number{0};
    int indent{0};
    std::vector<std::string> tokens;  // strings keep their quotes
    bool opens_block{false};
};

bool lex(const std::string& source, std::vector<Line>& lines, ParseResult& result) {
    std::istringstream input(source);
    std::string raw;
    int number = 0;
    while (std::getline(input, raw)) {
        ++number;
        if (!raw.empty() && raw.back() == '\r') {
            raw.pop_back();
        }
        Line line;
        line.number = number;
        size_t i = 0;
        while (i < raw.size() && (raw[i] == ' ' || raw[i] == '\t')) {
            line.indent += raw[i] == '\t' ? 2 : 1;
            ++i;
        }
        std::string token;
        bool in_string = false;
        for (; i < raw.size(); ++i) {
            const char c = raw[i];
            if (in_string) {
                token += c;
                if (c == '"') {
                    in_string = false;
                    line.tokens.push_back(token);
                    token.clear();
                }
                continue;
            }
            if (c == '#') {
                break;
            }
            if (c == '"') {
                if (!token.empty()) {
                    line.tokens.push_back(token);
                    token.clear();
                }
                token = "\"";
                in_string = true;
                continue;
            }
            if (c == ' ' || c == '\t' || c == ',') {
                if (!token.empty()) {
                    line.tokens.push_back(token);
                    token.clear();
                }
                continue;
            }
            token += c;
        }
        if (in_string) {
            result = {false, number, "unterminated string", {}};
            return false;
        }
        if (!token.empty()) {
            line.tokens.push_back(token);
        }
        if (line.tokens.empty()) {
            continue;
        }
        auto& last = line.tokens.back();
        if (last == ":") {
            line.tokens.pop_back();
            line.opens_block = true;
        } else if (last.size() > 1 && last.back() == ':' && last.front() != '"') {
            last.pop_back();
            line.opens_block = true;
        }
        if (line.tokens.empty()) {
            result = {false, number, "stray ':'", {}};
            return false;
        }
        lines.push_back(std::move(line));
    }
    return true;
}

// ---------------------------------------------------------------------------
// AST
// ---------------------------------------------------------------------------
enum class Op {
    Pin,
    Set,
    Toggle,
    Pulse,
    Pwm,
    Wait,
    Log,
    Every,
    On,
    Loop,
    Repeat,
    If,
    Stop,
};

struct Stmt {
    Op op{Op::Stop};
    int line{0};
    int gpio{-1};
    int value{0};
    uint64_t duration_ns{0};
    uint32_t hz{0};
    int duty{0};
    int count{0};
    hw::Edge edge{hw::Edge::Both};
    hw::Bias bias{hw::Bias::Off};
    std::string mode;
    std::vector<std::string> log_parts;  // literal text or "@<gpio>"
    std::vector<Stmt> body;
    std::vector<Stmt> else_body;
    int handler{-1};
};

using Block = std::vector<Stmt>;

struct Program {
    Block main;
    std::vector<const Stmt*> handlers;  // every / on statements
    std::vector<ScriptPin> pins;
};

class Parser {
public:
    Parser(const std::vector<Line>& lines, ParseResult& result) : lines_(lines), result_(result) {}

    bool parse(Program& program) {
        size_t index = 0;
        if (!parse_block(index, lines_.empty() ? 0 : lines_[0].indent, program.main)) {
            return false;
        }
        program.pins = pins_;
        collect(program.main, program);
        result_.pins = pins_;
        return true;
    }

private:
    void collect(Block& block, Program& program) {
        for (auto& stmt : block) {
            if (stmt.op == Op::Every || stmt.op == Op::On) {
                stmt.handler = static_cast<int>(program.handlers.size());
                program.handlers.push_back(&stmt);
            }
            collect(stmt.body, program);
            collect(stmt.else_body, program);
        }
    }

    bool fail(int line, const std::string& message) {
        result_ = {false, line, message, {}};
        return false;
    }

    bool parse_block(size_t& index, int indent, Block& block) {
        while (index < lines_.size()) {
            const Line& line = lines_[index];
            if (line.indent < indent) {
                return true;
            }
            if (line.indent > indent) {
                return fail(line.number, "unexpected indent");
            }
            ++index;
            Stmt stmt;
            if (!parse_stmt(line, stmt)) {
                return false;
            }
            const bool needs_block = stmt.op == Op::Every || stmt.op == Op::On || stmt.op == Op::Loop ||
                                     stmt.op == Op::Repeat || stmt.op == Op::If;
            if (needs_block != line.opens_block) {
                return fail(line.number, needs_block ? "missing ':' and indented body" : "unexpected ':'");
            }
            if (needs_block) {
                if (index >= lines_.size() || lines_[index].indent <= indent) {
                    return fail(line.number, "empty block");
                }
                if (!parse_block(index, lines_[index].indent, stmt.body)) {
                    return false;
                }
                if (stmt.op == Op::If && index < lines_.size() && lines_[index].indent == indent &&
                    lower(lines_[index].tokens[0]) == "else") {
                    const Line& else_line = lines_[index];
                    if (!else_line.opens_block || else_line.tokens.size() != 1) {
                        return fail(else_line.number, "write 'else:'");
                    }
                    ++index;
                    if (index >= lines_.size() || lines_[index].indent <= indent) {
                        return fail(else_line.number, "empty else block");
                    }
                    if (!parse_block(index, lines_[index].indent, stmt.else_body)) {
                        return false;
                    }
                }
            }
            block.push_back(std::move(stmt));
        }
        return true;
    }

    int resolve_pin(const std::string& token) const {
        const auto key = lower(token);
        auto alias = aliases_.find(key);
        if (alias != aliases_.end()) {
            return alias->second;
        }
        std::string digits;
        if (key.rfind("gpio", 0) == 0) {
            digits = key.substr(4);
        } else if (key.rfind("g", 0) == 0) {
            digits = key.substr(1);
        } else {
            return -1;
        }
        if (digits.empty() || digits.size() > 2 ||
            !std::all_of(digits.begin(), digits.end(), [](unsigned char c) { return std::isdigit(c); })) {
            return -1;
        }
        const int gpio = std::stoi(digits);
        return gpio <= 27 ? gpio : -1;
    }

    bool declared(int gpio) const {
        return std::any_of(pins_.begin(), pins_.end(), [&](const ScriptPin& p) { return p.gpio == gpio; });
    }

    std::string mode_of(int gpio) const {
        for (const auto& p : pins_) {
            if (p.gpio == gpio) {
                return p.mode;
            }
        }
        return "";
    }

    static bool parse_duration(const std::string& token, uint64_t& out) {
        const auto t = lower(token);
        char* end = nullptr;
        const double value = std::strtod(t.c_str(), &end);
        if (end == t.c_str() || value < 0) {
            return false;
        }
        const std::string unit(end);
        double scale = 1e6;  // default ms
        if (unit == "ms" || unit.empty()) {
            scale = 1e6;
        } else if (unit == "s" || unit == "sec") {
            scale = 1e9;
        } else if (unit == "us") {
            scale = 1e3;
        } else if (unit == "m" || unit == "min") {
            scale = 60e9;
        } else {
            return false;
        }
        out = static_cast<uint64_t>(value * scale);
        return true;
    }

    static bool parse_freq(const std::string& token, uint32_t& out) {
        const auto t = lower(token);
        char* end = nullptr;
        const double value = std::strtod(t.c_str(), &end);
        if (end == t.c_str() || value <= 0) {
            return false;
        }
        const std::string unit(end);
        double scale = 1;
        if (unit == "khz" || unit == "k") {
            scale = 1000;
        } else if (unit != "hz" && !unit.empty()) {
            return false;
        }
        out = static_cast<uint32_t>(value * scale);
        return true;
    }

    static bool parse_duty(const std::string& token, int& out) {
        std::string t = token;
        if (!t.empty() && t.back() == '%') {
            t.pop_back();
        }
        char* end = nullptr;
        const long value = std::strtol(t.c_str(), &end, 10);
        if (end == t.c_str() || *end != '\0' || value < 0 || value > 100) {
            return false;
        }
        out = static_cast<int>(value);
        return true;
    }

    static bool parse_level(const std::string& token, int& out) {
        const auto t = lower(token);
        if (t == "high" || t == "on" || t == "1") {
            out = 1;
            return true;
        }
        if (t == "low" || t == "off" || t == "0") {
            out = 0;
            return true;
        }
        return false;
    }

    bool need_pin(const Line& line, size_t at, Stmt& stmt, bool must_output) {
        if (at >= line.tokens.size()) {
            return fail(line.number, "missing pin");
        }
        stmt.gpio = resolve_pin(line.tokens[at]);
        if (stmt.gpio < 0) {
            return fail(line.number, "unknown pin '" + line.tokens[at] + "' (use G22 or an alias)");
        }
        if (!declared(stmt.gpio)) {
            return fail(line.number, "declare it first: pin " + hw_name(stmt.gpio) + " out");
        }
        if (must_output && mode_of(stmt.gpio) == "IN") {
            return fail(line.number, hw_name(stmt.gpio) + " is an input");
        }
        return true;
    }

    static std::string hw_name(int gpio) { return "G" + std::to_string(gpio); }

    bool parse_stmt(const Line& line, Stmt& stmt) {
        const auto& t = line.tokens;
        const auto word = lower(t[0]);
        stmt.line = line.number;

        if (word == "pin") {
            stmt.op = Op::Pin;
            if (t.size() < 3) {
                return fail(line.number, "pin <G..> out|in|pwm");
            }
            stmt.gpio = resolve_pin(t[1]);
            if (stmt.gpio < 0) {
                return fail(line.number, "unknown pin '" + t[1] + "'");
            }
            if (declared(stmt.gpio)) {
                return fail(line.number, hw_name(stmt.gpio) + " declared twice");
            }
            const auto mode = lower(t[2]);
            if (mode == "out" || mode == "output") {
                stmt.mode = "OUT";
            } else if (mode == "in" || mode == "input") {
                stmt.mode = "IN";
            } else if (mode == "pwm") {
                stmt.mode = "PWM";
                stmt.hz = 1000;
                stmt.duty = 0;
            } else {
                return fail(line.number, "mode must be out, in or pwm");
            }
            std::string alias;
            for (size_t i = 3; i < t.size(); ++i) {
                const auto opt = lower(t[i]);
                int level = 0;
                uint32_t hz = 0;
                int duty = 0;
                if (opt == "as" && i + 1 < t.size()) {
                    alias = lower(t[++i]);
                } else if (opt.rfind("pull=", 0) == 0) {
                    const auto v = opt.substr(5);
                    stmt.bias = v == "up" ? hw::Bias::Up : (v == "down" ? hw::Bias::Down : hw::Bias::Off);
                } else if (opt.rfind("drive=", 0) == 0) {
                    // Drive strength is bank wide; set it on the Voltage page.
                } else if (parse_level(opt, level) && stmt.mode == "OUT") {
                    stmt.value = level;
                } else if (stmt.mode == "PWM" && parse_freq(opt, hz) && opt.find('%') == std::string::npos) {
                    stmt.hz = hz;
                } else if (stmt.mode == "PWM" && parse_duty(opt, duty)) {
                    stmt.duty = duty;
                } else {
                    return fail(line.number, "unknown option '" + t[i] + "'");
                }
            }
            if (!alias.empty()) {
                if (resolve_pin(alias) >= 0 && aliases_.count(alias) == 0) {
                    return fail(line.number, "alias looks like a pin name");
                }
                aliases_[alias] = stmt.gpio;
            }
            pins_.push_back({stmt.gpio, alias, stmt.mode, -1});
            return true;
        }
        if (word == "set" || word == "high" || word == "low") {
            stmt.op = Op::Set;
            if (word == "set") {
                if (!need_pin(line, 1, stmt, true)) {
                    return false;
                }
                if (t.size() < 3 || !parse_level(t[2], stmt.value)) {
                    return fail(line.number, "set <pin> high|low");
                }
            } else {
                if (!need_pin(line, 1, stmt, true)) {
                    return false;
                }
                stmt.value = word == "high" ? 1 : 0;
            }
            return true;
        }
        if (word == "toggle") {
            stmt.op = Op::Toggle;
            return need_pin(line, 1, stmt, true);
        }
        if (word == "pulse") {
            stmt.op = Op::Pulse;
            if (!need_pin(line, 1, stmt, true)) {
                return false;
            }
            size_t at = 2;
            stmt.value = 1;
            if (at < t.size() && parse_level(t[at], stmt.value)) {
                ++at;
            }
            if (at >= t.size() || !parse_duration(t[at], stmt.duration_ns)) {
                return fail(line.number, "pulse <pin> [high|low] <time>");
            }
            return true;
        }
        if (word == "pwm") {
            stmt.op = Op::Pwm;
            if (!need_pin(line, 1, stmt, true)) {
                return false;
            }
            if (mode_of(stmt.gpio) != "PWM") {
                return fail(line.number, "declare as: pin " + hw_name(stmt.gpio) + " pwm");
            }
            if (t.size() == 3 && lower(t[2]) == "off") {
                stmt.duty = 0;
                stmt.hz = 1000;
                return true;
            }
            if (t.size() < 4 || !parse_freq(t[2], stmt.hz) || !parse_duty(t[3], stmt.duty)) {
                return fail(line.number, "pwm <pin> <freq> <duty>%");
            }
            if (stmt.hz > 5000) {
                return fail(line.number, "soft PWM max 5 kHz");
            }
            return true;
        }
        if (word == "wait" || word == "sleep" || word == "delay") {
            stmt.op = Op::Wait;
            if (t.size() < 2 || !parse_duration(t[1], stmt.duration_ns)) {
                return fail(line.number, "wait <time> e.g. wait 100ms");
            }
            return true;
        }
        if (word == "log" || word == "print") {
            stmt.op = Op::Log;
            for (size_t i = 1; i < t.size(); ++i) {
                if (t[i].size() >= 2 && t[i].front() == '"') {
                    stmt.log_parts.push_back(t[i].substr(1, t[i].size() - 2));
                    continue;
                }
                const int gpio = resolve_pin(t[i]);
                if (gpio >= 0) {
                    stmt.log_parts.push_back("@" + std::to_string(gpio));
                } else {
                    stmt.log_parts.push_back(t[i]);
                }
            }
            return true;
        }
        if (word == "every") {
            stmt.op = Op::Every;
            if (t.size() < 2 || !parse_duration(t[1], stmt.duration_ns) || stmt.duration_ns < kMs) {
                return fail(line.number, "every <time>: (min 1ms)");
            }
            return true;
        }
        if (word == "on" || word == "when") {
            stmt.op = Op::On;
            if (t.size() < 3) {
                return fail(line.number, "on <pin> rise|fall|change:");
            }
            stmt.gpio = resolve_pin(t[1]);
            if (stmt.gpio < 0 || !declared(stmt.gpio)) {
                return fail(line.number, "declare the watched pin: pin " + t[1] + " in");
            }
            const auto edge = lower(t[2]);
            if (edge == "rise" || edge == "rising" || edge == "up") {
                stmt.edge = hw::Edge::Rising;
            } else if (edge == "fall" || edge == "falling" || edge == "down") {
                stmt.edge = hw::Edge::Falling;
            } else if (edge == "change" || edge == "both" || edge == "edge") {
                stmt.edge = hw::Edge::Both;
            } else {
                return fail(line.number, "edge must be rise, fall or change");
            }
            stmt.duration_ns = 0;
            for (size_t i = 3; i < t.size(); ++i) {
                const auto opt = lower(t[i]);
                if (opt.rfind("debounce=", 0) == 0 && parse_duration(opt.substr(9), stmt.duration_ns)) {
                    continue;
                }
                return fail(line.number, "unknown option '" + t[i] + "'");
            }
            return true;
        }
        if (word == "loop" || word == "forever") {
            stmt.op = Op::Loop;
            return true;
        }
        if (word == "repeat") {
            stmt.op = Op::Repeat;
            if (t.size() < 2) {
                return fail(line.number, "repeat <count>:");
            }
            stmt.count = std::atoi(t[1].c_str());
            if (stmt.count <= 0) {
                return fail(line.number, "repeat count must be > 0");
            }
            return true;
        }
        if (word == "if") {
            stmt.op = Op::If;
            if (t.size() < 3) {
                return fail(line.number, "if <pin> high|low:");
            }
            stmt.gpio = resolve_pin(t[1]);
            if (stmt.gpio < 0 || !declared(stmt.gpio)) {
                return fail(line.number, "unknown pin '" + t[1] + "'");
            }
            if (!parse_level(t[2], stmt.value)) {
                return fail(line.number, "if <pin> high|low:");
            }
            return true;
        }
        if (word == "stop" || word == "exit") {
            stmt.op = Op::Stop;
            return true;
        }
        if (word == "else") {
            return fail(line.number, "else without if");
        }
        return fail(line.number, "unknown command '" + t[0] + "'");
    }

    const std::vector<Line>& lines_;
    ParseResult& result_;
    std::map<std::string, int> aliases_;
    std::vector<ScriptPin> pins_;
};

bool compile(const std::string& source, Program& program, ParseResult& result) {
    std::vector<Line> lines;
    result = {};
    if (!lex(source, lines, result)) {
        return false;
    }
    Parser parser(lines, result);
    return parser.parse(program);
}

} // namespace

ParseResult check_pcs(const std::string& source) {
    Program program;
    ParseResult result;
    compile(source, program, result);
    return result;
}

// ---------------------------------------------------------------------------
// Runtime
// ---------------------------------------------------------------------------
struct ScriptHost::Impl {
    mutable std::mutex mutex;
    std::deque<std::string> log;
    ScriptState state{ScriptState::Idle};
    std::string name;
    std::string status;
    std::atomic<int> line{0};
    std::atomic<uint64_t> ticks{0};
    std::vector<ScriptPin> pins;
    std::string python_path;

    // native
    std::unique_ptr<Program> program;
    std::thread thread;
    std::atomic<bool> stop_requested{false};
    std::vector<int> pwm_pins;

    // python
    int child_pid{-1};
    int child_fd{-1};
    std::string partial;

    void append(const std::string& text) {
        live::Hub::instance().line(live::Channel::Script, text);
        std::lock_guard<std::mutex> lock(mutex);
        log.push_back(text);
        while (log.size() > 300) {
            log.pop_front();
        }
    }

    void set_state(ScriptState next, const std::string& message) {
        std::lock_guard<std::mutex> lock(mutex);
        state = next;
        status = message;
    }

    struct Frame {
        const Block* block;
        size_t pc;
        int remaining;  // -1 forever, >0 repeat count, 0 single pass
    };

    struct Task {
        std::vector<Frame> stack;
        uint64_t wake{0};
        int handler{-1};
    };

    struct Handler {
        const Stmt* stmt{nullptr};
        bool enabled{false};
        bool busy{false};
        uint64_t next{0};
        int last{-1};
        int debounced{-1};
        uint64_t stable_since{0};
    };

    struct Restore {
        int gpio;
        int level;
        uint64_t at;
    };

    std::map<int, int> levels;  // output shadow levels

    bool write_pin(int gpio, int level) {
        levels[gpio] = level;
        return hw::Gpio::instance().write(gpio, level);
    }

    void update_pin_level(int gpio, int level) {
        std::lock_guard<std::mutex> lock(mutex);
        for (auto& p : pins) {
            if (p.gpio == gpio) {
                p.level = level;
            }
        }
    }

    std::string format_log(const Stmt& stmt) {
        std::string text;
        for (const auto& part : stmt.log_parts) {
            if (!text.empty()) {
                text += ' ';
            }
            if (!part.empty() && part[0] == '@') {
                const int gpio = std::atoi(part.c_str() + 1);
                const int level = hw::Gpio::instance().read(gpio);
                text += "G" + std::to_string(gpio) + "=" + (level < 0 ? "?" : std::to_string(level));
            } else {
                text += part;
            }
        }
        return text;
    }

    // Runs one task until it blocks or finishes. Returns false on `stop`.
    bool run_task(Task& task, uint64_t now, std::vector<Handler>& handlers, std::vector<Restore>& restores) {
        int budget = 2000;
        while (!task.stack.empty() && budget-- > 0) {
            Frame& frame = task.stack.back();
            if (frame.pc >= frame.block->size()) {
                if (frame.remaining == -1) {
                    frame.pc = 0;
                    // A loop that never waits must still let others run.
                    if (budget < 1900) {
                        task.wake = now + kMs;
                        return true;
                    }
                    continue;
                }
                if (frame.remaining > 1) {
                    --frame.remaining;
                    frame.pc = 0;
                    continue;
                }
                task.stack.pop_back();
                continue;
            }
            const Stmt& stmt = (*frame.block)[frame.pc++];
            line = stmt.line;
            auto& gpio = hw::Gpio::instance();
            switch (stmt.op) {
                case Op::Pin:
                    break;
                case Op::Set:
                    write_pin(stmt.gpio, stmt.value);
                    update_pin_level(stmt.gpio, stmt.value);
                    break;
                case Op::Toggle: {
                    const int level = levels[stmt.gpio] ? 0 : 1;
                    write_pin(stmt.gpio, level);
                    update_pin_level(stmt.gpio, level);
                    break;
                }
                case Op::Pulse:
                    write_pin(stmt.gpio, stmt.value);
                    update_pin_level(stmt.gpio, stmt.value);
                    restores.erase(std::remove_if(restores.begin(), restores.end(),
                                                  [&](const Restore& r) { return r.gpio == stmt.gpio; }),
                                   restores.end());
                    restores.push_back({stmt.gpio, stmt.value ? 0 : 1, now + stmt.duration_ns});
                    break;
                case Op::Pwm: {
                    PinSetup setup;
                    setup.gpio = stmt.gpio;
                    setup.behaviour = Behaviour::Pwm;
                    setup.pwm_hz = stmt.hz;
                    setup.pwm_duty = stmt.duty;
                    std::string error;
                    if (!PinEngine::instance().apply(setup, error)) {
                        append("! pwm G" + std::to_string(stmt.gpio) + ": " + error);
                    }
                    break;
                }
                case Op::Wait:
                    task.wake = now + stmt.duration_ns;
                    return true;
                case Op::Log:
                    append(format_log(stmt));
                    break;
                case Op::Every:
                case Op::On: {
                    auto& handler = handlers[static_cast<size_t>(stmt.handler)];
                    handler.enabled = true;
                    handler.next = now + (stmt.op == Op::Every ? stmt.duration_ns : 0);
                    if (stmt.op == Op::On) {
                        handler.last = gpio.read(stmt.gpio);
                        handler.debounced = handler.last;
                        handler.stable_since = now;
                    }
                    break;
                }
                case Op::Loop:
                    task.stack.push_back({&stmt.body, 0, -1});
                    break;
                case Op::Repeat:
                    task.stack.push_back({&stmt.body, 0, stmt.count});
                    break;
                case Op::If: {
                    const int level = gpio.read(stmt.gpio);
                    const Block& chosen = level == stmt.value ? stmt.body : stmt.else_body;
                    if (!chosen.empty()) {
                        task.stack.push_back({&chosen, 0, 0});
                    }
                    break;
                }
                case Op::Stop:
                    return false;
            }
        }
        if (!task.stack.empty()) {
            task.wake = now + kMs;  // budget exhausted: yield
        }
        return true;
    }

    bool claim_pins(std::string& error) {
        auto& gpio = hw::Gpio::instance();
        for (const auto& pin : pins) {
            if (pin.mode == "PWM") {
                continue;
            }
            hw::LineConfig line;
            line.direction = pin.mode == "OUT" ? hw::Direction::Output : hw::Direction::Input;
            const Stmt* decl = find_decl(program->main, pin.gpio);
            line.bias = decl ? decl->bias : hw::Bias::Off;
            line.initial = decl ? decl->value : 0;
            if (PinEngine::instance().active(pin.gpio)) {
                PinEngine::instance().stop(pin.gpio);
            }
            if (!gpio.claim(pin.gpio, line, kOwner, error)) {
                gpio.release_owner(kOwner);
                return false;
            }
            levels[pin.gpio] = line.initial;
        }
        for (const auto& pin : pins) {
            if (pin.mode != "PWM") {
                continue;
            }
            const Stmt* decl = find_decl(program->main, pin.gpio);
            PinSetup setup;
            setup.gpio = pin.gpio;
            setup.behaviour = Behaviour::Pwm;
            setup.pwm_hz = decl ? decl->hz : 1000;
            setup.pwm_duty = decl ? decl->duty : 0;
            if (!PinEngine::instance().apply(setup, error)) {
                gpio.release_owner(kOwner);
                return false;
            }
            pwm_pins.push_back(pin.gpio);
        }
        return true;
    }

    static const Stmt* find_decl(const Block& block, int gpio) {
        for (const auto& stmt : block) {
            if (stmt.op == Op::Pin && stmt.gpio == gpio) {
                return &stmt;
            }
        }
        return nullptr;
    }

    void native_loop() {
        std::vector<Handler> handlers(program->handlers.size());
        for (size_t i = 0; i < handlers.size(); ++i) {
            handlers[i].stmt = program->handlers[i];
        }
        std::vector<Task> tasks;
        tasks.push_back({{{&program->main, 0, 0}}, 0, -1});
        std::vector<Restore> restores;
        auto& gpio = hw::Gpio::instance();
        bool stopped_by_script = false;

        while (!stop_requested) {
            const uint64_t now = hw::now_ns();
            uint64_t next = now + 20 * kMs;

            for (auto it = restores.begin(); it != restores.end();) {
                if (now >= it->at) {
                    write_pin(it->gpio, it->level);
                    update_pin_level(it->gpio, it->level);
                    it = restores.erase(it);
                } else {
                    next = std::min(next, it->at);
                    ++it;
                }
            }

            bool any_polling = false;
            for (size_t i = 0; i < handlers.size(); ++i) {
                auto& h = handlers[i];
                if (!h.enabled) {
                    continue;
                }
                if (h.stmt->op == Op::Every) {
                    if (now >= h.next) {
                        ++ticks;
                        if (!h.busy) {
                            h.busy = true;
                            tasks.push_back({{{&h.stmt->body, 0, 0}}, 0, static_cast<int>(i)});
                        }
                        h.next += h.stmt->duration_ns;
                        if (h.next < now) {
                            h.next = now + h.stmt->duration_ns;
                        }
                    }
                    next = std::min(next, h.next);
                } else {
                    any_polling = true;
                    const int level = gpio.read(h.stmt->gpio);
                    update_pin_level(h.stmt->gpio, level);
                    if (level != h.last) {
                        h.last = level;
                        h.stable_since = now;
                    }
                    if (level >= 0 && h.debounced != level && now - h.stable_since >= h.stmt->duration_ns) {
                        const int previous = h.debounced;
                        h.debounced = level;
                        const bool rising = level == 1;
                        const bool fire = previous >= 0 &&
                                          (h.stmt->edge == hw::Edge::Both ||
                                           (h.stmt->edge == hw::Edge::Rising && rising) ||
                                           (h.stmt->edge == hw::Edge::Falling && !rising));
                        if (fire && !h.busy) {
                            h.busy = true;
                            tasks.push_back({{{&h.stmt->body, 0, 0}}, 0, static_cast<int>(i)});
                        }
                    }
                }
            }

            for (size_t i = 0; i < tasks.size();) {
                Task& task = tasks[i];
                if (task.wake > now) {
                    next = std::min(next, task.wake);
                    ++i;
                    continue;
                }
                if (!run_task(task, now, handlers, restores)) {
                    stopped_by_script = true;
                    break;
                }
                if (task.stack.empty()) {
                    if (task.handler >= 0) {
                        handlers[static_cast<size_t>(task.handler)].busy = false;
                    }
                    tasks.erase(tasks.begin() + static_cast<long>(i));
                    continue;
                }
                next = std::min(next, task.wake);
                ++i;
            }
            if (stopped_by_script) {
                break;
            }

            const bool handlers_live = std::any_of(handlers.begin(), handlers.end(),
                                                   [](const Handler& h) { return h.enabled; });
            if (tasks.empty() && !handlers_live && restores.empty()) {
                set_state(ScriptState::Finished, "done (pins held)");
                return;
            }
            if (any_polling) {
                next = std::min(next, now + kMs);
            }
            hw::sleep_until_ns(next);
        }
        if (stopped_by_script) {
            set_state(ScriptState::Finished, "stopped by script");
        }
    }

    void release_native() {
        for (int gpio : pwm_pins) {
            PinEngine::instance().stop(gpio);
        }
        pwm_pins.clear();
        hw::Gpio::instance().release_owner(kOwner);
    }
};

ScriptHost& ScriptHost::instance() {
    static ScriptHost host;
    return host;
}

ScriptHost::ScriptHost() : impl_(std::make_unique<Impl>()) {}

ScriptHost::~ScriptHost() {
    stop();
}

void ScriptHost::set_python_path(const std::string& module_dir) {
    impl_->python_path = module_dir;
}

void ScriptHost::log(const std::string& line) {
    impl_->append(line);
}

bool ScriptHost::start(const std::string& path, const std::string& source, std::string& error) {
    stop();
    auto& impl = *impl_;
    const auto slash = path.find_last_of('/');
    impl.name = slash == std::string::npos ? path : path.substr(slash + 1);
    impl.line = 0;
    impl.ticks = 0;
    {
        std::lock_guard<std::mutex> lock(impl.mutex);
        impl.pins.clear();
    }

    const bool is_python = path.size() > 3 && path.compare(path.size() - 3, 3, ".py") == 0;
    if (is_python) {
#if RTX_HAVE_POSIX_SPAWN
        int fds[2];
        if (pipe(fds) < 0) {
            error = "pipe failed";
            return false;
        }
        const pid_t pid = fork();
        if (pid < 0) {
            close(fds[0]);
            close(fds[1]);
            error = "fork failed";
            return false;
        }
        if (pid == 0) {
            setsid();
            dup2(fds[1], STDOUT_FILENO);
            dup2(fds[1], STDERR_FILENO);
            close(fds[0]);
            close(fds[1]);
            if (!impl.python_path.empty()) {
                setenv("PYTHONPATH", impl.python_path.c_str(), 1);
                setenv("PYTHONDONTWRITEBYTECODE", "1", 1);
            }
            setenv("PYTHONUNBUFFERED", "1", 1);
            execlp("python3", "python3", "-u", path.c_str(), static_cast<char*>(nullptr));
            std::fprintf(stderr, "! python3 not found on this device\n");
            _exit(127);
        }
        close(fds[1]);
        fcntl(fds[0], F_SETFL, fcntl(fds[0], F_GETFL) | O_NONBLOCK);
        impl.child_pid = pid;
        impl.child_fd = fds[0];
        impl.partial.clear();
        impl.set_state(ScriptState::Running, "python3 pid " + std::to_string(pid));
        impl.append("> python3 " + impl.name);
        return true;
#else
        error = "Python scripts need a POSIX system";
        return false;
#endif
    }

    auto program = std::make_unique<Program>();
    ParseResult result;
    if (!compile(source, *program, result)) {
        error = "line " + std::to_string(result.line) + ": " + result.message;
        impl.set_state(ScriptState::Failed, error);
        impl.line = result.line;
        return false;
    }
    impl.program = std::move(program);
    {
        std::lock_guard<std::mutex> lock(impl.mutex);
        impl.pins = result.pins;
    }
    if (!impl.claim_pins(error)) {
        impl.set_state(ScriptState::Failed, error);
        impl.program.reset();
        return false;
    }
    impl.stop_requested = false;
    impl.set_state(ScriptState::Running, "running");
    impl.append("> run " + impl.name);
    impl.thread = std::thread([&impl] { impl.native_loop(); });
    return true;
}

void ScriptHost::stop() {
    auto& impl = *impl_;
#if RTX_HAVE_POSIX_SPAWN
    if (impl.child_pid > 0) {
        kill(-impl.child_pid, SIGTERM);
        for (int i = 0; i < 30; ++i) {
            int status = 0;
            if (waitpid(impl.child_pid, &status, WNOHANG) == impl.child_pid) {
                impl.child_pid = -1;
                break;
            }
            usleep(10000);
        }
        if (impl.child_pid > 0) {
            kill(-impl.child_pid, SIGKILL);
            waitpid(impl.child_pid, nullptr, 0);
            impl.child_pid = -1;
        }
        poll();
        if (impl.child_fd >= 0) {
            close(impl.child_fd);
            impl.child_fd = -1;
        }
        impl.set_state(ScriptState::Stopped, "stopped");
        impl.append("> stopped");
    }
#endif
    if (impl.thread.joinable() || impl.program) {
        impl.stop_requested = true;
        if (impl.thread.joinable()) {
            impl.thread.join();
        }
        impl.release_native();
        impl.program.reset();
        bool was_running = false;
        {
            std::lock_guard<std::mutex> lock(impl.mutex);
            was_running = impl.state == ScriptState::Running || impl.state == ScriptState::Finished;
        }
        if (was_running) {
            impl.set_state(ScriptState::Stopped, "pins released");
            impl.append("> stopped, pins released");
        }
    }
}

void ScriptHost::poll() {
#if RTX_HAVE_POSIX_SPAWN
    auto& impl = *impl_;
    if (impl.child_fd >= 0) {
        char buffer[512];
        while (true) {
            const auto got = read(impl.child_fd, buffer, sizeof(buffer));
            if (got <= 0) {
                break;
            }
            impl.partial.append(buffer, static_cast<size_t>(got));
        }
        size_t newline;
        while ((newline = impl.partial.find('\n')) != std::string::npos) {
            impl.append(impl.partial.substr(0, newline));
            impl.partial.erase(0, newline + 1);
        }
    }
    if (impl.child_pid > 0) {
        int status = 0;
        if (waitpid(impl.child_pid, &status, WNOHANG) == impl.child_pid) {
            impl.child_pid = -1;
            if (!impl.partial.empty()) {
                impl.append(impl.partial);
                impl.partial.clear();
            }
            const int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
            if (code == 0) {
                impl.set_state(ScriptState::Finished, "exit 0");
            } else {
                impl.set_state(ScriptState::Failed, "exit " + std::to_string(code));
            }
            impl.append("> python exited (" + std::to_string(code) + ")");
            if (impl.child_fd >= 0) {
                close(impl.child_fd);
                impl.child_fd = -1;
            }
        }
    }
#endif
}

ScriptState ScriptHost::state() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->state;
}

bool ScriptHost::running() const {
    return state() == ScriptState::Running;
}

std::string ScriptHost::name() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->name;
}

int ScriptHost::current_line() const {
    return impl_->line;
}

uint64_t ScriptHost::ticks() const {
    return impl_->ticks;
}

std::string ScriptHost::status_line() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->status;
}

std::vector<ScriptPin> ScriptHost::pins() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->pins;
}

std::vector<std::string> ScriptHost::log_tail(size_t count) const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    std::vector<std::string> out;
    const size_t start = impl_->log.size() > count ? impl_->log.size() - count : 0;
    for (size_t i = start; i < impl_->log.size(); ++i) {
        out.push_back(impl_->log[i]);
    }
    return out;
}

void ScriptHost::clear_log() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->log.clear();
}

} // namespace engine
