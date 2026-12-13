"""MicroPython-style `machine` module for RTX Analyzer on CardputerZero.

Runs on the device's normal CPython 3 and talks straight to the Linux kernel:
GPIO through the gpiochip character device (v2 uAPI), I2C through /dev/i2c-N
and SPI through /dev/spidev*. No extra packages are needed.

    from machine import Pin, PWM, I2C, SPI
    import utime

    led = Pin(22, Pin.OUT)
    btn = Pin(23, Pin.IN, Pin.PULL_UP)
    while True:
        led.value(not btn.value())
        utime.sleep_ms(10)

When no gpiochip is present (desktop simulator) the module simulates pins.
"""

import ctypes
import fcntl
import glob
import os
import struct
import threading
import time

__all__ = ["Pin", "PWM", "I2C", "SPI", "freq", "reset", "unique_id"]

# --- GPIO v2 uAPI ----------------------------------------------------------
_FLAG_INPUT = 0x04
_FLAG_OUTPUT = 0x08
_FLAG_OPEN_DRAIN = 0x40
_FLAG_PULL_UP = 0x100
_FLAG_PULL_DOWN = 0x200
_FLAG_BIAS_DISABLED = 0x400
_ATTR_OUTPUT_VALUES = 2

_GET_LINE = 0xC250B407
_SET_CONFIG = 0xC110B40D
_GET_VALUES = 0xC010B40E
_SET_VALUES = 0xC010B40F
_CHIPINFO = 0x8044B401


class _Attr(ctypes.Structure):
    _fields_ = [("id", ctypes.c_uint32), ("padding", ctypes.c_uint32), ("values", ctypes.c_uint64)]


class _CfgAttr(ctypes.Structure):
    _fields_ = [("attr", _Attr), ("mask", ctypes.c_uint64)]


class _Config(ctypes.Structure):
    _fields_ = [("flags", ctypes.c_uint64), ("num_attrs", ctypes.c_uint32),
                ("padding", ctypes.c_uint32 * 5), ("attrs", _CfgAttr * 10)]


class _Request(ctypes.Structure):
    _fields_ = [("offsets", ctypes.c_uint32 * 64), ("consumer", ctypes.c_char * 32),
                ("config", _Config), ("num_lines", ctypes.c_uint32),
                ("event_buffer_size", ctypes.c_uint32), ("padding", ctypes.c_uint32 * 5),
                ("fd", ctypes.c_int32)]


class _Values(ctypes.Structure):
    _fields_ = [("bits", ctypes.c_uint64), ("mask", ctypes.c_uint64)]


assert ctypes.sizeof(_Request) == 592 and ctypes.sizeof(_Config) == 272


def _find_chip():
    best = None
    for path in sorted(glob.glob("/dev/gpiochip*")):
        try:
            fd = os.open(path, os.O_RDWR)
        except OSError:
            continue
        info = bytearray(68)
        try:
            fcntl.ioctl(fd, _CHIPINFO, info)
        except OSError:
            os.close(fd)
            continue
        label = bytes(info[32:64]).split(b"\0")[0].decode(errors="replace")
        lines = struct.unpack_from("<I", info, 64)[0]
        soc = "bcm" in label or "pinctrl" in label
        score = (soc, lines)
        if lines >= 28 and (best is None or score > best[0]):
            if best is not None:
                os.close(best[1])
            best = (score, fd)
        else:
            os.close(fd)
    return best[1] if best else None


_chip_fd = _find_chip()
SIMULATED = _chip_fd is None
if SIMULATED:
    print("[machine] no gpiochip found: simulating pins")


