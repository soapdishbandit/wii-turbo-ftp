"""Wii Turbo FTP 1.1: find the best USB upload settings in one session, then confirm them.
Usage: python3 upload_lab.py WII_IP
Every upload is a new turbo-uplab-*.tmp file on USB that is read back, compared and deleted. Stops at the first problem."""
import ftplib, hashlib, os, re, secrets, socket, statistics, struct, sys, time
from pathlib import Path

MIB = 1024 * 1024
LOG = Path(__file__).resolve().parent / f"uplab-{time.strftime('%Y%m%d-%H%M%S')}.log"
log = LOG.open("w", encoding="utf-8")
BLOCK = os.urandom(256 * 1024)
idle_seen = 0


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
    q = fields(site(ftp, "QUEUEPROFILE"))
    if f["eth"] != 1 or f["gone_s"] or r["errors"] or t["txerr"] or q["errors"] or q["failed"]:
        raise RuntimeError(f"adapter or drive errors: {f} {r} {t} {q}")


def upload(ftp, mib, tx, rate, phase):
    """One upload, verified and deleted. Returns MB/s with and without time lost to a free-space search."""
    got = fields(site(ftp, f"UPLAB {tx} {rate}"))
    if got["up_tx"] != tx or got["up_rate"] != rate or fields(site(ftp, f"HDDRXPHASE {phase}"))["mode"] != phase:
        raise RuntimeError("the Wii did not accept the settings")
    size, name = mib * MIB, f"/usb1/turbo-uplab-{secrets.token_hex(8)}.tmp"
    site(ftp, f"XSIZE {size}")
    h, info, made = hashlib.sha256(), b"", False
    try:
        t = time.perf_counter()
        conn = ftp.transfercmd("STOR " + name)
        made = True
        with conn:
            for i in range(size // len(BLOCK)):
                part = i.to_bytes(8, "big") + BLOCK[8:]
                h.update(part)
                conn.sendall(part)
            info = conn.getsockopt(socket.IPPROTO_TCP, socket.TCP_INFO, 256)
        ftp.voidresp()
        up = time.perf_counter() - t
        retrans = struct.unpack_from("=I", info, 100)[0]
        rwnd = struct.unpack_from("=Q", info, 176)[0] / 1e6
        s, u = fields(site(ftp, "STORPROFILE")), fields(site(ftp, "UPLAB"))
        fs = fields(site(ftp, "FSPROFILE"))
        site(ftp, "CPU"); site(ftp, "READAHEAD"); site(ftp, "RINGCONTENTION")
        healthy(ftp)
        g, n = hashlib.sha256(), 0

        def take(b):
            nonlocal n
            n += len(b)
            g.update(b)
        ftp.retrbinary("RETR " + name, take, blocksize=256 * 1024)
        if n != size or g.digest() != h.digest():
            raise RuntimeError("the file read back does not match")
        speed = size / up / 1e6
        stall = s["wait_us"] / 1e6
        say(f"send {tx} rate {rate or 'off':>5} receive {phase}: {speed:.3f} MB/s | drive busy {s['write_us'] / 1e6:.1f} s, "
            f"held up by drive {stall:.1f} s, FAT reads {fs.get('reads', 0)} in {fs.get('read_us', 0) / 1e6:.1f} s, resent {retrans}, window-limited {rwnd:.1f} s")
        return speed, stall
    finally:
        if made:
            ftp.delete(name)


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    ftp = ftplib.FTP()
    try:
        say(ftp.connect(sys.argv[1], 21, timeout=60))
        if "1.1.0" not in ftp.getwelcome():
            raise RuntimeError("this is not 1.1.0")
        ftp.login("test", "test")
        ftp.voidcmd("TYPE I")
        site(ftp, "CPU 0")
        say("Free-space search fix, read-only check")
        sums = {}
        for on in (0, 1, 0, 1):
            site(ftp, f"READAHEAD {on}")
            r = fields(site(ftp, "FATSCAN 65536"))
            sums.setdefault(on, []).append(r["us"] / 1e6)
            if r["ok"] != 1 or sums.setdefault("sum", r["sum"]) != r["sum"]:
                raise RuntimeError("read-ahead returned different data")
        say(f"  8 MiB of small reads: {min(sums[0]):.2f} s before, {min(sums[1]):.2f} s with the fix, same data")
        upload(ftp, 8, 1, 0, 2)
        say("ROUND 1, 128 MiB each")
        base = (1, 0, 2)
        plan = [base, (2, 0, 2), (1, 18000, 2), (1, 16000, 2), (1, 14500, 2), (1, 13500, 2), (1, 12500, 2), base]
        score = {}
        for c in plan:
            speed, stall = upload(ftp, 128, *c)
            score.setdefault(c, []).append(speed)
        best = max(score, key=lambda c: max(score[c]))
        say("round 1 best:", best)
        say("ROUND 2, 128 MiB each")
        r = best[1] or 14500
        for c in [(best[0], r, 0), (best[0], r, 1), (2, r, 2), (2, r, 1)]:
            speed, stall = upload(ftp, 128, *c)
            score.setdefault(c, []).append(speed)
        best = max(score, key=lambda c: max(score[c]))
        say("best so far:", best)
        if best != base:
            say("CONFIRM, 256 MiB each")
            final = {base: [], best: []}
            for c in (base, best, best, base):
                final[c].append(upload(ftp, 256, *c)[0])
            for c, v in final.items():
                say(f"  {'original' if c == base else 'best    '} {c}: " + ", ".join(f"{x:.3f}" for x in v) + " MB/s")
        else:
            say("Nothing beat the original settings.")
        say("PASS")
        return 0
    except (RuntimeError, KeyError, OSError, EOFError, *ftplib.all_errors) as exc:
        say(f"FAIL: {exc!r}")
        return 1
    finally:
        try:
            ftp.quit()
        except (OSError, EOFError, *ftplib.all_errors):
            pass
        say("Log saved to", LOG)


if __name__ == "__main__":
    sys.exit(main())
