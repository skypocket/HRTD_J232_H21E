using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Windows.Forms;
using System.Collections.Generic;
using System.Text;
using System.IO;
using System.Threading;

namespace J232
{
internal sealed class Trend : Control
{
    readonly List<double[]> points = new List<double[]>();
    readonly Color[] colors = { Color.FromArgb(0, 126, 131), Color.FromArgb(65, 102, 206), Color.FromArgb(211, 113, 28),
                                Color.FromArgb(134, 87, 162), Color.FromArgb(34, 140, 88) };
    internal bool Latency;
    internal string Caption = "等待查询";
    internal Trend()
    {
        Dock = DockStyle.Fill;
        DoubleBuffered = true;
        BackColor = Color.White;
    }
    internal void Reset(string title)
    {
        Caption = title;
        points.Clear();
        Invalidate();
    }
    internal void Push(params double[] values)
    {
        points.Add(values);
        if (points.Count > 180) points.RemoveAt(0);
        Invalidate();
    }
    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        int left = 62, top = 54, w = Width - left - 185, h = Height - top - 39;
        if (w < 60 || h < 45) return;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        using (var f = new Font(Font, FontStyle.Bold))
            g.DrawString(Latency ? "回环延迟   /   ms" : "五通道趋势   /   ADC 原码", f, Brushes.DarkSlateGray, 15, 10);
        g.DrawString(Caption, Font, Brushes.SlateGray, left + w - 175, 10);
        double limit = 4095;
        if (Latency)
        {
            limit = 10;
            foreach (var row in points)
                limit = Math.Max(limit, 10 * Math.Ceiling(row[0] / 10));
        }
        using (var grid = new Pen(Color.FromArgb(228, 235, 240)))
        {
            for (int i = 0; i <= 4; i++)
            {
                int y = top + h * i / 4;
                g.DrawLine(grid, left, y, left + w, y);
                g.DrawString((limit * (4 - i) / 4).ToString(Latency ? "0.#" : "0"), Font, Brushes.SlateGray, 10, y - 9);
            }
            for (int i = 0; i <= 6; i++)
            {
                int x = left + w * i / 6;
                g.DrawLine(grid, x, top, x, top + h);
                if (points.Count > 6)
                    g.DrawString((1 + (points.Count - 1) * i / 6).ToString(), Font, Brushes.SlateGray, x - 6,
                                 top + h + 7);
            }
        }
        if (points.Count == 0)
            g.DrawString(Latency ? "选择载荷和测试次数，开始后显示往返时间。" : "选择相别后查询设备，或载入离线示例。",
                         Font, Brushes.SlateGray, left + 24, top + h / 2);
        int series = Latency ? 1 : 5;
        for (int j = 0; j < series; j++)
        {
            int y = top + Math.Min(53, h / 5) * j;
            int x = left + w + 22;
            using (var pen = new Pen(colors[j], 1.8f)) using (var b = new SolidBrush(colors[j]))
            {
                g.FillEllipse(b, x, y + 6, 9, 9);
                g.DrawString(Latency ? "往返时间" : Wave.Names[j], Font, Brushes.DarkSlateGray, x + 16, y);
                double v = points.Count == 0 ? -1 : points[points.Count - 1][j];
                g.DrawString(v < 0 ? "—" : v.ToString(Latency ? "F2" : "F0"), Font, b, x + 100, y);
                PointF last = new PointF();
                bool connected = false;
                for (int i = 0; i < points.Count; i++)
                {
                    v = points[i][j];
                    if (v < 0)
                    {
                        connected = false;
                        continue;
                    }
                    var pt = new PointF(left + w * i / (float)Math.Max(1, points.Count - 1),
                                        top + h - (float)(v * h / limit));
                    if (connected) g.DrawLine(pen, last, pt);
                    if (!connected || i == points.Count - 1) g.FillEllipse(b, pt.X - 2.7f, pt.Y - 2.7f, 5.4f, 5.4f);
                    connected = true;
                    last = pt;
                }
            }
        }
        g.DrawString("显示点序号", Font, Brushes.SlateGray, left + w + 22, top + h + 6);
    }
}
internal sealed partial class Viewer
{
    static readonly Color Ink = Color.FromArgb(26, 49, 67), Teal = Color.FromArgb(0, 113, 119),
                          Navy = Color.FromArgb(19, 40, 57);
    readonly Panel liveTab = new Panel(), debugTab = new Panel(), stressTab = new Panel(), waveTab = new Panel(),
                   historyTab = new Panel();
    readonly Label heading = Line(), linkState = Line(), device = Line(), counters = Line(), versions = Line(),
                   report = Line(), stamp = Line();
    readonly Button probe = Btn("查询一次"), live = Btn("连续监测"), simulate = Btn("离线示例"),
                    startBench = Btn("开始测试");
    readonly Dictionary<Panel, Button> nav = new Dictionary<Panel, Button>();
    readonly Trend adc = new Trend(), latency = new Trend { Latency = true };
    readonly NumericUpDown period = Number(250, 60000, 1000, 100), size = Number(1, 128, 32, 1),
                           rounds = Number(1, 100000, 1000, 100), delay = Number(0, 60000, 100, 10),
                           duration = Number(1, 4320, 60, 1);
    readonly ComboBox mode = Choices(105);
    readonly CheckBox compact =
        new CheckBox { Text = "仅保存报告和逐轮 CSV", AutoSize = true, Padding = new Padding(4, 5, 0, 0) };
    static NumericUpDown Number(int min, int max, int val, int step)
    {
        return new NumericUpDown { Minimum = min,    Maximum = max, Value = val,
                                   Increment = step, Width = 86,    ThousandsSeparator = true };
    }
    static void Primary(Button b)
    {
        b.BackColor = b.FlatAppearance.BorderColor = Teal;
        b.ForeColor = Color.White;
        b.FlatAppearance.MouseOverBackColor = Color.FromArgb(2, 94, 99);
    }
    static TableLayoutPanel Split(int left)
    {
        var panel =
            new TableLayoutPanel { Dock = DockStyle.Fill, RowCount = 1, ColumnCount = 2, Margin = Padding.Empty };
        panel.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, left));
        panel.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        return panel;
    }
    void Navigate(Panel page)
    {
        heading.Text = nav[page].Text.Trim();
        foreach (var pair in nav)
        {
            bool active = pair.Key == page;
            pair.Key.Visible = active;
            pair.Value.BackColor = active ? Color.FromArgb(27, 77, 90) : Navy;
            pair.Value.ForeColor = active ? Color.White : Color.FromArgb(185, 204, 216);
            pair.Value.Invalidate();
        }
        page.BringToFront();
    }
    void SetupWorkspace()
    {
        Text = "J232   ·   星闪联调工作台    v0.7.4";
        BackColor = Color.FromArgb(240, 245, 248);
        ForeColor = Ink;
        var shell = Split(164);
        Controls.Add(shell);
        var rail = Stack(73, 42, 52, 52, 52, 52, 52, 52, 52, 52, 0, 46);
        rail.Margin = Padding.Empty;
        rail.BackColor = Navy;
        var brand = Line();
        brand.Text = "  J232";
        brand.Font = new Font("Segoe UI", 23, FontStyle.Bold);
        brand.ForeColor = Color.White;
        rail.Controls.Add(brand);
        var subtitle = Line();
        subtitle.Text = "    星闪联调工作台";
        subtitle.ForeColor = Color.FromArgb(118, 205, 199);
        rail.Controls.Add(subtitle);
        var host = new Panel { Dock = DockStyle.Fill, Margin = new Padding(2, 5, 2, 0) };
        string[] names = { "设备监测", "串口与透传", "压力测试", "故障录波", "历史记录", "参数设置", "功耗测试", "设备配置" };
        var pages = new[] { liveTab, debugTab, stressTab, waveTab, historyTab, settingsTab, powerTab, identityTab };
        for (int i = 0; i < pages.Length; i++)
        {
            int icon = i;
            var page = pages[i];
            page.Dock = DockStyle.Fill;
            page.BackColor = Color.White;
            page.Padding = new Padding(14);
            var b = new Button { FlatStyle = FlatStyle.Flat,
                                 Text = names[i],
                                 TextAlign = ContentAlignment.MiddleLeft,
                                 Padding = new Padding(44, 0, 0, 0),
                                 Margin = new Padding(0, 2, 0, 2),
                                 Dock = DockStyle.Fill,
                                 Font = new Font(Font.FontFamily, 10.5f),
                                 Cursor = Cursors.Hand };
            b.FlatAppearance.BorderSize = 0;
            b.FlatAppearance.MouseOverBackColor = Color.FromArgb(30, 65, 82);
            b.Click += (s, e) => Navigate(page);
            b.Paint += (s, e) =>
            {
                var g = e.Graphics;
                g.SmoothingMode = SmoothingMode.AntiAlias;
                if (b.ForeColor == Color.White) g.FillRectangle(Brushes.Turquoise, 0, 2, 3, b.Height - 4);
                using (var p = new Pen(b.ForeColor, 1.6f))
                {
                    g.TranslateTransform(19, b.Height / 2 - 9);
                    if (icon == 0)
                    {
                        g.DrawRectangle(p, 0, 1, 18, 13);
                        g.DrawLine(p, 5, 18, 13, 18);
                        g.DrawLine(p, 9, 14, 9, 18);
                    }
                    if (icon == 1)
                    {
                        g.DrawLines(p, new[] { new Point(1, 4), new Point(7, 9), new Point(1, 14) });
                        g.DrawLine(p, 9, 14, 18, 14);
                    }
                    if (icon == 2)
                    {
                        for (int j = 0; j < 4; ++j)
                            g.DrawLine(p, j * 5, 16, j * 5, new[] { 10, 5, 8, 1 }[j]);
                    }
                    if (icon == 3)
                        g.DrawLines(p, new[] { new Point(0, 10), new Point(4, 10), new Point(7, 0), new Point(11, 18),
                                               new Point(14, 10), new Point(19, 10) });
                    if (icon == 5)
                    {
                        for (int j = 0; j < 3; j++)
                        {
                            int x = j == 1 ? 12 : 4;
                            g.DrawLine(p, 0, 3 + j * 6, x - 2, 3 + j * 6);
                            g.DrawLine(p, x + 2, 3 + j * 6, 18, 3 + j * 6);
                            g.DrawEllipse(p, x - 2, 1 + j * 6, 4, 4);
                        }
                    }
                    if (icon == 7)
                    {
                        g.DrawRectangle(p, 0, 2, 19, 15);
                        g.DrawEllipse(p, 4, 5, 4, 4);
                        g.DrawArc(p, 2, 10, 8, 7, 190, 160);
                        g.DrawLine(p, 12, 7, 16, 7);
                        g.DrawLine(p, 12, 11, 16, 11);
                    }
                    if (icon == 6)
                        g.DrawLines(p, new[] { new Point(11, 0), new Point(2, 11), new Point(9, 11),
                                               new Point(7, 19), new Point(17, 7), new Point(10, 7), new Point(11, 0) });
                    if (icon == 4)
                    {
                        g.DrawEllipse(p, 0, 0, 18, 18);
                        g.DrawLine(p, 9, 4, 9, 10);
                        g.DrawLine(p, 9, 10, 14, 12);
                    }
                }
            };
            nav.Add(page, b);
            rail.Controls.Add(b);
            host.Controls.Add(page);
        }
        rail.Controls.Add(new Panel());
        var foot = Line();
        foot.Text = "    v0.7.4   /   台架版";
        foot.ForeColor = Color.LightSteelBlue;
        rail.Controls.Add(foot);
        var main = Stack(58, 54, 0, 9, 31);
        main.Padding = new Padding(16, 4, 16, 6);
        main.Margin = Padding.Empty;
        var header = Split(260);
        heading.Font = new Font(Font.FontFamily, 17, FontStyle.Bold);
        header.Controls.Add(heading);
        linkState.TextAlign = ContentAlignment.MiddleRight;
        header.Controls.Add(linkState);
        main.Controls.Add(header);
        var bar = Strip(LabelOf("串口"), com, refresh, LabelOf("波特率"), baud, toggle, phase, fetch, upgrade, cancel);
        bar.Padding = new Padding(5, 7, 0, 0);
        bar.BackColor = Color.White;
        main.Controls.Add(bar);
        main.Controls.Add(host);
        main.Controls.Add(progress);
        main.Controls.Add(status);
        shell.Controls.Add(rail);
        shell.Controls.Add(main);
        SetupLive();
        SetupStress();
        SetupHistory();
        SetupSettings();
        SetupPower();
        SetupIdentity();
        Navigate(liveTab);
    }
    void SetupLive()
    {
        var layout = Stack(47, 40, 0, 35, 31);
        liveTab.Controls.Add(layout);
        Primary(live);
        stamp.Dock = DockStyle.None;
        stamp.Width = 280;
        stamp.Height = 32;
        layout.Controls.Add(Strip(probe, live, LabelOf("间隔 ms"), period, simulate, stamp));
        device.BackColor = Color.FromArgb(232, 246, 245);
        device.ForeColor = Teal;
        device.Padding = new Padding(10, 0, 0, 0);
        layout.Controls.Add(device);
        layout.Controls.Add(adc);
        layout.Controls.Add(counters);
        layout.Controls.Add(versions);
        versions.ForeColor = Color.SlateGray;
        ResetLive("等待设备");
        simulate.Click += (s, e) => ShowDemo();
        phase.SelectedIndexChanged += (s, e) => ResetLive("等待查询");
        com.TextChanged += (s, e) => ResetLive("等待查询");
        probe.Click += async (s, e) => await MonitorDevice(false);
        live.Click += async (s, e) => await MonitorDevice(true);
    }
    void ResetLive(string caption)
    {
        adc.Reset(caption);
        stamp.Text = "";
        device.Text = "通过 H21E Client 读取当前相别的状态和五路抽样值";
        counters.Text = "ADC1 行波电流    /    ADC2 电池电压、暂态电流、电场、工频电流";
        versions.Text = "每次查询采集一组趋势点。高速信号请查看故障录波。";
    }
    void ShowSnapshot(Snapshot x, string when)
    {
        stamp.Text = when;
        device.Text = string.Format("{0} 相    ·    SLE {1}    ·    PPS {2}    ·    运行 {3:N0} s    ·    ADC1   " +
                                        "{4:N0} S/s    ·    ADC2   {5:N0} S/s    ·    故障 {6}",
                                    (char)('A' + x.Node - 1), (x.Flags & 1) > 0 ? "已连接" : "未连接",
                                    (x.Flags & 2) > 0 ? "已锁定" : "未锁定", x.Seconds, x.MainHz, x.AuxHz, x.Faults);
        counters.Text = string.Format("纪元 {0}    已采 {1:N0} 帧    重启 {2}（原因 {3}）    捕获丢失 {4}    PPS {5} " +
                                          "   发送错误 {6}    接收溢出 {7}    协议错误 {8}",
                                      x.Epoch, x.Frames, x.Restarts, x.Reason, x.Lost, x.Pps, x.TxErrors, x.Overruns,
                                      x.ProtocolErrors);
        versions.Text = "MCU   " + x.Mcu + "       H21E Server   " + (x.Server == "" ? "未上报" : x.Server) +
                        "       OTA   " + ((x.Flags & 8) > 0 ? "支持" : "未启用");
        adc.Caption = x.Valid ? "最近 180 个查询点" : "本次抽样无效";
        adc.Push(x.Valid ? Array.ConvertAll(x.Values, v => (double)v) : new double[] { -1, -1, -1, -1, -1 });
    }
    void ShowDemo()
    {
        ResetLive("示例");
        byte[] a = new byte[128];
        a[0] = 1;
        a[1] = (byte)(phase.SelectedIndex + 1);
        a[2] = 15;
        Wire.Words(1824, 3840000, 1, 0, 0, 3, 1823, 0, 0, 0, 1000000, 12800).CopyTo(a, 4);
        Encoding.ASCII.GetBytes("v0.7.0").CopyTo(a, 64);
        Encoding.ASCII.GetBytes("v0.6.0").CopyTo(a, 96);
        for (int i = 0; i < 150; i++)
        {
            double t = i / 10.0;
            int[] v = {
                (int)(1990 + 98 * Math.Sin(4 * t) + 720 * Math.Exp(-Math.Pow((i - 87) * 0.19, 2)) * Math.Cos(i)),
                (int)(3400 - 6 * t + 27 * Math.Sin(t)), (int)(1210 + 203 * Math.Sin(t * 2.1) + 95 * Math.Cos(t * 3)),
                (int)(2730 + 198 * Math.Cos(t * 1.4)), (int)(570 + 180 * Math.Sin(t * 2.2))
            };
            for (int j = 0; j < 5; j++)
                BitConverter.GetBytes((ushort)v[j]).CopyTo(a, 52 + 2 * j);
            ShowSnapshot(new Snapshot(a, a[1]), "离线示例   ·   模拟数据");
        }
        adc.Caption = "模拟数据";
        status.Text = "离线示例，未向设备发送命令。";
    }
    async System.Threading.Tasks.Task MonitorDevice(bool continuous)
    {
        int gap = (int)period.Value;
        ResetLive("正在查询");
        Action<Snapshot, DateTime> render = (snap, when) =>
            Invoke((Action)(() =>
                            {
                                if (snap == null)
                                {
                                    stamp.Text = "本轮超时   ·   等待重试";
                                    device.Text = "无应答，下方计数来自上一次有效查询。";
                                    adc.Caption = "本轮超时";
                                    adc.Push(-1, -1, -1, -1, -1);
                                    return;
                                }
                                ShowSnapshot(snap, "更新于   " + when.ToString("HH:mm:ss.fff"));
                                status.Text = continuous ? "监测中，点击顶部“取消”结束。" : "已读取设备状态";
                            }));
        await Run(null, job: (link, dir, token) => Bench.Monitor(link, dir, token, gap, continuous, render),
                  title: continuous ? "连续监测" : "设备查询");
    }
    void SetupStress()
    {
        var layout = Stack(48, 34, 0, 108, 44);
        stressTab.Controls.Add(layout);
        Primary(startBench);
        mode.Items.AddRange(new object[] { "按次数", "按时长" });
        mode.SelectedIndexChanged += (s, e) =>
        {
            rounds.Enabled = mode.SelectedIndex == 0;
            duration.Enabled = !rounds.Enabled;
        };
        mode.SelectedIndex = 0;
        layout.Controls.Add(Strip(LabelOf("载荷 B"), size, mode, LabelOf("次数"), rounds, LabelOf("分钟"), duration,
                                  LabelOf("间隔 ms"), delay, startBench));
        var hint = Line();
        hint.Text = "每轮发送伪随机正文并逐字节核对。每轮只发一次，超时计入统计。开启自动保存后写入逐轮 CSV 和汇总。";
        layout.Controls.Add(hint);
        layout.Controls.Add(latency);
        report.Text = "等待测试";
        report.Padding = new Padding(16, 4, 8, 4);
        report.BackColor = Color.FromArgb(235, 245, 247);
        layout.Controls.Add(report);
        var folderButton = Btn("查看报告目录");
        layout.Controls.Add(Strip(folderButton, compact, LabelOf("仅统计成功轮次的延迟。有效吞吐量包含等待间隔。")));
        string recent = null;
        folderButton.Enabled = false;
        folderButton.Click += (s, e) =>
        {
            try
            {
                if (Directory.Exists(recent)) System.Diagnostics.Process.Start(recent);
            }
            catch (Exception ex)
            {
                Report(ex.Message);
            }
        };
        startBench.Click += async (s, e) =>
        {
            var plan = new BenchPlan((int)size.Value, (int)rounds.Value, (int)delay.Value,
                                     mode.SelectedIndex == 0 ? 0 : (int)duration.Value,
                                     com.Text + "   " + baud.Text + "   " + phase.Text);
            if (string.IsNullOrWhiteSpace(com.Text))
            {
                status.Text = "请选择串口";
                return;
            }
            latency.Reset("最近 180 个显示点");
            report.Text = "等待应答";
            folderButton.Enabled = false;
            bool reportsOnly = compact.Checked;
            Action<Wire, string, CancellationToken> test = (wire, dir, token) =>
            {
                recent = dir;
                Bench.Run(wire, plan, dir, token,
                          (i, t, v) => Invoke((Action)(() =>
                                                       {
                                                           progress.Value = i;
                                                           report.Text = t;
                                                           if (!double.IsNaN(v))
                                                           {
                                                               latency.Push(v);
                                                               status.Text = "正在测试    " + plan.Description;
                                                               return;
                                                           }
                                                           status.Text = t.Split('\r')[0];
                                                           log.Note(t);
                                                           folderButton.Enabled = dir != null;
                                                       })));
            };
            await Run(null, job: test, title: "压力测试", reportsOnly: reportsOnly);
        };
    }
    void PreviewPage(string arg)
    {
        if (arg == "--identity" || arg == "--idsmall")
        {
            Navigate(identityTab);
            ShowHub(new ushort[] { 12, 3001, 3002, 0 });
            ShowIdentity(new DeviceId(1, 12, 3001, 4), "模拟数据");
            return;
        }
        if (arg == "--power" || arg == "--powersmall")
        {
            PreviewPower();
            return;
        }
        if (arg == "--preview" || arg == "--fft" || arg == "--compact")
        {
            Display(Wave.Demo(), "模拟数据");
            if (arg == "--fft")
            {
                channel.SelectedIndex = 3;
                fft.PerformClick();
                if (spectrum.Data == null) throw new Exception("频谱页");
            }
            else
            {
                plot.Place(2400);
                plot.Place(3020);
            }
            return;
        }
        if (arg == "--console" || arg == "--small")
        {
            Navigate(debugTab);
            Example();
            return;
        }
        if (arg == "--history")
        {
            Navigate(historyTab);
            catalog = Catalog.Scan(Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "checks", "catalog"));
            FilterRows();
            historyCount.Text = "离线示例   ·   " + historyCount.Text;
            return;
        }
        if (arg == "--settings" || arg == "--paramsmall")
        {
            Navigate(settingsTab);
            ShowSettings(
                new Parameters(Wire.Words(1, 3, 3, 10, 1000000, 100, 26000000, 0, 270, 130, 15, 20, 20, 80, 80, 0)),
                "离线示例");
            return;
        }
        if (arg == "--stress")
        {
            Navigate(stressTab);
            var s = new BenchStats();
            for (int i = 0; i < 160; ++i)
            {
                double x = 19 + 1.7 * Math.Sin(i * 0.31) + 1.2 * Math.Cos(i * 0.79) + (i % 41 == 0 ? 9 : 0);
                s.Success(x);
                latency.Push(x);
            }
            latency.Caption = "离线示例";
            s.Seconds = 19;
            report.Text = "模拟数据\r\n" + s.Summary(32);
            return;
        }
        ShowDemo();
    }
}
}
