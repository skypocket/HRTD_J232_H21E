using System;
using System.IO;
using System.Data;
using System.Drawing;
using System.Windows.Forms;
using System.Threading.Tasks;
using System.Text.RegularExpressions;
using System.Collections.Generic;

namespace J232
{
internal static class Catalog
{
    internal static DataTable Scan(string root)
    {
        var table = new DataTable("Record");
        foreach (string name in new[] { "保存时间", "相别", "故障号", "主通道点数", "辅助帧数", "采样率", "校验",
                                        "文件" })
            table.Columns.Add(name);
        if (!Directory.Exists(root)) return table;
        var dirs = new List<string> { root };
        foreach (var folder in Directory.GetDirectories(root))
            if ((File.GetAttributes(folder) & FileAttributes.ReparsePoint) == 0) dirs.Add(folder);
        foreach (string folder in dirs)
        {
            foreach (string path in Directory.GetFiles(folder, "*.j232"))
            {
                if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0) continue;
                var m = Regex.Match(Path.GetFileName(path), @"^J232_([ABC])_\d+_");
                string phase = m.Success ? m.Groups[1].Value : "未知";
                string date = File.GetLastWriteTime(path).ToString("yyyy-MM-dd HH:mm:ss");
                try
                {
                    var wave = Archive.Load(path);
                    table.Rows.Add(date, phase, wave.Id, wave.Count, wave.AuxCount, wave.Rate, "通过", path);
                }
                catch (Exception ex)
                {
                    if (!(ex is InvalidDataException || ex is IOException || ex is UnauthorizedAccessException)) throw;
                    table.Rows.Add(date, phase, "—", "—", "—", "—", "异常", path);
                }
            }
        }
        table.DefaultView.Sort = "保存时间 DESC, 文件 DESC";
        return table;
    }
    internal static void SaveIndex(DataTable table, string root)
    {
        Directory.CreateDirectory(root);
        string target = Path.Combine(root, "record-index.xml");
        string tmp = target + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            table.WriteXml(tmp, XmlWriteMode.WriteSchema);
            if (File.Exists(target))
                File.Replace(tmp, target, null);
            else
                File.Move(tmp, target);
        }
        finally
        {
            if (File.Exists(tmp)) File.Delete(tmp);
        }
    }
}
internal sealed class Measurement
{
    public int Low = 4095, High;
    public double Rms;
    public Measurement(Wave wave, int ch, int first, int last)
    {
        if (first < 0 || first > last || last >= (ch == 0 ? wave.Count : wave.AuxCount))
            throw new ArgumentOutOfRangeException();
        double sum = 0;
        for (int i = first; i <= last; i++)
        {
            int v = wave.Read(ch, i);
            Low = Math.Min(Low, v);
            High = Math.Max(High, v);
            sum += (double)v * v;
        }
        Rms = Math.Sqrt(sum / (last - first + 1));
    }
}
internal sealed partial class Viewer
{
    readonly ListView archiveRows = new ListView { Dock = DockStyle.Fill, View = View.Details, FullRowSelect = true,
                                                   HideSelection = false, MultiSelect = false };
    readonly TextBox filter = new TextBox { Width = 180 };
    readonly ComboBox filterPhase = Choices(100);
    readonly Label historyCount = Line(), measure = Line();
    readonly Button rescan = Btn("刷新索引"), openEntry = Btn("查看录波");
    DataTable catalog;
    string library;
    void SetupHistory()
    {
        var content = Stack(49, 38, 0, 37);
        historyTab.Controls.Add(content);
        filterPhase.Items.AddRange(new object[] { "全部相别", "A", "B", "C", "未知" });
        filterPhase.SelectedIndex = 0;
        var choose = Btn("选择目录");
        var home = Btn("默认目录");
        Primary(openEntry);
        content.Controls.Add(Strip(filterPhase, LabelOf("故障号或日期"), filter, rescan, choose, home, openEntry));
        content.Controls.Add(historyCount);
        content.Controls.Add(archiveRows);
        var path = Line();
        path.Text = library = TraceBook.Home;
        content.Controls.Add(path);
        int[] widths = { 185, 63, 100, 110, 92, 100, 75, 340 };
        int i = 0;
        foreach (string n in new[] { "保存时间", "相别", "故障号", "主通道点数", "辅助帧数", "采样率 Hz", "校验",
                                     "文件" })
            archiveRows.Columns.Add(n, widths[i++]);
        filter.TextChanged += (s, e) => FilterRows();
        filterPhase.SelectedIndexChanged += (s, e) => FilterRows();
        rescan.Click += async (s, e) => await RefreshIndex();
        historyTab.VisibleChanged += async (s, e) =>
        {
            if (historyTab.Visible && !previewing) await RefreshIndex();
        };
        home.Click += async (s, e) =>
        {
            if (!rescan.Enabled) return;
            path.Text = library = TraceBook.Home;
            await RefreshIndex();
        };
        choose.Click += async (s, e) =>
        {
            if (!rescan.Enabled) return;
            using (var d = new FolderBrowserDialog { Description = "选择录波目录，检查当前目录和直接子目录" })
            {
                if (d.ShowDialog() != DialogResult.OK) return;
                path.Text = library = d.SelectedPath;
                await RefreshIndex();
            }
        };
        archiveRows.DoubleClick += (s, e) => OpenEntry();
        openEntry.Click += (s, e) => OpenEntry();
        archiveRows.KeyDown += (s, e) =>
        {
            if (e.KeyCode == Keys.Enter) OpenEntry();
        };
    }
    async Task RefreshIndex()
    {
        if (!rescan.Enabled) return;
        rescan.Enabled = false;
        historyCount.Text = "正在核对录波和 CRC32C…";
        string root = library;
        try
        {
            var data = await Task.Run(() => Catalog.Scan(root));
            if (IsDisposed) return;
            catalog = data;
            FilterRows();
            if (root == TraceBook.Home && Directory.Exists(root)) await Task.Run(() => Catalog.SaveIndex(data, root));
        }
        catch (Exception ex)
        {
            if (!IsDisposed) historyCount.Text = "索引异常   " + ex.Message;
        }
        finally
        {
            if (!IsDisposed) rescan.Enabled = true;
        }
    }
    void FilterRows()
    {
        if (catalog == null) return;
        string key = filter.Text.Trim();
        int invalid = 0;
        archiveRows.BeginUpdate();
        archiveRows.Items.Clear();
        foreach (DataRowView r in catalog.DefaultView)
        {
            if (filterPhase.SelectedIndex > 0 && r[1].ToString() != filterPhase.Text) continue;
            if (!(r[0].ToString().Contains(key) || r[2].ToString().Contains(key))) continue;
            var cells = Array.ConvertAll(r.Row.ItemArray, v => v.ToString());
            string full = cells[7];
            cells[7] = Path.GetFileName(full);
            var item = new ListViewItem(cells) { Tag = full };
            if (cells[6] != "通过")
            {
                item.ForeColor = Color.Firebrick;
                ++invalid;
            }
            archiveRows.Items.Add(item);
        }
        archiveRows.EndUpdate();
        historyCount.Text = string.Format("当前 {0} 条    共 {1} 条    当前异常 {2} 条    ·    双击记录查看波形",
                                          archiveRows.Items.Count, catalog.Rows.Count, invalid);
    }
    void OpenEntry()
    {
        if (stop != null || archiveRows.SelectedItems.Count == 0) return;
        var item = archiveRows.SelectedItems[0];
        try
        {
            Display(Archive.Load((string)item.Tag), "历史  " + item.SubItems[1].Text + "  " + item.Text);
        }
        catch (Exception ex)
        {
            Report(ex.Message);
        }
    }
    Control AnalysisBar()
    {
        measure.AutoSize = true;
        measure.Dock = DockStyle.None;
        measure.Padding = new Padding(5, 6, 0, 0);
        var clear = Btn("清除游标");
        clear.Click += (s, e) =>
        {
            if (spectrum.Data == null) plot.ResetMarks();
        };
        var p = Strip(clear, exportFft, measure);
        plot.Measured = t => measure.Text = t;
        return p;
    }
    static void CheckAnalysis(string root)
    {
        var stats = new BenchStats();
        for (int i = 1; i <= 100; i++)
            stats.Success(i);
        if (stats.Percentile(95) != 95 || stats.Percentile(99) != 99 || stats.Percentile(50) != 50)
            throw new Exception("分位数异常");
        var w = Wave.Demo();
        Array.Clear(w.Samples, 0, w.Samples.Length);
        w.Samples[0] = 3;
        w.Samples[2] = 4;
        var m = new Measurement(w, 0, 0, 1);
        if (m.High - m.Low != 1 || Math.Abs(m.Rms - Math.Sqrt(12.5)) > 1e-8) throw new Exception("区间统计异常");
        for (int k = 0; k < w.AuxCount; k++)
        {
            var value = (ushort)Math.Round(2048 + 1200 * Math.Sin(2 * Math.PI * 20 * k / w.AuxCount));
            BitConverter.GetBytes(value).CopyTo(w.Samples, 2 * (w.Count + 4 * k));
        }
        Spectrum spectrum = new Spectrum(w, 1);
        if (spectrum.Peak != 20 || spectrum.Peak * spectrum.Step != 500 || Math.Abs(spectrum.Magnitudes[20] - 1200) > 1)
            throw new Exception("FFT 频点或幅值异常");
        spectrum.Export(Path.Combine(root, "fft.csv"));
        if (File.ReadAllLines(Path.Combine(root, "fft.csv")).Length != 258) throw new Exception("FFT CSV 行数");
        var dir = Path.Combine(root, "catalog");
        Directory.CreateDirectory(dir);
        Archive.Save(w, Path.Combine(dir, "J232_C_17_123.j232"));
        File.WriteAllText(Path.Combine(dir, "bad.j232"), "invalid");
        var items = Catalog.Scan(dir);
        if (items.Select("相别='C' AND 校验='通过'").Length != 1 || items.Select("校验='异常'").Length != 1)
            throw new Exception("索引异常");
        Catalog.SaveIndex(items, dir);
        var recovered = new DataTable();
        recovered.ReadXml(Path.Combine(dir, "record-index.xml"));
        if (recovered.Rows.Count != items.Rows.Count) throw new Exception("索引写入异常");
    }
}
}
