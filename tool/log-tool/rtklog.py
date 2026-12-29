#!/usr/bin/env python3
"""Decode Realtek RTK log captures (RTL87x3G / BB2U and Bee2 / RTL8762D).

Usage:
    rtklog.py <capture> [--trace-dir DIR] [-f config.json] [-o out.log]
    rtklog.py -p /dev/ttyUSB1 [-b 2000000] -f config.json [-o out.log] [--bin cap.bin]
    rtklog.py <capture> applications/bin/app.trace      (app level only)

<capture> is either a raw serial capture ("cat /dev/ttyUSB1", no timestamps) or
a .bin written by ConsoleDebugAnalyzer / DebugAnalyzer (with host timestamps).

Trace files are the TRACEADR-headed *.trace files produced by the SDK build
(applications/bin/app.trace, ROM.trace, upperstack.trace, boot_patch0.trace,
DSP_*.trace) plus the index headers LOG1.h / patch_log.h / stack_patch_log.h.

For Bee2 / RTL8762D the trace files are flat string blobs loaded into fixed
address windows (ROM 0x000000, Platform 0x0A0000, Upperstack 0x140000,
App 0x800000, Patch 0xC00000); the index headers there are LOG1.h / Patch.h /
Stack_patch.h.

Pure Python 3 (stdlib only), no third-party dependencies.
"""

import argparse
import datetime
import json
import os
import re
import struct
import sys
import time

# --------------------------------------------------------------------------
# module names (MODULE_ID of RTL87x3G, see SDK trace.h)
# --------------------------------------------------------------------------
MODULE_NAMES = {
    0: "PATCH", 1: "OS", 2: "OSIF", 3: "BOOT", 4: "PM", 5: "AES", 6: "FS",
    7: "DEBUG", 8: "PHY", 9: "DVFS", 12: "DM", 13: "BTM", 14: "AUDIO",
    15: "REMOTE", 17: "ENGAGE", 18: "SYS", 22: "UART", 23: "EFLASH",
    24: "CODEC", 25: "DIPC", 26: "MMI", 27: "USB", 28: "SDIO", 29: "CHARGER",
    30: "DSP", 31: "CONSOLE", 32: "CTC", 33: "IO", 34: "SHM", 35: "LOADER",
    36: "TEST", 48: "APP", 49: "DFU", 50: "RFCOMM", 51: "PROFILE",
    52: "PROTOCOL", 53: "GAP", 54: "BTE", 55: "BTIF", 56: "GATT", 57: "SMP",
    58: "SDP", 59: "L2CAP", 60: "HCI", 61: "SNOOP", 62: "UPPER", 63: "LOWER",
}

# subtype of the log frame (trace.h: T_LOG_SUBTYPE)
SUBTYPE_BDADDR = 0x00
SUBTYPE_STRING = 0x01
SUBTYPE_BINARY = 0x02
SUBTYPE_DOUBLE = 0x03
SUBTYPE_UINT64 = 0x04
SUBTYPE_FORMAT = 0x10
SUBTYPE_DIRECT = 0x11
SUBTYPE_TEXT = 0x12
SUBTYPE_DOWN_SNOOP = 0x15
SUBTYPE_UP_SNOOP = 0x16
SUBTYPE_LOWERSTACK = 0x17
SUBTYPE_INDEX = 0x18
SUBTYPE_STACK_INDEX = 0x19

# Bee2 / RTL8762D (SBee2) subtypes (8762D SDK trace.h, T_LOG_SUBTYPE)
BEE2_SUBTYPE_DIRECT = 0x00
BEE2_SUBTYPE_FORMAT = 0x10
BEE2_SUBTYPE_DOWN_MESSAGE = 0x11
BEE2_SUBTYPE_UP_MESSAGE = 0x12
BEE2_SUBTYPE_DOWN_SNOOP = 0x20
BEE2_SUBTYPE_UP_SNOOP = 0x28
BEE2_SUBTYPE_BDADDR = 0x30
BEE2_SUBTYPE_STRING = 0x40
BEE2_SUBTYPE_BINARY = 0x50
BEE2_SUBTYPE_INDEX = 0x60
BEE2_SUBTYPE_STACK_INDEX = 0x61
BEE2_SUBTYPE_DOUBLE = 0x80
BEE2_LOWERSTACK_TYPE = 0xF9
BEE2_KNOWN_SUBTYPES = frozenset((
    0x00, 0x10, 0x11, 0x12, 0x20, 0x24, 0x28, 0x2C,
    0x30, 0x40, 0x50, 0x60, 0x61, 0x70, 0x80,
))

