using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.Globalization;
using System.IO;
using System.IO.Ports;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;
#if !J232_VIEWER
using System.Windows.Forms.DataVisualization.Charting;
#endif

internal static class Meter
{
    private static readonly CultureInfo Invariant = CultureInfo.InvariantCulture;
    private const ushort VoltageRegister = 0x0100;
    private const ushort UpdateRegister = 0x004C;
    internal const string CsvHeader = "sequence,poll_started_local,request_local,response_local,elapsed_ms,round_trip_ms,voltage_v,current_a,status,baud,slave,refresh_ms";

    internal sealed class Settings
    {
        internal string Port, Path;
        internal int Baud, Slave, Seconds;
    }

    internal sealed class Sample
    {
        internal int Sequence, RefreshMs;
        internal double ElapsedMs;
        internal float Voltage, Current;
        internal string Error;
    }

    private static ushort Crc(byte[] data, int count)
    {
        ushort crc = 0xFFFF;
        for (int i = 0; i < count; ++i)
        {
            crc ^= data[i];
            for (int bit = 0; bit < 8; ++bit)
                crc = (ushort)((crc >> 1) ^ ((crc & 1) != 0 ? 0xA001 : 0));
        }
        return crc;
    }

    private static byte[] Request(int slave, ushort address, byte registers)
    {
        byte[] frame = { (byte)slave, 3, (byte)(address >> 8), (byte)address, 0, registers, 0, 0 };
        ushort crc = Crc(frame, 6);
        frame[6] = (byte)crc;
        frame[7] = (byte)(crc >> 8);
        return frame;
    }

    private static uint Word32(byte[] bytes, int offset)
    {
        return ((uint)bytes[offset] << 24) | ((uint)bytes[offset + 1] << 16) |
               ((uint)bytes[offset + 2] << 8) | bytes[offset + 3];
    }

    private static float Float32(byte[] bytes, int offset)
    {
        return BitConverter.ToSingle(BitConverter.GetBytes(Word32(bytes, offset)), 0);
    }

    private static byte[] Receive(SerialPort port, byte slave, byte dataLength)
    {
        var candidate = new List<byte>();
        var timeout = Stopwatch.StartNew();
        bool badCrc = false;

        while (timeout.ElapsedMilliseconds < 350)
        {
            try { candidate.Add((byte)port.ReadByte()); }
            catch (TimeoutException) { continue; }

            while (candidate.Count >= 3)
            {
                bool exception = candidate[1] == 0x83;
                if (candidate[0] != slave || (!exception && (candidate[1] != 3 || candidate[2] != dataLength)))
                {
                    candidate.RemoveAt(0);
                    continue;
                }

                int size = exception ? 5 : dataLength + 5;
                if (candidate.Count < size)
                    break;

                byte[] frame = candidate.GetRange(0, size).ToArray();
                if (Crc(frame, size - 2) != (frame[size - 2] | frame[size - 1] << 8))
                {
                    badCrc = true;
                    candidate.RemoveAt(0);
                    continue;
                }
                if (exception)
                    throw new InvalidDataException("modbus_exception_" + frame[2].ToString("X2", Invariant));
                return frame;
            }
        }
        throw new InvalidDataException(badCrc ? "crc_error" : "timeout");
    }

    private static int ReadRefresh(SerialPort port, int slave)
    {
        byte[] query = Request(slave, UpdateRegister, 2);
        try
        {
            port.Write(query, 0, query.Length);
            uint index = Word32(Receive(port, (byte)slave, 4), 3);
            int[] intervals = { 100, 250, 500, 1000, 2000, 5000 };
            return index < intervals.Length ? intervals[index] : 0;
        }
        catch (InvalidDataException) { return 0; }
    }

    private static string Stamp(DateTimeOffset time)
    {
        return time.ToString("yyyy-MM-dd HH:mm:ss.fff zzz", Invariant);
    }

