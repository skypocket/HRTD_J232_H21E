"""HC32F460 独立测量镜像。逐项复位并选择 SRAM 档位，绝不擦写 Flash。"""
import argparse
from contextlib import nullcontext
import csv
import hashlib
import json
import math
from pathlib import Path
import re
import struct
import subprocess
import time

from intelhex import IntelHex
from pyocd.core.helpers import ConnectHelper
import serial

FIELDS = "state request hrc hclk sys stable div pll cache rate periph ticks primary aux errors last_primary last_aux".split()
CLOCKS = [1, 2, 3, 4, 5, 6, 7, 10, 266, 11, 12, 13, 14, 15, 22, 21, 20, 532, 23, 31]
RATES = [16, 17, 18, 19, 30, 286, 542, 798, 543, 799]


def check(ok, message):
    if not ok:
        raise RuntimeError(message)


def profile(target, addr):
    return dict(zip(FIELDS, struct.unpack("<17I", bytes(target.read_memory_block8(addr, 68)))))


def timing(port):
    with serial.Serial(port, 115200, timeout=4, write_timeout=1) as link:
        link.reset_input_buffer()
        link.write(b"timing\r")
        line = link.readline().decode("ascii", "replace").strip()
    check("adc_hz=" in line, "调试串口无 timing 回复 " + line)
    return line


def select(target, addr, code):
    target.reset()
    time.sleep(0.40)
    check(target.read32(addr) == 0x504D0001 and not target.read32(addr + 4), "SRAM 未就绪")
    target.write32(addr + 4, code)
    target.flush()
    time.sleep(3.5 if (code & 255) in (30, 31) else 1.8)
    snap = profile(target, addr)
    check(snap["state"] == 0x504D0003 and snap["request"] == code, f"配置失败 {snap}")
    return snap


def validate(code, a, b, lines):
    mode = code & 255
    mask = {1: 1, 2: 33, 3: 9, 4: 8, 5: 40, 6: 1, 7: 33}.get(mode, 33 if code & 256 else 40)
    check(a["stable"] & 0x29 == mask, "振荡器状态不符")
    check(a["cache"] == int(bool(code & 512)), "Cache 状态不符")
    check(a["state"] == b["state"] and a["request"] == b["request"], "测量期间复位")
    check(mode == 21 or b["ticks"] > a["ticks"], "SysTick 停止")
    if 16 <= mode <= 19 or mode == 23:
        for name, active in (("primary", mode in (17, 19)), ("aux", mode in (18, 19))):
            delta = b[name] - a[name]
            check(delta > (b["ticks"] - a["ticks"]) * .95 if active else delta == 0, name + " 游标异常")
        check(not b["errors"], "DMA 错误")
    if mode in (30, 31):
        x, y = [dict(re.findall(r"(\w+)=(\w+)", s)) for s in lines]
        check(all(int(t["adc_hz"]) == a["rate"] and t["clock"] == ("HRC_PLL" if code & 256 else "XTAL8_PLL")
                  and t["epoch"] == "1" and t["restarts"] == "0" for t in (x, y))
              and x["uart_late"] == y["uart_late"] and x["tx_abort"] == y["tx_abort"]
              and int(y["frames"]) > int(x["frames"]), "采样连续性或时钟异常")


def open_probe(args):
    return ConnectHelper.session_with_chosen_probe(
        unique_id=args.probe, target_override="hc32f460xe", frequency=250000,
        options={"connect_mode": "attach", "resume_on_disconnect": True, "auto_unlock": False, "no_config": True}
    )


