using System;
using System.Drawing;
using System.IO;
using System.Text;
using System.Globalization;
using System.Windows.Forms;

namespace J232
{
// 全通道记录去均值后乘周期 Hann 窗，补零到二的幂。非直流、非 Nyquist 点使用单边峰值。
internal sealed class Spectrum
{
    public readonly double[] Magnitudes;
    public readonly double Step, Resolution;
    public readonly int Peak;
    internal Spectrum(Wave wave, int channel)
    {
        int count = channel == 0 ? wave.Count : wave.AuxCount;
        if (count < 8) throw new InvalidDataException("当前通道的有效样本不足 8 点");
        int n = 8;
        while (n < count)
            n *= 2;
        double rate = channel == 0 ? wave.Rate : wave.AuxRate;
        Step = rate / n;
        Resolution = rate / count;
        double[] real = new double[n], imag = new double[n];
        double mean = 0, weight = 0;
        for (int i = 0; i < count; ++i)
            mean += wave.Read(channel, i);
        mean /= count;
        for (int i = 0; i < count; ++i)
        {
            double win = 0.5 - 0.5 * Math.Cos(2 * Math.PI * i / count);
            weight += win;
            real[i] = (wave.Read(channel, i) - mean) * win;
        }
        for (int i = 1, j = 0; i < n; ++i)
        {
            int bit = n >> 1;
            while ((j & bit) != 0)
            {
                j ^= bit;
                bit >>= 1;
            }
            j ^= bit;
            if (i < j)
            {
                double tmp = real[j];
                real[j] = real[i];
                real[i] = tmp;
            }
        }
        for (int len = 2; len <= n; len *= 2)
        {
            for (int k = 0; k < len / 2; ++k)
            {
                double c = Math.Cos(2 * Math.PI * k / len), s = -Math.Sin(2 * Math.PI * k / len);
                for (int a = k; a < n; a += len)
                {
                    int b = a + len / 2;
                    double x = real[b] * c - imag[b] * s, y = real[b] * s + imag[b] * c;
                    real[b] = real[a] - x;
                    imag[b] = imag[a] - y;
                    real[a] += x;
                    imag[a] += y;
                }
            }
        }
        Magnitudes = new double[n / 2 + 1];
        for (int i = 0; i < Magnitudes.Length; ++i)
        {
            Magnitudes[i] = Math.Sqrt(real[i] * real[i] + imag[i] * imag[i]) * (i == 0 || i == n / 2 ? 1 : 2) / weight;
            if (i > 0 && Magnitudes[i] > 0 && (Peak == 0 || Magnitudes[i] > Magnitudes[Peak])) Peak = i;
        }
    }
    public void Export(string path)
    {
        using (var file = new StreamWriter(path, false, new UTF8Encoding(true)))
        {
            file.WriteLine("频率Hz,单边峰值ADC原码");
            for (int i = 0; i < Magnitudes.Length; ++i)
                file.WriteLine(string.Format(CultureInfo.InvariantCulture, "{0:G12},{1:G12}", i * Step, Magnitudes[i]));
        }
    }
}
internal sealed class SpectrumPlot : Control
{
    internal Spectrum Data;
    int hover = -1;
    internal SpectrumPlot()
    {
        DoubleBuffered = true;
        BackColor = Color.White;
        Dock = DockStyle.Fill;
        MouseMove += (s, e) =>
        {
            hover = e.X;
            Invalidate();
        };
        MouseLeave += (s, e) =>
        {
            hover = -1;
            Invalidate();
        };
    }
    protected override void OnPaint(PaintEventArgs e)
    {
        if (Data == null) return;
        int width = Width - 110, height = Height - 115;
        if (width < 50 || height < 45) return;
        var g = e.Graphics;
        int n = Data.Magnitudes.Length - 1;
        double high = 0;
        foreach (var v in Data.Magnitudes)
            high = Math.Max(high, v);
        high = Math.Max(1, high * 1.1);
        int cursor = hover >= 70 && hover <= width + 70 ? (int)Math.Round((hover - 70) * n / (double)width) : Data.Peak;
        string title = string.Format("单边幅值    /    {0:N2} Hz     峰值 {1:F3} 原码     ·     频点间距 {2:N2} Hz",
                                     cursor * Data.Step, Data.Magnitudes[cursor], Data.Step);
        g.DrawString(title, Font, Brushes.DarkSlateGray, 15, 14);
        using (var grid = new Pen(Color.FromArgb(228, 235, 241))) using (var pen = new Pen(Color.Teal, 1.45f))
        {
            for (int j = 0; j <= 4; j++)
            {
                int y = 60 + height * j / 4;
                g.DrawLine(grid, 70, y, 70 + width, y);
                g.DrawString((high * (4 - j) / 4).ToString("0.##"), Font, Brushes.SlateGray, 6, y - 9);
            }
            for (int j = 0; j <= 6; j++)
            {
                int x = 70 + width * j / 6;
                g.DrawLine(grid, x, 60, x, 60 + height);
                g.DrawString((n * Data.Step * j / 6).ToString("0.#"), Font, Brushes.SlateGray, x - 23, 68 + height);
            }
            g.DrawString("Hz", Font, Brushes.SlateGray, 10, 68 + height);
            for (int k = 0; k <= n; k++)
            {
                float x = 70 + width * k / (float)n;
                g.DrawLine(pen, x, height + 60, x, (float)(height + 60 - height * Data.Magnitudes[k] / high));
            }
            float selected = 70 + width * cursor / (float)n;
            g.DrawLine(Pens.OrangeRed, selected, 60, selected, 60 + height);
        }
    }
}
internal sealed partial class Viewer
{
    readonly Button fft = Btn("频谱"), exportFft = Btn("导出频谱");
    readonly SpectrumPlot spectrum = new SpectrumPlot();
    void SetupSpectrum(Control holder)
    {
        holder.Controls.Add(spectrum);
        spectrum.Visible = false;
        holder.Controls.Add(plot);
        fft.Click += (s, e) =>
        {
            if (spectrum.Data != null)
            {
                TimeView();
                return;
            }
            if (plot.Data == null)
            {
                status.Text = "请先打开录波";
                return;
            }
            try
            {
                var data = new Spectrum(plot.Data, plot.Channel);
                spectrum.Data = data;
                plot.Visible = false;
                spectrum.Visible = true;
                spectrum.BringToFront();
                fft.Text = "时域";
                exportFft.Enabled = true;
                measure.Text =
                    "全记录去均值，Hann 窗。采样率除以原始点数为 " + data.Resolution.ToString("F2") + " Hz。";
                status.Text = data.Peak == 0 ? "无交流分量"
                                             : "最高非直流频点   " + (data.Step * data.Peak).ToString("N2") +
                                                   " Hz     移动鼠标查看各频点";
            }
            catch (Exception ex)
            {
                Report(ex.Message);
            }
        };
        exportFft.Enabled = false;
        exportFft.Click += (s, e) =>
        {
            using (var d = new SaveFileDialog { Filter = "CSV|*.csv", FileName = "FFT_" + plot.Data.Id + "_" +
                                                                                 Wave.Names[plot.Channel] + ".csv" })
            {
                if (d.ShowDialog() != DialogResult.OK) return;
                try
                {
                    spectrum.Data.Export(d.FileName);
                    status.Text = "已导出 " + d.FileName;
                }
                catch (Exception ex)
                {
                    Report(ex.Message);
                }
            }
        };
    }
    void TimeView()
    {
        spectrum.Data = null;
        spectrum.Visible = false;
        plot.Visible = true;
        fft.Text = "频谱";
        exportFft.Enabled = false;
        plot.ResetMarks();
    }
}
}