# Bee2 trace files are loaded into these 64KB-aligned address windows
# (DebugAnalyzer FormatStringV2 / s_dictTraceRange).
FLAT_TRACE_BASES = {
    'romtracefile': 0x000000,
    'platformtracefile': 0x0A0000,
    'upperstacktracefile': 0x140000,
    'apptracefile': 0x800000,
    'patchtracefile': 0xC00000,
    'patchextensiontracefile': 0xC00000,
    'dspaudiotracefile': 0x1000000,
    'dspvoicetracefile': 0x1010000,
    'dsppatchtracefile': 0x1020000,
    'dspapptracefile': 0x1028000,
}
DEFAULT_FLAT_BASE = 0x800000  # App trace

# magic byte of "special" parameters (the value in a %s / %b / %llx slot)
MAGIC_STRING = 0xDA
MAGIC_BINARY = 0xCD
MAGIC_UINT64 = 0xDE
MAGIC_BDADDR = 0xBD
MAGIC_DOUBLE = 0xDF

TS_LEN = 19  # "MM-DD#HH:MM:SS.mmm("

FMT_RE = re.compile(r'%([-+ #0]*)(\d*)(?:\.(\d+))?(ll|l|h)?([diuxXoscp%bf])')
HASH_DEFINE = re.compile(
    r'^\s*#define\s+(\w+)\s+(0[xX][0-9a-fA-F]+|\d+)\s*//\s*"(.*)"\s*$')


class TraceFile:
    """One TRACEADR-headed trace file: format strings addressed by SDK address."""

    def __init__(self, path):
        with open(path, 'rb') as f:
            self.data = f.read()
        if self.data[:8] != b'TRACEADR' or len(self.data) < 16:
            raise ValueError('not a TRACEADR trace file: %s' % path)
        self.start, self.end = struct.unpack('<II', self.data[8:16])
        self.path = path

    def lookup(self, addr):
        if self.start <= addr < self.end:
            off = addr - self.start
            if 0 <= off < len(self.data):
                end = self.data.find(b'\0', off)
                if end < 0:
                    end = len(self.data)
                return self.data[off:end].decode('latin1')
        return None


class FlatTrace:
    """Bee2 / 8762D trace table: a plain blob of NUL-terminated strings.

    The blob is addressed by a 24-bit virtual address: the high byte selects
    the trace file window (ROM / Platform / Upperstack / App / Patch) and the
    low 16 bits are the byte offset inside it.
    """

    def __init__(self, path, base=DEFAULT_FLAT_BASE):
        with open(path, 'rb') as f:
            self.data = f.read()
        self.path = path
        self.base = base
        self.start = base
        self.end = base + len(self.data)

    def lookup(self, addr):
        off = addr - self.base
        if 0 <= off < len(self.data):
            end = self.data.find(b'\0', off)
            if end < 0:
                end = len(self.data)
            return self.data[off:end].decode('latin1')
        return None


def guess_flat_base(path):
    """Pick a Bee2 trace window from the conventional file name."""
    low = os.path.basename(path).lower()
    if 'rom' in low:
        return 0x000000
    if 'platform' in low:
        return 0x0A0000
    if 'upper' in low:
        return 0x140000
    if 'patch' in low:
        return 0xC00000
    if 'dsp' in low or 'adsp' in low:
        return 0x1028000
    return DEFAULT_FLAT_BASE


class StringTable:
    """Index-based format table parsed from LOG1.h / patch_log.h / stack_patch_log.h."""

    def __init__(self, path=None):
        self.table = {}
        if path:
            self.load(path)

    def load(self, path):
        with open(path, 'rb') as f:
            text = f.read().decode('utf-8', 'replace')
        for line in text.splitlines():
            m = HASH_DEFINE.match(line)
            if m:
                self.table[int(m.group(2), 0)] = (m.group(3)
                                                  .replace('\\"', '"')
                                                  .replace('\\\\', '\\'))
        return self

    def get(self, idx):
        return self.table.get(idx)


def parse_index_header(paths):
    """Parse a set of .h index files, return StringTable."""
    t = StringTable()
    for p in paths:
        if p and os.path.exists(p):
            t.load(p)
    return t


