<p align="center">
  <img src="./assets/images/rtx_256.png" alt="RTX Analyzer icon" width="96" />
</p>

<div align="center">
    <h1>RTX Analyzer</h1>
    <p>A pocket UART, I2C, SPI and GPIO debugger for the M5Stack CardputerZero.</p>
</div>

<p align="center">
  <img src="./screenshot/readme_home@2x.png" alt="RTX Analyzer home screen, Turbo+ theme" width="320" />
</p>

RTX Analyzer (RX/TX) turns the CardputerZero into a quick bench tool. You open a serial terminal at any baud
rate, scan and poke I2C registers, run SPI transfers, and drive or watch GPIOs, all from the built-in keyboard.
Every protocol lets you pick its pins, and every setting is saved between runs.

It is built from the CardputerZero LVGL template (C++17, LVGL 9.5, CMake) and is packaged with
[spkg](https://github.com/spirala99/spkg), which builds it on the spkg build servers from `spkg.json`.

| Turbo+ (default) | Phosphor+ (Settings → Theme) |
| --- | --- |
| ![](screenshot/turbo_gpio_pins.png) | ![](screenshot/phosphor_gpio_pins.png) |
| ![](screenshot/turbo_uart_term.png) | ![](screenshot/phosphor_uart_term.png) |
| ![](screenshot/turbo_i2c_scan.png) | ![](screenshot/phosphor_i2c_scan.png) |
| ![](screenshot/turbo_gpio_scripts.png) | ![](screenshot/phosphor_gpio_editor.png) |

## Pages

The tab bar holds **Home, UART, I2C, SPI, GPIO and Settings**. `Tab` moves to the next tab, and `Esc` goes back
to Home. Press `Esc` twice on Home to quit. Every page shows the EXT header strip at the top, with the pins in
use highlighted, and the Grove port on the side.

### UART

- **Port:** `EXT` uses the header UART (G14 TX pin 12, G15 RX pin 14, `/dev/serial0`, `ttyAMA0` or `ttyS0`).
  `GROVE` uses the same UART on the Grove port and sets the G4 mux LOW. `USB` uses a USB serial adapter
  (`/dev/ttyUSB*`, `/dev/ttyACM*`). `SOFT` bit-bangs a UART on **any two free GPIOs**, up to 19200 baud.
- **Baud:** use the presets from 300 baud to 3 Mbaud, or press Enter to type any rate, such as 31250 or 250k. Arbitrary
  rates use `termios2`/`BOTHER`.
- **Frame:** data bits 5 to 8, parity NONE/EVEN/ODD, 1 or 2 stop bits, and flow control NONE, RTS/CTS or XON/XOFF.
- **Terminal:** you can set the TX line ending (none, CR, LF, CRLF), ASCII or HEX view, send as text or hex, local
  echo and timestamps. In the terminal, `/` commands change settings live: `/hex`, `/ascii`, `/hexsend`, `/eol`,
  `/echo`, `/time`, `/baud N` and `/clear`.

### I2C

- **Scan:** shows a grid of 0x03 to 0x77 with known parts named, such as SSD1306, BMI270 and RX8130.
- **Access:** pick an address, an optional register and a read length, then read, or write hex bytes.
- **Port:** `EXT` is I2C1 on header pins 8 and 10 (G2/G3). `GROVE` is the same bus on the Grove port and sets G4
  HIGH. `SOFT` is a bit-banged bus on any two free GPIOs, at 10 to 400 kHz, with clock stretching, bus recovery and
  optional internal pull-ups.
- I2C1 is also the CardputerZero's internal bus (keyboard 0x34, IMU 0x68, RTC 0x32, codec 0x10, IO expander 0x4F).
  The app marks those devices "internal" and warns before you write to them.

### SPI

- **Bus:** `KERNEL` uses spidev on SPI0 (SCLK G11, MOSI G10, MISO G9, CE1 G7, or CE0). `SOFT` bit-bangs SPI on any four
  free GPIOs, with CS active low or high.
- **Options:** mode 0 to 3 (with a live CPOL/CPHA timing diagram), clock, MSB or LSB first, and 8 or 16 bits.
- **Transfer:** a full-duplex transfer of the TX hex bytes. The default `9F 00 00 00` reads a SPI flash JEDEC ID.

### GPIO: custom pin page

- **Pins:** lists every user GPIO on the EXT header (G26, G23, G22, G11, G10, G9, G7, G14, G15). For each pin it
  shows the mode, the behaviour and the live level. `Space` toggles an output, `I` makes the pin an input, `A`
  applies and `X` frees.
- **Behaviour** (keys 1 to 8):
  - Free
  - Input (with pull up, down or none)
  - Steady high or low
  - Blink (period and duty)
  - PWM (software, up to about 5 kHz)
  - Pulse (width, count and repeat interval)
  - Follow (mirror another pin, with invert and delay)
  - On edge (an input edge drives an action pulse)

  Each behaviour has a waveform preview, and changes apply live while it runs.
- **Voltage and drive:** a level bar (0 to 3.3 V, with a reminder that the pins are **not 5 V tolerant**), the pad
  drive strength (2 to 16 mA for bank G0 to G27), the average voltage of a PWM duty, and the pull.
- **Scripts:** a list of `.pcs` pin scripts and `.py` Python scripts, with a built-in editor (syntax colours and
  auto-indent), run and stop, status, the claimed pins and the log.

### Settings

- Theme TURBO+ / PHOSPHOR+
- Grove side
- Grove mux auto (G4) or off
- Hardware AUTO or forced SIM
- GPIO chip
- Release pins on exit
- Stop all

## Scripting

### `.pcs` pin scripts

`.pcs` is a small, indentation-based language that runs inside the app. Blocks run as cooperative tasks.

```text
# blink LED, pulse buzzer on button
pin G22 out as led
pin G23 in pull=up as btn
pin G26 out
every 500ms:
  toggle led
on btn fall debounce=20ms:
  pulse G26 high 200ms
  log "button pressed" btn
```

| Statement | Meaning |
| --- | --- |
| `pin Gx out [high\|low] [as name]` | Declare an output (pins must be declared before use) |
| `pin Gx in [pull=up\|down\|off] [as name]` | Declare an input |
| `pin Gx pwm <freq> <duty>%` | Declare a PWM pin, such as `pin G7 pwm 1khz 25%` |
| `high x`, `low x`, `set x 1`, `toggle x` | Drive an output |
| `pulse x [high\|low] <dur>` | One pulse |
| `pwm x <freq> <duty>%` / `pwm x off` | Change PWM |
| `wait <dur>` (also `sleep`, `delay`) | Pause this task |
| `log "text" [pins...]` (also `print`) | Write to the script log |
| `every <dur>:` | Repeat a block on a timer |
| `on x rise\|fall\|change [debounce=dur]:` | Run a block on an edge |
| `loop:` / `repeat N:` / `if x high\|low:` ... `else:` | Control flow |
| `stop` | End the script |

Durations take `us`, `ms`, `s` or `m`, and frequencies take `hz`, `khz` or `k`.

### Python (MicroPython-style)

`.py` scripts run with the device's Python 3, with a bundled **MicroPython-compatible `machine` and `utime`**
module on the path (`assets/python`). Most MicroPython pin snippets work unchanged.

```python
from machine import Pin, PWM, I2C, SPI
import utime

led = Pin(22, Pin.OUT)
btn = Pin(23, Pin.IN, Pin.PULL_UP)
pwm = PWM(Pin(7), freq=1000, duty_u16=16384)
i2c = I2C(1)
print(i2c.scan())
while btn.value():
    led.toggle()
    utime.sleep_ms(250)
```

- `Pin` supports IN, OUT and OPEN_DRAIN, PULL_UP and PULL_DOWN, `value`, `on`, `off`, `toggle`, `irq` and `deinit`.
- `PWM` supports `freq`, `duty_u16` and `duty`.
- `I2C(1)` supports `scan`, `readfrom`, `writeto`, `readfrom_mem` and `writeto_mem`.
- `SPI(0, cs)` supports `read`, `write` and `write_readinto`.

`Pin` uses the GPIO character device directly, so it needs no libgpiod or root. Scripts and the app share the pin
ownership rules, so a pin that a script uses is shown as busy on the other pages.

Scripts are kept in `$SPKG_DATA_DIR/scripts` (or `~/.config/rtx-analyzer/scripts`). Three examples are created on
first run.

## Hardware notes

- The app uses the Linux GPIO **character device v2 uAPI** directly, through raw ioctls, plus `spidev`, `i2c-dev` and
  `termios2`. It does not need libgpiod.
- spkg permissions: `peripherals` binds `/dev/gpiochip*`, `/dev/i2c-*`, `/dev/spidev*`, `/dev/ttyS*` and
  `/dev/ttyAMA*`. It does **not** bind USB serial adapters or `/dev/mem`. Inside the spkg sandbox, USB UART
  devices therefore do not appear, and pad drive strength is read-only. Both work when you run the binary
  outside the sandbox (drive strength then needs root).
- Enable the kernel buses in `/boot/firmware/config.txt` if they are off: `dtparam=spi=on`, `dtparam=i2c_arm=on`,
  and `enable_uart=1`, with the serial console disabled.
- If no gpiochip can be opened (as on the desktop), everything falls back to a **simulator**. The tab bar then
  shows `SIM`. In simulation, the UART answers `ping`, the I2C bus has six fake devices, and the SPI bus has a
  W25Q128.

### Keys on the CardputerZero

| Key | Action |
| --- | --- |
| `fn` + `F`/`X`/`Z`/`C` | Up, down, left, right (arrow keys also work) |
| `` ` `` | Esc: back. Press it twice on Home to quit |
| `Tab` / `Shift+Tab` | Next or previous tab, or indent in the editor |
| `Enter` | Open or activate |
| `Backspace` | Delete in text fields, otherwise back |
| Letters and digits | Page shortcuts, shown in the footer |

## Building

### On the spkg servers

Push and build in spkg: `spkg.json` runs the `cp0-cross` preset and installs into `out/`. The entrypoint is
`bin/rtx_analyzer`.

### Locally

Requirements: CMake 3.31 or newer, Ninja, and a C++17 compiler. The desktop build also needs SDL2, libpng,
FreeType and fmt.

```bash
# desktop simulator
cmake --preset linux-x86-64
cmake --build --preset linux-x86-64-dbg
./build/linux-x86-64/Debug/rtx_analyzer

# CardputerZero (aarch64, downloads the BSP sysroot on first run)
cmake --preset cp0-cross
cmake --build --preset cp0-cross-rel
DESTDIR="$PWD/out" cmake --install build/cp0-cross --prefix /
```

`RTX_TOUR=<dir> ./rtx_analyzer` renders every page in both themes to PNG files and exits. The screenshots in
`screenshot/` were made this way. `RTX_THEME=phosphor` forces a theme for one run.

### Source layout

```text
src/hw/       GPIO (chardev v2), UART (termios2 + soft), I2C (kernel + soft), SPI (spidev + soft), pads, board pinout
src/engine/   pin behaviour engine, .pcs interpreter, Python runner
src/core/     settings (INI in $SPKG_DATA_DIR/rtx-analyzer.conf)
src/ui/       themes, drawing helpers, shell (tabs, footer, prompt, toast) and the screens
src/app/      entry point, display/input setup, desktop simulator frame
src/platform/ evdev keyboard, screenshots
assets/       VT323 and Share Tech Mono fonts (OFL), icons, python/machine.py + utime.py
```

## License

MIT. VT323 and Share Tech Mono are under the SIL Open Font License (`assets/fonts/OFL-VT323-ShareTechMono.txt`).
