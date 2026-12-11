"""Grain configuration record read by the camera on each capture.

One ASCII line, `zvgrain 1 mode N` plus a newline, where 1 is the format version and N the grain
mode (0 Off, 1 Weak Small, 2 Weak Large, 3 Strong Small, 4 Strong Large). The camera treats an
absent, oversized or malformed record as Off, and so does this reader.
"""
from pathlib import Path

VERSION = 1
MODES = range(5)
MAX_RECORD_BYTES = 64
PREFIX = f'zvgrain {VERSION} mode '.encode('ascii')


def format_record(mode: int) -> bytes:
    if mode not in MODES:
        raise ValueError(f'grain mode {mode} outside 0..4')
    return PREFIX + str(mode).encode('ascii') + b'\n'


def parse_record(data: bytes) -> int:
    if len(data) > MAX_RECORD_BYTES:
        return 0
    line = data.removesuffix(b'\n').removesuffix(b'\r')
    if not line.startswith(PREFIX):
        return 0
    digit = line[len(PREFIX):]
    return int(digit) if len(digit) == 1 and digit.isdigit() and int(digit) in MODES else 0


def write_record(path: Path, mode: int) -> None:
    Path(path).write_bytes(format_record(mode))


def read_record(path: Path) -> int:
    try:
        return parse_record(Path(path).read_bytes())
    except FileNotFoundError:
        return 0
