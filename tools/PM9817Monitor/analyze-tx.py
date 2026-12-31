"""Audit ABBA uploads, per-slot diagnostics and measured MCU energy (standard library)."""
import argparse
import bisect
import csv
from datetime import datetime
import hashlib
import json
import math
from pathlib import Path
import re
from statistics import mean, median


def check(condition, message):
    if not condition:
        raise ValueError(message)


def csvrows(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        return list(csv.DictReader(stream))


def stamp(text):
    return round(datetime.fromisoformat(text[:23]).timestamp() * 1000)


class Power:
    def __init__(self, path):
        rows = csvrows(path)
        points = [(stamp(r["response_local"]), float(r["current_a"]) * 1000)
                  for r in rows if r["status"] == "ok"]
        self.time, self.current = zip(*points)
        gaps = [b-a for a, b in zip(self.time, self.time[1:])]
        check(len(points) >= .98 * len(rows) and min(gaps) >= 0 and max(gaps) < 700,
              f"Insufficient meter coverage: {path}")
        self.stats = dict(samples=len(points), attempts=len(rows), gap_ms=max(gaps),
                          duration_ms=self.time[-1]-self.time[0])
        self.area = [0.0]
        for dt, ma in zip(gaps, self.current):
            self.area.append(self.area[-1] + dt * ma)

    def integral(self, t):
        check(self.time[0] <= t <= self.time[-1], "Outside meter record")
        i = bisect.bisect_right(self.time, t) - 1
        return self.area[i] + (t-self.time[i]) * self.current[i]

    def average(self, begin, end):
        check(end > begin, "Invalid interval")
        return (self.integral(end)-self.integral(begin))/(end-begin)


def field(s, k):
    return int(re.search(k + r"=(\d+)", s)[1])


def verify_read(row, payload):
    """Check the recorded frame independently of the viewer's decoded text."""
    frame = bytes.fromhex(row["HEX"])
    crc = 0xffffffff
    for byte in frame[:-4]:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0x82f63b78 if crc & 1 else 0)
    check(len(frame) == 173 and frame[:2] == b"\x01\x90" and frame[17] == 0xc2 and
          frame[28] == 0 and crc ^ 0xffffffff == int.from_bytes(frame[-4:], "little"),
          "Invalid READ reply or CRC32C")
    offset = int.from_bytes(frame[37:41], "little")
    check(offset == field(row["指令及字段"], "偏移") and
          int.from_bytes(frame[20:24], "little") == field(row["指令及字段"], "事务") and
          frame[41:-4] == payload[offset:offset+128], "READ reply differs from saved data")


def review(folder, a, b, meter, voltage, idle):
    rows = csvrows(next(folder.rglob("traffic.csv")))
    payload = next(folder.rglob("payload.bin")).read_bytes()
    check(len(payload) == 19456, f"Incomplete payload {folder}")
    for r in rows:
        if r["方向"] == "RX" and r["指令及字段"].startswith("READ ") and "结果=0" in r["指令及字段"]:
            verify_read(r, payload)

    def messages(direction, op):
        return [(stamp(r["本机时间"]), r["指令及字段"]) for r in rows
                if r["方向"] == direction and r["指令及字段"].startswith(op + " ")
                and (direction == "TX" or ("通过" in r["指令及字段"] and "结果=0" in r["指令及字段"]))]

    requests = messages("TX", "READ")
    replies = messages("RX", "READ")
    tx = {(field(s, "事务"), field(s, "偏移")) for _, s in requests}
    good = [field(s, "偏移") for _, s in replies if "数据=128 B" in s and field(s, "记录") == 1
            and (field(s, "事务"), field(s, "偏移")) in tx]
    check(set(good) == set(range(0, len(payload), 128)), f"Missing block {folder}")
    tick = a["tick"] + (a["tickHigh"] << 32)
    offers = messages("RX", "OFFER")
    check(any(f"tick={tick} " in s and "ADC1=1000000 Hz" in s for _, s in offers),
          f"Record mismatch {folder}")
    start = messages("TX", "OFFER")[0][0]
    end = messages("RX", "CLOSE")[-1][0]
    seconds = (end-start)/1000
    ma = meter.average(start, end)
    counts = "irq dma dmaerr reloads zeros address count abort uart_err restarts reads other matched readmiss othermiss retry offerretry noticeretry stray suppressed notices frames pps"
    d = {k: (b[k]-a[k]) & 0xffffffff for k in counts.split()}
    d["rereply"] = d["retry"] - d["offerretry"] - d["noticeretry"]
    check(19000 < b["uptime"]-a["uptime"] < 21000 and d["dma" if not a["mode"] else "irq"] == 0,
          f"Invalid slot {folder}")
    return dict(tag=folder.name, seconds=seconds, ma=ma, mj=ma*voltage*seconds,
                extra_mj=None if idle is None else (ma-idle)*voltage*seconds,
                offer_repeat=len(messages("TX", "OFFER"))-1, grant_repeat=len(messages("TX", "GRANT"))-1,
                close_repeat=len(messages("TX", "CLOSE"))-1, read_requests=len(requests),
                repeats=len(requests)-152, blocks=len(set(good)), duplicate=len(good)-152,
                sha256=hashlib.sha256(payload).hexdigest(), **d)


def summarize(rows):
    x = sorted(r["seconds"] for r in rows)
    means = {k: mean(r[k] for r in rows) for k in ("seconds", "ma", "mj", "extra_mj") if rows[0][k] is not None}
    totals = {k: sum(r[k] for r in rows) for k in rows[0] if isinstance(rows[0][k], int)}
    return dict(n=len(x), p95=x[math.ceil(.95*len(x))-1], low=x[0], high=x[-1],
                median=median(x), **means, **totals)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("run", type=Path)
    p.add_argument("--idle", type=Path, help="34 s baseline; integrate 30 s from the third second")
    p.add_argument("--voltage", type=float, default=3.3)
    args = p.parse_args()
    folder = args.run
    meter = Power(folder / "pm.csv")
    idle = None
    if args.idle:
        ref = Power(args.idle)
        idle = ref.average(ref.time[0]+3000, ref.time[0]+33000)
    snap = json.loads((folder / "counters.json").read_text())
    check(len(snap) >= 5 and len(snap) % 4 == 1 and all(
        s["gate"] == 1 and s["hclk"] == 32000000 and s["session"] == 0 and s["record"] == 1 and
        s["state"] == 2 and s["saved"] == 7680 and s["tick"] == snap[0]["tick"] and
        s["tickHigh"] == snap[0]["tickHigh"] and s["epoch"] == snap[0]["epoch"] for s in snap)
        and not snap[-1]["unread"], "Unexpected benchmark state")
    results = []
    for i, (a, b) in enumerate(zip(snap, snap[1:])):
        tag = "IDDI"[i % 4] + f"{i+1:02}"
        check(tag[0] == "ID"[a["mode"]], "Mode mismatch")
        results.append(review(folder/tag, a, b, meter, args.voltage, idle))
    check(len({r["sha256"] for r in results}) == 1, "Payload changed")
    with (folder/"rounds.csv").open("w", encoding="utf-8-sig", newline="") as f:
        w = csv.DictWriter(f, fieldnames=results[0])
        w.writeheader()
        w.writerows(results)
    summary = dict(idle=idle, voltage=args.voltage, meter=meter.stats)
    for mode in "ID":
        summary[mode] = summarize([r for r in results if r["tag"][0] == mode])
    text = json.dumps(summary, indent=2)
    (folder/"summary.json").write_text(text, encoding="utf-8")
    print(text)


if __name__ == "__main__":
    main()