    internal static void Capture(Settings settings, CancellationToken cancel, Action<Sample> update)
    {
        if (settings.Baud < 1200 || settings.Baud > 921600 || settings.Slave < 1 ||
            settings.Slave > 247 || settings.Seconds < 1)
            throw new ArgumentException("波特率、站号或采集时长无效。");

        using (var port = new SerialPort(settings.Port, settings.Baud, Parity.None, 8, StopBits.One))
        {
            port.ReadTimeout = 30;
            port.WriteTimeout = 300;
            port.Open();

            using (var file = new FileStream(settings.Path, FileMode.CreateNew, FileAccess.Write, FileShare.Read))
            using (var writer = new StreamWriter(file, new UTF8Encoding(true)))
            {
                writer.AutoFlush = true;
                writer.WriteLine(CsvHeader);
                port.DiscardInBuffer();

                // RTU 帧之间的最小空闲时间。实际轮询频率也取决于仪表应答速度。
                double gapMs = settings.Baud > 19200 ? 1.75 : 35000.0 / settings.Baud;
                int refreshMs = ReadRefresh(port, settings.Slave);
                byte[] query = Request(settings.Slave, VoltageRegister, 4);
                var clock = Stopwatch.StartNew();
                DateTimeOffset anchor = DateTimeOffset.Now;
                double nextRequestMs = gapMs;
                int sequence = 0;

                while (!cancel.IsCancellationRequested && clock.Elapsed.TotalSeconds < settings.Seconds)
                {
                    double remaining = nextRequestMs - clock.Elapsed.TotalMilliseconds;
                    if (remaining > 0 && cancel.WaitHandle.WaitOne((int)Math.Ceiling(remaining)))
                        break;
                    if (clock.Elapsed.TotalSeconds >= settings.Seconds || cancel.IsCancellationRequested)
                        break;

                    var sample = new Sample { Sequence = ++sequence, RefreshMs = refreshMs };
                    double sent = clock.Elapsed.TotalMilliseconds;
                    try
                    {
                        port.Write(query, 0, query.Length);
                        byte[] response = Receive(port, (byte)settings.Slave, 8);
                        sample.Voltage = Float32(response, 3);
                        sample.Current = Float32(response, 7);
                        if (float.IsNaN(sample.Voltage) || float.IsInfinity(sample.Voltage) ||
                            float.IsNaN(sample.Current) || float.IsInfinity(sample.Current))
                            sample.Error = "invalid_value";
                    }
                    catch (InvalidDataException ex)
                    {
                        sample.Error = ex.Message;
                        port.DiscardInBuffer();
                    }
                    catch (TimeoutException) { sample.Error = "write_timeout"; }
                    double received = clock.Elapsed.TotalMilliseconds;
                    nextRequestMs = received + gapMs;
                    sample.ElapsedMs = received;
                    writer.WriteLine(string.Format(Invariant, "{0},{1},{2},{3},{4:F3},{5:F3},{6},{7},{8},{9},{10},{11}",
                        sequence, Stamp(anchor), Stamp(anchor.AddTicks((long)(sent * TimeSpan.TicksPerMillisecond))),
                        Stamp(anchor.AddTicks((long)(received * TimeSpan.TicksPerMillisecond))),
                        received, received - sent,
                        sample.Error == null ? sample.Voltage.ToString("R", Invariant) : "",
                        sample.Error == null ? sample.Current.ToString("R", Invariant) : "",
                        sample.Error ?? "ok", settings.Baud, settings.Slave, refreshMs == 0 ? "" : refreshMs.ToString(Invariant)));
                    if (update != null)
                        update(sample);
                }
            }
        }
    }

    // 固定向量覆盖文档示例、连续寄存器请求和高字在前的浮点解码。
    internal static void SelfTest()
    {
        if (BitConverter.ToString(Request(1, 0x1000, 2)) != "01-03-10-00-00-02-C0-CB" ||
            BitConverter.ToString(Request(1, VoltageRegister, 4)) != "01-03-01-00-00-04-45-F5" ||
            Float32(new byte[] { 0x3F, 0x80, 0, 0 }, 0) != 1.0f ||
            Float32(new byte[] { 0xBF, 0, 0, 0 }, 0) != -0.5f)
            throw new InvalidOperationException("Modbus self-test failed.");
    }

#if J232_VIEWER
}
#else
    [STAThread]
    private static int Main(string[] args)
    {
        if (args.Length > 0)
        {
            try
            {
                if (args.Length == 1 && args[0] == "--self-test")
                {
                    SelfTest();
                    return 0;
                }
                if (args.Length != 5)
                    return 2;
                Capture(new Settings { Port = args[0], Baud = int.Parse(args[1]), Slave = int.Parse(args[2]),
                    Seconds = int.Parse(args[3]), Path = args[4] }, CancellationToken.None, null);
                return 0;
            }
            catch (Exception ex)
            {
                if (args.Length == 5)
                    File.WriteAllText(args[4] + ".error.txt", ex.Message, Encoding.UTF8);
                return 1;
            }
        }

        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        Application.Run(new MonitorForm());
        return 0;
    }
}

internal sealed class MonitorForm : Form
{
    private readonly TextBox port = new TextBox { Text = "COM3", Width = 66 };
    private readonly NumericUpDown baud = new NumericUpDown { Minimum = 1200, Maximum = 921600, Value = 9600, Width = 88 };
    private readonly NumericUpDown slave = new NumericUpDown { Minimum = 1, Maximum = 247, Value = 1, Width = 50 };
    private readonly NumericUpDown seconds = new NumericUpDown { Minimum = 1, Maximum = 86400, Value = 60, Width = 76 };
    private readonly Button start = new Button { Text = "开始采集", AutoSize = true };
    private readonly Button stop = new Button { Text = "停止", AutoSize = true, Enabled = false };
    private readonly Label status = new Label { Dock = DockStyle.Fill, AutoEllipsis = true, TextAlign = ContentAlignment.MiddleLeft };
    private readonly Chart chart = new Chart { Dock = DockStyle.Fill };
    private readonly Series voltage = new Series("电压 V") { ChartType = SeriesChartType.FastLine, Color = Color.RoyalBlue };
    private readonly Series current = new Series("电流 A") { ChartType = SeriesChartType.FastLine, Color = Color.DarkOrange, YAxisType = AxisType.Secondary };
    private CancellationTokenSource cancel;
    private int validCount, errorCount;
    private readonly List<Meter.Sample> pending = new List<Meter.Sample>(100);
    private readonly System.Windows.Forms.Timer repaint = new System.Windows.Forms.Timer { Interval = 150 };

