using System;
using System.Drawing;
using System.Diagnostics;
using System.IO;
using System.IO.Ports;
using System.Text;
using System.Windows.Forms;

namespace J232
{
internal sealed partial class Viewer
{
    readonly Button toggle = Btn("打开串口"), refresh = Btn("刷新"), direct = Btn("串口直发"), echo = Btn("星闪回环"),
                    loadWave = Btn("打开录波"), saveWave = Btn("保存录波");
    readonly CheckBox capture =
        new CheckBox { Text = "自动保存", Checked = true, AutoSize = true, Padding = new Padding(0, 4, 0, 0) };
    readonly CheckBox follow =
        new CheckBox { Text = "跟随最新", Checked = true, AutoSize = true, Padding = new Padding(0, 4, 0, 0) };
    readonly ComboBox preset = Choices(197), format = Choices(98), ending = Choices(90);
    readonly NumericUpDown repeat = new NumericUpDown { Minimum = 1, Maximum = 100, Value = 1, Width = 62 };
    readonly TextBox input = new TextBox { Dock = DockStyle.Fill, MaxLength = 20000 };
    readonly TextBox detail = new TextBox { Dock = DockStyle.Fill,
                                            Multiline = true,
                                            ReadOnly = true,
                                            BackColor = Color.White,
                                            ScrollBars = ScrollBars.Vertical,
                                            BorderStyle = BorderStyle.FixedSingle };
    readonly Label bytes = Line(), stats = Line(), folder = Line();
    readonly ListView traffic =
        new ListView { Dock = DockStyle.Fill, View = View.Details,   FullRowSelect = true,
                       MultiSelect = false,   HideSelection = false, HeaderStyle = ColumnHeaderStyle.Nonclickable };
    readonly Timer timer = new Timer { Interval = 60 };
    readonly TraceBook log = new TraceBook();
    SerialPort terminal;
    string location;
    static Label Line()
    {
        return new Label { Dock = DockStyle.Fill, AutoEllipsis = true, TextAlign = ContentAlignment.MiddleLeft };
    }
    static ComboBox Choices(int width)
    {
        return new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Width = width };
    }
    static TableLayoutPanel Stack(params int[] heights)
    {
        var p = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = heights.Length };
        p.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        foreach (int h in heights)
            p.RowStyles.Add(h == 0 ? new RowStyle(SizeType.Percent, 100) : new RowStyle(SizeType.Absolute, h));
        return p;
    }
    static FlowLayoutPanel Strip(params Control[] controls)
    {
        var p = new FlowLayoutPanel { Dock = DockStyle.Fill, WrapContents = false, Margin = Padding.Empty };
        p.Controls.AddRange(controls);
        return p;
    }
    const string Pps = "01 15 01 00 00 00 00 00 0B B7 9C 7B";
    void SetupTabs(Control waveBar)
    {
        var w = Stack(45, 0, 40);
        waveTab.Controls.Add(w);
        w.Controls.Add(waveBar);
        var chart = new Panel { Dock = DockStyle.Fill };
        SetupSpectrum(chart);
        w.Controls.Add(chart);
        w.Controls.Add(AnalysisBar());
        var stack = Stack(43, 35, 31, 43, 0, 131, 30);
        debugTab.Controls.Add(stack);
        var clear = Btn("清空列表");
        var export = Btn("保存日志");
        var browse = Btn("打开目录");
        stack.Controls.Add(Strip(LabelOf("指令"), preset, format, ending, direct, LabelOf("次数"), repeat, echo,
                                 LabelOf("回环正文 1–128 B")));
        stack.Controls.Add(input);
        stack.Controls.Add(bytes);
        stats.Width = 323;
        stats.Dock = DockStyle.None;
        stats.Height = 32;
        stack.Controls.Add(Strip(stats, follow, capture, export, browse, clear));
        stack.Controls.Add(traffic);
        stack.Controls.Add(detail);
        stack.Controls.Add(folder);
        traffic.Columns.Add("本机时间", 118);
        traffic.Columns.Add("方向", 65);
        traffic.Columns.Add("字节", 68);
        traffic.Columns.Add("指令与校验", 470);
        traffic.Columns.Add("原始数据", 360);
        traffic.Resize += (s, e) => traffic.Columns[4].Width = Math.Max(180, traffic.ClientSize.Width - 747);
        traffic.SelectedIndexChanged += (s, e) =>
        { detail.Text = traffic.SelectedItems.Count == 0 ? "" : ((TraceRow)traffic.SelectedItems[0].Tag).Detail; };
        traffic.MouseDown += (s, e) =>
        {
            if (traffic.GetItemAt(e.X, e.Y) != null) follow.Checked = false;
        };
        traffic.KeyDown += (s, e) => follow.Checked = false;
        follow.CheckedChanged += (s, e) =>
        {
            if (follow.Checked) Latest();
        };
        format.Items.AddRange(new object[] { "UTF-8", "HEX" });
        ending.Items.AddRange(new object[] { "无结尾", "CR", "LF", "CRLF" });
        format.SelectedIndexChanged += (s, e) =>
        {
            ending.Enabled = format.SelectedIndex == 0;
            PreviewInput();
        };
        ending.SelectedIndexChanged += (s, e) => PreviewInput();
        input.TextChanged += (s, e) => PreviewInput();
        preset.Items.AddRange(new object[] { "AT", "AT+HELP?", "AT+STATUS?", "AT+LINK?", "AT+PPS?", "AT+MODE?",
                                             "AT+BAUD?", "AT+MODE=1", "data", "+++", "DATA  /  PPS_STATUS",
                                             "回环  /  二进制样例", "Client  /  link", "Client  /  pps status",
                                             "MCU  /  help", "MCU  /  status", "MCU  /  timing", "MCU  /  version",
                                             "MCU  /  h21e" });
        preset.SelectedIndexChanged += (s, e) =>
        {
            var t = preset.Text.Replace("MCU  /  ", "").Replace("Client  /  ", "");
            bool hex = t.StartsWith("DATA") || t.StartsWith("回环");
            ending.SelectedIndex = hex || t == "+++" ? 0 : 1;
            format.SelectedIndex = hex ? 1 : 0;
            input.Text = hex ? (t.StartsWith("DATA") ? Pps : "00 FF 2B 2B 2B 0D 0A 55 AA") : t;
        };
        preset.SelectedIndex = 0;
        toggle.Click += (s, e) =>
        {
            if (terminal != null)
            {
                ClosePort();
                return;
            }
            try
            {
                int speed;
                if (com.Text.Trim() == "" || !int.TryParse(baud.Text, out speed) || speed <= 0)
                    throw new ArgumentException("请选择串口和有效波特率");
                if (MeterBusy(com.Text)) throw new InvalidOperationException("该串口正在采集功耗");
                terminal = Wire.OpenPort(com.Text.Trim(), speed);
                BeginCapture();
                Report("已打开 " + terminal.PortName + "   " + speed + "  8N1");
            }
            catch (Exception ex)
            {
                ClosePort();
                Report(ex.Message);
            }
            EnableControls();
        };
        direct.Click += (s, e) =>
        {
            try
            {
                var data = Payload(false);
                terminal.Write(data, 0, data.Length);
                log.Record(true, data);
                status.Text = "已写入串口 " + data.Length + " B，查看 RX 核对设备应答。";
            }
            catch (Exception ex)
            {
                Report(ex.Message);
            }
        };
        Primary(echo);
        echo.Click += async (s, e) =>
        {
            try
            {
                await Run(null, Payload(true), (int)repeat.Value);
            }
            catch (Exception ex)
            {
                Report(ex.Message);
            }
        };
        clear.Click += (s, e) =>
        {
            log.Clear();
            traffic.Items.Clear();
            detail.Clear();
        };
        export.Click += (s, e) =>
        {
            using (
                var dialog =
                    new FolderBrowserDialog { Description = "选择父目录，另存最近 3000 条记录及对应的 TX、RX 原始流" })
            {
                if (dialog.ShowDialog() != DialogResult.OK) return;
                try
                {
                    SetFolder(log.Export(dialog.SelectedPath));
                    status.Text = "日志已另存到 " + location;
                }
                catch (Exception ex)
                {
                    Report(ex.Message);
                }
            }
        };
        browse.Click += (s, e) =>
        {
            try
            {
                var path = location ?? TraceBook.Home;
                Directory.CreateDirectory(path);
                Process.Start(new ProcessStartInfo(path) { UseShellExecute = true, Verb = "open" });
            }
            catch (Exception ex)
            {
                Report(ex.Message);
            }
        };
        capture.CheckedChanged += (s, e) =>
        {
            SetFolder(location);
            EnableControls();
        };
        saveWave.Click += (s, e) =>
        {
            using (var d =
                       new SaveFileDialog { Filter = "J232 录波|*.j232", FileName = "J232_" + plot.Data.Id + ".j232" })
            {
                if (d.ShowDialog() != DialogResult.OK) return;
                try
                {
                    Archive.Save(plot.Data, d.FileName);
                    status.Text = "已保存 " + d.FileName;
                }
                catch (Exception ex)
                {
                    Report(ex.Message);
                }
            }
        };
        loadWave.Click += (s, e) =>
        {
            using (var d = new OpenFileDialog { Filter = "J232 录波|*.j232" })
            {
                if (d.ShowDialog() != DialogResult.OK) return;
                try
                {
                    Display(Archive.Load(d.FileName), "本地录波");
                    status.Text = "已打开 " + d.FileName;
                }
                catch (Exception ex)
                {
                    Report(ex.Message);
                }
            }
        };
        detail.Font = new Font("Consolas", 10);
        SetFolder(null);
        EnableControls();
        timer.Tick += (s, e) =>
        {
            if (stop == null && terminal != null) Receive();
            Drain();
        };
        timer.Start();
        Disposed += (s, e) =>
        {
            timer.Dispose();
            ClosePort();
            log.Dispose();
        };
    }
    void SetFolder(string path)
    {
        location = path;
        folder.ForeColor = ForeColor;
        folder.Text = (capture.Checked ? "自动保存到  " + TraceBook.Home : "自动保存已关闭") +
                      (path == null ? "    ·    手动保存最近 3000 条记录" : "    ·    最近目录  " + path);
    }
    void Report(string message)
    {
        log.Note(message);
        status.Text = message;
    }
    void EnableControls()
    {
        bool free = stop == null;
        SettingsEnabled();
        compact.Enabled = free && terminal == null && capture.Checked;
        if (!compact.Enabled && free) compact.Checked = false;
        period.Enabled = size.Enabled = mode.Enabled = delay.Enabled = openEntry.Enabled = free;
        rounds.Enabled = free && mode.SelectedIndex == 0;
        duration.Enabled = free && mode.SelectedIndex == 1;
        probe.Enabled = live.Enabled = startBench.Enabled = simulate.Enabled = free;
        linkState.Text = !free ? "任务运行中" : terminal == null ? "串口未打开" : terminal.PortName + "   已连接";
        linkState.ForeColor = free && terminal == null ? Color.SlateGray : Teal;
        com.Enabled = baud.Enabled = refresh.Enabled = capture.Enabled = free && terminal == null;
        toggle.Text = terminal == null ? "打开串口" : "关闭串口";
        direct.Enabled = free && terminal != null;
        fetch.Enabled = upgrade.Enabled = demo.Enabled = phase.Enabled = toggle.Enabled = loadWave.Enabled =
            echo.Enabled = free;
        save.Enabled = saveWave.Enabled = free && plot.Data != null;
        fft.Enabled = plot.Data != null;
        cancel.Enabled = !free;
        EnablePower();
        EnableIdentity();
    }
    void BeginCapture()
    {
        if (capture.Checked)
        {
            log.Start(TraceBook.Home);
            SetFolder(log.Folder);
        }
    }
    void EndCapture()
    {
        log.Flush();
        log.Stop();
    }
    void ClosePort()
    {
        var old = terminal;
        terminal = null;
        if (old != null && stop == null)
        {
            try
            {
                for (int i = 0; i < 16 && old.BytesToRead > 0; i++)
                    log.Record(false, Wire.ReadPort(old));
            }
            catch (Exception ex)
            {
                log.Note("关闭前读取失败。" + ex.Message);
            }
        }
        if (old != null)
        {
            try
            {
                old.Dispose();
                Report("串口已关闭");
            }
            catch (Exception ex)
            {
                Report(ex.Message);
            }
        }
        EndCapture();
        if (!IsDisposed && !Disposing) EnableControls();
    }
    void Receive()
    {
        try
        {
            for (int j = 0; j < 8 && terminal.BytesToRead > 0; j++)
                log.Record(false, Wire.ReadPort(terminal));
        }
        catch (TimeoutException)
        {
        }
        catch (Exception ex)
        {
            ClosePort();
            Report(ex.Message);
        }
    }
    byte[] Payload(bool loop)
    {
        var data = Codec.Input(input.Text, format.SelectedIndex == 1, loop ? 0 : Math.Max(0, ending.SelectedIndex));
        if (data.Length == 0 || data.Length > (loop ? 128 : 4096))
            throw new FormatException(loop ? "回环正文应为 1–128 字节" : "串口直发应为 1–4096 字节");
        return data;
    }
    void PreviewInput()
    {
        try
        {
            var a = Payload(false);
            bytes.Text = "直发  " + a.Length + " B     " + Codec.Hex(a);
            bytes.ForeColor = Color.FromArgb(32, 91, 115);
        }
        catch (Exception ex)
        {
            bytes.Text = ex.Message;
            bytes.ForeColor = Color.Firebrick;
        }
    }
    void Latest()
    {
        if (traffic.Items.Count == 0) return;
        var item = traffic.Items[traffic.Items.Count - 1];
        item.Selected = true;
        item.EnsureVisible();
    }
    void Drain()
    {
        string text;
        var rows = log.Drain(out text);
        if (stats.Text != text) stats.Text = text;
        if (capture.Checked && log.Failure != null)
        {
            folder.Text = log.Failure;
            folder.ForeColor = Color.Firebrick;
        }
        if (rows.Length == 0) return;
        traffic.BeginUpdate();
        foreach (var r in rows)
        {
            string summary = r.Description.Split('\r')[0];
            string raw = r.Data.Length == 0                ? ""
                         : r.Description == "串口原始数据" ? Codec.Text(r.Data)
                                                           : Codec.Hex(r.Data);
            var item = new ListViewItem(new[] { r.Time.Substring(11), r.Direction, r.Data.Length.ToString(), summary,
                                                raw.Length > 150 ? raw.Substring(0, 150) + "…" : raw });
            item.Tag = r;
            item.ForeColor = r.Bad                 ? Color.Firebrick
                             : r.Direction == "TX" ? Color.FromArgb(12, 82, 153)
                             : r.Direction == "RX" ? Color.FromArgb(0, 105, 84)
                                                   : Color.FromArgb(89, 99, 111);
            traffic.Items.Add(item);
        }
        while (traffic.Items.Count > TraceBook.Limit)
            traffic.Items.RemoveAt(0);
        traffic.EndUpdate();
        if (follow.Checked) Latest();
    }
    void Example()
    {
        log.Note("离线示例，未连接串口");
        log.Record(true, Encoding.ASCII.GetBytes("AT\r"));
        log.Record(false, Encoding.ASCII.GetBytes("OK\r\n"));
        log.Record(true, Encoding.ASCII.GetBytes("data\r"));
        log.Record(true, Codec.Input(Pps, true, 0));
        using (var link = new Wire("", 0, 1, System.Threading.CancellationToken.None, p => new byte[0]))
        {
            var a = link.Frame(0x44, Codec.Input("00 FF 2B 2B 2B 0D 0A 55 AA", true, 0));
            log.Record(true, a);
            byte[] r = new byte[a.Length - 3];
            r[0] = 1;
            r[1] = 0x90;
            r[6] = (byte)(a[6] - 3);
            Array.Copy(a, 12, r, 8, 20);
            r[10] = 1;
            r[11] = 0;
            r[14]++;
            r[17] = 0xc4;
            r[18]++;
            Array.Copy(a, 32, r, 29, 9);
            Wire.Words(Wire.Crc(r, r.Length - 4, 0x82f63b78)).CopyTo(r, r.Length - 4);
            log.Record(false, r);
        }
        preset.SelectedItem = "回环  /  二进制样例";
        Drain();
    }
}
}