class Pin:
    IN = 0
    OUT = 1
    OPEN_DRAIN = 2
    PULL_UP = 1
    PULL_DOWN = 2
    IRQ_RISING = 1
    IRQ_FALLING = 2

    def __init__(self, id, mode=-1, pull=None, value=None):
        self.id = int(id)
        self._fd = None
        self._mode = self.IN
        self._pull = None
        self._sim = 0
        self._irq_thread = None
        self._irq_stop = False
        self.init(self.IN if mode == -1 else mode, pull, value)

    def _flags(self):
        flags = {self.IN: _FLAG_INPUT, self.OUT: _FLAG_OUTPUT,
                 self.OPEN_DRAIN: _FLAG_OUTPUT | _FLAG_OPEN_DRAIN}[self._mode]
        if self._pull == self.PULL_UP:
            flags |= _FLAG_PULL_UP
        elif self._pull == self.PULL_DOWN:
            flags |= _FLAG_PULL_DOWN
        else:
            flags |= _FLAG_BIAS_DISABLED
        return flags

    def init(self, mode=-1, pull=None, value=None):
        if mode != -1:
            self._mode = mode
        self._pull = pull
        initial = 1 if value else 0
        if SIMULATED:
            if value is not None:
                self._sim = initial
            return
        if self._fd is not None:
            os.close(self._fd)
            self._fd = None
        req = _Request()
        req.offsets[0] = self.id
        req.num_lines = 1
        req.consumer = b"rtx-py"
        req.config.flags = self._flags()
        if self._mode != self.IN:
            req.config.num_attrs = 1
            req.config.attrs[0].attr.id = _ATTR_OUTPUT_VALUES
            req.config.attrs[0].attr.values = initial
            req.config.attrs[0].mask = 1
        try:
            fcntl.ioctl(_chip_fd, _GET_LINE, req)
        except OSError as err:
            raise OSError(err.errno, "G%d: %s (stop it in RTX Analyzer first?)" % (self.id, err.strerror))
        self._fd = req.fd

    def value(self, v=None):
        if v is None:
            if SIMULATED:
                return self._sim
            vals = _Values(0, 1)
            fcntl.ioctl(self._fd, _GET_VALUES, vals)
            return int(vals.bits & 1)
        v = 1 if v else 0
        self._sim = v
        if not SIMULATED:
            fcntl.ioctl(self._fd, _SET_VALUES, _Values(v, 1))
        return None

    def __call__(self, v=None):
        return self.value(v)

    def on(self):
        self.value(1)

    def off(self):
        self.value(0)

    high = on
    low = off

    def toggle(self):
        self.value(0 if self.value() else 1)

    def irq(self, handler=None, trigger=IRQ_FALLING | IRQ_RISING, debounce_ms=5):
        """Calls handler(pin) on edges. Polled every millisecond in a thread."""
        self._irq_stop = True
        if self._irq_thread:
            self._irq_thread.join()
        if handler is None:
            return
        self._irq_stop = False

        def worker():
            last = self.value()
            stable = time.monotonic()
            reported = last
            while not self._irq_stop:
                now = time.monotonic()
                level = self.value()
                if level != last:
                    last = level
                    stable = now
                if level != reported and (now - stable) * 1000 >= debounce_ms:
                    reported = level
                    if (level and trigger & self.IRQ_RISING) or (not level and trigger & self.IRQ_FALLING):
                        handler(self)
                time.sleep(0.001)

        self._irq_thread = threading.Thread(target=worker, daemon=True)
        self._irq_thread.start()

    def deinit(self):
        self.irq(None)
        if self._fd is not None:
            os.close(self._fd)
            self._fd = None

    def __repr__(self):
        return "Pin(G%d)" % self.id


class PWM:
    """Software PWM in a thread (up to ~2 kHz); 3.3 V pulses, not a DC level."""

    def __init__(self, pin, freq=1000, duty_u16=None, duty=None):
        self.pin = pin if isinstance(pin, Pin) else Pin(pin, Pin.OUT)
        self.pin.init(Pin.OUT)
        self._freq = freq
        self._duty = 32768 if duty_u16 is None else duty_u16
        if duty is not None:
            self.duty(duty)
        self._stop = False
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()

    def _run(self):
        while not self._stop:
            period = 1.0 / max(1, self._freq)
            high = period * self._duty / 65535
            if high > 0:
                self.pin.value(1)
                time.sleep(high)
            if period - high > 0:
                self.pin.value(0)
                time.sleep(period - high)

    def freq(self, value=None):
        if value is None:
            return self._freq
        self._freq = int(value)

    def duty_u16(self, value=None):
        if value is None:
            return self._duty
        self._duty = max(0, min(65535, int(value)))

    def duty(self, value=None):
        """MicroPython esp-style duty, 0..1023."""
        if value is None:
            return self._duty * 1023 // 65535
        self._duty = max(0, min(1023, int(value))) * 65535 // 1023

    def deinit(self):
        self._stop = True
        self._thread.join()
        self.pin.value(0)