def measure(args, session, addr, code, result):
    # 保持同一会话，或只在选择档位与采样结束后连接。仪表读数期间不访问目标。
    def connection():
        return open_probe(args) if args.detach else nullcontext(session)

    with connection() as probe:
        select(probe.target, addr, code)
        a = result["before"] = profile(probe.target, addr)
    if args.detach:
        time.sleep(1.0)
    app = (code & 255) in (30, 31)
    lines = result["timing"] = []
    if app:
        lines.append(timing(args.debug))
        time.sleep(0.6)
    path = args.output / (result["name"] + ".csv")
    subprocess.run([str(Path(__file__).with_name("PM9817Monitor.exe")), args.meter, "9600", "1",
                    str(args.seconds), str(path)], check=True, timeout=args.seconds + 15,
                   creationflags=subprocess.CREATE_NO_WINDOW)
    if app:
        lines.append(timing(args.debug))
    with connection() as probe:
        b = result["after"] = profile(probe.target, addr)
    with path.open(encoding="utf-8-sig", newline="") as f:
        rows = list(csv.DictReader(f))
    last = area = 0.
    value = None
    count = 0
    for row in rows:
        if row["status"] != "ok":
            continue
        ms = float(row["elapsed_ms"])
        ma = float(row["current_a"]) * 1000
        check(math.isfinite(ma) and ms > last, "仪表数据异常")
        area += (ms - last) * (ma if value is None else value)
        value, last = ma, ms
        count += 1
    check(count > 0 and last >= args.seconds * 950, "有效时间不足")
    result.update(mA=area / last, duration_ms=last, valid=count, total=len(rows))
    validate(code, a, b, lines)
    check(count >= .98 * len(rows), "回包有效率低于 98%")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--hex", type=Path, required=True)
    cli.add_argument("--output", type=Path, required=True)
    cli.add_argument("--probe", required=True)
    cli.add_argument("--meter", default="COM9")
    cli.add_argument("--debug", default="COM4")
    cli.add_argument("--seconds", type=int, default=10)
    cli.add_argument("--repeat", type=int, default=3)
    cli.add_argument("--codes", type=int, nargs="+", default=RATES)
    cli.add_argument("--detach", action="store_true", help="采集窗口内关闭 SWD 调试会话")
    args = cli.parse_args()
    check(args.repeat > 0 and args.seconds >= 2 and args.meter.upper() != args.debug.upper(), "参数无效")
    check(set(args.codes) <= set(RATES + CLOCKS) and len(set(args.codes)) == len(args.codes), "档位无效")
    image = IntelHex(str(args.hex))
    blob = image.tobinarray().tobytes()
    check(image.minaddr() == 0 and image.maxaddr() < 0x12000 and b"-matrix " in blob, "非独立功耗固件")
    linkmap = args.hex.with_suffix(".map").read_text(errors="replace")
    addr = int(re.search(r"(?m)^ +s_power +(0x[0-9a-f]+) +Data +68 +board\.o", linkmap)[1], 16)
    check(0x1FFF8000 <= addr <= 0x20026FBC and addr % 4 == 0, "SRAM 地址异常")
    check(not args.output.exists(), "请使用新输出目录")
    with open_probe(args) as session:
        target = session.target
        actual = b"".join(bytes(target.read_memory_block8(i, min(4096, len(blob)-i)))
                          for i in range(0, len(blob), 4096))
        check(blob == actual, "运行镜像与所选 HEX 不一致")
        if args.detach:
            session.close()
        args.output.mkdir(parents=True)
        errors = 0
        for n in range(args.repeat):
            for code in (args.codes if n % 2 == 0 else reversed(args.codes)):
                result = dict(name=f"m{code:03d}_r{n+1}", code=code, detached=args.detach, sha256=hashlib.sha256(blob).hexdigest())
                try:
                    measure(args, session, addr, code, result)
                except (RuntimeError, serial.SerialException, subprocess.SubprocessError) as exc:
                    result["error"] = str(exc)
                    errors += 1
                (args.output / (result["name"] + ".json")).write_text(
                    json.dumps(result, indent=2, ensure_ascii=False), encoding="utf-8")
                print(result["name"], round(result.get("mA", 0), 4), result.get("error", "ok"), flush=True)
                check(errors < 4, "异常过多，停止测量")
        check(not errors, f"{errors} 个异常结果，须复核")


if __name__ == "__main__":
    main()
