<p align="center">
  <img src="./assets/images/rtx_256.png" alt="RTX Analyzer icon" width="96" />
</p>

<div align="center">
    <h1>RTX Analyzer</h1>
    <p>A pocket UART, I2C, SPI and GPIO debugger for the M5Stack CardputerZero.</p>
</div>

<p align="center">
  <img src="./screenshot/readme_home@2x.png" alt="RTX Analyzer home screen, Modern theme" width="320" />
</p>

RTX Analyzer (RX/TX) turns the CardputerZero into a quick bench tool. You open a serial terminal at any baud
rate, scan and poke I2C registers, run SPI transfers, and drive or watch GPIOs, all from the built-in keyboard.
Every protocol lets you pick its pins, and every setting is saved between runs.

It is built from the CardputerZero LVGL template (C++17, LVGL 9.5, CMake) and is packaged with
[spkg](https://github.com/spirala99/spkg), which builds it on the spkg build servers from `spkg.json`.

| Modern (default) | |
| --- | --- |
| ![](screenshot/modern_uart_term.png) | ![](screenshot/modern_uart_console.png) |
| ![](screenshot/modern_gpio_pins_live.png) | ![](screenshot/modern_pinmap_uart.png) |
| ![](screenshot/modern_i2c_scan.png) | ![](screenshot/modern_gpio_behaviour.png) |
| ![](screenshot/modern_gpio_scripts.png) | ![](screenshot/modern_power.png) |

Turbo+ (DOS blue) and Phosphor+ (CRT green) are still in Settings → Theme.

| Turbo+ | Phosphor+ |
| --- | --- |
| ![](screenshot/turbo_gpio_pins.png) | ![](screenshot/phosphor_gpio_pins.png) |
| ![](screenshot/turbo_uart_term.png) | ![](screenshot/phosphor_uart_term.png) |

## Install on a CardputerZero

RTX Analyzer ships as a normal Debian package for the stock CardputerZero image. It installs like any other app
and shows up in the launcher.

### 1. Get the package

Download `RTXAnalyzer_<version>_rev1_arm64.deb` from the
[latest release](https://github.com/oalispahic/RTX-Analyzer/releases/latest). Then get it onto the device in one of these ways:

- **Straight on the device**, if it is online:
  ```sh
  wget https://github.com/oalispahic/RTX-Analyzer/releases/download/v1.5.1/RTXAnalyzer_1.5.1_rev1_arm64.deb
  ```
- **From your computer over Wi-Fi**, replacing `pi` and the address with your device's user and IP:
  ```sh
  scp RTXAnalyzer_1.5.1_rev1_arm64.deb pi@192.168.1.10:~
  ```
- **On a USB stick or the SD card**, by copying the file across.

### 2. Install it

On the device (in a terminal, or over `ssh`):

```sh
sudo apt install ./RTXAnalyzer_1.5.1_rev1_arm64.deb
```

`apt` also installs the few libraries it needs (FreeType, libpng, libjpeg) if they are missing. The
package installs:

- the app as `/usr/bin/rtx_analyzer`;
- its launcher entry and icon under `/usr/share/APPLaunch/`;
- fonts and scripts under `/usr/share/rtx_analyzer/`;
- default settings in `/etc/rtx-analyzer.conf`.

Your own settings are saved in `~/.config/rtx-analyzer/`.

### 3. Open it

**RTX Analyzer** appears in the launcher. If it doesn't show up right away, reboot once. You can also start it
from a terminal with `rtx_analyzer`.

### Permissions

On the stock image the default user can already use the GPIO, I2C, SPI and serial devices. If a page says
*permission denied*, add your user to those groups, then log out and back in, or reboot:

```sh
sudo usermod -aG gpio,i2c,spi,dialout $USER
```

To use the header UART on pins 12/14, it must be enabled once, as described under
[Power and IO bring-up](#power-and-io-bring-up).

### Update or remove

To update, install a newer `.deb` the same way. To remove the app:

```sh
sudo apt remove rtxanalyzer
```

### Build the package yourself

If you'd rather build it, run this on any Linux PC (Ubuntu or Debian). You need CMake 3.31+, Ninja and
`crossbuild-essential-arm64`:

```sh
git clone https://github.com/oalispahic/RTX-Analyzer && cd RTX-Analyzer
cmake --preset cp0-cross -DAPP_INSTALL_SYSTEMD_SERVICE=OFF
cmake --build --preset cp0-cross-rel
cpack --preset cp0-cross-deb        # writes dist/RTXAnalyzer_<version>_rev1_arm64.deb
```

Then copy the `.deb` to the device and install it as in step 2.

## Watch from your laptop over SSH

The little screen is fine for a quick look, but you can follow the same live session in a terminal on your laptop,
with full-width lines, scrollback, copy and paste, and a real keyboard.

1. On the device, press **`Ctrl+O`** on any page ("Open to SSH"). The panel shows your device's address. The setting
   is remembered, so you only do this once; it is also in Settings → SSH.
2. On the laptop, log in and attach:
   ```sh
   ssh pi@192.168.1.10
   rtx
   ```
   or in one go: `ssh -t pi@192.168.1.10 rtx`

**Installed from the SPKG Store?** Store apps run in a sandbox and cannot add commands themselves, so the first time
the panel shows a longer line. Run it once: it adds `rtx` to `/usr/local/bin` (or `~/.local/bin` without `sudo`) and
attaches. To paste it instead of typing the path, use this on the device:

```sh
sh "$(find ~ /opt /var/lib -name rtx-attach 2>/dev/null | head -n 1)"
```

<p align="center"><img src="screenshot/modern_ssh.png" alt="Open to SSH panel" width="320" /></p>

You get everything the app reads, each line with its time: **UART** (both directions), **I2C** scans and transfers,
**SPI** transfers, **GPIO** input edges and **script** output. What arrived shortly before you attached is shown
first. Whatever you type is sent to the open UART with the line ending set on the device, and shows up on both screens.
Several terminals can be attached at once, and the UART terminal counts them (`SSH 2`).

| Command | What it does |
| --- | --- |
| `rtx` | Everything, with a prompt |
| `rtx uart gpio` | Only those streams (`uart`, `i2c`, `spi`, `gpio`, `script`) |
| `rtx --raw` | A plain serial console, for a Linux shell or U-Boot: every key goes straight through, `Ctrl+]` quits |
| `rtx --hex` | UART as a hex dump |
| `rtx --log boot.txt` | Also append the output to a file |
| `ssh pi@192.168.1.10 rtx -n > boot.txt` | Save straight to a file on the laptop |

While attached, `/send AA 55 0D` sends hex bytes, `/hex` and `/time` switch the view, and `/quit` or `Ctrl+C` leaves
(the app keeps running). `rtx --help` lists the rest.

- The app does the reading, so keep it open, with the UART terminal open for UART data. If you close the app, attached
  terminals wait and pick up again when it is back.
- Nothing is opened to the network: the app listens on a local Unix socket (`/tmp/rtx-analyzer.sock`), and SSH does the
  rest. Only the app's own user, root and members of `dialout` can attach.
- If the panel says the SSH server is off, run `sudo systemctl enable --now ssh` on the device once.
- `rtx` is short for `rtx_analyzer attach`.

## Pages

The tab bar holds **Home, UART, I2C, SPI, GPIO, CLK (clock), WIRE, PWR (power) and SET (settings)**. Home has a
tile for each page; press `1` to `8` to jump straight to one. `Tab` moves to the next tab, and `Esc` goes back
to Home. Press `Esc` twice on Home to quit. The header of every page shows a small map of the 14-pin EXT header
with the pins in use lit. **Hold `Del` (Backspace)** for the full pin map, drawn as you see the header from the front (pin 1 bottom right): every header pin with its number, GPIO
and role in the current mode, and the Grove port (GND, 5V and its two signals) as a column on the side set in
Settings. `,` and `.` switch the mode (GPIO, UART, I2C, SPI), the arrows move the cursor, `Enter` jumps to that
pin's page, and releasing `Del` closes it. A short press of `Del` still goes back. (`Tab` is not used for this
because holding it locks the device.)

### UART

- **Port:** `EXT` uses the header UART (G14 TX pin 12, G15 RX pin 14, `/dev/serial0`, `ttyAMA0` or `ttyS0`).
  `GROVE` uses the same UART on the Grove port and sets the G4 mux LOW. `USB` uses a USB serial adapter
  (`/dev/ttyUSB*`, `/dev/ttyACM*`). `SOFT` bit-bangs a UART on **any two free GPIOs**, up to 19200 baud.
- **Baud:** use the presets from 300 baud to 3 Mbaud, or press Enter to type any rate, such as 31250 or 250k. Arbitrary
  rates use `termios2`/`BOTHER`.
- **Frame:** data bits 5 to 8, parity NONE/EVEN/ODD, 1 or 2 stop bits, and flow control NONE, RTS/CTS or XON/XOFF.
- **Terminal:** `Open` shows the compact terminal (tab bar hidden, RX/TX lamps, baud and line ending on screen).
  `Ctrl+F` switches to the full-screen console, which fits about 50 % more lines; `Esc` steps back
  console → compact → setup.
- **Scrolling:** `↑`/`↓` scroll one line, `←`/`→` (or `Tab`/`Shift+Tab`) scroll one page, `Home`/`End` jump to the
  start or the live end. While you are scrolled back, new lines do not move the view: a `↓ live +N` pill counts
  them, and `Enter` on an empty line jumps back to live. The terminal keeps the last 2000 lines.
- **Terminal keys:** `Ctrl+D` timestamps, `Ctrl+X` hex view, `Ctrl+E` line ending, `Ctrl+A` text size S/M/L,
  `Ctrl+L` clear. `/` commands still work: `/hex`, `/ascii`, `/hexsend`, `/eol`, `/echo`, `/time`, `/baud N`,
  `/full` and `/clear`. `Ctrl+O` opens the session to [SSH](#watch-from-your-laptop-over-ssh). RX lines are cyan, your TX lines yellow, and lines with `ERR`/`WARN` are tinted.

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
- **Transfer:** press `Space` for a full-duplex transfer of the TX hex bytes. The default `9F 00 00 00` reads a SPI flash JEDEC ID.

### GPIO: custom pin page

- **Pins:** lists every user GPIO on the EXT header (G26, G23, G22, G11, G10, G9, G7, G14, G15). For each pin it
  shows the mode, the behaviour and the live level. `Space` toggles an output, `I` makes the pin an input, `A`
  applies and `O` (or `Del`) frees.
- **Several pins at once:** press `M` to mark the pin under the cursor (a pink bar appears beside it), or `Shift+M`
  to mark every free pin or clear all marks. While pins are marked:
  - `A`, `O`, `I` and `Space` act on all marked pins. `A` starts them on the same tick, so pins applied together
    stay in phase, even when each has its own behaviour (for example one at 25 % PWM and another blinking).
  - Opening the behaviour page on a marked pin edits all of them together: picking a behaviour or changing a value
    copies it to every marked pin, live if they are running.
- **Freeing a pin** stops its behaviour and turns it back into a plain input with no pull, so it really floats. A
  pin that another pin follows or watches is freed together with the pins that depend on it, and the toast names
  them. Pins held by a running script, the clock or a protocol page say who holds them instead.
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
  auto-indent), run (`R`) and stop, status, the claimed pins and the log (`L` clears it).

### Clock

The CLK page puts a square-wave clock on a GPIO. Pick the pin, the method and the frequency (←/→ steps through
presets, Enter types any value such as `32768`, `4k` or `12.5M`), then press `Space` to start or stop.

| Method | Pins | Range | Notes |
| --- | --- | --- | --- |
| `SPI` | G11 (SPI SCLK, pin 7) | 8 kHz to 62.5 MHz | The fastest. SCLK runs in bursts of 32768 cycles with a short gap between bursts. The driver rounds to the nearest rate the SPI divider can make |
| `UART` | G14 (UART TX, pin 12) | 150 Hz to 2 MHz | Sends `0x55` back to back. With 8N1 framing that is a perfectly alternating bit stream, so a continuous 50 % square wave at baud / 2. Shows the rate the kernel actually set |
| `SOFT` | Any free GPIO | 1 Hz to 50 kHz | A real-time thread toggles the pin. Adjustable duty. Expect some jitter above a few kHz |

The CardputerZero does not route any of the SoC's hardware clock (GPCLK) or hardware PWM pins to the EXT header,
so these three are the fastest clocks the header can produce.

### Signal builder

Press `S` on the CLK page to open the signal builder. It plays a sequence of steps on one GPIO, as many steps as
you like (up to 32), for example *2 pulses of 25 ms, a 100 ms pause, then 500 ms high*:

| Step | What it does |
| --- | --- |
| `HIGH` | Holds the pin high for a time |
| `LOW` | Holds the pin low for a time (a pause) |
| `PULSES` | N high pulses of a width, with a low gap between them (not after the last one) |
| `CLOCK` | A 50 % square wave at 1 Hz to 20 kHz for a time |

The strip at the top draws the whole sequence (each step gets a few pixels, the rest is by length) and a yellow
playhead while it plays. In the list, `↑`/`↓` pick a step, `←`/`→` change its length (its count for `PULSES`),
`E` types a value (`25`, `1.5s`, `500us`; a bare number is ms), `Enter` opens the step editor, `A` adds a copy of
the step below it, `D` deletes it and `[`/`]` move it. Below the steps are the pin, Repeat (once, 2 to 100 times
or Loop) and the idle level the pin sits at before and after. `Space` plays and stops; when a run ends the pin is
held at the idle level until you play again, press `R` or change the pin. A real-time thread plays the edges on an
absolute schedule, so long sequences do not drift. The sequence is saved with the settings.

### Wire checker

The WIRE page tests a jumper or cable and tells you where to plug it. The two target pins light up in the header
strip and are spelled out under the form. Press `Space` to start; the test repeats about 6 times a second, so you
can wiggle the wire. When it passes twice in a row the panel turns green with a big check mark and **WIRE OK**.

| Mode | Plug | What it does |
| --- | --- | --- |
| `UART` | pin 12 (TX) to pin 14 (RX) | Sends 24 random bytes on the hardware UART at the chosen baud and checks they come back unchanged. Reports bytes lost and bad bits |
| `GPIO` | any two pins (A and B) | A drives high and low while B is held the opposite way by its pull-up / pull-down, so B must follow A. The free safe pins are watched for shorts |
| `FIND` | between any of pins 1, 3, 5, 13 | Checks every pair of the safe pins (G26, G23, G22, G7) and names the pins the wire joins |

`G9`-`G11`, `G14` and `G15` are SPI and UART pins. Using them as plain GPIO (GPIO mode, soft protocols, soft clock)
switches them out of SPI/UART mode, and inside the spkg sandbox the app cannot switch them back, so the hardware
UART/SPI on those pins stay off until reboot. The app warns when you pick one.

### Power and IO bring-up

On the CardputerZero the header 5V (pin 6), the Grove 5V and the pins 1/3 GPIO/USB switch are behind the M5IOE1 IO
expander (I2C1, `0x4F`), and they all boot **off**. The stock image exposes them as `/sys/class/leds/ext_5v_out`,
`grove_5v_out` and `ext_usb_gpio_fun`, but spkg's sandbox does not mount `/sys`. So at every launch the app:

1. writes the sysfs LED nodes when they are visible (running outside the sandbox), otherwise
2. sets the expander's output and mode registers directly over `/dev/i2c-1` (IO13 = EXT 5V, IO4 = Grove 5V,
   IO1 low = pins 1/3 as G26/G23), next to the kernel driver, which keeps no register cache, and
3. checks the header UART: `/dev/ttyS0` present, `8250.nr_uarts` not 0 on the kernel command line (that is what
   `enable_uart=1` controls), and no `console=serial0` stealing it.

While the app runs it re-checks every 5 seconds and puts back anything that dropped. The expander keeps its
state after the app exits, until reboot, so the rails stay on for other tools too. The PWR page shows each
rail (ON/OFF), lets you turn them on or off, turn the bring-up off, and press `Space` to apply now.

What the app cannot do from inside the sandbox, because it needs root and a reboot, is enable the UART itself.
If the PWR page says the UART is off or taken by the console, run this once on the device:

```sh
echo enable_uart=1 | sudo tee -a /boot/firmware/config.txt
sudo sed -i 's/console=serial0,[0-9]* //' /boot/firmware/cmdline.txt
sudo systemctl disable --now serial-getty@ttyS0
sudo reboot
```

The Grove UART/I2C switch (G4, `grove_fun`) also belongs to the kernel LED driver. It boots as UART, which the app
leaves alone; switching the Grove port to I2C only works when `/sys/class/leds/grove_fun` is writable.

### Settings

- Theme Modern (default), Turbo+ or Phosphor+
- SSH: open the live session to a laptop (`Enter` shows how to connect)
- Text size S / M / L for the terminal
- Grove side
- Grove mux auto (G4) or off
- Hardware AUTO or forced SIM
- GPIO chip
- Release pins on exit
- Stop all

## Scripting

### `.pcs` pin scripts

`.pcs` (pin control script) is a small language made for RTX Analyzer. It covers the jobs that are awkward to set up
one pin at a time: blink this, watch that button, send a burst of pulses, step a PWM duty. Scripts run inside the
app, so they start instantly, need no Python, and show their live pin levels and log on the Scripts page. When you
need real logic (math, I2C/SPI traffic, files), use a `.py` script instead.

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

#### Layout

- One statement per line. `#` starts a comment. Words are case-insensitive, and spaces or commas separate them.
- A line that ends in `:` opens a block. The block is the lines below it that are indented further (spaces; a tab
  counts as 2). Every line in a block must use the same indent, like Python.
- Pins are written `G22` or `GPIO22` (BCM numbers G0 to G27), or by an alias from `as`.

#### Declaring pins

Every pin a script touches must be declared first, at the top of the script. All pins are claimed when the script
starts, so a busy pin is reported before anything runs.

| Declaration | Meaning |
| --- | --- |
| `pin G22 out` | Output, starts low |
| `pin G22 out high` | Output, starts high (`low`, `on`, `off`, `1`, `0` also work) |
| `pin G23 in` | Input, no pull |
| `pin G23 in pull=up` | Input with the internal pull-up (`pull=down`, `pull=off`) |
| `pin G7 pwm` | Software PWM, 1 kHz, 0 % |
| `pin G7 pwm 2khz 25%` | Software PWM with a start frequency and duty |
| `... as name` | Give the pin an alias, such as `pin G22 out as led` |

#### Statements

| Statement | Meaning |
| --- | --- |
| `high led`, `low led` | Drive an output |
| `set led high` / `set led 0` | The same, with the level as a word or 0/1 |
| `toggle led` | Flip an output |
| `pulse led 200ms` | Drive high, and return low after 200 ms. `pulse led low 5ms` makes a low pulse. A pulse does **not** wait: the next line runs at once, and a new pulse on the same pin replaces a pending one |
| `pwm G7 1khz 60%` | Change PWM frequency and duty (up to 5 kHz) |
| `pwm G7 off` | PWM duty to 0 % |
| `wait 100ms` | Pause this block (`sleep` and `delay` are the same) |
| `log "text" btn led` | Add a line to the script log. Pin names print their level, as in `G23=1` |
| `stop` | End the whole script (`exit` also works) |

#### Blocks

| Block | Meaning |
| --- | --- |
| `loop:` | Repeat the body forever (`forever:` also works) |
| `repeat 3:` | Run the body 3 times |
| `if btn low:` ... `else:` | Pick a branch from the current level of a pin. `else:` is optional |
| `every 500ms:` | Start a timer that runs the body every 500 ms (minimum 1 ms) |
| `on btn fall:` | Run the body on each falling edge of an input. Edges are `rise`, `fall` or `change`. Add `debounce=20ms` to ignore bounces |

#### How it runs

- The top level runs once, from top to bottom. `every` and `on` lines don't block. They switch on their handler and
  the script moves on.
- Each `every` and `on` body runs as its own task, so a `wait` inside one handler doesn't hold up the others. A
  handler that is still running when its next tick or edge arrives skips that one, so handlers never pile up.
- Inputs are sampled every 1 ms, so `on` catches edges a few ms apart. Pulses and waits shorter than about a
  millisecond are best effort, so use the SPI or UART pages for real high-speed signals.
- The script ends after the top level is done, unless an `every` or `on` handler or a pending pulse keeps it
  alive. The pins keep their last levels until you press `R` to stop, which releases them.
- Mistakes are caught before the script starts. The editor's `Esc` (save) runs the same check and shows the line,
  for example `line 4: declare it first: pin G26 out`.

#### More examples

```text
# SOS on G22, forever
pin G22 out as led
loop:
  repeat 3:
    pulse led 150ms
    wait 300ms
  repeat 3:
    pulse led 450ms
    wait 600ms
  wait 1s
```

```text
# PWM fade on G7: 0 to 100 % in 10 % steps
pin G7 pwm 1khz 0% as fan
loop:
  pwm fan 1khz 0%
  wait 200ms
  pwm fan 1khz 10%
  wait 200ms
  pwm fan 1khz 20%
  wait 200ms
  pwm fan 1khz 50%
  wait 200ms
  pwm fan 1khz 100%
  wait 1s
```

```text
# Mirror a button onto an LED, and log each press
pin G23 in pull=up as btn
pin G22 out as led
on btn change debounce=10ms:
  if btn low:
    high led
    log "pressed"
  else:
    low led
```

```text
# Trigger: wait for G26 to go high, then send 5 x 1 ms pulses on G22 and stop
pin G26 in pull=down as arm
pin G22 out as trig
on arm rise:
  repeat 5:
    pulse trig 1ms
    wait 2ms
  stop
```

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
| `F` / `X` / `Z` / `C` | Up, down, left, right, as printed on the keys (with or without `fn`). In text fields, the editor and the UART terminal they type letters, and `fn` + `F`/`X`/`Z`/`C` are the arrows |
| `` ` `` | Esc: back. Press it twice on Home to quit |
| `Tab` / `Shift+Tab` | Next or previous tab, or indent in the editor |
| Hold `Del` | Full-screen pin map with the Grove port, closes on release |
| `Enter` | Open or activate |
| `Backspace` | Delete in text fields, otherwise back |
| Other letters and digits | Page shortcuts, shown in the footer (`Shift` + `F`/`X`/`Z`/`C` types the letter) |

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

`RTX_TOUR=<dir> ./rtx_analyzer` renders every page in all three themes to PNG files and exits
(`RTX_TOUR_THEME=modern` limits it to one). The screenshots in `screenshot/` were made this way.
`RTX_THEME=modern|turbo|phosphor` forces a theme for one run.

### Source layout

```text
src/hw/       GPIO (chardev v2), UART (termios2 + soft), I2C (kernel + soft), SPI (spidev + soft), pads, board pinout,
              clock outputs, signal builder player, power.cpp (M5IOE1 5V rails / EXT mode bring-up, UART check)
src/engine/   pin behaviour engine, .pcs interpreter, Python runner
src/core/     settings (INI in $SPKG_DATA_DIR/rtx-analyzer.conf), the open UART, live stream server and
              `attach` client
src/ui/       themes, drawing helpers, shell (tabs, footer, prompt, toast) and the screens
src/app/      entry point, display/input setup, desktop simulator frame
src/platform/ evdev keyboard, screenshots
assets/       VT323 and Share Tech Mono fonts (OFL), icons, python/machine.py + utime.py
```

## License

MIT. VT323 and Share Tech Mono are under the SIL Open Font License (`assets/fonts/OFL-VT323-ShareTechMono.txt`).
