/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "app.h"
#include "live_client.h"

#include <cstring>

int main(int argc, char** argv) {
    // `rtx_analyzer attach`: the terminal side of "Open to SSH". No display.
    if (argc > 1 && std::strcmp(argv[1], "attach") == 0) {
        return live::run_attach(argc - 1, argv + 1);
    }
    app::Application application;
    return application.run();
}
