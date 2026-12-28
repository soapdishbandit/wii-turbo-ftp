"""Wii Turbo FTP 1.1.0: real SD and USB transfers, every file read back and compared.
Usage: python3 storage_test.py WII_IP
Creates only turbo-101-<random>.tmp files and deletes only the ones it made. Stops at the first problem."""
import ftplib, hashlib, os, re, secrets, sys, time
from pathlib import Path

MIB = 1024 * 1024
BIG = int(os.environ.get("MIB", "256"))
STEPS = [("sd", 8), ("usb1", 8), ("sd", BIG), ("sd", BIG)] + [("usb1", BIG)] * 4
LOG = Path(__file__).resolve().parent / f"storage-{time.strftime('%Y%m%d-%H%M%S')}.log"
log = LOG.open("w", encoding="utf-8")


def say(*parts):
    line = time.strftime("%H:%M:%S ") + " ".join(map(str, parts))
    print(line, flush=True)
    log.write(line + "\n")
    log.flush()


def fields(text):
    return {k: int(v) for k, v in re.findall(r"\b(\w+)=(-?\d+)\b", text)}


class Data:
    """Random block with a counter, so misplaced or repeated blocks change the hash."""
    def __init__(self, size):
        self.left, self.n, self.block, self.h = size, 0, os.urandom(256 * 1024 - 8), hashlib.sha256()

    def read(self, _):
        part = (self.n.to_bytes(8, "big") + self.block)[:self.left]
        self.n += 1
        self.left -= len(part)
        self.h.update(part)
        return part


def healthy(ftp):
    text = ftp.sendcmd("SITE USBTIME")
    f = fields(text)
    if f["eth"] != 1 or f["gone_s"] or f["list"] < 0:
        raise RuntimeError("the Ethernet adapter dropped off the USB list: " + text)
    rx = ftp.sendcmd("SITE RXDIAG")
    if fields(rx).get("errors") != 0:
        raise RuntimeError("receive errors: " + rx)


def step(ftp, vol, mib, results):
    size, name = mib * MIB, f"/{vol}/turbo-101-{secrets.token_hex(8)}.tmp"
    say(f"START {vol} {mib} MiB {name}")
    ftp.sendcmd(f"SITE XSIZE {size}")
    data, made = Data(size), False
    try:
        t = time.perf_counter()
        made = True
        ftp.storbinary("STOR " + name, data, blocksize=256 * 1024)
        up = size / (time.perf_counter() - t) / 1e6
        healthy(ftp)
        got, count = hashlib.sha256(), 0

        def take(b):
            nonlocal count
            got.update(b)
            count += len(b)
        t = time.perf_counter()
        ftp.retrbinary("RETR " + name, take, blocksize=256 * 1024)
        down = count / (time.perf_counter() - t) / 1e6
        if count != size or got.digest() != data.h.digest():
            raise RuntimeError("the file read back does not match what was sent")
        healthy(ftp)
        results.append((vol, mib, up, down))
        say(f"MATCH {vol} {mib} MiB: upload {up:.3f} MB/s, download {down:.3f} MB/s")
    finally:
        if made:
            try:
                ftp.delete(name)
                say("deleted", name)
            except (OSError, EOFError, *ftplib.all_errors) as exc:
                say("COULD NOT DELETE", name, repr(exc))


def main():
    if len(sys.argv) != 2:
        sys.exit("Usage: python3 storage_test.py WII_IP")
    host, _, port = sys.argv[1].partition(":")
    ftp, results = ftplib.FTP(), []
    try:
        say(ftp.connect(host, int(port or 21), timeout=60))
        if "1.1.0" not in ftp.getwelcome():
            raise RuntimeError("this is not 1.1.0")
        ftp.login("test", "test")
        ftp.voidcmd("TYPE I")
        lab, hand = ftp.sendcmd("SITE RAMLAB"), ftp.sendcmd("SITE NCDHANDOFF")
        say(lab)
        say(hand)
        f, h = fields(lab), fields(hand)
        if f["mode"] or not f["usb_mounted"] or not f["sd_mounted"]:
            raise RuntimeError("start with A, with the SD card and USB drive both ready")
        if h["mode"] != 1 or h["to"] != 0 or h["verified"] != 1:
            raise RuntimeError("the no-interface handoff is not active")
        for cmd in ("SDSPACE", "SPACE"):
            text = ftp.sendcmd("SITE " + cmd)
            say(cmd, text)
            if fields(text)["free_bytes"] < 2 * BIG * MIB:
                raise RuntimeError("not enough free space")
        healthy(ftp)
        for vol, mib in STEPS:
            step(ftp, vol, mib, results)
        ups = [r[2] for r in results if r[:2] == ("usb1", BIG)][-4:]
        downs = [r[3] for r in results if r[:2] == ("usb1", BIG)][-4:]
        say(f"PASS: {len(results)} files matched. USB drive average {sum(ups) / 4:.3f} up, {sum(downs) / 4:.3f} down MB/s")
        ftp.quit()
        return 0
    except (RuntimeError, KeyError, OSError, EOFError, *ftplib.all_errors) as exc:
        say(f"FAIL after {len(results)} good files: {exc!r}")
        say("Do not start more transfers. Take a photo of the TV, then press HOME.")
        return 1
    finally:
        say("Log saved to", LOG)


if __name__ == "__main__":
    sys.exit(main())
