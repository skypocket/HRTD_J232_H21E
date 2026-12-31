"""HC32F460 32 MHz 专用测量镜像。只选 SRAM 档位，计量期间关闭 SWD 会话。"""
import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
import re
import struct
import subprocess
import time
from threading import Event, Thread

from intelhex import IntelHex
from pyocd.core.helpers import ConnectHelper
import serial

FIELDS = "state request hrc hclk sys stable div pll cache rate periph ticks primary aux errors last_primary last_aux".split()
BAUD = [9600, 115200, 460800, 1000000]
RATE = [12800, 25600, 125000, 250000, 500000, 1000000]
GATES = [10, 11, 12, 13, 14, 15, 20, 21, 22] + list(range(40, 50))
ADC = [16, 17, 18, 19, 23] + list(range(50, 57)) + list(range(60, 66))
UART = [g + n for g in range(70, 161, 10) for n in range(4)]
OTHER = [1, 2, 3, 4, 5, 6, 7, 10, 20, 266, 778, 787]
DEFAULT = [n + 512 for n in GATES + ADC + UART]


def check(ok, message):
    if not ok:
        raise RuntimeError(message)


def profile(target, addr):
    return dict(zip(FIELDS, struct.unpack("<17I", bytes(target.read_memory_block8(addr, 68)))))


def probe(uid):
    return ConnectHelper.session_with_chosen_probe(
        unique_id=uid, target_override="hc32f460xe", frequency=250000,
        options={"connect_mode": "attach", "resume_on_disconnect": True, "reset_type": "sysresetreq",
                 "auto_unlock": False, "no_config": True})


