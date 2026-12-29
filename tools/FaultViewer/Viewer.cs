using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.IO.Ports;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;
using System.Diagnostics;
using System.Text;

namespace J232
{
internal sealed class Plot : Panel
{
    public Wave Data;
    public int Channel;
    public double Zoom = 1, Center = 0;
    int cursor = -1;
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
            if (e.Button == MouseButtons.Right)
            {
                Center = 0;
                Zoom = 1;
            }
            else
                Center = Math.Max(0, Math.Min(1, (e.X - 70.0) / (Width - 98)));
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
        double hz = main ? Data.Rate : Data.AuxRate;
        if (n == 0)
        {
            g.DrawString("本次故障缺少完整的 ADC2 快照", Font, Brushes.SlateGray, 42, 80);
            return;
        }
        int shown = Math.Max(2, (int)(n / Zoom));
        int first = Math.Max(0, Math.Min(n - shown, (int)((Center > 0 ? Center * n : pre) - shown / 2.0)));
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
                g.DrawString(((first - pre + (shown - 1) * i / 8.0) * 1000 / hz).ToString("0.###"), Font,
                             Brushes.SlateGray, x - 18, y0 + h + 7);
            }
            g.DrawString("ms", Font, Brushes.SlateGray, 14, y0 + h + 7);
            if (pre >= first && pre < first + shown)
            {
                float x = x0 + (float)((pre - first) * step);
                g.DrawLine(marker, x, y0, x, y0 + h);
                g.DrawString("触发", Font, Brushes.OrangeRed, x + 4, y0 - 23);
            }
            PointF[] pts = new PointF[shown];
            for (int i = 0; i < shown; i++)
                pts[i] = new PointF((float)(x0 + i * step), y0 + h - Data.Read(Channel, first + i) * h / 4095f);
            g.DrawLines(trace, pts);
            if (cursor >= x0 && cursor <= x0 + w)
            {
                int idx = Math.Min(shown - 1, (int)Math.Round((cursor - x0) / step));
                g.DrawLine(Pens.SlateGray, cursor, y0, cursor, y0 + h);
                g.FillEllipse(Brushes.Teal, pts[idx].X - 4, pts[idx].Y - 4, 8, 8);
                var txt =
                    string.Format("{0:F5} ms   {1}", (first + idx - pre) * 1000 / hz, Data.Read(Channel, first + idx));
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
                      channel = new ComboBox { Width = 144, DropDownStyle = ComboBoxStyle.DropDownList };
    readonly Plot plot = new Plot();
    readonly Label info = new Label { AutoSize = true, Padding = new Padding(8, 6, 0, 0) };
    readonly Label status =
        new Label { Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleLeft, AutoEllipsis = true };
    readonly ProgressBar progress = new ProgressBar { Dock = DockStyle.Fill };
    readonly Button fetch = Btn("读取故障"), upgrade = Btn("MCU 升级"), cancel = Btn("取消"), demo = Btn("示例波形"),
                    save = Btn("导出 CSV");
    CancellationTokenSource stop;
    static Button Btn(string t)
    {
        return new Button { Text = t,
                            AutoSize = true,
                            FlatStyle = FlatStyle.Flat,
                            Padding = new Padding(5, 1, 5, 1),
                            BackColor = Color.White,
                            ForeColor = Color.FromArgb(22, 68, 94) };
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
        ClientSize = new Size(1220, 800);
        MinimumSize = new Size(1080, 700);
        BackColor = Color.FromArgb(239, 244, 248);
        ForeColor = Color.FromArgb(29, 60, 77);
        Padding = new Padding(16);
        var root = Stack(46, 49, 0, 14, 32);
        Controls.Add(root);
        root.Controls.Add(new Label { Text = "J232    /    星闪联调与故障录波",
                                      Font = new Font(Font.FontFamily, 17, FontStyle.Bold), Dock = DockStyle.Fill });
        var bar =
            new FlowLayoutPanel { Dock = DockStyle.Fill, WrapContents = false, Padding = new Padding(0, 3, 0, 0) };
        var row = new FlowLayoutPanel { Dock = DockStyle.Fill, WrapContents = false };
        root.Controls.Add(bar);
        root.Controls.Add(tabs);
        root.Controls.Add(progress);
        root.Controls.Add(status);

        bar.Controls.AddRange(new Control[] { LabelOf("串口"), com, refresh, LabelOf("波特率"), baud, toggle, phase,
                                              fetch, cancel, upgrade });
        row.Controls.AddRange(new Control[] { channel, loadWave, saveWave, save, demo, info });
        fetch.BackColor = Color.FromArgb(4, 105, 136);
        fetch.ForeColor = Color.White;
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
        upgrade.Click += async (s, e) =>
        {
            using (var d = new OpenFileDialog { Filter = "HC32F460 OTA 应用|*.bin" })
            {
                if (d.ShowDialog() != DialogResult.OK) return;
                try
                {
                    var image = File.ReadAllBytes(d.FileName);
                    Wire.CheckImage(image);
                    if (MessageBox.Show(
                            "将向 " + phase.Text + " 写入 " + image.Length +
                                " 字节并重启。升级时暂停录波。仅限已装引导器的隔离台架，请保持供电。继续吗？",
                            "确认升级", MessageBoxButtons.YesNo, MessageBoxIcon.Warning,
                            MessageBoxDefaultButton.Button2) == DialogResult.Yes)
                        await Run(image);
                }
                catch (Exception ex)
                {
                    status.Text = ex.Message;
                }
            }
        };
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
        plot.Zoom = 1;
        plot.Center = 0;
        channel.SelectedIndex = 0;
        plot.Invalidate();
        info.Text = source + "   /   故障 " + w.Id + "   /   捕获 " + w.Tick + " tick" +
                    (w.AuxCount == 0 ? "   /   无 ADC2 快照" : "");
        tabs.SelectedTab = waveTab;
        save.Enabled = saveWave.Enabled = true;
        status.Text = "滚轮缩放，单击选择查看位置，右键复位。橙线表示触发点，纵轴为 12 位 ADC 原码。";
    }
    async Task Run(byte[] image, byte[] echoData = null, int count = 1)
    {
        int speed;
        string name = com.Text.Trim();
        byte node = (byte)(phase.SelectedIndex + 1);
        if (name.Length == 0 || !int.TryParse(baud.Text, out speed) || speed <= 0)
        {
            status.Text = "请先选择串口和波特率";
            return;
        }
        stop = new CancellationTokenSource();
        EnableControls();
        tabs.SelectedTab = debugTab;
        progress.Value = 0;
        status.Text = "正在连接 " + name;
        try
        {
            if (terminal == null) BeginCapture();
            log.Note(name + "  " + speed + "  8N1   " + phase.Text + "   " +
                     (echoData != null ? "星闪回环"
                      : image == null  ? "读取故障"
                                       : "MCU 升级"));
            Action<int, string> show = (i, t) => Invoke((Action)(() =>
                                                                 {
                                                                     progress.Value = i;
                                                                     status.Text = t;
                                                                     if (image != null && i >= 96)
                                                                         cancel.Enabled = false;
                                                                 }));
            Wave result =
                await Task.Run(() =>
                               {
                                   using (var link = new Wire(name, speed, node, stop.Token, null, log, terminal))
                                   {
                                       if (echoData != null)
                                           link.Echo(echoData, count, show);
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
            }
            else if (image != null)
                log.Note(status.Text);
        }
        catch (OperationCanceledException)
        {
            Report(echoData != null ? "回环已取消" : "已取消。未释放的授权将在空闲 10 秒后失效。");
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
    static void CheckWave(Wave wave, string dir)
    {
        string file = Path.Combine(dir, "test.j232");
        Archive.Save(wave, file);
        Wave copy = Archive.Load(file);
        if (!Same(copy.Header, wave.Header) || !Same(copy.Samples, wave.Samples)) throw new Exception("录波往返不一致");
        copy.Export(file + ".csv");
        if (File.ReadAllLines(file + ".csv").Length != 1 + wave.Count + 4 * wave.AuxCount)
            throw new Exception("CSV 行数");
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
            for (int i = 0; i < raw.Length; ++i) raw[i] = 1;
            book.Record(false, raw);
            book.Flush();
            string counts;
            var fragments = book.Drain(out counts);
            if (fragments.Length != 2 || fragments[0].Data.Length != 4095) throw new Exception("原始流分段");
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
                    using (var proc = Process.Start(new ProcessStartInfo(
                               args[1]) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardInput = true,
                                          RedirectStandardOutput = true }))
                    {
                        Func<byte[], byte[]> step = p =>
                        {
                            proc.StandardInput.WriteLine(BitConverter.ToString(p).Replace("-", ""));
                            proc.StandardInput.Flush();
                            var line = proc.StandardOutput.ReadLine();
                            var data = new byte[line.Length / 2];
                            for (int j = 0; j < data.Length; j++)
                                data[j] = Convert.ToByte(line.Substring(2 * j, 2), 16);
                            return data;
                        };
                        string root = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "checks");
                        CheckLog(root);
                        using (var log = new TraceBook()) using (
                            var w = new Wire("", 0, 1, CancellationToken.None, step, log))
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
                            var snapshot = w.Monitor(1);
                            if (!snapshot.Valid || snapshot.Frames != 123456 || snapshot.Values[4] != 2004 ||
                                snapshot.MainHz != 1000000 || snapshot.AuxHz != 12800 ||
                                snapshot.Mcu != "MCU-test" || snapshot.Server != "SLE-test") return 6;
                            string mismatch = "";
                            if (w.Echo(new byte[] { 42 }, 1, (i, t) => mismatch = t) != 0 ||
                                !mismatch.Contains("首个差异偏移 0")) return 5;
                            if (args.Length == 3)
                                w.Upgrade(File.ReadAllBytes(args[2]), (i, s) =>
                                                                      {});
                            log.Flush();
                            log.Stop();
                            var csv = File.ReadAllText(Path.Combine(log.Folder, "traffic.csv"));
                            foreach (string marker in new[] { "ECHO 回环 应答", "CRC 错误", "未获有效回复", "GRANT",
                                                              "READ 读块", "CLOSE" })
                                if (!csv.Contains(marker)) throw new Exception("缺少 " + marker);
                        }
                        proc.StandardInput.Close();
                        proc.WaitForExit();
                        return proc.ExitCode;
                    }
                }
                if ((args[0] == "--preview" || args[0] == "--console") && args.Length == 2)
                {
                    Application.EnableVisualStyles();
                    using (var ui = new Viewer())
                    {
                        if (args[0] == "--preview") ui.Display(Wave.Demo(), "模拟数据");
                        ui.ShowInTaskbar = false;
                        ui.StartPosition = FormStartPosition.Manual;
                        ui.Location = new Point(-4000, -4000);
                        ui.Show();
                        if (args[0] == "--console") ui.Example();
                        ui.PerformLayout();
                        Application.DoEvents();
                        using (var b = new Bitmap(ui.Controls[0].Width, ui.Controls[0].Height))
                        {
                            ui.Controls[0].DrawToBitmap(b, new Rectangle(0, 0, b.Width, b.Height));
                            b.Save(args[1]);
                        }
                    }
                }
                return 0;
            }
            catch (Exception ex)
            {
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