def load_trace_file(path, base=None):
    """Load a TRACEADR trace (RTL87x3G) or a flat Bee2 (8762D) trace blob."""
    with open(path, 'rb') as f:
        head = f.read(8)
    if head == b'TRACEADR':
        return TraceFile(path)
    if base is None:
        base = guess_flat_base(path)
    return FlatTrace(path, base)


def load_trace_dir_from_config(cfg_path):
    """Return [(path, flat_base_or_None)] for the configured trace files."""
    with open(cfg_path, 'r', encoding='utf-8') as f:
        cfg = json.load(f)
    fmt = cfg.get('fmtStrFiles', {}) or {}
    out = []
    seen = set()
    for k, p in fmt.items():
        if not p or p in seen or not os.path.exists(p):
            continue
        seen.add(p)
        out.append((p, FLAT_TRACE_BASES.get(k.lower())))
    return out


def discover_traces(search_dirs):
    """Find *.trace / index headers in the given directories (recursive)."""
    trace_paths = []
    index_paths = []
    for d in search_dirs:
        if not d or not os.path.isdir(d):
            continue
        for root, _dirs, files in os.walk(d):
            for fn in files:
                full = os.path.join(root, fn)
                low = fn.lower()
                if low.endswith('.trace'):
                    trace_paths.append(full)
                elif low in ('log1.h', 'patch_log.h', 'stack_patch_log.h',
                             'patch.h', 'stack_patch.h'):
                    index_paths.append(full)
    return trace_paths, index_paths


TS_RE = re.compile(r'^\d\d-\d\d#\d\d:\d\d:\d\d\.\d\d\d\($')


def parse_frames(buf):
    """Split a capture into frames.

    Frame on the wire:  7e <len> <payload: len-2> 7e
    A capture saved by ConsoleDebugAnalyzer/DebugAnalyzer carries a host
    timestamp before the closing 7e:   ... payload 0x20 <19 bytes> 7e
    """
    frames = []
    n = len(buf)
    pos = buf.find(b'\x7e')
    while 0 <= pos and pos + 2 < n:
        ln = buf[pos + 1]
        if ln >= 6 and pos + ln <= n:
            end = pos + ln  # 7e + len + payload
            if end + 1 + TS_LEN <= n and buf[end] == 0x20:
                try:
                    ts = buf[end + 1:end + 1 + TS_LEN].decode('ascii')
                except UnicodeDecodeError:
                    ts = ''
                if TS_RE.match(ts):
                    frames.append((buf[pos + 2:end], ts[:-1]))
                    pos = buf.find(b'\x7e', end + 1 + TS_LEN)
                    continue
            if end < n and buf[end] == 0x7e:
                frames.append((buf[pos + 2:end], None))
                pos = end
                continue
        pos = buf.find(b'\x7e', pos + 1)
    return frames


