"""Read the same bench recording over SLE in 20 s ABBA slots. No Flash writes."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import time

from intelhex import IntelHex
from pyocd.core.helpers import ConnectHelper


ROOT = Path(__file__).resolve().parents[2]
IMAGE_ROOT = ROOT / "mcu/HC32F460/MDK-ARM/output"
FIELDS = ("uptime mode irq dma dmaerr reloads zeros address count abort uart_err epoch restarts "
          "unread record pps frames state saved tick reads other matched readmiss othermiss retry "
          "offerretry noticeretry stray session gate hclk suppressed notices tickHigh magic").split()


def check(ok, message):
    if not ok:
        raise RuntimeError(message)


def connect():
    probes = ConnectHelper.get_all_connected_probes(blocking=False)
    check(len(probes) == 1, "Connect exactly one probe")
    return ConnectHelper.session_with_chosen_probe(
        unique_id=probes[0].unique_id, target_override="hc32f460xe", frequency=250000,
        options={"connect_mode": "attach", "resume_on_disconnect": True,
                 "auto_unlock": False, "no_config": True})


class Bench:
    def __init__(self, target, renew):
        name = "Bench_32_TxRenew" if renew else "Bench_32_TxCompare"
        path = IMAGE_ROOT / name / name
        version = b"v0.7.13-tx2 " if renew else b"v0.7.13-tx "
        self.target = target
        image = IntelHex(str(path.with_suffix(".hex")))
        data = image.tobinarray().tobytes()
        check(image.segments() == [(0, len(data))] and version in data and len(data) <= 65536,
              "Expected a standalone TX comparison build")
        check(bytes(target.read_memory_block8(0, len(data))) == data, "Installed Flash differs from HEX")
        layout = path.with_suffix(".map").read_text(errors="replace")

        def address(name, size):
            match = re.search(r"(0x[0-9a-fA-F]+)\s+-\s+(0x[0-9a-fA-F]+)\s+Zero\s+RW\s+\d+\s+"
                              r"\.bss\." + name + r"\s+acq_app\.o", layout)
            check(match and int(match[2], 16) == size, "Check Keil map for " + name)
            addr = int(match[1], 16)
            check(0x20000000 <= addr <= 0x20030000 - size and addr % 4 == 0, "Invalid SRAM address")
            return addr

        self.box = address("tx_command", 16)
        self.log = address("tx_log", 66 * 4 * len(FIELDS))
        check(target.read32(self.box) == 0, "Command in progress")

    def snapshot(self, index):
        n = len(FIELDS)
        values = self.target.read_memory_block32(self.log + index * 4 * n, n)
        check(values[-1] == 0x1320ABCD, "Incomplete snapshot")
        return dict(zip(FIELDS, values))

    def command(self, cmd, count=0):
        t = self.target
        if cmd == 3:
            t.write32(self.box + 4, count)
        t.write32(self.box, cmd)
        t.flush()
        for _ in range(50):
            time.sleep(.02)
            if not t.read32(self.box):
                return self.snapshot(0)
        raise TimeoutError("No response from bench firmware")


def save(path, obj):
    path.write_text(json.dumps(obj, indent=2), encoding="utf-8")


def prepare(args):
    with connect() as probe:
        board = Bench(probe.target, args.renew)
        before = board.command(1)
        check(before["gate"] == 1 and before["hclk"] == 32000000 and before["epoch"] == 1,
              "Check clock, USART3 and sampling")
        check(not before["session"] and not before["unread"], "Active transfer or unread recording")
        if args.reuse_tick:
            check(before["record"] == 1, "No record to reuse")
        else:
            check(not before["record"], "Use a fresh board or pass --reuse-tick for a confirmed test record")
            board.command(2)
            time.sleep(1.5)
        state = board.command(1)
        tick = state["tick"] + (state["tickHigh"] << 32)
        check(state["record"] == 1 and state["state"] == 2 and state["saved"] == 7680 and
              tick and (not args.reuse_tick or tick == args.reuse_tick), "Unexpected record")
        start = time.monotonic() + 5
        state = board.command(3, args.rounds)
        check(4900 < probe.target.read32(board.box + 8) - state["uptime"] < 5100, "Schedule rejected")
        save(args.output / "before.json", state)
    return tick, start


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("output", type=Path)
    p.add_argument("--client", default="COM14")
    p.add_argument("--meter", default="COM9")
    p.add_argument("--node", type=int, choices=[1, 2, 3], default=1)
    p.add_argument("--rounds", type=int, choices=range(4, 65, 4), default=60)
    p.add_argument("--renew", action="store_true", help="Require the RenewOnRead image")
    p.add_argument("--reuse-tick", type=int, help="Only reuse a confirmed bench recording with this tick")
    args = p.parse_args()
    monitor = Path(__file__).with_name("PM9817Monitor.exe")
    check(monitor.exists() and (ROOT / "build/FaultViewer/J232Viewer.exe").exists(), "Build both tools first")
    check(args.client.upper() != args.meter.upper(), "Separate COM ports required")
    args.output = args.output.resolve()
    args.output.mkdir(parents=True)
    tick, start = prepare(args)
    reference = None
    failed = []
    with subprocess.Popen([str(monitor), args.meter, "9600", "1", str(7 + 20 * args.rounds),
                           str(args.output / "pm.csv")], creationflags=subprocess.CREATE_NO_WINDOW) as meter:
        for i in range(args.rounds):
            tag = "IDDI"[i % 4] + f"{i+1:02}"
            folder = args.output / tag
            folder.mkdir()
            time.sleep(max(0, start + i * 20 + 2.3 - time.monotonic()))
            if meter.poll() is not None:
                failed.append("meter")
                break
            with (folder / "fetch.log").open("w", encoding="utf-8") as log:
                result = subprocess.run(["pwsh", "-NoProfile", "-File",
                    str(ROOT / "tools/FaultViewer/bench-wave.ps1"), "-WirelessOnly", "-ExpectedTick",
                    str(tick), "-Node", str(args.node), "-Client", args.client, "-Output", str(folder)],
                    stdout=log, stderr=subprocess.STDOUT, creationflags=subprocess.CREATE_NO_WINDOW)
            files = list(folder.rglob("payload.bin"))
            data = files[0].read_bytes() if len(files) == 1 else b""
            if result.returncode or len(data) != 19456 or (reference is not None and data != reference):
                failed.append(tag)
            else:
                reference = data
            print(tag, "failed" if tag in failed else "ok", flush=True)
            if time.monotonic() >= start + (i+1) * 20:
                failed.append("slot overrun")
                break
        status = meter.wait()
    time.sleep(max(0, start + args.rounds * 20 + 1 - time.monotonic()))
    with connect() as probe:
        board = Bench(probe.target, args.renew)
        save(args.output / "final.json", board.command(1))
        count = probe.target.read32(board.box + 12)
        check(count == args.rounds + 1, f"Unexpected snapshot count {count}")
        rows = [board.snapshot(i+1) for i in range(count)]
        save(args.output / "counters.json", rows)
    check(not status and not failed, f"Meter status {status}, failures {failed}")
    check(all(row["gate"] and row["epoch"] == 1 and row["record"] == 1 and not row["session"]
              and row["tick"] + (row["tickHigh"] << 32) == tick for row in rows) and not rows[-1]["unread"],
          "Check recording, timing and session state")
    check(all(row["mode"] == int("0110"[i % 4]) for i, row in enumerate(rows[:-1])), "Mode mismatch")


if __name__ == "__main__":
    main()
