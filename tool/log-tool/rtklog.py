#!/usr/bin/env python3
"""Decode Realtek RTK log frames from a raw UART capture.

usage: rtklog.py <raw-capture.bin> <app.trace>

RTL87x3G (BB2Ultra) frames are delimited by 0x7e and start with a length byte:

    7e <len> <payload: len-2 bytes> 20 <19-byte timestamp> 7e

The payload starts with a 3-byte sequence number, flags, module/level info,
the subtype and a 4-byte tick.  Only the subtypes needed for application
logs are decoded here:

    0x10 FORMAT  format string address (4 bytes) + 4-byte arguments
    0x11 DIRECT  plain text
    0x01 STRING  string table record, id in payload[2], text from payload[6]

Format strings come from the app trace table of the same build
(applications/bin/app.trace or firmware/app.trace).  String arguments carry a
0xDA magic and an id into the STRING records, which may appear before or
after the log frame that references them.
"""

import struct
import sys

DEFAULT_TRACE_BASE = 0xE0640000
TS_LEN = 19  # "MM-DD#HH:MM:SS.mmm("
STR = {}


def load_trace(path):
    with open(path, "rb") as f:
        return f.read()


def trace_base(trace):
    if trace[:8] == b"TRACEADR":
        return int.from_bytes(trace[10:14], "little") << 16
    return DEFAULT_TRACE_BASE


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


def iter_frames(buf):
    """Yield frame payloads, using the length byte so 0x7e in data is safe."""
    n = len(buf)
    pos = buf.find(b"\x7e")
    while 0 <= pos and pos + 2 < n:
        ln = buf[pos + 1]
        if ln >= 6:
            end = pos + ln  # 0x7e + len + payload
            if (end + 1 + TS_LEN < n and buf[end] == 0x20
                    and buf[end + 1 + TS_LEN] == 0x7e):
                yield buf[pos + 2:end]
                pos = end + 1 + TS_LEN
                continue
            if end < n and buf[end] == 0x7e:
                yield buf[pos + 2:end]
                pos = end
                continue
        pos = buf.find(b"\x7e", pos + 1)


def decode(buf, trace):
    frames = list(iter_frames(buf))

    # Collect the string table first: records can be interleaved freely with
    # the log frames that reference them.
    for p in frames:
        if len(p) > 6 and p[4] == 0x01 and p[5] == 0x01:
            STR[p[2]] = p[6:].decode("utf-8", "replace")

    base = trace_base(trace)
    lines = []
    for p in frames:
        if len(p) < 6:
            continue
        if p[5] == 0x10 and len(p) >= 14:
            addr = struct.unpack("<I", p[10:14])[0]
            off = addr - base
            if 0 <= off < len(trace):
                fmt = cstr(trace, off)
                args = [struct.unpack("<I", p[k:k + 4])[0]
                        for k in range(14, 14 + (len(p) - 14) // 4 * 4, 4)]
                lines.append(fmt_value(fmt, args))
        elif p[5] == 0x11 and len(p) > 10:
            lines.append(p[10:].decode("utf-8", "replace"))
    return lines


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__.strip())
    buf = open(sys.argv[1], "rb").read()
    trace = load_trace(sys.argv[2])
    for line in decode(buf, trace):
        print(line)
