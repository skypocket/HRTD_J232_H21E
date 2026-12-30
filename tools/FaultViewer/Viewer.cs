using System;
using System.Drawing;
using System.Text;
using System.IO;
using System.IO.Ports;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;
[assembly:System.Reflection.AssemblyVersion("0.7.4.0")]

namespace J232
{
internal sealed class Plot : Panel
{
    public Wave Data;
    public int Channel;
    public double Zoom = 1, Center = 0;
    int cursor = -1, markA = -1, markB = -1, viewStart, viewCount;
    internal Action<string> Measured;
    internal void ResetMarks()
    {
        markA = markB = -1;
        if (Measured != null) Measured("按住 Shift 依次单击两点设置游标 A 和 B，滚轮缩放，右键复位。");
        Invalidate();
    }
    internal void Place(int idx)
    {
        if (markA < 0 || markB >= 0)
        {
            markA = idx;
            markB = -1;
            Measured("A   样本 " + markA + "    原码 " + Data.Read(Channel, idx) + "     ·     Shift + 单击设置 B");
        }
        else
        {
            markB = idx;
            var m = new Measurement(Data, Channel, Math.Min(markA, markB), Math.Max(markA, markB));
            Measured(string.Format(
                "A  {0}    B  {1}    Δt  {2:F3} μs    Δ值  {3}    峰峰值  {4}    有效值  {5:F2}（含直流，ADC 原码）",
                markA, markB, 1000000.0 * (markB - markA) / Data.Hz(Channel),
                Data.Read(Channel, markB) - Data.Read(Channel, markA), m.High - m.Low, m.Rms));
        }
    }
    public Plot()
    {
        DoubleBuffered = true;
        BackColor = Color.White;
        Dock = DockStyle.Fill;
        MouseMove += (s, e) =>
        {
            cursor = e.X;
            Invalidate();
        };
        MouseLeave += (s, e) =>
        {
            cursor = -1;
            Invalidate();
        };
        MouseWheel += (s, e) =>
        {
            Zoom = Math.Max(1, Math.Min(64, Zoom * (e.Delta > 0 ? 2 : 0.5)));
            Invalidate();
        };
        MouseClick += (s, e) =>
        {
            if (Data == null || viewCount < 2 || Width <= 98) return;
            double point = Math.Max(0, Math.Min(1, (e.X - 70.0) / (Width - 98)));
            int idx = viewStart + (int)Math.Round((viewCount - 1) * point);
            if (e.Button == MouseButtons.Right)
            {
                Center = 0;
                Zoom = 1;
                ResetMarks();
            }
            else if ((ModifierKeys & Keys.Shift) != 0)
                Place(idx);
            else
                Center = (idx + 0.5) / (Channel == 0 ? Data.Count : Data.AuxCount);
            Invalidate();
        };
    }
    protected override void OnPaint(PaintEventArgs e)
    {
        base.OnPaint(e);
        Graphics g = e.Graphics;
        int x0 = 70, y0 = 62, w = Width - 98, h = Height - 112;
        if (w < 50 || h < 40) return;
        if (Data == null)
        {
            g.DrawString("选择汇集端串口，读取最近一次故障。也可以先查看示例波形。", Font, Brushes.SlateGray, 42, 80);
            return;
        }
        bool main = Channel == 0;
        int n = main ? Data.Count : Data.AuxCount, pre = main ? Data.Pre : Data.AuxPre;
        double hz = Data.Hz(Channel);
        double trigger = pre - Data.PhaseMs(Channel) * hz / 1000;
        viewCount = 0;
        if (n < 2)
        {
            g.DrawString("本通道缺少可绘制的样本", Font, Brushes.SlateGray, 42, 80);
            return;
        }
        int shown = Math.Max(2, (int)(n / Zoom));
        int first = Math.Max(0, Math.Min(n - shown, (int)((Center > 0 ? Center * n : pre) - shown / 2.0)));
        viewStart = first;
        viewCount = shown;
        double step = w / (shown - 1.0);
        int min = 4095, max = 0;
        for (int i = 0; i < n; i++)
        {
            int v = Data.Read(Channel, i);
            min = Math.Min(min, v);
            max = Math.Max(max, v);
        }
        g.DrawString(string.Format("{0}    {1:N0} S/s    {2:N0} 点    原码 {3} – {4}    ×{5}", Wave.Names[Channel], hz,
                                   n, min, max, Zoom),
                     Font, Brushes.DarkSlateGray, 18, 16);
        using (var grid = new Pen(Color.FromArgb(226, 234, 242))) using (
            var trace = new Pen(Color.FromArgb(0, 117, 153),
                                1.35f)) using (var marker = new Pen(Color.FromArgb(220, 86, 38), 1.4f))
        {
            for (int i = 0; i <= 4; i++)
            {
                int y = y0 + h * i / 4;
                g.DrawLine(grid, x0, y, x0 + w, y);
                g.DrawString(((4 - i) * 4095 / 4).ToString(), Font, Brushes.SlateGray, 12, y - 9);
            }
            for (int i = 0; i <= 8; i++)
            {
                int x = x0 + w * i / 8;
                g.DrawLine(grid, x, y0, x, y0 + h);
                g.DrawString(Data.RelativeMs(Channel, first + (shown - 1) * i / 8.0).ToString("0.###"), Font,
                             Brushes.SlateGray, x - 18, y0 + h + 7);
            }
            g.DrawString("ms", Font, Brushes.SlateGray, 14, y0 + h + 7);
            if (trigger >= first && trigger < first + shown)
            {
                float x = x0 + (float)((trigger - first) * step);
                g.DrawLine(marker, x, y0, x, y0 + h);
                g.DrawString("触发", Font, Brushes.OrangeRed, x + 4, y0 - 23);
            }
            PointF[] pts = new PointF[shown];
            for (int i = 0; i < shown; i++)
                pts[i] = new PointF((float)(x0 + i * step), y0 + h - Data.Read(Channel, first + i) * h / 4095f);
            g.DrawLines(trace, pts);
            foreach (int mark in new[] { markA, markB })
            {
                if (mark < first || mark >= first + shown) continue;
                float x = pts[mark - first].X;
                g.DrawLine(Pens.MediumPurple, x, y0, x, y0 + h);
                g.DrawString(mark == markA ? "A" : "B", Font, Brushes.Indigo, x + 3, y0 + 4);
            }
            if (cursor >= x0 && cursor <= x0 + w)
            {
                int idx = Math.Min(shown - 1, (int)Math.Round((cursor - x0) / step));
                g.DrawLine(Pens.SlateGray, cursor, y0, cursor, y0 + h);
                g.FillEllipse(Brushes.Teal, pts[idx].X - 4, pts[idx].Y - 4, 8, 8);
                var txt = string.Format("{0:F5} ms   {1}", Data.RelativeMs(Channel, first + idx),
                                        Data.Read(Channel, first + idx));
                g.DrawString(txt, Font, Brushes.Teal, Width - 230, 16);
            }
        }
    }
}
internal sealed partial class Viewer : Form
{
    readonly ComboBox com = new ComboBox { Width = 100 },
                      phase = new ComboBox { Width = 90, DropDownStyle = ComboBoxStyle.DropDownList },
                      baud = new ComboBox { Width = 110 },
                      channel = new ComboBox { Width = 126, DropDownStyle = ComboBoxStyle.DropDownList };
    readonly Plot plot = new Plot();
    readonly Label info = new Label { AutoSize = true, Padding = new Padding(8, 6, 0, 0) };
    readonly Label status =
        new Label { Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleLeft, AutoEllipsis = true };
    readonly ProgressBar progress = new ProgressBar { Dock = DockStyle.Fill };
    readonly Button fetch = Btn("读取故障"), upgrade = Btn("MCU 升级"), cancel = Btn("取消"), demo = Btn("示例波形"),
                    save = Btn("导出 CSV");
    CancellationTokenSource stop;
    bool previewing;
    static Button Btn(string t)
    {
        var button = new Button { Text = t,
                                  AutoSize = true,
                                  FlatStyle = FlatStyle.Flat,
                                  Padding = new Padding(7, 2, 7, 2),
                                  BackColor = Color.White,
                                  ForeColor = Ink,
                                  Cursor = Cursors.Hand };
        button.FlatAppearance.BorderColor = Color.FromArgb(207, 219, 228);
        button.FlatAppearance.MouseOverBackColor = Color.FromArgb(221, 240, 243);
        return button;
    }
    static Label LabelOf(string s)
    {
        return new Label { Text = s, AutoSize = true, Padding = new Padding(3, 5, 0, 0) };
    }
    public Viewer()
    {
        Text = "J232  /  串口联调、故障录波与 MCU 维护";
        Font = new Font("Microsoft YaHei UI", 10);
        StartPosition = FormStartPosition.CenterScreen;
        ClientSize = new Size(1340, 826);
        MinimumSize = new Size(1160, 705);
        BackColor = Color.FromArgb(239, 244, 248);
        ForeColor = Color.FromArgb(29, 60, 77);
        var row = Strip();
        SetupWorkspace();
        row.Controls.AddRange(new Control[] { channel, loadWave, saveWave, save, demo, fft, info });
        Primary(fetch);
        refresh.Click += (s, e) => RefreshPorts();
        RefreshPorts();
        baud.Items.AddRange(new object[] { "115200", "921600", "1000000" });
        baud.SelectedIndex = 0;
        phase.Items.AddRange(new object[] { "A 相", "B 相", "C 相" });
        phase.SelectedIndex = 0;
        channel.Items.AddRange(Wave.Names);
        channel.SelectedIndex = 0;
        channel.SelectedIndexChanged += (s, e) =>
        {
            plot.Channel = channel.SelectedIndex;
            TimeView();
            plot.Center = 0;
            plot.Zoom = 1;
            plot.Invalidate();
        };
        SetupTabs(row);
        demo.Click += (s, e) => Display(Wave.Demo(), "模拟数据");
        fetch.Click += async (s, e) => await Run(null);
        cancel.Click += (s, e) =>
        {
            if (stop != null) stop.Cancel();
        };
        save.Click += (s, e) =>
        {
            using (var d = new SaveFileDialog { Filter = "CSV|*.csv", FileName = "J232_" + plot.Data.Id + ".csv" })
            {
                if (d.ShowDialog() != DialogResult.OK) return;
                try
                {
                    plot.Data.Export(d.FileName);
                    status.Text = "已导出 " + d.FileName;
                }
                catch (Exception ex)
                {
                    status.Text = ex.Message;
                }
            }
        };
        upgrade.Click += async (s, e) => await PickUpgrade(false);
        rescueButton.Click += async (s, e) => await PickUpgrade(true);
        FormClosing += (s, e) =>
        {
            if (stop != null)
            {
                e.Cancel = true;
                if (cancel.Enabled) stop.Cancel();
            }
        };
        status.Text = "开发版   ·   连接 H21E Client，默认 115200 8N1   ·   仅用于隔离台架";
    }
    void RefreshPorts()
    {
        com.Items.Clear();
        com.Items.AddRange(SerialPort.GetPortNames());
        if (com.Items.Count > 0) com.SelectedIndex = 0;
    }
    void Display(Wave w, string source)
    {
        plot.Data = w;
        TimeView();
        plot.Zoom = 1;
        plot.Center = 0;
        channel.SelectedIndex = 0;
        plot.Invalidate();
        info.Text = source + "   /   故障 " + w.Id + "   /   捕获 " + w.Tick + " tick" +
                    (w.AuxCount == 0 ? "   /   无 ADC2 快照" : "");
        Navigate(waveTab);
        fft.Enabled = save.Enabled = saveWave.Enabled = true;
        status.Text = "滚轮缩放，单击选择查看位置，右键复位。橙线表示触发点，纵轴为 12 位 ADC 原码。";
    }
    async Task PickUpgrade(bool rescue)
    {
        if (rescue && terminal != null)
        {
            status.Text = "请先关闭已打开的串口，选择 MCU 直连串口";
            return;
        }
        using (var d = new OpenFileDialog { Filter = "HC32F460 OTA 应用|*.bin" })
        {
            if (d.ShowDialog() != DialogResult.OK) return;
            try
            {
                var image = File.ReadAllBytes(d.FileName);
                Wire.CheckImage(image);
                string target = rescue ?
                    "直连 " + com.Text + "，固定 115200 8N1，不按相别寻址。\r\n" +
                    "请将 MCU 的 PC7 (TX) 接适配器 RX，PC8 (RX) 接 TX，并共地。\r\n" +
                    "确认后请按 MCU 复位键。需预装 v0.7 引导器。\r\n" :
                    "通过星闪向 " + phase.Text + " 升级，期间暂停录波。\r\n";
                if (MessageBox.Show(target + "将写入 " + image.Length +
                    " 字节并重启，仅限隔离台架。请保持供电。继续吗？",
                    rescue ? "确认串口救援" : "确认升级", MessageBoxButtons.YesNo, MessageBoxIcon.Warning,
                    MessageBoxDefaultButton.Button2) == DialogResult.Yes)
                    await Run(image, title: rescue ? "串口救援" : "MCU 升级", rescue: rescue);
            }
            catch (Exception ex)
            {
                status.Text = ex.Message;
            }
        }
    }
    async Task Run(byte[] image, byte[] echoData = null, int count = 1,
                   Action<Wire, string, CancellationToken> job = null, string title = null, bool reportsOnly = false, bool rescue = false)
    {
        int speed;
        if (stop != null) return;
        string name = com.Text.Trim();
        byte node = (byte)(phase.SelectedIndex + 1);
        if (name.Length == 0 || !int.TryParse(rescue ? "115200" : baud.Text, out speed) || speed <= 0)
        {
            status.Text = "请先选择串口和波特率";
            return;
        }
        if (MeterBusy(name) || (image != null && powerStop != null))
        {
            status.Text = "功耗采集进行中，请使用独立的星闪串口，升级前先停止采集。";
            return;
        }
        if (image != null) { ClearVersions(); ClearIdentity(); }
        stop = new CancellationTokenSource();
        EnableControls();
        if (job == null) Navigate(debugTab);
        progress.Value = 0;
        status.Text = "正在连接 " + name;
        try
        {
            if (terminal == null)
            {
                if (reportsOnly && capture.Checked)
                {
                    log.StartReports(TraceBook.Home);
                    SetFolder(log.Folder);
                }
                else
                    BeginCapture();
            }
            log.Note(name + "  " + speed + "  8N1   " + (rescue ? "USART3" : phase.Text) + "   " +
                     (title ?? (echoData != null ? "星闪回环"
                                : image == null  ? "读取故障"
                                                 : "MCU 升级")));
            Action<int, string> show = (i, t) => Invoke((Action)(() =>
                                                                 {
                                                                     progress.Value = i;
                                                                     status.Text = t;
                                                                     if (image != null && i >= 96)
                                                                         cancel.Enabled = false;
                                                                 }));
            string dir = capture.Checked ? log.Folder : null;
            Wave result =
                await Task.Run(() =>
                               {
                                   using (var link = new Wire(name, speed, node, stop.Token, null, log, terminal, rescue))
                                   {
                                       if (job != null)
                                           job(link, dir, stop.Token);
                                       else if (echoData != null)
                                           link.Echo(echoData, count, show);
                                       else if (rescue)
                                           link.Rescue(image, show);
                                       else if (image != null)
                                           link.Upgrade(image, show);
                                       else
                                           return link.Fetch(show);
                                       return null;
                                   }
                               });
            if (result != null)
            {
                Display(result, phase.Text + "  " + name);
                log.Note("录波读取完成   记录号 " + result.Id);
                if (capture.Checked)
                {
                    var path = Path.Combine(log.Folder, "J232_" + (char)('A' + node - 1) + "_" + result.Id + "_" +
                                                            DateTime.Now.ToString("HHmmss_fff"));
                    try
                    {
                        Archive.Save(result, path + ".j232");
                        result.Export(path + ".csv");
                        status.Text = "已保存录波与 CSV   " + path + ".j232";
                    }
                    catch (Exception ex)
                    {
                        Report("读取成功，保存失败。" + ex.Message);
                    }
                }
                if (result.ConfirmWarning != null) Report(result.ConfirmWarning);
            }
            else if (image != null)
                log.Note(status.Text);
        }
        catch (OperationCanceledException)
        {
            Report(rescue ? "串口救援已取消。引导器空闲 15 秒后复位，重新选择同一镜像可续传。"
                   : job != null        ? title + "已停止"
                   : echoData != null ? "回环已取消"
                                      : "已取消。未释放的授权将在空闲 10 秒后失效。");
        }
        catch (Exception ex)
        {
            Report(ex.Message);
        }
        finally
        {
            stop.Dispose();
            stop = null;
            if (terminal == null) EndCapture();
            EnableControls();
        }
    }
    [STAThread]
    static int Main(string[] args)
    {
        if (args.Length > 0)
        {
            try
            {
                var v = Encoding.ASCII.GetBytes("123456789");
                if (Wire.Crc(v, 9, 0x82f63b78) != 0xe3069283 || Wire.Crc(v, 9, 0xedb88320) != 0xcbf43926) return 2;
                if (args[0] == "--test" && args.Length >= 2)
                {
                    return TestDevice(args);
                }
                if (args.Length == 3 && args[0] == "--power-report")
                {
                    PowerReport.Replay(args[1], args[2]);
                    return 0;
                }
                if (args.Length == 2 &&
                    Array.IndexOf(new[] { "--preview", "--live", "--fft", "--console", "--history", "--stress",
                                          "--small", "--compact", "--settings", "--paramsmall", "--power", "--powersmall",
                                          "--identity", "--idsmall" },
                                  args[0]) >= 0)
                {
                    Application.EnableVisualStyles();
                    using (var ui = new Viewer())
                    {
                        ui.previewing = true;
                        if (args[0] == "--idsmall" || args[0] == "--powersmall" ||
                            args[0] == "--paramsmall" || args[0] == "--small" || args[0] == "--compact")
                            ui.Size = ui.MinimumSize;
                        ui.ShowInTaskbar = false;
                        ui.StartPosition = FormStartPosition.Manual;
                        ui.Location = new Point(-4000, -4000);
                        ui.Show();
                        ui.PreviewPage(args[0]);
                        ui.PerformLayout();
                        Application.DoEvents();
                        using (var b = new Bitmap(ui.Controls[0].Width, ui.Controls[0].Height))
                        {
                            ui.Controls[0].DrawToBitmap(b, new Rectangle(0, 0, b.Width, b.Height));
                            b.Save(args[1]);
                        }
                    }
                }
                else
                    return 9;
                return 0;
            }
            catch (Exception ex)
            {
                if (args[0] == "--test")
                    File.WriteAllText(Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "test-error.log"),
                                      ex.ToString());
                Console.Error.WriteLine(ex);
                return 1;
            }
        }
        Application.EnableVisualStyles();
        Application.Run(new Viewer());
        return 0;
    }
}
}
