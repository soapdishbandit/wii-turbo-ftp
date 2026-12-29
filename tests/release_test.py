"""Final checks for a release build. python3 release_test.py WII_IP [fault|speed|long|idle|log] ...
Every file is new (turbo-test-*.tmp), read back, compared and deleted. The first error stops everything."""
import ftplib, hashlib, io, os, re, secrets, sys, time

MIB = 1024 * 1024
BLOCK = os.urandom(256 * 1024)
SCALE = int(os.environ.get("SCALE", "1"))
IDLE = float(os.environ.get("IDLE", "720"))


def say(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def site(f, c):
    return {k: int(v) for k, v in re.findall(r"\b(\w+)=(-?\d+)\b", f.sendcmd("SITE " + c))}


def connect(host):
    host, _, port = host.partition(":")
    f = ftplib.FTP()
    hello = f.connect(host, int(port or 21), timeout=120)
    f.login("t", "t")
    f.voidcmd("TYPE I")
    return f, hello


def healthy(f, faults=0):
    r, t, b, e = (site(f, c) for c in ("RXDIAG", "TXPIPE", "USBRETRY", "EHCI"))
    if r["errors"] or r["bad"] or t["txerr"] or b["failures"] != faults or b["lost"] or b["recovered"] != faults:
        raise RuntimeError(f"not healthy: {r} {t} {b}")
    return b, e


def move(f, where, mib, faults=0, fault=False):
    size, name = max(1, mib // SCALE) * MIB, f"/{where}/turbo-test-{secrets.token_hex(8)}.tmp"
    f.sendcmd(f"SITE XSIZE {size}")
    if fault:
        site(f, "USBFAULT 1")
    h, g, got = hashlib.sha256(), hashlib.sha256(), [0]

    class Src:
        i = 0

        def read(self, _):
            if self.i * len(BLOCK) >= size:
                return b""
            p = self.i.to_bytes(8, "big") + BLOCK[8:]
            self.i += 1
            h.update(p)
            return p
    t = time.perf_counter()
    f.storbinary("STOR " + name, Src(), blocksize=len(BLOCK))
    up = size / (time.perf_counter() - t) / 1e6
    slow = site(f, "STORPROFILE")["sector_max_us"] / 1e6

    def take(x):
        got[0] += len(x)
        g.update(x)
    t = time.perf_counter()
    f.retrbinary("RETR " + name, take, blocksize=len(BLOCK))
    down = size / (time.perf_counter() - t) / 1e6
    if got[0] != size or g.digest() != h.digest():
        raise RuntimeError(f"{name} does not match; file kept")
    healthy(f, faults)
    f.delete(name)
    b, e = healthy(f, faults)
    r = site(f, "READAHEAD")
    say(f"{where} {size // MIB} MiB: up {up:.2f}, down {down:.2f} MB/s, match | slowest drive write {slow:.2f} s, fast timing {e['fast']}, retries {b['recovered']}, read-ahead {r['fills']}")
    return up, down


def main():
    host, jobs = sys.argv[1], sys.argv[2:]
    f, hello = connect(host)
    say(hello)
    healthy(f)
    say("USB timing", site(f, "EHCI"))
    if "fault" in jobs:
        n = 0
        for mib in (1, 8, 32):
            n += 1
            move(f, "usb1", mib, n, True)
        say("PASS fault: every pretend failure was repeated and the files match")
    if "speed" in jobs:
        for mib in (8, 256, 256, 256):
            move(f, "usb1", mib)
        for where in ("sd", "usb1", "sd", "usb1", "sd"):
            move(f, where, 64)
            if site(f, "EHCI")["fast"] != (where == "usb1"):
                raise RuntimeError("wrong USB timing for " + where)
        say("PASS speed")
    if "long" in jobs:
        move(f, "usb1", 2000)
        say("PASS long")
    if "idle" in jobs:
        move(f, "usb1", 8)
        f.quit()
        say(f"leaving the drive alone for {IDLE / 60:.0f} minutes")
        time.sleep(IDLE)
        f, _ = connect(host)
        t = time.perf_counter()
        move(f, "usb1", 64)
        say(f"PASS idle, {time.perf_counter() - t:.1f} s for the whole check; longest drive command {site(f, 'USBRETRY')['slowest_us'] / 1e6:.2f} s")
    if "log" in jobs:
        out = io.BytesIO()
        try:
            f.retrbinary("RETR /sd/apps/skynet-turbo-ftp-v02/error-log.txt", out.write)
            print(out.getvalue().decode("latin1"))
        except ftplib.error_perm as x:
            say("no error log on the SD card:", x)
    say("USB timing", site(f, "EHCI"), site(f, "USBRETRY"))
    f.quit()
    say("DONE")


if __name__ == "__main__":
    main()
