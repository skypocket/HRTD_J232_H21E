using System;
using System.Drawing;
using System.IO;
using System.IO.Ports;
using System.Diagnostics;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace J232
{
internal sealed class PowerChart : Panel
{
    internal PowerData Data;
    internal PowerChart()
    {
        DoubleBuffered = true;
        Dock = DockStyle.Fill;
    }
    protected override void OnPaint(PaintEventArgs e)
    {
        PowerReport.Chart(e.Graphics, Font, Width, Height, Data == null ? null : Data.ChartSnapshot());
    }
}
internal sealed partial class Viewer
{
    readonly Panel powerTab = new Panel();
    readonly ComboBox meterPort = new ComboBox { Width = 93 }, meterRate = new ComboBox { Width = 84, Text = "9600" };
    readonly NumericUpDown station = Number(1, 247, 1, 1), seconds = Number(1, 86400, 60, 10),
                           supply = Number(0, 1000, 0, 1);
    readonly TextBox powerNote = new TextBox { Width = 324 }, mcuBuild = new TextBox { Width = 209 },
                     serverBuild = new TextBox { Width = 209 }, clientBuild = new TextBox { Width = 209 };
    readonly Button powerStart = Btn("开始采集"), powerEnd = Btn("停止"), powerLoad = Btn("导入 CSV"),
                    powerExport = Btn("导出报表"), powerOpen = Btn("打开报表"), readBuild = Btn("读取固件"),
                    meterRefresh = Btn("刷新");
    readonly Label powerInfo = Line(), powerStats = Line(), powerSource = Line(), powerPath = Line();
    readonly Label[] powerValues = { Line(), Line(), Line(), Line() };
    readonly PowerChart powerChart = new PowerChart();
    CancellationTokenSource powerStop;
    bool powerClosing, powerWorking;
    string versionOrigin, deviceInfo, sampleFile, reportDir;
    PowerReport captured;
    DateTime sourceTime;
    bool MeterBusy(string name)
    {
        return powerStop != null &&
               string.Equals(meterPort.Text.Trim(), name.Trim(), StringComparison.OrdinalIgnoreCase);
    }
    void MeterList()
    {
        string value = meterPort.Text;
        meterPort.Items.Clear();
        foreach (string p in SerialPort.GetPortNames())
            meterPort.Items.Add(p);
        meterPort.Text = value;
    }
    void ClearVersions()
    {
        mcuBuild.Clear();
        serverBuild.Clear();
        clientBuild.Clear();
        versionOrigin = deviceInfo = null;
        ShowOrigin();
    }
    void ShowOrigin() { powerSource.Text = versionOrigin ?? "可独立采集。测试前可读取所选相固件，或手填版本。"; }
    void SetupPower()
    {
        station.Width = 59;
        seconds.Width = 77;
        supply.DecimalPlaces = 3;
        supply.Increment = 0.1M;
        meterRate.Items.AddRange(new object[] { "4800", "9600", "19200", "38400", "57600", "115200" });
        MeterList();
        var page = Stack(45, 39, 43, 36, 78, 30, 0, 32, 43, 29);
        powerTab.Controls.Add(page);
        Primary(powerStart);
        page.Controls.Add(Strip(LabelOf("PM9817D"), meterPort, meterRefresh, LabelOf("波特率"), meterRate,
                                LabelOf("站号"), station, LabelOf("秒"), seconds, powerStart, powerEnd));
        page.Controls.Add(Strip(LabelOf("工况"), powerNote, LabelOf("固定电压 V"), supply,
                                LabelOf("0 使用仪表电压，手填则估算功耗")));
        page.Controls.Add(
            Strip(LabelOf("MCU"), mcuBuild, LabelOf("Server"), serverBuild, LabelOf("Client"), clientBuild, readBuild));
        page.Controls.Add(powerSource);
        var band =
            new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 4, RowCount = 1, Margin = Padding.Empty };
        string[] labels = { "当前电流   mA", "平均电流   mA", "当前电压   V", "平均功率   mW" };
        for (int i = 0; i < 4; i++)
        {
            band.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 25));
            var metric = Stack(26, 0);
            metric.Padding = new Padding(10, 2, 0, 2);
            metric.BackColor = Color.FromArgb(239, 247, 248);
            var title = Line();
            title.Text = labels[i];
            metric.Controls.Add(title);
            powerValues[i].TextAlign = ContentAlignment.TopLeft;
            powerValues[i].Font = new Font("Segoe UI", 16, FontStyle.Bold);
            powerValues[i].ForeColor = Teal;
            powerValues[i].Text = "—";
            metric.Controls.Add(powerValues[i]);
            band.Controls.Add(metric);
        }
        page.Controls.Add(band);
        page.Controls.Add(powerStats);
        page.Controls.Add(powerChart);
        powerInfo.ForeColor = Teal;
        page.Controls.Add(powerInfo);
        page.Controls.Add(
            Strip(powerLoad, powerExport, powerOpen, LabelOf("自动保存原始 CSV、统计 CSV 和可打印的 HTML 报表")));
        page.Controls.Add(powerPath);
        powerStats.Text = "电流趋势   /   mA";
        powerInfo.Text = "功耗仪和星闪需使用不同的串口。可先启动功耗采集，再运行回环或压力测试。";
        powerPath.Text = Path.Combine(TraceBook.Home, "Power");
        foreach (var box in new[] { mcuBuild, serverBuild, clientBuild })
            box.TextChanged += (s, e) =>
            {
                versionOrigin = "手填版本";
                deviceInfo = null;
                ShowOrigin();
            };
        com.TextChanged += (s, e) => ClearVersions();
        baud.TextChanged += (s, e) => ClearVersions();
        phase.SelectedIndexChanged += (s, e) => ClearVersions();
        meterRefresh.Click += (s, e) => MeterList();
        readBuild.Click += async (s, e) =>
        {
            ClearVersions();
            await Run(null, job: ReadBuildInfo, title: "读取固件版本");
        };
        powerStart.Click += async (s, e) => await CapturePower();
        powerEnd.Click += (s, e) =>
        {
            if (powerStop != null)
            {
                powerStop.Cancel();
                powerEnd.Enabled = false;
            }
        };
        powerLoad.Click += async (s, e) => await ImportPower();
        powerExport.Click += async (s, e) => await ExportPower();
        powerOpen.Click += (s, e) =>
        {
            try
            {
                Process.Start(Path.Combine(reportDir, "report.html"));
            }
            catch (Exception ex)
            {
                status.Text = ex.Message;
            }
        };
        supply.ValueChanged += (s, e) =>
        {
            if (powerChart.Data != null && captured == null && powerStop == null)
            {
                powerChart.Data.Supply = (double)supply.Value;
                RenderPower();
            }
        };
        var pulse = new System.Windows.Forms.Timer { Interval = 200 };
        pulse.Tick += (s, e) =>
        {
            if (powerStop != null && powerTab.Visible) RenderPower();
        };
        pulse.Start();
        Disposed += (s, e) => pulse.Dispose();
        FormClosing += (s, e) =>
        {
            if (powerWorking)
            {
                powerClosing = e.Cancel = true;
                if (powerStop != null) powerStop.Cancel();
            }
        };
        ShowOrigin();
    }
    void ReadBuildInfo(Wire wire, string dir, CancellationToken token)
    {
        var snap = wire.Monitor(3);
        DeviceId identity = null;
        try { identity = DeviceId.Read(wire, 1); }
        catch (TimeoutException) { }
        catch (InvalidDataException) { }
        string client = wire.ClientVersion();
        token.ThrowIfCancellationRequested();
        Invoke((Action)(() =>
        {
            mcuBuild.Text = snap.Mcu;
            serverBuild.Text = snap.Server;
            clientBuild.Text = client ?? "";
            deviceInfo = (identity == null ? phase.Text : identity.ToString()) + " · " + com.Text + " · " + baud.Text + " bit/s · ADC " + snap.MainHz + " / " +
                         snap.AuxHz + " S/s";
            versionOrigin = "设备读回   " + phase.Text + "   " + DateTimeOffset.Now.ToString("yyyy-MM-dd HH:mm:ss zzz") +
                (string.IsNullOrWhiteSpace(snap.Server) ? "   ·   未读到 Server 版本" : "") +
                (string.IsNullOrWhiteSpace(client) ? "   ·   未读到 Client 版本" : "");
            ShowOrigin();
            status.Text = "已更新版本信息，请等待设备进入待测工况后再开始采集。";
        }));
    }
    void EnablePower()
    {
        bool ready = !powerWorking;
        powerStart.Enabled = powerLoad.Enabled = readBuild.Enabled = ready && stop == null;
        powerEnd.Enabled = powerStop != null && !powerStop.IsCancellationRequested;
        powerOpen.Enabled = ready && reportDir != null;
        powerExport.Enabled = ready && sampleFile != null;
        powerNote.Enabled = supply.Enabled = meterPort.Enabled = meterRate.Enabled = meterRefresh.Enabled =
            station.Enabled = seconds.Enabled = mcuBuild.Enabled = serverBuild.Enabled = clientBuild.Enabled = ready;
        if (!ready) com.Enabled = baud.Enabled = refresh.Enabled = phase.Enabled = upgrade.Enabled = false;
    }
    void WorkPower(bool busy)
    {
        powerWorking = busy;
        EnableControls();
        if (!busy && powerClosing)
        {
            powerClosing = false;
            Close();
        }
    }
    void RenderPower()
    {
        var d = powerChart.Data;
        if (d == null) return;
        lock (d)
        {
            bool valid = d.Good > 0 && d.LastError == null;
            powerValues[0].Text = PowerData.F(d.Current, valid);
            powerValues[1].Text = PowerData.F(d.Mean);
            powerValues[2].Text = PowerData.F(d.Voltage, valid);
            powerValues[3].Text = PowerData.F(d.MeanPower, d.HasVoltage);
            powerStats.Text = "电流趋势   /   mA       峰值  " + PowerData.F(d.High, d.Good > 0) + " mA       电量  " +
                              PowerData.F(d.Mah, d.Covered > 0) + " mAh       能量  " +
                              PowerData.F(d.Mwh, d.HasVoltage && d.Covered > 0) + " mWh";
            powerInfo.Text = string.Format(
                "{0:0.0} s     有效积分 {1:0.0} s     成功 {2}     失败 {3}     仪表刷新 {4}     {5}", d.Elapsed / 1000,
                d.Covered / 1000, d.Good, d.Count - d.Good, d.Refresh == 0 ? "未知" : d.Refresh + " ms",
                d.LastError ?? (d.Supply > 0   ? "按 " + PowerData.F(d.Supply) + " V 估算"
                                : d.Good == 0  ? "等待应答"
                                : d.HasVoltage ? (d.Zeros == 0 ? "仪表实测" : "仪表实测，含 " + d.Zeros + " 次 0 V")
                                               : "电压全为 0 V，请检查电压接线"));
        }
        powerChart.Invalidate();
    }
    PowerReport Metadata()
    {
        return new PowerReport { Mcu = mcuBuild.Text,    Server = serverBuild.Text, Client = clientBuild.Text,
                                 Origin = versionOrigin, Device = deviceInfo,       Notes = powerNote.Text };
    }
    async Task CapturePower()
    {
        string port = meterPort.Text.Trim().ToUpperInvariant();
        int rate;
        if (!System.Text.RegularExpressions.Regex.IsMatch(port, @"^COM[1-9][0-9]*$") ||
            !int.TryParse(meterRate.Text, out rate) || rate < 1200 || rate > 921600)
        {
            status.Text = "请先填写功耗仪串口和波特率";
            return;
        }
        if (terminal != null && string.Equals(terminal.PortName, port, StringComparison.OrdinalIgnoreCase))
        {
            status.Text = "该串口已连接星闪，请选择独立功耗仪串口";
            return;
        }
        var report = Metadata();
        report.Port = port;
        var settings =
            new Meter.Settings { Port = port, Baud = rate, Slave = (int)station.Value, Seconds = (int)seconds.Value };
        var live = new PowerData((double)supply.Value);
        powerStop = new CancellationTokenSource();
        var token = powerStop.Token;
        WorkPower(true);
        powerChart.Data = live;
        sampleFile = reportDir = null;
        captured = report;
        RenderPower();
        try
        {
            string dir = PowerReport.Folder(Path.Combine(TraceBook.Home, "Power"));
            settings.Path = Path.Combine(dir, "samples.csv");
            powerPath.Text = "采集中    " + dir;
            string failure = null;
            try
            {
                await Task.Run(() => Meter.Capture(settings, token,
                                                   s =>
                                                   { lock (live) live.Add(s); }));
            }
            catch (Exception ex)
            {
                failure = ex.Message;
            }
            report.Outcome = failure != null                 ? "采集中断 · " + failure
                             : token.IsCancellationRequested ? "手动停止"
                                                             : "定时结束";
            powerPath.Text = report.Outcome + "    " + dir;
            if (live.Count == 0)
            {
                status.Text = failure ?? "未收到轮询记录";
                return;
            }
            sampleFile = settings.Path;
            sourceTime = File.GetLastWriteTimeUtc(sampleFile);
            var saved = await Task.Run(() =>
                                       {
                                           var data = PowerData.Load(settings.Path, live.Supply);
                                           report.Write(dir, data);
                                           return data;
                                       });
            reportDir = dir;
            powerChart.Data = saved;
            status.Text = "功耗报表已保存    " + dir;
            ClearVersions();
            powerSource.Text = "本次版本已归档，下一次测试前可重新读取。";
        }
        catch (Exception ex)
        {
            status.Text = "采集或生成报表失败    " + ex.Message;
        }
        finally
        {
            powerStop.Dispose();
            powerStop = null;
            RenderPower();
            WorkPower(false);
        }
    }
    async Task ImportPower()
    {
        using (var dlg = new OpenFileDialog { Filter = "PM9817D 原始记录|*.csv" })
        {
            if (dlg.ShowDialog() != DialogResult.OK) return;
            string file = dlg.FileName;
            WorkPower(true);
            try
            {
                var time = File.GetLastWriteTimeUtc(file);
                var d = await Task.Run(() => PowerData.Load(file, 0));
                powerChart.Data = d;
                captured = null;
                sampleFile = file;
                sourceTime = time;
                reportDir = null;
                ClearVersions();
                supply.Value = 0;
                powerNote.Text = Path.GetFileNameWithoutExtension(file);
                powerPath.Text = "历史记录    " + file;
                status.Text = "已导入原始 CSV。可补填当时的固件版本及工况，再导出报表。";
                RenderPower();
            }
            catch (Exception ex)
            {
                status.Text = ex.Message;
            }
            finally
            {
                WorkPower(false);
            }
        }
    }
    async Task ExportPower()
    {
        using (var dlg = new FolderBrowserDialog { Description = "选择报表存放目录，将创建独立子目录" })
        {
            if (dlg.ShowDialog() != DialogResult.OK) return;
            string parent = dlg.SelectedPath;
            WorkPower(true);
            try
            {
                var report = captured ?? Metadata();
                if (captured == null)
                {
                    if (deviceInfo != null)
                        throw new InvalidOperationException("历史数据请手填当时版本，不能关联当前设备读数。");
                    report.Outcome = "历史导入";
                    report.Source = Path.GetFileName(sampleFile);
                }
                if (File.GetLastWriteTimeUtc(sampleFile) != sourceTime)
                    throw new IOException("原始文件已更改，请重新导入");
                double v = powerChart.Data.Supply;
                reportDir = await Task.Run(() => report.CopyTo(sampleFile, parent, v));
                powerPath.Text = "报表已导出    " + reportDir;
                status.Text = "已保存原始记录和报表    " + reportDir;
            }
            catch (Exception ex)
            {
                status.Text = ex.Message;
            }
            finally
            {
                WorkPower(false);
            }
        }
    }
    void PreviewPower()
    {
        Navigate(powerTab);
        meterPort.Text = "COM3";
        mcuBuild.Text = "v0.7.0";
        serverBuild.Text = clientBuild.Text = "v0.6.0";
        powerNote.Text = "低功耗 · 32 MHz · 回环测试";
        powerSource.Text = "模拟数据    ·    A 相    ·    未连接设备";
        var d = new PowerData(0);
        for (int i = 1; i <= 600; i++)
            d.Add(new Meter.Sample { ElapsedMs = i * 100, RefreshMs = 100,
                                     Current = (float)((4.6 + 0.12 * Math.Sin(i * 0.52) + 0.07 * Math.Cos(i * 4.5) +
                                                        (i % 105 < 16 ? 3.7 : 0)) /
                                                       1000),
                                     Voltage = (float)(3.3 + 0.01 * Math.Cos(i)) });
        powerChart.Data = d;
        RenderPower();
        powerInfo.Text = powerInfo.Text.Replace("仪表实测", "模拟读数");
        powerPath.Text = "示例预览    ·    未保存";
    }
}
}
