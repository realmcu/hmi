#!/usr/bin/env python3
"""Decode Realtek RTK log frames (0x7e + length) from a raw UART capture.

usage: rtklog.py <raw-capture.bin> <app.trace>

The format strings are resolved from the app trace table of the same build
(applications/bin/app.trace or firmware/app.trace).
"""

import struct
import sys

TRACE_BASE = 0xE0640000


def load_trace(path):
    with open(path, "rb") as f:
        return f.read()


def cstr(data, off):
    if off < 0 or off >= len(data):
        return None
    end = data.find(b"\0", off)
    if end < 0:
        end = len(data)
    return data[off:end].decode("latin1", "replace")


def args_s(v):
    if (v >> 24) == 0xDA:
        return STR.get(v & 0xFF, "<str%#x>" % (v & 0xFFFFFF))
    return "0x%x" % v


def fmt_value(fmt, args):
    out = []
    ai = 0
    i = 0
    while i < len(fmt):
        if fmt[i] == "%" and i + 1 < len(fmt):
            j = i + 1
            while j < len(fmt) and fmt[j] in "0123456789.-+#hl":
                j += 1
            spec = fmt[j] if j < len(fmt) else ""
            if spec == "%":
                out.append("%")
                i = j + 1
                continue
            if ai >= len(args):
                out.append(fmt[i:j + 1])
                i = j + 1
                continue
            v = args[ai]
            ai += 1
            if spec == "s":
                out.append(args_s(v))
            elif spec == "u":
                out.append(str(v))
            elif spec == "d":
                out.append(str(v if v < 0x80000000 else v - 0x100000000))
            elif spec in "xX":
                out.append(format(v, spec))
            else:
                out.append(hex(v))
            i = j + 1
        else:
            out.append(fmt[i])
            i += 1
    return "".join(out)


STR = {}


def decode(buf, trace):
    frames = []
    i = 0
    while i < len(buf) - 1:
        if buf[i] == 0x7E:
            ln = buf[i + 1]
            if 2 <= ln <= 255 and i + ln <= len(buf):
                frames.append(buf[i:i + ln])
                i += ln
                continue
        i += 1

    lines = []
    for f in frames:
        # string table record: 7e <len> .. id @4 .. 01 01 <text> 7e
        if len(f) > 8 and f[6] == 0x01 and f[7] == 0x01 and 0x20 <= f[8] < 0x7F:
            sid = f[8 - 4]
            s = f[8:]
            try:
                STR[sid] = s.decode("utf-8", "replace")
            except Exception:
                pass
            continue
        p = f.find(b"\x01\x10")
        if p >= 0 and p + 10 <= len(f):
            addr = struct.unpack("<I", f[p + 6:p + 10])[0]
            if TRACE_BASE <= addr < TRACE_BASE + len(trace):
                fmt = cstr(trace, addr - TRACE_BASE)
                rest = f[p + 10:]
                args = [struct.unpack("<I", rest[k:k + 4])[0]
                        for k in range(0, len(rest) // 4 * 4, 4)]
                lines.append(fmt_value(fmt, args))
            continue
        # direct text (subtype 0x11)
        q = f.find(b"\x01\x11")
        if q >= 0:
            txt = f[q + 6:].split(b"\x7e")[0]
            lines.append(txt.decode("utf-8", "replace"))
    return lines


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__.strip())
    buf = open(sys.argv[1], "rb").read()
    trace = load_trace(sys.argv[2])
    for line in decode(buf, trace):
        print(line)
