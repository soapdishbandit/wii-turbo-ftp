"""Wii Turbo FTP handoff lab: watch the adapter while idle, then send RAM-only uploads.
Usage: python3 handoff_test.py WII_IP
Nothing is written to the SD card or USB drive: the Wii must be in a RAM lab, or this stops."""
import ftplib, os, re, sys, time
from pathlib import Path

IDLE = int(os.environ.get("IDLE_S", "300"))
PASSES = int(os.environ.get("PASSES", "4"))
SIZE = int(os.environ.get("MIB", "256")) * 1024 * 1024
NAMES = {2: "saved Wi-Fi", 3: "no interface", 4: "placeholder Wi-Fi"}
LOG = Path(__file__).resolve().parent / f"handoff-{time.strftime('%Y%m%d-%H%M%S')}.log"
log = LOG.open("w", encoding="utf-8")


def say(*parts):
    line = time.strftime("%H:%M:%S ") + " ".join(map(str, parts))
    print(line, flush=True)
    log.write(line + "\n")
    log.flush()


def fields(text):
    return {k: int(v) for k, v in re.findall(r"\b(\w+)=(-?\d+)\b", text)}


class Zeros:
    def __init__(self, size):
        self.left = size

    def read(self, n):
        n = min(n, self.left)
        self.left -= n
        return bytes(n)


def usb(ftp):
    text = ftp.sendcmd("SITE USBTIME")
    f = fields(text)
    if f["eth"] != 1 or f["gone_s"] or f["list"] < 0:
        raise RuntimeError("the Ethernet adapter dropped off the USB list: " + text)
    return f


def main():
    if len(sys.argv) != 2:
        sys.exit("Usage: python3 handoff_test.py WII_IP")
    host, _, port = sys.argv[1].partition(":")
    ftp, mode, done, speeds = ftplib.FTP(), None, "connecting", []
    try:
        say(ftp.connect(host, int(port or 21), timeout=30))
        ftp.login("test", "test")
        ftp.voidcmd("TYPE I")
        text = ftp.sendcmd("SITE RAMLAB")
        say(text)
        lab = fields(text)
        if "1.0.1" not in ftp.getwelcome() or lab["mode"] not in NAMES or lab["usb_mounted"] or lab["sd_mounted"]:
            raise RuntimeError("start the 1.0.1 test app in a RAM lab first (B, then + or - or 2)")
        mode = NAMES[lab["mode"]]
        text = ftp.sendcmd("SITE NCDHANDOFF")
        say(text)
        if fields(text)["verified"] != 1:
            raise RuntimeError("the Wii did not confirm the handoff")
        done = "idle watch"
        say(f"Mode: {mode}. Watching the adapter for {IDLE} s with no transfers.")
        end = time.monotonic() + IDLE
        beat = 0
        while time.monotonic() < end:
            f = usb(ftp)
            if beat % 6 == 0:
                say(f"idle ok, samples={f['samples']} changes={f['changes']}")
            beat += 1
            time.sleep(min(5, max(0, end - time.monotonic())))
        for i in range(1, PASSES + 1):
            done = f"upload {i}"
            t = time.perf_counter()
            reply = ftp.storbinary("STOR /ramtest-opt", Zeros(SIZE), blocksize=256 * 1024)
            speed = SIZE / (time.perf_counter() - t) / 1e6
            if fields(reply).get("bytes") != SIZE:
                raise RuntimeError("wrong byte count: " + reply)
            usb(ftp)
            rx = ftp.sendcmd("SITE RXDIAG")
            if fields(rx).get("errors") != 0:
                raise RuntimeError("receive errors: " + rx)
            speeds.append(speed)
            say(f"upload {i}: {speed:.3f} MB/s, adapter present, no receive errors")
        say(f"PASS: {mode}, {IDLE} s idle and {PASSES} uploads, {min(speeds):.3f} to {max(speeds):.3f} MB/s")
        say("Now press HOME on the Wii and check that every shutdown line is green.")
        ftp.quit()
        return 0
    except (RuntimeError, KeyError, OSError, EOFError, *ftplib.all_errors) as exc:
        say(f"FAIL during {done} ({mode or 'mode unknown'}): {exc!r}")
        say("Take a photo of the TV, then press HOME. Power-cycle the Wii before the next test.")
        return 1
    finally:
        say("Log saved to", LOG)


if __name__ == "__main__":
    sys.exit(main())
