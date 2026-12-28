"""Wii Turbo FTP 1.1: compare send depths 1 (original), 2 and 3 in one session.
Usage: python3 tx_test.py WII_IP [--drive]
Default: memory-only downloads, no storage used. --drive also uploads ONE 256 MiB temporary file to USB,
downloads it at each depth with every byte checked, then deletes it."""
import ftplib, hashlib, os, re, secrets, statistics, sys, time
from pathlib import Path

LOG = Path(__file__).resolve().parent / f"tx-{time.strftime('%Y%m%d-%H%M%S')}.log"
log = LOG.open("w", encoding="utf-8")


def say(*parts):
    line = time.strftime("%H:%M:%S ") + " ".join(map(str, parts))
    print(line, flush=True)
    log.write(line + "\n")
    log.flush()


def fields(text):
    return {k: int(v) for k, v in re.findall(r"\b(\w+)=(-?\d+)\b", text)}


def site(ftp, cmd):
    text = ftp.sendcmd("SITE " + cmd)
    log.write(f"    {cmd}: {text}\n")
    return text


def healthy(ftp):
    f, r, t = fields(site(ftp, "USBTIME")), fields(site(ftp, "RXDIAG")), fields(site(ftp, "TXPIPE"))
    if f["eth"] != 1 or f["gone_s"] or r["errors"] or t["txerr"]:
        raise RuntimeError(f"adapter or transfer errors: {f} {r} {t}")


def cpu(ftp):
    c = fields(site(ftp, "CPU"))
    return 100 * c["idle_us"] / max(1, c["elapsed_us"])


def download(ftp, name, depth):
    got = fields(site(ftp, f"TXPIPE {depth}"))
    if got["set"] != depth or got["max"] < depth:
        raise RuntimeError(f"depth {depth} is not available: {got}")
    h, count, first, last = hashlib.sha256(), 0, None, None

    def take(b):
        nonlocal count, first, last
        last = time.perf_counter()
        first = first or last
        count += len(b)
        h.update(b)
    ftp.retrbinary("RETR " + name, take, blocksize=256 * 1024)
    idle = cpu(ftp)
    healthy(ftp)
    p = fields(site(ftp, "TXPIPE"))
    speed = count / (last - first) / 1e6
    say(f"depth {depth}: {speed:.3f} MB/s, CPU idle {idle:.0f}%, queued up to {p['peak']}, {count} bytes")
    return speed, h.hexdigest(), count


def table(title, rows):
    say(title)
    for d in sorted(rows):
        say(f"  depth {d}: median {statistics.median(rows[d]):.3f}, range {min(rows[d]):.3f} to {max(rows[d]):.3f} MB/s, {len(rows[d])} runs")


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    ftp, name = ftplib.FTP(), None
    try:
        say(ftp.connect(sys.argv[1], 21, timeout=60))
        if "1.1.0" not in ftp.getwelcome():
            raise RuntimeError("this is not 1.1.0")
        ftp.login("test", "test")
        ftp.voidcmd("TYPE I")
        site(ftp, "CPU 1")
        rows = {1: [], 2: [], 3: []}
        for d in (1, 2, 3, 3, 2, 1):
            speed, _, count = download(ftp, "/ramtest-big", d)
            if count != 128 * 1024 * 1024:
                raise RuntimeError("wrong size")
            rows[d].append(speed)
        table("MEMORY ONLY", rows)
        if "--drive" in sys.argv:
            size, block = 256 * 1024 * 1024, os.urandom(256 * 1024)
            h, left = hashlib.sha256(), size
            path = f"/usb1/turbo-txlab-{secrets.token_hex(8)}.tmp"

            class Data:
                n = 0

                def read(self, _):
                    if self.n * len(block) >= size:
                        return b""
                    part = self.n.to_bytes(8, "big") + block[8:]
                    self.n += 1
                    h.update(part)
                    return part
            say("uploading", path)
            name = path
            t = time.perf_counter()
            ftp.storbinary("STOR " + path, Data(), blocksize=256 * 1024)
            say(f"upload {size / (time.perf_counter() - t) / 1e6:.3f} MB/s, CPU idle {cpu(ftp):.0f}%")
            healthy(ftp)
            rows = {1: [], 2: [], 3: []}
            for d in (1, 2, 3, 3, 2, 1):
                speed, digest, count = download(ftp, path, d)
                if count != size or digest != h.hexdigest():
                    raise RuntimeError(f"depth {d}: downloaded file does not match")
                rows[d].append(speed)
            table("USB DRIVE, every download matched", rows)
        say("PASS")
        return 0
    except (RuntimeError, KeyError, OSError, EOFError, *ftplib.all_errors) as exc:
        say(f"FAIL: {exc!r}")
        return 1
    finally:
        try:
            if name:
                ftp.delete(name)
                say("deleted", name)
            ftp.sendcmd("SITE CPU 0")
            ftp.quit()
        except (OSError, EOFError, *ftplib.all_errors) as exc:
            say("cleanup problem:", repr(exc))
        say("Log saved to", LOG)


if __name__ == "__main__":
    sys.exit(main())
