"""MicroPython-style `utime` helpers for RTX Analyzer Python scripts."""

import time as _time

sleep = _time.sleep
time = _time.time


def sleep_ms(ms):
    _time.sleep(ms / 1000.0)


def sleep_us(us):
    _time.sleep(us / 1000000.0)


def ticks_ms():
    return int(_time.monotonic() * 1000) & 0x3FFFFFFF


def ticks_us():
    return int(_time.monotonic() * 1000000) & 0x3FFFFFFF


def ticks_add(ticks, delta):
    return (ticks + delta) & 0x3FFFFFFF


def ticks_diff(a, b):
    diff = (a - b) & 0x3FFFFFFF
    return diff - 0x40000000 if diff & 0x20000000 else diff