    internal MonitorForm()
    {
        Text = "PM9817D 电压与电流采集";
        Width = 960;
        Height = 560;
        MinimumSize = new Size(720, 390);
        Font = new Font("Microsoft YaHei UI", 9);
        var layout = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 3, Padding = new Padding(12) };
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 46));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 33));
        var toolbar = new FlowLayoutPanel { Dock = DockStyle.Fill, WrapContents = false };
        foreach (Control control in new Control[] { LabelFor("串口"), port, LabelFor("波特率"), baud,
                 LabelFor("站号"), slave, LabelFor("采集秒数"), seconds, start, stop })
            toolbar.Controls.Add(control);
        var axes = new ChartArea();
        axes.AxisX.Title = "相对采集起点（s）";
        axes.AxisY.Title = "电压（V）";
        axes.AxisY2.Title = "电流（A）";
        chart.ChartAreas.Add(axes);
        chart.Legends.Add(new Legend());
        chart.Series.Add(voltage);
        chart.Series.Add(current);
        status.Text = "选择串口后开始采集。采集值和主机时间戳将写入 CSV。";
        layout.Controls.Add(toolbar, 0, 0);
        layout.Controls.Add(chart, 0, 1);
        layout.Controls.Add(status, 0, 2);
        Controls.Add(layout);
        start.Click += async (sender, e) => await StartCapture();
        stop.Click += (sender, e) => cancel.Cancel();
        repaint.Tick += (sender, e) => DrawSamples();
        FormClosing += (sender, e) => { if (cancel != null) { cancel.Cancel(); e.Cancel = true; } };
    }

    private static Label LabelFor(string name)
    {
        return new Label { Text = name, AutoSize = true, Margin = new Padding(6, 8, 1, 0) };
    }

    private void QueueSample(Meter.Sample sample)
    {
        lock (pending) { pending.Add(sample); }
    }

    private void DrawSamples()
    {
        Meter.Sample[] batch;
        lock (pending)
        {
            if (pending.Count == 0)
                return;
            batch = pending.ToArray();
            pending.Clear();
        }
        foreach (Meter.Sample sample in batch)
        {
            if (sample.Error != null)
            {
                ++errorCount;
                var v = new DataPoint(sample.ElapsedMs / 1000.0, 0) { IsEmpty = true };
                var c = new DataPoint(sample.ElapsedMs / 1000.0, 0) { IsEmpty = true };
                voltage.Points.Add(v);
                current.Points.Add(c);
            }
            else
            {
                ++validCount;
                voltage.Points.AddXY(sample.ElapsedMs / 1000.0, sample.Voltage);
                current.Points.AddXY(sample.ElapsedMs / 1000.0, sample.Current);
            }
            if (voltage.Points.Count > 900)
            {
                voltage.Points.RemoveAt(0);
                current.Points.RemoveAt(0);
            }
        }
        Meter.Sample last = batch[batch.Length - 1];
        string latest = last.Error ?? string.Format("{0:G6} V  /  {1:G6} A", last.Voltage, last.Current);
        status.Text = string.Format("{0}    有效 {1}    失败 {2}    仪表刷新 {3}",
            latest, validCount, errorCount, last.RefreshMs == 0 ? "未知" : last.RefreshMs + " ms");
    }

    private async Task StartCapture()
    {
        using (var save = new SaveFileDialog { Filter = "CSV 文件|*.csv", OverwritePrompt = false,
               FileName = "PM9817D_" + DateTime.Now.ToString("yyyyMMdd_HHmmss") + ".csv" })
        {
            if (save.ShowDialog(this) != DialogResult.OK)
                return;
            var settings = new Meter.Settings { Port = port.Text.Trim(), Baud = (int)baud.Value, Slave = (int)slave.Value,
                Seconds = (int)seconds.Value, Path = save.FileName };
            voltage.Points.Clear();
            current.Points.Clear();
            validCount = errorCount = 0;
            cancel = new CancellationTokenSource();
            start.Enabled = false;
            stop.Enabled = true;
            repaint.Start();
            try
            {
                status.Text = "正在打开 " + settings.Port + "…";
                await Task.Run(() => Meter.Capture(settings, cancel.Token, QueueSample));
                DrawSamples();
                status.Text = string.Format("已保存 {0}    有效 {1}    失败 {2}", settings.Path, validCount, errorCount);
            }
            catch (Exception ex) { status.Text = ex.Message; }
            finally
            {
                repaint.Stop();
                cancel.Dispose();
                cancel = null;
                start.Enabled = true;
                stop.Enabled = false;
            }
        }
    }
}
#endif