def test_serial(port, mode, stop, out):
    # COM4 仅连台架 USART3。禁止向 H21E 数据口写测试图样。
    try:
        baud = BAUD[mode % 10]
        with serial.Serial(port, baud, timeout=0.1, write_timeout=1) as uart:
            # 切速后先让 USB 串口桥排空旧字节。计数在测量窗口开始前启动。
            time.sleep(.15)
            uart.reset_input_buffer()
            count = bad = 0
            sending = 110 <= mode < 130
            chunk = b'\x55' * min(32768, baud // 30)
            start = time.monotonic()
            while not stop.is_set():
                if sending:
                    count += uart.write(chunk)
                else:
                    data = uart.read(max(1, min(4096, uart.in_waiting)))
                    count += len(data)
                    bad += len(data) - data.count(0x55)
            if sending:
                uart.flush()
            out.update(baud=baud, serial_bytes=count, serial_bad=bad,
                       bytes_s=count / (time.monotonic() - start))
    except Exception as exc:
        out["serial_error"] = str(exc)


def validate(r):
    a, b = r["before"], r["after"]
    mode = r["code"] & 255
    ticks = b["ticks"] - a["ticks"]
    x, y = [b[k] - a[k] for k in ("primary", "aux")]
    check(a["state"] == b["state"] == 0x504D0003 and b["request"] == r["code"], "测量期间复位")
    hz = 32000000 if mode >= 10 else 16000000 if mode <= 3 else 8000000
    mask = {1: 1, 2: 33, 3: 9, 4: 8, 5: 40, 6: 1, 7: 33}.get(mode, 33 if r["code"] & 256 else 40)
    check(b["hclk"] == hz and b["stable"] & 41 == mask and b["cache"] == int(bool(r["code"] & 512)), "时钟不符")
    check(not b["errors"] and (ticks > 0 if mode != 21 else ticks == 0), "外设错误或节拍异常")
    if mode in ADC or mode >= 140:
        check(b["rate"] == (RATE[mode-60] if 60 <= mode <= 65 else 1000000), "触发频率不符")
        for value, active in ((x, mode in (17, 19, 52, 54, 55) or mode >= 60),
                              (y, mode in (18, 19, 53, 54, 55) or mode >= 60)):
            check(value > ticks * .95 if active else value == 0, f"转换计数异常 {x}/{y}/{ticks}")
    if mode in UART:
        group = mode // 10 * 10
        check("serial_error" not in r and r["serial_bad"] == 0, "串口错误")
        expected = 0 if group in (70, 130, 140) else 400 if group == 100 else r["baud"] / 10
        check(abs(r["bytes_s"] - expected) <= .08 * expected, "实测吞吐与目标不符")
        if group == 130:
            check(y == 0, "待机 DMA 游标有变化")
        if group in (90, 110):
            check(y > ticks * .70, "DMA 未持续推进")
        if group in (80, 100, 120):
            check(abs((x + y) * 1000 / ticks - expected) < expected * .10, "串口中断计数异常")


def measure(args, uid, addr, r):
    code = r["code"]
    mode = code & 255
    with probe(uid) as session:
        t = session.target
        t.reset()
        time.sleep(.45)
        check(t.read32(addr) == 0x504D0001 and not t.read32(addr + 4), "SRAM 未就绪")
        t.write32(addr + 4, code)
        t.flush()
        deadline = time.monotonic() + 5
        while t.read32(addr) != 0x504D0003:
            check(time.monotonic() < deadline, "档位启动失败")
            time.sleep(.1)
    stopped = Event()
    worker = None
    if mode in UART:
        worker = Thread(target=test_serial, args=(args.debug, mode, stopped, r))
        worker.start()
    try:
        time.sleep(.5)
        with probe(uid) as session:
            r["before"] = profile(session.target, addr)
        time.sleep(1)
        path = args.output / (r["name"] + ".csv")
        subprocess.run([str(Path(__file__).with_name("PM9817Monitor.exe")), args.meter, "9600", "1",
                        str(args.seconds), str(path)], check=True, timeout=args.seconds + 15,
                       creationflags=subprocess.CREATE_NO_WINDOW)
        with probe(uid) as session:
            r["after"] = profile(session.target, addr)
    finally:
        stopped.set()
        if worker:
            worker.join()
    with path.open(encoding="utf-8-sig", newline="") as f:
        rows = list(csv.DictReader(f))
    good = [v for v in rows if v["status"] == "ok"]
    samples = [(float(v["elapsed_ms"]), float(v["current_a"]) * 1000) for v in good]
    check(samples and len(good) >= .98 * len(rows), "仪表回包不足")
    last, area, old, gap = 0, 0, samples[0][1], 0
    for ms, ma in samples:
        check(ms > last and math.isfinite(ma), "时间或电流异常")
        gap = max(gap, ms - last)
        area += (ms - last) * old
        last, old = ms, ma
    r.update(mA=area / last, valid=len(good), total=len(rows), duration_ms=last, gap_ms=gap)
    check(last >= args.seconds * 950 and gap < 700, "计量时长或回包间隔异常")
    validate(r)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--hex", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--meter", default="COM9")
    parser.add_argument("--debug", default="COM4")
    parser.add_argument("--seconds", type=int, default=6)
    parser.add_argument("--repeat", type=int, default=3)
    parser.add_argument("--codes", type=int, nargs="+", default=DEFAULT)
    args = parser.parse_args()
    check(args.repeat >= 1 and args.seconds >= 3 and args.debug.upper() != args.meter.upper(), "参数异常")
    check(set(args.codes) <= set(DEFAULT + OTHER) and len(args.codes) == len(set(args.codes)), "无效档位")
    probes = ConnectHelper.get_all_connected_probes(blocking=False)
    check(len(probes) == 1, "请只连接一台目标探头")
    uid = probes[0].unique_id
    image = IntelHex(str(args.hex))
    blob = image.tobinarray().tobytes()
    check(image.minaddr() == 0 and image.maxaddr() < 65536 and b"v0.7.12-matrix " in blob, "非 32 MHz 台架")
    linkmap = args.hex.with_suffix(".map").read_text(errors="replace")
    addr = int(re.search(r"(?m)^ +s_power +(0x[0-9a-f]+) +Data +68 +board\.o", linkmap)[1], 16)
    check(0x1FFF8000 <= addr <= 0x20026FBC and addr % 4 == 0, "地址异常")
    args.output.mkdir(parents=True, exist_ok=False)
    with probe(uid) as session:
        check(bytes(session.target.read_memory_block8(0, len(blob))) == blob, "镜像不匹配")
    errors = consecutive = 0
    for rep in range(args.repeat):
        for code in args.codes if rep % 2 == 0 else reversed(args.codes):
            row = dict(name=f"m{code:03d}_r{rep+1}", code=code, sha256=hashlib.sha256(blob).hexdigest())
            try:
                measure(args, uid, addr, row)
                consecutive = 0
            except Exception as exc:
                row["error"] = str(exc)
                errors += 1
                consecutive += 1
            (args.output / (row["name"] + ".json")).write_text(json.dumps(row, ensure_ascii=False, indent=2), encoding="utf8")
            print(row["name"], round(row.get("mA", 0), 5), round(row.get("bytes_s", 0)), row.get("error", "ok"), flush=True)
            check(consecutive < 5, "连续五个窗口异常，停止")
    check(not errors, "存在异常档位，详见 JSON")


if __name__ == "__main__":
    main()
