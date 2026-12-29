using System;
using System.IO;
using System.Text;
using System.Threading;
using System.Diagnostics;
using System.Globalization;
using System.Linq;

namespace J232
{
internal sealed class BenchPlan
{
    public readonly int Size, Rounds, Delay, Minutes;
    public readonly string Source;
    internal BenchPlan(int size, int rounds, int delay, int minutes, string source)
    {
        if (size < 1 || size > 128 || rounds < 1 || rounds > 100000 || delay < 0 || delay > 60000 || minutes < 0 ||
            minutes > 4320)
            throw new ArgumentOutOfRangeException();
        Size = size;
        Rounds = rounds;
        Delay = delay;
        Minutes = minutes;
        Source = source;
    }
    internal string Description
    {
        get {
            return Source + "   " + Size + " B   " + (Minutes > 0 ? Minutes + " 分钟" : Rounds + " 轮") + "   间隔 " +
                   Delay + " ms";
        }
    }
}
// 长时间运行只保留 0.1 ms 直方图，逐轮明细单独落盘。
internal sealed class BenchStats
{
    readonly int[] histogram = new int[20001];
    public int Ok, Timeout, Different, Rejected;
    public double Sum, Min = double.MaxValue, Max, Seconds;
    public int Count
    {
        get {
            return Ok + Timeout + Different + Rejected;
        }
    }
    internal void Success(double ms)
    {
        ++Ok;
        Sum += ms;
        Min = Math.Min(Min, ms);
        Max = Math.Max(Max, ms);
        histogram[(int)Math.Min(20000, Math.Round(ms * 10))]++;
    }
    internal double Percentile(int p)
    {
        long remaining = ((long)Ok * p + 99) / 100;
        for (int i = 0; i < histogram.Length; i++)
            if ((remaining -= histogram[i]) <= 0) return i / 10.0;
        return 0;
    }
    internal string Summary(int size)
    {
        var inv = CultureInfo.InvariantCulture;
        string result = string.Format(
            inv, "完成 {0:N0}    一致 {1:N0}    超时 {2:N0}    差异 {3:N0}    拒绝 {4:N0}    成功率 {5:F2}%", Count, Ok,
            Timeout, Different, Rejected, 100.0 * Ok / Math.Max(Count, 1));
        if (Ok == 0) return result + "\r\n尚无成功样本";
        return result + string.Format(inv,
                                      "\r\n往返时间（ms）    最小 {0:F2}    平均 {1:F2}    P50 {2:F1}    P95 {3:F1}  " +
                                          "  P99 {4:F1}    最大 {5:F2}\r\n经过 {6:F1} s    有效回传 {7:F1} B/s",
                                      Min, Sum / Ok, Percentile(50), Percentile(95), Percentile(99), Max, Seconds,
                                      Ok * (double)size / Math.Max(Seconds, 0.001));
    }
}
internal static class Bench
{
    internal static void Monitor(Wire link, string dir, CancellationToken token, int gap, bool continuous,
                                 Action<Snapshot, DateTime> render)
    {
        string name = "monitor_" + DateTime.Now.ToString("yyyyMMdd_HHmmss_fff") + ".csv";
        using (var file = dir == null ? null : new StreamWriter(Path.Combine(dir, name), false, new UTF8Encoding(true)))
        {
            if (file != null)
            {
                file.AutoFlush = true;
                file.WriteLine("本机时间,节点,标志,纪元,帧数,重启,捕获丢失,故障数,PPS,发送错误,接收溢出,协议错误," +
                               "行波电流,电池电压,暂态电流,电场,工频电流");
            }
            do
            {
                Snapshot snap;
                try
                {
                    snap = link.Monitor(continuous ? 1 : 3);
                }
                catch (TimeoutException)
                {
                    if (!continuous) throw;
                    render(null, DateTime.Now);
                    continue;
                }
                var when = DateTime.Now;
                if (file != null)
                    file.WriteLine(string.Join(",", when.ToString("yyyy-MM-dd HH:mm:ss.fff"), snap.Node, snap.Flags,
                                               snap.Epoch, snap.Frames, snap.Restarts, snap.Lost, snap.Faults, snap.Pps,
                                               snap.TxErrors, snap.Overruns, snap.ProtocolErrors,
                                               snap.Valid ? string.Join(",", snap.Values) : ",,,,"));
                render(snap, when);
                if (!continuous) break;
            } while (!token.WaitHandle.WaitOne(gap));
            token.ThrowIfCancellationRequested();
        }
    }
    internal static BenchStats Run(Wire wire, BenchPlan plan, string directory, CancellationToken token,
                                   Action<int, string, double> update)
    {
        var stats = new BenchStats();
        var rng = new Random(232);
        byte[] payload = new byte[plan.Size];
        string prefix =
            directory == null ? null : Path.Combine(directory, "echo_" + DateTime.Now.ToString("yyyyMMdd_HHmmss_fff"));
        var clock = Stopwatch.StartNew();
        string state = "中断";
        using (var csv = prefix == null ? null : new StreamWriter(prefix + ".csv", false, new UTF8Encoding(true)))
        {
            if (csv != null) csv.WriteLine("本机时间,轮次,字节,结果,耗时ms,首个差异偏移");
            try
            {
                double last = -1;
                while (plan.Minutes == 0 ? stats.Count < plan.Rounds : clock.Elapsed.TotalMinutes < plan.Minutes)
                {
                    token.ThrowIfCancellationRequested();
                    rng.NextBytes(payload);
                    string outcome;
                    int mismatch = -1;
                    double plotted = -1;
                    var watch = Stopwatch.StartNew();
                    try
                    {
                        var response = wire.Call(0x44, payload, 1);
                        watch.Stop();
                        if (payload.SequenceEqual(response))
                        {
                            outcome = "一致";
                            plotted = watch.Elapsed.TotalMilliseconds;
                            stats.Success(plotted);
                        }
                        else
                        {
                            outcome = "差异";
                            stats.Different++;
                            mismatch = 0;
                            while (mismatch < Math.Min(payload.Length, response.Length) &&
                                   payload[mismatch] == response[mismatch])
                                mismatch++;
                        }
                    }
                    catch (TimeoutException)
                    {
                        stats.Timeout++;
                        outcome = "超时";
                    }
                    catch (InvalidDataException)
                    {
                        stats.Rejected++;
                        outcome = "拒绝";
                    }
                    watch.Stop();
                    stats.Seconds = clock.Elapsed.TotalSeconds;
                    if (csv != null)
                    {
                        csv.WriteLine(string.Format(
                            CultureInfo.InvariantCulture, "{0:yyyy-MM-dd HH:mm:ss.fff},{1},{2},{3},{4:F3},{5}",
                            DateTime.Now, stats.Count, plan.Size, outcome, watch.Elapsed.TotalMilliseconds, mismatch));
                        if (stats.Count % 32 == 0 || plan.Delay >= 1000) csv.Flush();
                    }
                    double part =
                        plan.Minutes > 0 ? stats.Seconds / (60 * plan.Minutes) : stats.Count / (double)plan.Rounds;
                    if (stats.Seconds - last >= 0.16 || part >= 1)
                    {
                        update(Math.Min(100, (int)(part * 100)), stats.Summary(plan.Size), plotted);
                        last = stats.Seconds;
                    }
                    if (part < 1 && plan.Delay > 0)
                    {
                        int pause =
                            plan.Minutes == 0
                                ? plan.Delay
                                : Math.Min(plan.Delay, Math.Max(0, (int)((plan.Minutes * 60 - stats.Seconds) * 1000)));
                        if (token.WaitHandle.WaitOne(pause)) token.ThrowIfCancellationRequested();
                    }
                }
                state = "完成";
                return stats;
            }
            catch (OperationCanceledException)
            {
                state = "已取消";
                throw;
            }
            finally
            {
                stats.Seconds = clock.Elapsed.TotalSeconds;
                string text = state + "    " + plan.Description + "\r\n" + stats.Summary(plan.Size);
                if (prefix != null) File.WriteAllText(prefix + ".txt", text, new UTF8Encoding(true));
                update(state == "完成" ? 100 : 0, text, double.NaN);
            }
        }
    }
}
}
