#!/usr/bin/env python3
"""RTL8762D wristband UART download + LOG capture.

COM9 (/dev/ttyACM0) carries the control lines and COM8 (/dev/ttyACM1) is the
UART download port.  The current fixture wires RTS -> chip LOG/P0_3 (pull low
to enter ISP) and TXD -> chip RESET (break = reset); the firmware retargets LOG
to its TX pin (P3_0) so COM8 RX receives the log too.  Other fixtures can use
--strap dtr / --reset-line rts.
pyserial rts=True / break_condition=True mean "asserted", a LOW pin.

Runs on the Windows host (COM8/COM9 + DebugAnalyzer.exe) and on Linux
(/dev/ttyACM* + ConsoleDebugAnalyzer.out); paths are picked by os.name.

Commands:
    log     start DebugAnalyzer on the LOG port, reset the chip, print the log
    flash   pull the download strap, reset into ISP, run mpcli on the UART port,
            then reset again and print the boot log
    probe   try every known strap mechanism and report which one reaches ISP
"""

import argparse
import glob
import json
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time

import serial


def say(msg):
    print(f"[wb] {msg}", flush=True)


def set_line(ser, attr, value, tries=4):
    """cdc_acm occasionally answers EPROTO on the first line-control ioctl."""
    for attempt in range(tries):
        try:
            setattr(ser, attr, value)
            return
        except OSError:
            if attempt == tries - 1:
                raise
            time.sleep(0.15)


def find_analyzer():
    here = os.path.dirname(os.path.abspath(__file__))
    prof = os.path.expanduser("~")
    if os.name == "nt":
        cands = (
            os.path.join(prof, ".wristband-log", "tool", "DebugAnalyzer.exe"),
            os.path.join(prof, ".wristband-log", "mpcli", "DebugAnalyzer.exe"),
        )
    else:
        cands = (
            os.path.join(here, "..", "log", "log-tool", "console", "ConsoleDebugAnalyzer.out"),
            os.path.join(here, "..", "..", "tools", "log", "log-tool", "console",
                         "ConsoleDebugAnalyzer.out"),
        )
    for path in cands:
        if os.path.isfile(path):
            return path
    return None


def find_mpcli():
    here = os.path.dirname(os.path.abspath(__file__))
    prof = os.path.expanduser("~")
    if os.name == "nt":
        cands = (
            os.path.join(prof, ".wristband-log", "mpcli", "mpcli.exe"),
            os.path.join(here, "mpcli.exe"),
        )
    else:
        cands = (
            os.path.join(here, "mpcli"),
            os.path.join(prof, ".wristband-log", "mpcli", "mpcli"),
        )
    for path in cands:
        if os.path.isfile(path):
            return path
    return None


class Strap:
    """Holds the download strap on the LOG/control port."""

    def __init__(self, port, baud, mode, reset_line="rts"):
        self.mode = mode
        self.reset_line = reset_line
        self.ser = serial.Serial(port, baud, timeout=0.05)
        set_line(self.ser, "dtr", False)
        set_line(self.ser, "rts", False)
        self._stop = threading.Event()
        self._writer = None
        if mode == "rts":
            set_line(self.ser, "rts", True)
        elif mode == "dtr":
            set_line(self.ser, "dtr", True)
        elif mode == "break":
            self.ser.break_condition = True
        elif mode == "tx0":
            self._writer = threading.Thread(target=self._spam_zero, daemon=True)
            self._writer.start()

    def _spam_zero(self):
        while not self._stop.is_set():
            try:
                self.ser.write(b"\x00" * 8)
            except serial.SerialException:
                return
            time.sleep(0.005)

    def reset(self, hold=0.1):
        if self.reset_line == "tx":
            self.ser.break_condition = True
            time.sleep(hold)
            self.ser.break_condition = False
        else:
            set_line(self.ser, "rts", True)
            time.sleep(hold)
            set_line(self.ser, "rts", False)

    def release(self):
        self._stop.set()
        if self._writer is not None:
            self._writer.join(1)
        try:
            self.ser.break_condition = False
            set_line(self.ser, "dtr", False)
        except (serial.SerialException, OSError):
            pass

    def close(self):
        self.release()
        self.ser.close()


def pulse_reset(port, baud, hold=0.1, reset_line="rts"):
    ser = serial.Serial(port, baud, timeout=0.05)
    try:
        set_line(ser, "dtr", False)
        set_line(ser, "rts", False)
        if reset_line == "tx":
            ser.break_condition = True
            time.sleep(hold)
            ser.break_condition = False
        else:
            set_line(ser, "rts", True)
            time.sleep(hold)
            set_line(ser, "rts", False)
    finally:
        ser.close()