class I2C:
    """Kernel I2C bus. I2C(1) is the EXT header / Grove bus (SDA G2, SCL G3)."""

    _SLAVE = 0x0703
    _RDWR = 0x0707

    def __init__(self, id=1, freq=None):
        self.path = id if isinstance(id, str) else "/dev/i2c-%d" % id
        self._fd = None if SIMULATED else os.open(self.path, os.O_RDWR)

    def _addr(self, addr):
        fcntl.ioctl(self._fd, self._SLAVE, addr)

    def scan(self):
        found = []
        if SIMULATED:
            return [0x10, 0x32, 0x3C, 0x68]
        for addr in range(0x08, 0x78):
            try:
                self._addr(addr)
                os.read(self._fd, 1)
                found.append(addr)
            except OSError:
                pass
        return found

    def readfrom(self, addr, nbytes):
        if SIMULATED:
            return bytes(nbytes)
        self._addr(addr)
        return os.read(self._fd, nbytes)

    def writeto(self, addr, buf):
        if SIMULATED:
            return len(buf)
        self._addr(addr)
        return os.write(self._fd, bytes(buf))

    def readfrom_mem(self, addr, memaddr, nbytes):
        if SIMULATED:
            return bytes(nbytes)
        reg = ctypes.create_string_buffer(bytes([memaddr]), 1)
        out = ctypes.create_string_buffer(nbytes)

        class Msg(ctypes.Structure):
            _fields_ = [("addr", ctypes.c_uint16), ("flags", ctypes.c_uint16),
                        ("len", ctypes.c_uint16), ("buf", ctypes.c_void_p)]

        class Rdwr(ctypes.Structure):
            _fields_ = [("msgs", ctypes.c_void_p), ("nmsgs", ctypes.c_uint32)]

        msgs = (Msg * 2)(Msg(addr, 0, 1, ctypes.cast(reg, ctypes.c_void_p)),
                         Msg(addr, 1, nbytes, ctypes.cast(out, ctypes.c_void_p)))
        fcntl.ioctl(self._fd, self._RDWR, Rdwr(ctypes.cast(msgs, ctypes.c_void_p), 2))
        return out.raw

    def writeto_mem(self, addr, memaddr, buf):
        return self.writeto(addr, bytes([memaddr]) + bytes(buf))


class SPI:
    """Kernel spidev. SPI(0, 1) is /dev/spidev0.1 (CE1 on G7, header pin 13)."""

    def __init__(self, bus=0, cs=1, baudrate=1000000, polarity=0, phase=0, bits=8):
        self.path = "/dev/spidev%d.%d" % (bus, cs)
        self.baudrate = baudrate
        self.bits = bits
        self._fd = None if SIMULATED else os.open(self.path, os.O_RDWR)
        if self._fd is not None:
            fcntl.ioctl(self._fd, 0x40016B01, struct.pack("B", (polarity << 1) | phase))

    def write_readinto(self, write_buf, read_buf):
        if SIMULATED:
            for i in range(len(read_buf)):
                read_buf[i] = 0xFF
            return
        tx = ctypes.create_string_buffer(bytes(write_buf), len(write_buf))
        rx = ctypes.create_string_buffer(len(write_buf))
        xfer = struct.pack("QQIIHBBBBBB", ctypes.addressof(tx), ctypes.addressof(rx), len(write_buf),
                           self.baudrate, 0, self.bits, 0, 0, 0, 0, 0)
        fcntl.ioctl(self._fd, 0x40206B00, xfer)
        read_buf[:] = rx.raw[: len(read_buf)]

    def write(self, buf):
        self.write_readinto(buf, bytearray(len(buf)))

    def read(self, nbytes, write=0x00):
        out = bytearray(nbytes)
        self.write_readinto(bytes([write]) * nbytes, out)
        return bytes(out)


def freq():
    return 1000000000


def unique_id():
    try:
        with open("/proc/device-tree/serial-number", "rb") as handle:
            return handle.read().strip(b"\0")
    except OSError:
        return b"sim"


def reset():
    raise SystemExit(0)