class Decoder:
    def __init__(self, traces, log1=None, patch=None, stack_patch=None):
        self.traces = traces
        self.log1 = log1 or StringTable()
        self.patch = patch or StringTable()
        self.stack_patch = stack_patch or StringTable()
        self.strings = {}
        self.binaries = {}
        self.uint64s = {}
        self.doubles = {}
        self.bdaddrs = {}
        # Bee2 special parameters are delivered as their own frames and then
        # consumed in order by the next FORMAT / INDEX frame.
        self.bee2_q = {'string': [], 'binary': [], 'bdaddr': [],
                       'double': [], 'uint64': []}

    # -- trace lookup ----------------------------------------------------
    def query_fmt(self, addr):
        for t in self.traces:
            s = t.lookup(addr)
            if s is not None:
                return s
        return None

    def _qpop(self, kind):
        q = self.bee2_q.get(kind)
        if q:
            return q.pop(0)
        return None

    # -- value formatting ------------------------------------------------
    def _fmt_arg(self, conv, flags, width, prec, v, _lm=None, bee2=False):
        if conv == 's':
            magic = (v >> 24) & 0xFF
            if bee2:
                if magic == MAGIC_BDADDR:
                    raw = self._qpop('bdaddr')
                    if raw is None:
                        return '!!ERROR!!'
                    return '::'.join('%02X' % b for b in reversed(raw))
                if magic == MAGIC_STRING:
                    s = self._qpop('string')
                    return s if s is not None else '!!ERROR!!'
                return '!!ERROR!!'
            if magic == MAGIC_BDADDR:
                return self._bdaddr(v & 0xFF)
            if magic == MAGIC_STRING:
                s = self.strings.get(v & 0xFF)
                return s if s is not None else '!!ERROR!!'
            # plain pointer value
            return self.strings.get(v & 0xFF, '!!ERROR!!')
        if conv == 'b':
            if bee2:
                raw = self._qpop('binary')
                if raw is None:
                    return '!!ERROR!!'
                return ' '.join('%02X' % b for b in raw)
            return self._binary(v)
        if conv == 'p':
            return '0x%08x' % v
        if conv == 'c':
            return chr(v & 0xFF)
        # length modifier ll -> 64-bit special parameter
        if bee2 and v >> 24 == MAGIC_UINT64:
            val = self._qpop('uint64')
            if val is None:
                val = 0
        elif bee2 and v >> 24 == MAGIC_DOUBLE:
            val = self._qpop('double')
            if val is None:
                val = 0.0
        elif v >> 24 == MAGIC_UINT64:
            val = self.uint64s.get(v & 0xFF, 0)
        elif v >> 24 == MAGIC_DOUBLE:
            val = self.doubles.get(v & 0xFF, 0.0)
        else:
            val = v
        if conv in ('d', 'i'):
            if isinstance(val, float):
                val = int(val)
            if val >= 0x80000000 and val <= 0xFFFFFFFF:
                val -= 0x100000000
            spec = '%' + flags + width + ('.%s' % prec if prec else '') + 'd'
            return spec % val
        if conv in ('u', 'x', 'X', 'o'):
            if conv == 'x' and _lm == 'll':
                conv = 'X'  # 64-bit hex in the official tool is upper case
            return ('%' + flags + width + ('.%s' % prec if prec else '')
                    + conv) % val
        if conv in ('f', 'e', 'g'):
            return ('%' + flags + width + ('.%s' % prec if prec else '')
                    + conv) % float(val)
        return str(v)

    def _bdaddr(self, idx):
        raw = self.bdaddrs.get(idx)
        if raw is None:
            return '!!ERROR!!'
        return '::'.join('%02X' % b for b in reversed(raw))

    def _binary(self, v):
        raw = self.binaries.get(v & 0xFF)
        if raw is None:
            return '!!ERROR!!'
        return ' '.join('%02X' % b for b in raw)

    def format_message(self, fmt, args, bee2=False):
        if not bee2 and not args and '%' in fmt:
            # official decoder prints the format string verbatim when the
            # frame carries no parameters at all
            return fmt
        out = []
        ai = 0
        pos = 0
        for m in FMT_RE.finditer(fmt):
            out.append(fmt[pos:m.start()])
            pos = m.end()
            flags, width, prec, _lm, conv = m.groups()
            if conv == '%':
                out.append('%')
                continue
            if ai >= len(args):
                if bee2:
                    out.append('!!ERROR!!')
                    continue
                # RTL87x3G: official decoder drops a conversion without argument
                continue
            v = args[ai]
            ai += 1
            out.append(self._fmt_arg(conv, flags, width, prec, v, _lm,
                                     bee2=bee2))
        out.append(fmt[pos:])
        return ''.join(out)

    # -- special parameter frames ---------------------------------------
    def _store_special(self, p):
        st = p[5]
        pid = p[2]
        if st == SUBTYPE_STRING:
            s = p[6:]
            nul = s.find(b'\0')
            if nul >= 0:
                s = s[:nul]
            self.strings[pid] = s.decode('utf-8', 'replace')
        elif st == SUBTYPE_BINARY:
            self.binaries[pid] = p[6:]
        elif st == SUBTYPE_UINT64 and len(p) >= 14:
            self.uint64s[pid] = int.from_bytes(p[6:14], 'little')
        elif st == SUBTYPE_DOUBLE and len(p) >= 14:
            self.doubles[pid] = struct.unpack('<d', p[6:14])[0]
        elif st == SUBTYPE_BDADDR and len(p) >= 12:
            self.bdaddrs[pid] = p[6:12]

    # -- frame decode ----------------------------------------------------
    def decode(self, frames):
        """Yield (timestamp, seq, internal_time, message) tuples."""
        # RTL87x3G payload byte [4] is the log version (1); Bee2 (RTL8762D)
        # payload byte [4] is the log type (0x21 = RTL8762D).
        probe = next((p for p, _ in frames if len(p) >= 6), None)
        if probe is not None and probe[4] != 1:
            for item in self.decode_bee2(frames):
                yield item
            return

        # Collect special parameters first: string/binary/uint64/bdaddr
        # records may be interleaved anywhere relative to log frames.
        for p, _ts in frames:
            if len(p) > 6 and p[5] in (SUBTYPE_STRING, SUBTYPE_BINARY,
                                       SUBTYPE_UINT64, SUBTYPE_DOUBLE,
                                       SUBTYPE_BDADDR):
                self._store_special(p)

        for p, ts in frames:
            if len(p) < 10:
                continue
            st = p[5]
            seq = p[0]
            tick = struct.unpack('<I', p[6:10])[0]
            itm = '%d.%03d' % (tick // 1000, tick % 1000)

            if st == SUBTYPE_FORMAT and len(p) >= 14:
                addr = struct.unpack('<I', p[10:14])[0]
                fmt = self.query_fmt(addr)
                if fmt is None:
                    continue
                argc = p[3]
                args = [struct.unpack('<I', p[k:k + 4])[0]
                        for k in range(14, 14 + 4 * argc, 4)
                        if k + 4 <= len(p)]
                msg = self.format_message(fmt, args)
                tag = MODULE_NAMES.get(p[2], 'UNKNOWN')
                yield ts, seq, itm, '[%s] %s' % (tag, msg)

            elif st == SUBTYPE_DIRECT:
                yield ts, seq, itm, p[10:].decode('utf-8', 'replace')

            elif st == SUBTYPE_LOWERSTACK and len(p) >= 14:
                idx = struct.unpack('<H', p[2:4])[0]
                argc = p[10]
                lr = p[11] | (p[12] << 8) | (p[13] << 16)
                fmt = self.log1.get(idx)
                if fmt is None:
                    continue
                args = [struct.unpack('<I', p[k:k + 4])[0]
                        for k in range(14, 14 + 4 * argc, 4)
                        if k + 4 <= len(p)]
                yield (ts, seq, itm,
                       '[MODULE_LOWERSTACK] LR[0x%06X]%s'
                       % (lr, self.format_message(fmt, args)))

            elif st == SUBTYPE_INDEX and len(p) >= 14:
                idx = struct.unpack('<I', p[10:14])[0]
                fmt = self.patch.get(idx)
                if fmt is None:
                    continue
                argc = p[3]
                args = [struct.unpack('<I', p[k:k + 4])[0]
                        for k in range(14, 14 + 4 * argc, 4)
                        if k + 4 <= len(p)]
                yield (ts, seq, itm,
                       '[PATCH] %s' % self.format_message(fmt, args))

            elif st == SUBTYPE_STACK_INDEX and len(p) >= 14:
                idx = struct.unpack('<I', p[10:14])[0]
                fmt = self.stack_patch.get(idx)
                if fmt is None:
                    continue
                argc = p[3]
                args = [struct.unpack('<I', p[k:k + 4])[0]
                        for k in range(14, 14 + 4 * argc, 4)
                        if k + 4 <= len(p)]
                yield (ts, seq, itm,
                       '[PATCH] %s' % self.format_message(fmt, args))


    def decode_bee2(self, frames):
        """Decode Bee2 / RTL8762D (SBee2) log frames.

        Bee2 payload:  seq(1) checkSum(1) tick16(2) type(1) subtype(1) body
          subtype 0x00 DIRECT      body = text
          subtype 0x10 FORMAT      body = module(1) addr(3) argc(1) args
          subtype 0x60 INDEX       body = module(1) level(1) msgIndex1(2)
                                           msgIndex2(1) paraNum(1) args
          subtype 0x61 STACK_INDEX same as INDEX, Stack_patch.h table
          subtype 0x40 STRING / 0x30 BDADDR / 0x50 BINARY / 0x80 DOUBLE
                                   queued special parameters
          type 0xF9 LOWERSTACK     body = msgIndex(2) fileNum(1) lineNum(2)
                                           paraNum(1) args    (LOG1.h table)

        FORMAT addresses are 24-bit: the high byte selects the trace file
        window (ROM 0x00 / Platform 0x0A / Upperstack 0x14 / App 0x80 /
        Patch 0xC0) and the low 16 bits are the byte offset inside it.
        """
        for p, ts in frames:
            if len(p) < 6:
                continue
            seq = p[0]
            tick = p[2] | (p[3] << 8)
            itm = '%d' % tick
            typ = p[4]
            st = p[5]

            if typ == BEE2_LOWERSTACK_TYPE and len(p) >= 12:
                idx = p[6] | (p[7] << 8)
                file_num = p[8]
                line_num = p[9] | (p[10] << 8)
                argc = p[11]
                fmt = self.log1.get(idx)
                if fmt is None:
                    continue
                args = [struct.unpack('<I', p[k:k + 4])[0]
                        for k in range(12, 12 + 4 * argc, 4)
                        if k + 4 <= len(p)]
                msg = self.format_message(fmt, args, bee2=True)
                yield (ts, seq, itm,
                       '[MODULE_LOWERSTACK] File[%03d], Line[%04d] %s'
                       % (file_num, line_num, msg))

            elif st == BEE2_SUBTYPE_DIRECT:
                text = p[6:].split(b'\0')[0].decode('utf-8', 'replace')
                yield ts, seq, itm, text

            elif st == BEE2_SUBTYPE_STRING:
                self.bee2_q['string'].append(
                    p[6:].split(b'\0')[0].decode('utf-8', 'replace'))

            elif st == BEE2_SUBTYPE_BDADDR and len(p) >= 12:
                self.bee2_q['bdaddr'].append(p[6:12])

            elif st == BEE2_SUBTYPE_BINARY:
                self.bee2_q['binary'].append(p[6:])

            elif st == BEE2_SUBTYPE_DOUBLE and len(p) >= 14:
                self.bee2_q['double'].append(struct.unpack('<d', p[6:14])[0])

            elif st == BEE2_SUBTYPE_FORMAT and len(p) >= 11:
                module = p[6]
                addr = p[7] | (p[8] << 8) | (p[9] << 16)
                fmt = self.query_fmt(addr)
                if fmt is None:
                    continue
                argc = p[10]
                args = [struct.unpack('<I', p[k:k + 4])[0]
                        for k in range(11, 11 + 4 * argc, 4)
                        if k + 4 <= len(p)]
                msg = self.format_message(fmt, args, bee2=True)
                tag = MODULE_NAMES.get(module, 'UNKNOWN')
                yield ts, seq, itm, '[%s] %s' % (tag, msg)

            elif st in (BEE2_SUBTYPE_INDEX,
                        BEE2_SUBTYPE_STACK_INDEX) and len(p) >= 12:
                # LogHeaderIndex: module(1) level(1) msgIndex1(2)
                #                 msgIndex2(1) paraNum(1) args...
                module = p[6]
                idx = p[8] | (p[9] << 8) | (p[10] << 16)
                argc = p[11]
                if st == BEE2_SUBTYPE_INDEX:
                    table, name = self.patch, 'Patch'
                else:
                    table, name = self.stack_patch, 'Stack Patch'
                fmt = table.get(idx)
                if fmt is None:
                    msg = ("!!!ERROR!!!! String index[%d] doesn't exist "
                           "in %s index file." % (idx, name))
                else:
                    args = [struct.unpack('<I', p[k:k + 4])[0]
                            for k in range(12, 12 + 4 * argc, 4)
                            if k + 4 <= len(p)]
                    msg = self.format_message(fmt, args, bee2=True)
                tag = MODULE_NAMES.get(module, 'UNKNOWN')
                yield ts, seq, itm, '[%s] %s' % (tag, msg)

            elif st not in BEE2_KNOWN_SUBTYPES:
                # official DebugAnalyzer: "Invalid subType: <xx>"
                tag = MODULE_NAMES.get(p[6], 'UNKNOWN')
                yield ts, seq, itm, '[%s] Invalid subType: %02x' % (tag, st)

    # -- HCI snoop (for .cfa / btsnoop output) ----------------------------
    @staticmethod
    def _is_bee2(frames):
        probe = next((p for p, _ in frames if len(p) >= 6), None)
        return probe is not None and probe[4] != 1

    def extract_snoop(self, frames):
        """Return [(ts_string, flags, hci_bytes)] for the snoop frames.

        flags: 0x02 = host -> controller (command/data), 0x03 = controller -> host.
        RTL87x3G: subtype 0x15 (down) / 0x16 (up), data after tick(4).
        Bee2:     subtype 0x24 (down) / 0x2c (up) (also 0x20 / 0x28),
                  body = module(0x3d) len(1) flags(1) hci bytes.
        """
        bee2 = self._is_bee2(frames)
        out = []
        for p, ts in frames:
            if len(p) < 12:
                continue
            st = p[5]
            if not bee2:
                if st == 0x15:
                    out.append((ts, 0x02, p[10:]))
                elif st == 0x16:
                    out.append((ts, 0x03, p[10:]))
            else:
                if st in (0x20, 0x24):
                    out.append((ts, 0x02, p[9:]))
                elif st in (0x28, 0x2c):
                    out.append((ts, 0x03, p[9:]))
        return out


_TS_RE = re.compile(r'^(\d\d)-(\d\d)#(\d\d):(\d\d):(\d\d)\.(\d{3})$')


def btsnoop_timestamp(ts_str, year):
    """Convert "MM-DD#HH:MM:SS.mmm" to btsnoop microseconds since year 0."""
    m = _TS_RE.match(ts_str or '')
    if not m:
        return 0
    mo, da, hh, mi, ss, ms = (int(x) for x in m.groups())
    try:
        d = datetime.date(year, mo, da)
    except ValueError:
        return 0
    days = d.toordinal() + 365          # 0000-01-01 is day 0 (year 0 is leap)
    return ((days * 86400 + hh * 3600 + mi * 60 + ss) * 1000000
            + ms * 1000)


def write_cfa(path, snoop_records, year):
    """Write a btsnoop (HCI UART, H4) .cfa file from extract_snoop() output."""
    with open(path, 'wb') as f:
        f.write(b'btsnoop\0')
        f.write(struct.pack('>II', 1, 1002))   # version 1, HCI UART (H4)
        for ts_str, flags, data in snoop_records:
            us = btsnoop_timestamp(ts_str, year)
            f.write(struct.pack('>IIIIq', len(data), len(data), flags, 0, us))
            f.write(data)


class LiveParser:
    """Incremental 0x7e-framed parser for a live serial stream (no timestamps)."""

    def __init__(self):
        self.buf = bytearray()

    def feed(self, data):
        self.buf.extend(data)
        frames = []
        b = self.buf
        n = len(b)
        pos = b.find(b'\x7e')
        while 0 <= pos and pos + 2 < n:
            ln = b[pos + 1]
            if ln < 4:
                pos = b.find(b'\x7e', pos + 1)
                continue
            end = pos + ln
            if end >= n:
                break                      # wait for more bytes
            if b[end] == 0x7e:
                frames.append(bytes(b[pos + 2:end]))
                pos = end
                continue
            pos = b.find(b'\x7e', pos + 1)
        if pos < 0:
            b.clear()
        elif pos > 0:
            del b[:pos]
        return frames


def format_line(n, ts, seq, itm, msg):
    if itm.isdigit():
        return '%07d  %s  %03d %5d %s' % (n, ts if ts else '-', seq,
                                          int(itm), msg)
    return '%07d  %s  %03d  %s  %s' % (n, ts if ts else '-', seq, itm, msg)


def run_live(dec, args):
    """Decode a serial port in real time (needs pyserial)."""
    try:
        import serial
    except ImportError:
        sys.exit('live mode needs pyserial: pip install pyserial')

    ser = serial.Serial(args.port, args.baud, timeout=0.2)
    framer = LiveParser()
    logf = open(args.output, 'w', encoding='utf-8') if args.output else None
    binf = open(args.bin, 'wb') if args.bin else None
    cfaf = None
    if args.cfa:
        cfaf = open(args.cfa, 'wb')
        cfaf.write(b'btsnoop\0')
        cfaf.write(struct.pack('>II', 1, 1002))
    year = datetime.date.today().year
    n = 0
    first = True
    t0 = time.time()
    try:
        while True:
            if args.seconds and time.time() - t0 >= args.seconds:
                break
            chunk = ser.read(4096)
            if not chunk:
                continue
            now = datetime.datetime.now()
            ts19 = '%s.%03d(' % (now.strftime('%m-%d#%H:%M:%S'),
                                 now.microsecond // 1000)
            ts = ts19[:-1]
            for payload in framer.feed(chunk):
                if binf is not None:
                    if first:
                        binf.write(b'\x7e')
                        first = False
                    binf.write(bytes([len(payload) + 2]) + payload
                               + b' ' + ts19.encode() + b'\x7e')
                for item in dec.decode([(payload, ts)]):
                    n += 1
                    line = format_line(n, *item)
                    if not args.quiet:
                        print(line, flush=True)
                    if logf:
                        logf.write(line + '\n')
                        logf.flush()
                if cfaf is not None:
                    for tss, flags, data in dec.extract_snoop([(payload, ts)]):
                        us = btsnoop_timestamp(tss, year)
                        cfaf.write(struct.pack('>IIIIq', len(data), len(data),
                                               flags, 0, us) + data)
                        cfaf.flush()
    except KeyboardInterrupt:
        pass
    finally:
        ser.close()
        for f in (logf, binf, cfaf):
            if f:
                f.close()


def main(argv=None):
    ap = argparse.ArgumentParser(
        description='Decode RTL87x3G (BB2U) / Bee2 (RTL8762D) RTK log captures.')
    ap.add_argument('capture', nargs='?',
                    help='raw capture or DebugAnalyzer .bin')
    ap.add_argument('-p', '--port',
                    help='serial port for live decoding (e.g. /dev/ttyUSB1, COM3)')
    ap.add_argument('-b', '--baud', type=int, default=2000000,
                    help='serial baud rate for -p (default 2000000)')
    ap.add_argument('--bin',
                    help='(live) save the raw stream as a DebugAnalyzer .bin '
                         '(frames with host timestamps)')
    ap.add_argument('--seconds', type=float,
                    help='(live) stop after N seconds (default: until Ctrl+C)')
    ap.add_argument('-q', '--quiet', action='store_true',
                    help='(live) do not print decoded lines to stdout')
    ap.add_argument('app_trace', nargs='?',
                    help='app trace (platformTraceFile); optional')
    ap.add_argument('-f', '--config',
                    help='ConsoleDebugAnalyzer config.json (fmtStrFiles)')
    ap.add_argument('--trace-dir', action='append', default=[],
                    help='directory with *.trace / LOG1.h / Patch.h / Stack_patch.h (repeatable)')
    ap.add_argument('-o', '--output', help='write decoded log to file')
    ap.add_argument('--cfa',
                    help='write HCI snoop frames as a btsnoop .cfa file')
    args = ap.parse_args(argv)

    traces = []
    seen = set()

    def add_trace(p, base=None):
        try:
            t = load_trace_file(p, base)
        except Exception:
            return
        if t.path not in seen:
            seen.add(t.path)
            traces.append(t)

    if args.config:
        for p, base in load_trace_dir_from_config(args.config):
            add_trace(p, base)

    if args.app_trace and os.path.isfile(args.app_trace):
        add_trace(args.app_trace)

    search_dirs = list(args.trace_dir)
    if args.app_trace and os.path.isdir(args.app_trace):
        search_dirs.append(args.app_trace)
    for d in search_dirs:
        tp, ip = discover_traces([d])
        for p in tp:
            add_trace(p)

    # index headers: look next to the trace files and in the trace dirs
    idx_dirs = set()
    for t in traces:
        idx_dirs.add(os.path.dirname(t.path))
    idx_dirs.update(search_dirs)
    if args.app_trace and os.path.isdir(args.app_trace):
        idx_dirs.add(args.app_trace)

    log1_files, patch_files, stack_files = [], [], []
    index_targets = {
        'log1.h': log1_files,
        'patch_log.h': patch_files,
        'patch.h': patch_files,
        'stack_patch_log.h': stack_files,
        'stack_patch.h': stack_files,
    }
    for d in idx_dirs:
        try:
            entries = os.listdir(d)
        except OSError:
            continue
        for nm in entries:
            target = index_targets.get(nm.lower())
            if target is not None:
                target.append(os.path.join(d, nm))

    dec = Decoder(traces,
                  parse_index_header(log1_files),
                  parse_index_header(patch_files),
                  parse_index_header(stack_files))

    if args.port:
        run_live(dec, args)
        return

    if not args.capture:
        ap.error('a capture file or -p/--port is required')

    with open(args.capture, 'rb') as f:
        buf = f.read()

    out_lines = []
    for n, (ts, seq, itm, msg) in enumerate(dec.decode(parse_frames(buf)), 1):
        if itm.isdigit():
            out_lines.append('%07d  %s  %03d %5d %s'
                             % (n, ts if ts else '-', seq, int(itm), msg))
        else:
            out_lines.append('%07d  %s  %03d  %s  %s'
                             % (n, ts if ts else '-', seq, itm, msg))

    text = '\n'.join(out_lines) + ('\n' if out_lines else '')
    if args.output:
        with open(args.output, 'w', encoding='utf-8') as f:
            f.write(text)
    else:
        sys.stdout.write(text)

    if args.cfa:
        try:
            year = datetime.date.fromtimestamp(
                os.path.getmtime(args.capture)).year
        except OSError:
            year = datetime.date.today().year
        records = dec.extract_snoop(parse_frames(buf))
        write_cfa(args.cfa, records, year)


if __name__ == '__main__':
    main()