def kill_analyzers():
    if os.name == "nt":
        subprocess.run(["taskkill", "/IM", "DebugAnalyzer.exe", "/F"],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    else:
        subprocess.run(["pkill", "-f", "ConsoleDebugAnalyzer.out"],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)


def capture_once_windows(port, baud, trace, outdir, duration, reset_port, reset_line="rts"):
    analyzer = find_analyzer()
    proc = subprocess.Popen(
        [analyzer, "-j0", "-fs", "-sp", port, "-br", str(baud),
         "-aa", trace, "-fp", outdir, "-sl", "true"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    try:
        time.sleep(5)
        if reset_port:
            pulse_reset(reset_port, baud, reset_line=reset_line)
            say(f"reset pulsed on {reset_port}")
        time.sleep(duration)
    finally:
        proc.kill()
        proc.wait()

    logs = sorted(glob.glob(os.path.join(outdir, "*.log")), key=os.path.getmtime)
    return logs[-1] if logs else None


def capture_once_linux(port, baud, trace, outdir, duration, reset_port, reset_line="rts"):
    analyzer = find_analyzer()
    cfg_path = os.path.join(outdir, "console-debug-analyzer.json")
    cfg = {
        "outputDir": outdir,
        "maxBinSize": 20,
        "fmtStrFiles": {
            "romTraceFile": "",
            "platformTraceFile": trace,
            "upperstackTraceFile": "",
            "appTraceFile": trace,
            "patchTraceFile": "",
            "dspAppTraceFile": "",
            "dspAudioTraceFile": "",
            "dspVoiceTraceFile": "",
        },
    }
    with open(cfg_path, "w") as handle:
        json.dump(cfg, handle, indent=2)

    env = dict(os.environ)
    env.pop("DISPLAY", None)
    proc = subprocess.Popen(
        [analyzer, "-p", port, "-b", str(baud), "-partNum", "RTL87X2D", "-f", cfg_path],
        cwd=os.path.dirname(analyzer),
        env=env,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    try:
        time.sleep(2)
        if reset_port:
            pulse_reset(reset_port, baud, reset_line=reset_line)
            say(f"reset pulsed on {reset_port}")
        time.sleep(duration)
    finally:
        proc.send_signal(signal.SIGINT)
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()

    logs = sorted(glob.glob(os.path.join(outdir, "*.log")), key=os.path.getmtime)
    return logs[-1] if logs else None


def capture_once(port, baud, trace, outdir, duration, reset_port, reset_line="rts"):
    os.makedirs(outdir, exist_ok=True)
    for old in glob.glob(os.path.join(outdir, "*.log")):
        os.remove(old)
    kill_analyzers()
    if os.name == "nt":
        return capture_once_windows(port, baud, trace, outdir, duration, reset_port, reset_line)
    return capture_once_linux(port, baud, trace, outdir, duration, reset_port, reset_line)


def capture_log(port, baud, trace, outdir, duration, reset_port, reset_line="rts", attempts=3):
    if find_analyzer() is None:
        raise SystemExit("log decoder not found (DebugAnalyzer.exe / ConsoleDebugAnalyzer.out)")
    path = None
    for attempt in range(1, attempts + 1):
        path = capture_once(port, baud, trace, outdir, duration, reset_port, reset_line)
        if path and sum(1 for _ in open(path, encoding="utf-8-sig", errors="replace")) > 2:
            return path
        say(f"attempt {attempt}: decoded log is empty, retrying")
        time.sleep(1)
    return path


def print_log(path):
    with open(path, encoding="utf-8-sig", errors="replace") as handle:
        text = handle.read()
    print(text)
    say(f"decoded log: {path}")


def run_mpcli(mpcli, uart_port, extra):
    cmd = [mpcli, "-c", uart_port] + extra
    say("mpcli: " + " ".join(cmd))
    proc = subprocess.run(cmd, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, timeout=180)
    out = proc.stdout.decode("utf-8", errors="replace")
    print(out)
    say(f"mpcli exit code: {proc.returncode}")
    return proc.returncode


def write_mptool_config(images):
    stage = os.path.join(tempfile.gettempdir(), "wristband_mp")
    bin_dir = os.path.join(stage, "bin")
    os.makedirs(bin_dir, exist_ok=True)
    files = []
    for idx, (image, address) in enumerate(images):
        name = os.path.basename(image)
        dst = os.path.join(bin_dir, name)
        if os.path.abspath(image).lower() != os.path.abspath(dst).lower():
            shutil.copyfile(image, dst)
        files.append({"id": idx, "address": address, "name": name,
                      "enable": "1"})
    cfg = {
        "mptoolconfig": {
            "port": "COM8",
            "baud": "1000000",
            "appimage": {
                "relativepath": "bin",
                "file": files,
            },
        }
    }
    path = os.path.join(stage, "mptoolconfig.json")
    with open(path, "w") as handle:
        json.dump(cfg, handle, indent=2)
    return path


def cmd_log(args):
    path = capture_log(args.log_port, args.baud, args.trace, args.out,
                       args.duration, args.reset_port, args.reset_line)
    if path:
        print_log(path)
    return 0 if path else 1


def cmd_flash(args):
    mpcli = find_mpcli()
    if mpcli is None:
        raise SystemExit("mpcli.exe not found under ~/.wristband-log/mpcli")

    json_path = args.json
    if json_path is None:
        if not args.image:
            raise SystemExit("flash needs --json or --image")
        images = [(args.image, args.address)]
        if args.model_image:
            images.append((args.model_image, args.model_address))
        json_path = write_mptool_config(images)

    strap = Strap(args.ctrl_port, args.baud, args.strap, args.reset_line)
    try:
        strap.reset(args.reset_hold)
        say(f"ISP entry: strap={args.strap}, reset {args.reset_hold * 1000:.0f} ms "
            f"on {args.ctrl_port}, settle {args.isp_delay * 1000:.0f} ms")
        time.sleep(args.isp_delay)
        rc = run_mpcli(mpcli, args.uart_port, ["-a", "-f", json_path])
    finally:
        strap.close()

    if rc != 0:
        say("download failed; chip released back to normal run")
        say("if the error is 'recv hci evt Fail!', the chip never entered ISP:")
        say("  check the LOG pull-low line, then retry with a different --strap")
        pulse_reset(args.reset_port, args.baud, reset_line=args.reset_line)
        return rc

    say("download ok, resetting into the new image")
    path = capture_log(args.log_port, args.baud, args.trace, args.out,
                       args.duration, args.reset_port, args.reset_line)
    if path:
        print_log(path)
    return 0 if path else 1


def cmd_probe(args):
    mpcli = find_mpcli()
    if mpcli is None:
        raise SystemExit("mpcli.exe not found under ~/.wristband-log/mpcli")
    for mode in ("rts", "dtr", "break", "tx0", "none"):
        say(f"probe strap={mode}, reset_line={args.reset_line} on {args.ctrl_port}")
        strap = Strap(args.ctrl_port, args.baud, mode, args.reset_line)
        try:
            strap.reset(args.reset_hold)
            time.sleep(args.isp_delay)
            rc = run_mpcli(mpcli, args.uart_port, ["-I"])
        finally:
            strap.close()
        pulse_reset(args.reset_port, args.baud, reset_line=args.reset_line)
        if rc == 0:
            say(f"strap={mode} reached ISP")
            return 0
        say(f"strap={mode} did not reach ISP (rc={rc})")
        time.sleep(1)
    say("no strap mechanism reached ISP")
    return 1


def main():
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except AttributeError:
        pass

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=["log", "flash", "probe"])
    parser.add_argument("--log-port", default="COM8")
    parser.add_argument("--ctrl-port", default=None,
                        help="port that drives the reset/strap lines (default: COM9)")
    parser.add_argument("--uart-port", default="COM8")
    parser.add_argument("--reset-port", default="COM9",
                        help="port whose RTS resets the chip while COM9 is captured")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--duration", type=float, default=10)
    parser.add_argument("--trace", required=True)
    parser.add_argument("--out", default=os.path.join(os.path.expanduser("~"),
                                                      ".wristband-log", "run"))
    parser.add_argument("--json", help="mptoolconfig.json for the flash command")
    parser.add_argument("--image", help="MP tool image (wristband_MP.bin); builds the json automatically")
    parser.add_argument("--address", default="0x0082C000", help="flash address for --image")
    parser.add_argument("--model-image", help="optional XIP model image (pinch_model_MP.bin)")
    parser.add_argument("--model-address", default="0x00C7C000", help="flash address for --model-image")
    parser.add_argument("--strap", default="rts",
                        choices=["none", "rts", "dtr", "break", "tx0"],
                        help="output line that pulls LOG/P0_3 low (rts/dtr on --ctrl-port, "
                             "break/tx0 drive TX)")
    parser.add_argument("--reset-line", default="tx", choices=["rts", "tx"],
                        help="how the reset pulse is generated on --ctrl-port: "
                             "rts (RTS pin) or tx (break on TX)")
    parser.add_argument("--reset-hold", type=float, default=0.1,
                        help="reset pulse width in seconds")
    parser.add_argument("--isp-delay", type=float, default=0.5,
                        help="wait after reset release before mpcli, in seconds")
    args = parser.parse_args()
    if args.ctrl_port is None:
        args.ctrl_port = "COM9"

    return {"log": cmd_log, "flash": cmd_flash, "probe": cmd_probe}[args.command](args)


if __name__ == "__main__":
    sys.exit(main())
