using System;
using System.IO;
using System.Text;
using System.Diagnostics;
using System.Threading;

namespace J232
{
internal sealed partial class Viewer
{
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
                                                                        RedirectStandardOutput = true }))
        {
            Func<byte[], byte[]> step = p =>
            {
                proc.StandardInput.WriteLine(BitConverter.ToString(p).Replace("-", ""));
                proc.StandardInput.Flush();
                var line = proc.StandardOutput.ReadLine();
                if (line == null) throw new IOException("模拟设备提前退出");
                var data = new byte[line.Length / 2];
                for (int j = 0; j < data.Length; j++)
                    data[j] = Convert.ToByte(line.Substring(2 * j, 2), 16);
                return data;
            };
            string root = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "checks");
            CheckLog(root);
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
                if (wave.Id != 23 || wave.Read(0, 7679) != 3583 || wave.Read(4, 511) != 2047) return 3;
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
                if (args.Length == 3)
                    w.Upgrade(File.ReadAllBytes(args[2]), (i, s) =>
                                                          {});
                var plan = new BenchPlan(128, 10000, 0, 0, "simulation");
                var stats = Bench.Run(w, plan, log.Folder, CancellationToken.None,
                                      (i, t, x) =>
                                      {});
                if (stats.Ok != 10000 || stats.Count != 10000 || stats.Percentile(95) > stats.Percentile(99)) return 7;
                if (File.ReadAllLines(Directory.GetFiles(log.Folder, "echo_*.csv")[0]).Length != 10001) return 8;
                CheckAnalysis(root);
                CheckRejection();
                log.Flush();
                log.Stop();
                var csv = File.ReadAllText(Path.Combine(log.Folder, "traffic.csv"));
                foreach (string marker in new[] { "ECHO 回环 应答", "CRC 错误", "未获有效回复", "GRANT", "READ 读块",
                                                  "CLOSE" })
                    if (!csv.Contains(marker)) throw new Exception("缺少 " + marker);
            }
            proc.StandardInput.Close();
            proc.WaitForExit();
            return proc.ExitCode;
        }
    }
}
}
