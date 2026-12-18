/*
 * RTX Analyzer - application entry: display, input, settings and shell.
 *
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 * SPDX-License-Identifier: MIT
 */

#include "app.h"

#include "asset_manager.h"
#include "clock.h"
#include "power.h"
#include "gpio.h"
#include "linux_input.h"
#include "logger.h"
#include "pin_engine.h"
#include "screenshot_service.h"
#include "script.h"
#include "settings.h"
#include "shell.h"
#include "theme.h"

#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#if USE_DESKTOP
#include "desktop_simulator_frame.h"
#endif

#if !USE_DESKTOP
#if APP_USE_DRM
#include "src/drivers/display/drm/lv_linux_drm.h"
#else
#include "src/drivers/display/fb/lv_linux_fbdev.h"
#endif
#endif

#ifndef APP_FRAMEBUFFER_DEVICE
#define APP_FRAMEBUFFER_DEVICE "/dev/fb0"
#endif

#ifndef APP_DRM_DEVICE
#define APP_DRM_DEVICE "/dev/dri/card0"
#endif

#ifndef APP_DRM_CONNECTOR_ID
#define APP_DRM_CONNECTOR_ID -1
#endif

namespace app {
namespace {

#if !USE_DESKTOP
lv_display_t* init_device_display() {
#if APP_USE_DRM
    auto* display = lv_linux_drm_create();
    if (!display) {
        return nullptr;
    }
    if (lv_linux_drm_set_file(display, APP_DRM_DEVICE, APP_DRM_CONNECTOR_ID) != LV_RESULT_OK) {
        lv_display_delete(display);
        return nullptr;
    }
#else
    auto* display = lv_linux_fbdev_create();
    if (!display) {
        return nullptr;
    }
    // The spkg launcher names the framebuffer; fall back to the build default.
    const char* device = APP_FRAMEBUFFER_DEVICE;
    for (const char* var : {"LV_LINUX_FBDEV_DEVICE", "APPLAUNCH_LINUX_FBDEV_DEVICE"}) {
        const char* named = std::getenv(var);
        if (named && named[0] != '\0') {
            device = named;
            break;
        }
    }
    if (lv_linux_fbdev_set_file(display, device) != LV_RESULT_OK &&
        lv_linux_fbdev_set_file(display, "/dev/fb0") != LV_RESULT_OK) {
        lv_display_delete(display);
        return nullptr;
    }
#endif
    platform::init_key_input(display);
    return display;
}
#endif

bool global_key_listener(uint32_t key, const char*, bool long_pressed, void* user_data) {
    auto* shell = static_cast<ui::Shell*>(user_data);
    if (key == platform::kKeyPrintScreen) {
        if (!long_pressed) {
            const auto result = platform::screenshot::capture_active_screen();
            if (shell) {
                shell->toast(result.success ? "saved " + result.path : "screenshot failed: " + result.error,
                             result.success ? ui::Tone::Good : ui::Tone::Error, 3200);
            }
        }
        return true;
    }
    if (key == platform::kKeyHelp) {
        return true;
    }
    return shell && shell->handle_key(key, long_pressed);
}

void key_release_listener(uint32_t key, const char*, void* user_data) {
    if (auto* shell = static_cast<ui::Shell*>(user_data)) {
        shell->handle_release(key);
    }
}

void pump(int ms) {
    for (int elapsed = 0; elapsed < ms; elapsed += 5) {
        lv_timer_handler();
        lv_delay_ms(5);
    }
}

// RTX_TOUR=<dir>: renders every page in both themes, saves screenshots and
// exits. Used to review the layouts without a device.
void run_tour(ui::Shell& shell, ui::AppContext& ctx, const std::string& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    struct Step {
        const char* name;
        std::vector<uint32_t> keys;
    };
    const std::vector<Step> steps = {
        {"home", {}},
        {"uart_setup", {ui::kKeyTab}},
        {"uart_term", {'o', 'h', 'i', ui::kKeyEnter}},
        {"i2c_scan", {ui::kKeyEsc, ui::kKeyTab}},
        {"i2c_access", {ui::kKeyEnter}},
        {"spi", {ui::kKeyEsc, ui::kKeyTab, ' '}},
        {"gpio_pins", {ui::kKeyTab}},
        {"gpio_marked", {'m', ui::kKeyDown, 'm'}},
        {"gpio_behaviour", {ui::kKeyEnter}},
        {"gpio_blink", {'4', 'a'}},
        {"gpio_pins_live", {ui::kKeyEsc}},
        {"gpio_voltage", {'v'}},
        {"gpio_scripts", {ui::kKeyEsc, 'o', 'M', 's'}},
        {"gpio_python_run", {'r'}},
        {"gpio_pcs_run", {'r', ui::kKeyDown, 'r'}},
        {"gpio_editor", {'r', ui::kKeyEnter}},
        {"clock", {ui::kKeyEsc, ui::kKeyEsc, ui::kKeyTab}},
        {"clock_run", {' '}},
        {"wire", {' ', ui::kKeyTab}},
        {"wire_run", {' '}},
        {"wire_gpio_run", {' ', ui::kKeyRight, ' '}},
        {"wire_find_run", {' ', ui::kKeyRight, ' '}},
        {"power", {' ', ui::kKeyLeft, ui::kKeyLeft, ui::kKeyTab}},
        {"settings", {ui::kKeyTab}},
    };


    for (int pass = 0; pass < 2; ++pass) {
        const auto id = pass == 0 ? core::ThemeId::Turbo : core::ThemeId::Phosphor;
        ctx.settings.theme = id;
        ui::set_theme(id);
        shell.show_tab(0);
        shell.invalidate();
        pump(100);
        for (const auto& step : steps) {
            for (auto key : step.keys) {
                shell.inject(key);
                pump(60);
            }
            pump(std::string(step.name).find("_run") != std::string::npos ? 2500 : 400);
            shell.render_now();
            const auto result = platform::screenshot::capture_active_screen();
            const std::string target = dir + "/" + (pass == 0 ? "turbo_" : "phosphor_") + step.name + ".png";
            if (result.success) {
                std::filesystem::rename(result.path, target, ec);
                LOG_INFO("tour: {}", target);
            } else {
                LOG_WARN("tour screenshot failed: {}", result.error);
            }
        }
    }
}

} // namespace

int Application::run() {
    logger::Logger::init();
    logger::Logger::set_tag("rtx");

    lv_init();

    AssetManager assets;
    for (const auto& root : assets.roots()) {
        LOG_INFO("asset root: {}", root.string());
    }

    ui::AppContext ctx;
    ctx.settings_path = core::config_file();
    std::string error;
    const std::string system_config = core::system_config_file();
    if (!system_config.empty() && std::filesystem::is_regular_file(system_config)) {
        core::load_settings(system_config, ctx.settings, error);
    }
    if (std::filesystem::is_regular_file(ctx.settings_path)) {
        if (!core::load_settings(ctx.settings_path, ctx.settings, error)) {
            LOG_WARN("failed to load {}: {}", ctx.settings_path, error);
        }
    }
    if (const char* forced = std::getenv("RTX_THEME")) {
        ctx.settings.theme = std::string(forced) == "phosphor" ? core::ThemeId::Phosphor : core::ThemeId::Turbo;
    }

    bool chip_ok = false;
    if (!ctx.settings.simulate) {
        chip_ok = hw::Gpio::instance().open_chip(ctx.settings.gpio_chip, error);
        if (!chip_ok) {
            LOG_WARN("GPIO: {}; using simulation", error);
        }
    }
    ctx.simulate = USE_DESKTOP || ctx.settings.simulate || !chip_ok;
    LOG_INFO("GPIO: {} ({})", hw::Gpio::instance().chip_description(), ctx.simulate ? "simulated" : "real");

#if USE_DESKTOP
    DesktopSimulatorFrame simulator_frame(assets);
    auto* display = simulator_frame.display();
#else
    auto* display = init_device_display();
#endif
    if (!display) {
        LOG_ERROR("failed to initialize display");
        return 1;
    }

    ui::load_fonts(&assets);
    ui::set_theme(ctx.settings.theme);
    const auto python_dir = assets.resolve("python");
    ctx.python_dir = python_dir.empty() ? std::string() : python_dir.string();
    engine::ScriptHost::instance().set_python_path(ctx.python_dir);

    if (ctx.settings.power_on_start) {
        const auto io = hw::IoPower::instance().bring_up(ctx.settings.power, ctx.simulate);
        LOG_INFO("IO bring-up: expander {} | ext5v {} grove5v {} pins1/3-gpio {} | {}", io.expander_note,
                 static_cast<int>(io.ext_5v.state), static_cast<int>(io.grove_5v.state),
                 static_cast<int>(io.ext_gpio.state), io.uart.summary);
    } else {
        hw::IoPower::instance().check(ctx.settings.power, ctx.simulate);
    }

    ui::Shell shell(ctx);
    shell.start();
    platform::set_global_key_listener(global_key_listener, &shell);
    platform::set_key_release_listener(key_release_listener, &shell);

    LOG_INFO("RTX Analyzer started at {}x{}", lv_display_get_horizontal_resolution(display),
             lv_display_get_vertical_resolution(display));

    if (const char* tour = std::getenv("RTX_TOUR")) {
        run_tour(shell, ctx, tour);
    } else {
        uint32_t last_io = lv_tick_get();
        while (!shell.quit_requested()
#if USE_DESKTOP
               && simulator_frame.process_events()
#endif
        ) {
            lv_timer_handler();
            lv_delay_ms(5);
            // Keep the rails up: the expander has been seen to drop them.
            if (ctx.settings.power_on_start && lv_tick_elaps(last_io) > 5000) {
                last_io = lv_tick_get();
                hw::IoPower::instance().bring_up(ctx.settings.power, ctx.simulate);
            }
        }
    }

    platform::clear_global_key_listener(global_key_listener, &shell);
    platform::clear_key_release_listener(key_release_listener, &shell);
    engine::ScriptHost::instance().stop();
    hw::ClockOut::instance().stop();
    if (ctx.settings.release_on_exit) {
        engine::PinEngine::instance().stop_all();
        hw::Gpio::instance().release_all();
    }
    ctx.save();
    return 0;
}

} // namespace app
