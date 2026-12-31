using System;
using System.IO;
using System.Text;
using System.Diagnostics;
using System.Threading;

namespace J232
{
internal sealed partial class Viewer
{
    static void CheckPower(string root)
    {
        Meter.SelfTest();
        string reply = "+STATUS:\r\nHRTD-J232 Client\r\nfw=v0.5.0 test\r\nmode=CMD\r\n";
        if (Wire.ParseClientVersion(reply) != null || Wire.ParseClientVersion(reply + "OK\r\n") != "v0.5.0 test")
            throw new Exception("Client 版本应答");
        string dir = PowerReport.Folder(root);
        string raw = Path.Combine(dir, "samples.csv");
        string stamp = "2026-12-23 16:14:37.728 +08:00";
        Func<int, int, string, string> row = (n, t, values) =>
            n + "," + stamp + "," + stamp + "," + stamp + "," + t + ",15," + values + ",9600,1,100\r\n";
        string input = Meter.CsvHeader + "\r\n" + row(1, 20, "2,0.001,ok") + row(2, 120, "4,0.003,ok") +
                       row(3, 220, ",,crc_error") + row(4, 320, "3,0.004,ok") + row(5, 620, "5,0.002,ok") +
                       row(6, 2000, "3,0.006,ok");
        File.WriteAllText(raw, input);
        var d = PowerData.Load(raw, 0);
        if (d.Good != 5 || d.Gaps != 2 || d.Covered != 400 || d.Points.Count != 5 || !d.Points[2].Break ||
            Math.Abs(d.Mean - 2.75) > 0.00001 || Math.Abs(d.MeanPower - 10) > 0.00001 ||
            Math.Abs(d.Mah * 3600000 - 1100) > 0.001 || Math.Abs(d.Mwh * 3600000 - 4000) > 0.001)
            throw new Exception("时间加权、逐帧功率或断点积分");
        var report = new PowerReport { Notes = "=1+2<script>", Mcu = "test A", Server = "test B", Client = "test C" };
        string copy = report.CopyTo(raw, dir, 0);
        string html = File.ReadAllText(Path.Combine(copy, "report.html"));
        if (!html.Contains("class='paper cover'") || !html.Contains("<th>修订记录</th>") ||
            !html.Contains("<nav class='paper'>目录") || !html.Contains("id='setup'") ||
            !html.Contains("test C") || !html.Contains("&lt;script&gt;") || !html.Contains("data:image/png") ||
            !File.ReadAllText(Path.Combine(copy, "summary.csv")).Contains("'=1+2") || File.ReadAllText(raw) != input)
            throw new Exception("报表与原始 CSV");
        File.WriteAllText(raw, Meter.CsvHeader + "\r\n" + row(1, 10, "0,0.003,ok") + row(2, 110, "0,0.003,ok"));
        d = PowerData.Load(raw, 0);
        if (d.HasVoltage || d.Zeros != 2) throw new Exception("未接入电压");
        d.Supply = 3.3;
        if (Math.Abs(d.MeanPower - 9.9) > 0.00001) throw new Exception("固定电压估算");
        for (int i = 1; i <= 10000; ++i)
            d.Add(new Meter.Sample { ElapsedMs = 110 + i * 10, Current = i == 6000 ? 1 : 0 });
        if (d.Points.Count > 2048 || !d.ChartSnapshot().Points.Exists(b => b.High == 1000))
            throw new Exception("长时曲线峰值");
        foreach (string bad in new[] { row(1, 10, "0,NaN,ok"), row(1, 10, "0,1,ok") + row(2, 8, "0,1,ok") })
        {
            File.WriteAllText(raw, Meter.CsvHeader + "\r\n" + bad);
            try
            {
                PowerData.Load(raw, 0);
                throw new Exception("未拒绝异常读数");
            }
            catch (InvalidDataException) { }
        }
    }
    static void CheckWave(Wave wave, string dir)
    {
        string file = Path.Combine(dir, "test.j232");
        Archive.Save(wave, file);
        Wave copy = Archive.Load(file);
        if (!Same(copy.Header, wave.Header) || !Same(copy.Samples, wave.Samples)) throw new Exception("录波往返不一致");
        copy.Export(file + ".csv");
        if (File.ReadAllLines(file + ".csv").Length != 1 + wave.Count + 4 * wave.AuxCount)
            throw new Exception("CSV 行数");
        if (copy.Hz(2) != 12800 || copy.Hz(3) != 1600 || copy.Hz(4) != 1600 || copy.PhaseTicks != 4375 ||
            copy.RelativeMs(4, 128) != 0.2734375 || copy.RelativeMs(2, 128) != 0.0390625)
            throw new Exception("分速时间轴");
        var old = new Wave(Codec.Bytes(wave.Header, 0, 36));
        Archive.Save(old, file + ".legacy");
        if (Archive.Load(file + ".legacy").Hz(4) != 12800) throw new Exception("旧录波采样率");
        var data = File.ReadAllBytes(file);
        data[40] ^= 1;
        File.WriteAllBytes(file, data);
        try
        {
            Archive.Load(file);
            throw new Exception("未检出录波损坏");
        }
        catch (InvalidDataException)
        {
        }
    }
    static bool Same(byte[] a, byte[] b) { return System.Linq.Enumerable.SequenceEqual(a, b); }
    static void CheckLog(string root)
    {
        foreach (string invalid in new[] { "0x", "X0", "F", "001", "0xGG" })
        {
            try
            {
                Codec.Input(invalid, true, 0);
                throw new Exception("未检出无效 HEX");
            }
            catch (FormatException)
            {
            }
        }
        var tx = Codec.Input("=采样", false, 3);
        if (!Same(tx, Encoding.UTF8.GetBytes("=采样\r\n")) ||
            !Same(Codec.Input("0x01,FF00", true, 3), new byte[] { 1, 255, 0 }))
            throw new Exception("输入编码");
        using (var book = new TraceBook())
        {
            var rx = Codec.Input(Pps + " " + Pps + " 01 15", true, 0);
            rx[23] ^= 1;
            var raw = new byte[4096];
            for (int i = 0; i < raw.Length; ++i)
                raw[i] = 1;
            book.Record(false, raw);
            book.Flush();
            string counts;
            var fragments = book.Drain(out counts);
            if (fragments.Length != 2 || fragments[0].Data.Length != 4095) throw new Exception("原始流分段");
            book.Clear();
            book.StartReports(root);
            book.Record(true, tx);
            if (Directory.GetFiles(book.Folder).Length != 0) throw new Exception("精简模式误写原始数据");
            book.Clear();
            book.Start(root);
            book.Record(true, tx);
            book.Record(false, Codec.Bytes(rx, 0, 3));
            book.Record(false, Codec.Bytes(rx, 3, rx.Length - 3));
            book.Flush();
            string stats;
            var rows = book.Drain(out stats);
            if (rows.Length != 4 || rows[1].Bad || !rows[2].Bad || rows[3].Data.Length != 2)
                throw new Exception("拆帧");
            string snapshot = book.Export(root);
            book.Clear();
            book.Stop();
            foreach (var path in new[] { snapshot, book.Folder })
                if (!Same(File.ReadAllBytes(Path.Combine(path, "TX.bin")), tx) ||
                    !Same(File.ReadAllBytes(Path.Combine(path, "RX.bin")), rx) ||
                    !File.ReadAllText(Path.Combine(path, "traffic.csv")).Contains("'=采样"))
                    throw new Exception("日志保存");
        }
        using (var wire = new Wire("", 0, 1, CancellationToken.None, p => new byte[0]))
        {
            foreach (int size in new[] { 1, 28, 29, 64, 78, 79, 128 })
            {
                var frame = wire.Frame(0x44, new byte[size]);
                int pauses = 0, writes = 0;
                using (var data = new MemoryStream())
                {
                    Wire.WriteClientFrame(frame, (buf, offset, n) => {
                        if (n > 64 || n < 1 || offset != data.Length) throw new Exception("串口片段边界");
                        data.Write(buf, offset, n);
                        ++writes;
                    }, ms => {
                        if (ms != 8 || writes != ++pauses) throw new Exception("串口片段间隔");
                    });
                    if (writes != pauses + 1 || (frame.Length <= 64) != (writes == 1) ||
                        !Same(frame, data.ToArray())) throw new Exception("串口分段帧");
                }
            }
            if (wire.Echo(new byte[1], 2,
                          (i, t) =>
                          {}) != 0)
                throw new Exception("回环超时");
        }
    }
    static void CheckRejection()
    {
        using (var offline = new Wire("", 0, 1, CancellationToken.None, p => new byte[0]))
        {
            var stats = Bench.Run(offline, new BenchPlan(8, 4, 0, 0, "timeout"), null, CancellationToken.None,
                                  (i, t, v) =>
                                  {});
            if (stats.Timeout != 4 || stats.Ok != 0) throw new Exception("超时统计异常");
        }
        using (var wire = new Wire("", 0, 1, CancellationToken.None,
                                   p =>
                                   {
                                       var r = new byte[] { 1, 0x91, 0, 0, 0, 0, 2, 0, 1, 0, 0, 0, 0, 0 };
                                       Array.Copy(p, 2, r, 2, 4);
                                       Wire.Words(Wire.Crc(r, 10, 0x82f63b78)).CopyTo(r, 10);
                                       return r;
                                   }))
        {
            var plan = new BenchPlan(32, 3, 0, 0, "rejected");
            var result = Bench.Run(wire, plan, null, CancellationToken.None,
                                   (i, t, v) =>
                                   {});
            if (result.Rejected != 3 || result.Timeout != 0) throw new Exception("拒绝统计异常");
            using (var stop = new CancellationTokenSource())
            {
                try
                {
                    Bench.Run(wire, new BenchPlan(32, 1, 60000, 4320, "cancel"), null, stop.Token,
                              (i, t, v) => stop.Cancel());
                    throw new Exception("取消无效");
                }
                catch (OperationCanceledException)
                {
                }
            }
        }
    }
    static int TestDevice(string[] args)
    {
        using (var proc = Process.Start(new ProcessStartInfo(args[1]) { UseShellExecute = false, CreateNoWindow = true,
                                                                        RedirectStandardInput = true,
                                                                        RedirectStandardError = true,
                                                                        RedirectStandardOutput = true }))
        {
            Func<byte[], byte[]> step = p =>
            {
                proc.StandardInput.WriteLine(BitConverter.ToString(p).Replace("-", ""));
                proc.StandardInput.Flush();
                var line = proc.StandardOutput.ReadLine();
                if (line == null) throw new IOException("模拟设备提前退出 " + proc.StandardError.ReadToEnd());
                var data = new byte[line.Length / 2];
                for (int j = 0; j < data.Length; j++)
                    data[j] = Convert.ToByte(line.Substring(2 * j, 2), 16);
                return data;
            };
            string root = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "checks");
            CheckLog(root);
            CheckPower(root);
            using (var log = new TraceBook()) using (var w = new Wire("", 0, 1, CancellationToken.None, step, log))
            {
                log.Start(root);
                Action<int, string> progress = (i, t) =>
                {};
                if (w.Echo(Codec.Input("00 FF 2B2B2B 0D 0A", true, 0), 1, progress) != 1 ||
                    w.Echo(new byte[128], 1, progress) != 1)
                    return 4;
                var wave = w.Fetch((i, s) =>
                                   {});
                if (wave.ConfirmWarning != null || wave.Id != 23 || wave.Read(0, 7679) != 3583 || wave.Read(4, 511) != 2047) return 3;
                CheckWave(wave, log.Folder);
                Snapshot snapshot = null;
                Bench.Monitor(w, log.Folder, CancellationToken.None, 250, false, (data, when) => snapshot = data);
                var monitorCsv = Directory.GetFiles(log.Folder, "monitor_*.csv")[0];
                if (!File.ReadAllLines(monitorCsv) [1].EndsWith(",2000,2001,2002,2003,2004")) return 10;
                if (!snapshot.Valid || snapshot.Frames != 123456 || snapshot.Values[4] != 2004 ||
                    snapshot.MainHz != 1000000 || snapshot.AuxHz != 12800 || snapshot.Mcu != "MCU-test" ||
                    snapshot.Server != "SLE-test")
                    return 6;
                var before = Parameters.Read(w);
                var values = (uint[])before.Values.Clone();
                values[0] = 15;
                values[12] = 3;
                var changed = before.Apply(w, values, 0);
                if (changed.Values[0] != 15 || changed.Values[12] != 3 || (changed.Flags & 1) != 0) return 11;
                try
                {
                    before.Apply(w, before.Values, 0);
                    return 12;
                }
                catch (InvalidDataException)
                {
                }
                var stored = changed.Apply(w, values, 1);
                if (stored.Apply(w, values, 1).Revision != stored.Revision) return 13;
                if (stored.Apply(w, values, 3).Values[0] != 10) return 14;
                string mismatch = "";
                if (w.Echo(new byte[] { 42 }, 1, (i, t) => mismatch = t) != 0 || !mismatch.Contains("首个差异偏移 0"))
                    return 5;
                if (DeviceId.ParseGroup("+GROUP:31,1,2,0\r\nOK\r\n") != "31,1,2,0" ||
                    DeviceId.ParseGroup("+GROUP:31,1,2,0\r\n") != null) return 20;
                var initial = DeviceId.Read(w);
                var peers = new ushort[] { 1, initial.Device, 100, 0 };
                try
                {
                    initial.CheckPeers(peers, new DeviceId(2, 1, 302, 0));
                    return 21;
                }
                catch (InvalidDataException) { }
                var moved = initial.Save(w, new DeviceId(2, 1000, 502, 0));
                using (var b = new Wire("", 0, 2, CancellationToken.None, step, log))
                {
                    var second = DeviceId.Read(b);
                    if (!second.Matches(moved) || b.Monitor(1).Node != 2) return 22;
                    moved = second.Save(b, new DeviceId(3, 1000, 65535, 0));
                }
                using (var c = new Wire("", 0, 3, CancellationToken.None, step, log))
                {
                    if (!DeviceId.Read(c).Matches(moved) || c.Monitor(1).Node != 3) return 23;
                    moved = moved.Save(c, new DeviceId(1, 65535, 3201, 0));
                }
                if (!DeviceId.Read(w).Matches(moved)) return 24;
                if (args.Length == 3)
                {
                    var img = File.ReadAllBytes(args[2]);
                    var legacy = (byte[])img.Clone();
                    legacy[1032] ^= 1;
                    try { Wire.CheckImage(legacy); return 26; }
                    catch (InvalidDataException) { }
                    var begin = Wire.Words(99, Wire.Target, (uint)img.Length, Wire.Crc(img, img.Length, 0xedb88320));
                    w.Call(0x48, begin);
                    var first = new byte[136];
                    Wire.Words(99, 0).CopyTo(first, 0);
                    Array.Copy(img, 0, first, 8, 128);
                    w.Call(0x49, first);
                    w.Call(0x43, Wire.Words(99));
                    bool resumed = false;
                    w.Upgrade(img, (i, message) => { if (message.Contains("断点 128 /")) resumed = true; });
                    if (!resumed) return 27;
                }
                var post = DeviceId.Read(w);
                if (!post.Matches(moved) || post.Revision != moved.Revision) return 25;
                var plan = new BenchPlan(128, 10000, 0, 0, "simulation");
                var stats = Bench.Run(w, plan, log.Folder, CancellationToken.None,
                                      (i, t, x) =>
                                      {});
                if (stats.Ok != 10000 || stats.Count != 10000 || stats.Percentile(95) > stats.Percentile(99)) return 7;
                if (File.ReadAllLines(Directory.GetFiles(log.Folder, "echo_*.csv")[0]).Length != 10001) return 8;
                if (args.Length == 3)
                {
                    bool submitted = false;
                    bool dropped = false;
                    Func<byte[], byte[]> boot = p =>
                    {
                        if (p[1] == 0x4f)
                        {
                            var wrong = (byte[])p.Clone();
                            wrong[12] ^= 1;
                            if (step(wrong).Length != 0) throw new Exception("接受了损坏的握手帧");
                            Wire.Words(Wire.Crc(wrong, 16, 0x82f63b78)).CopyTo(wrong, 16);
                            if (step(wrong).Length != 0) throw new Exception("接受了不兼容的握手");
                        }
                        var response = step(p);
                        if (p[1] == 0x49 && !dropped)
                        {
                            dropped = true;
                            return new byte[0];
                        }
                        return response;
                    };
                    using (var direct = new Wire("", 115200, 1, CancellationToken.None, boot, log, null, true))
                        direct.Rescue(File.ReadAllBytes(args[2]), (i, message) => { submitted = i == 100; });
                    if (!submitted || !dropped) return 28;
                }
                CheckAnalysis(root);
                CheckRejection();
                log.Flush();
                log.Stop();
                var csv = File.ReadAllText(Path.Combine(log.Folder, "traffic.csv"));
                foreach (string marker in new[] { "ECHO 回环 应答", "CRC 错误", "未获有效回复", "GRANT", "READ 读块",
                                                  "CLOSE", "救援握手应答", "救援 WRITE 应答", "ID_SET 保存身份 应答" })
                    if (!csv.Contains(marker)) throw new Exception("缺少 " + marker);
            }
            proc.StandardInput.Close();
            proc.WaitForExit();
            return proc.ExitCode;
        }
    }
}
}
