using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.IO;
using System.Net;
using System.Text;

namespace J232
{
internal sealed class PowerReport
{
    internal string Port, Device, Mcu, Server, Client, Origin, Notes, Outcome, Source;
    internal static string Folder(string parent)
    {
        return Directory
            .CreateDirectory(Path.Combine(parent, "PM9817D_" + DateTime.Now.ToString("yyyyMMdd_HHmmss") + "_" +
                                                      Guid.NewGuid().ToString("N").Substring(0, 8)))
            .FullName;
    }
    internal static string Replay(string file, string parent)
    {
        var report = new PowerReport { Source = Path.GetFileName(file), Outcome = "历史导入" };
        return report.CopyTo(file, parent, 0);
    }
    internal string CopyTo(string file, string parent, double supply)
    {
        string dir = Folder(parent);
        string copy = Path.Combine(dir, "samples.csv");
        File.Copy(file, copy);
        Write(dir, PowerData.Load(copy, supply));
        return dir;
    }
    internal static void Chart(Graphics g, Font font, int width, int height, PowerData d)
    {
        g.Clear(Color.White);
        if (width < 180 || height < 70) return;
        if (d == null || d.Good == 0)
        {
            g.DrawString(d == null ? "选择功耗仪串口开始采集，或导入 PM9817D 原始 CSV。"
                                   : "等待有效读数，请检查接线、站号和波特率。",
                         font, Brushes.SlateGray, 24, 26);
            return;
        }
        int w = width - 120, h = height - 57;
        double span = Math.Max(0.0001, d.High - d.Low) * 1.12, top = (d.High + d.Low + span) / 2;
        using (var line = new Pen(Color.FromArgb(0, 125, 133), 1.5f)) using (var grid =
                                                                                 new Pen(Color.FromArgb(225, 235, 241)))
        {
            g.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
            int rows = h > 130 ? 4 : 2;
            for (int j = 0; j <= rows; j++)
            {
                float y = 20 + h * j / rows;
                g.DrawLine(grid, 84, y, 84 + w, y);
                g.DrawString((top - j * span / rows).ToString("0.####"), font, Brushes.SlateGray, 8, y - 10);
            }
            for (int j = 0; j <= 6; j++)
            {
                int x = 84 + w * j / 6;
                g.DrawLine(grid, x, 20, x, 20 + h);
                g.DrawString((d.Elapsed * j / 6000).ToString("0.##") + " s", font, Brushes.SlateGray, x - 19, h + 25);
            }
            var prev = new PointF();
            foreach (var b in d.Points)
            {
                float x = 84 + (float)(w * b.Ms / d.Elapsed), y1 = 20 + (float)(h * (top - b.High) / span),
                      y2 = 20 + (float)(h * (top - b.Low) / span);
                var pt = new PointF(x, (y1 + y2) / 2);
                if (!b.Break) g.DrawLine(line, prev, pt);
                g.DrawLine(line, x, y1, x, y2 + 0.6f);
                prev = pt;
            }
        }
    }
    internal void Write(string dir, PowerData d)
    {
        bool avg = d.Covered > 0, power = avg && d.HasVoltage;
        string basis = d.Supply > 0   ? "按手填 " + PowerData.F(d.Supply) + " V 估算"
                       : d.Good == 0  ? "无有效读数"
                       : d.HasVoltage ? "仪表实测"
                                      : "电压全为 0 V，请检查接线。功率和能量不可用";
        string[,] rows = {
            { "平均电流 / mA", PowerData.F(d.Mean, avg) },
            { "峰值电流 / mA", PowerData.F(d.High, d.Good > 0) },
            { "电量 / mAh", PowerData.F(d.Mah, avg) },
            { "平均功率 / mW", PowerData.F(d.MeanPower, power) },
            { "最低电流 / mA", PowerData.F(d.Low, d.Good > 0) },
            { "平均电压 / V", PowerData.F(d.MeanV, power) },
            { "峰值功率 / mW", PowerData.F(d.Supply > 0 ? d.High * d.Supply : d.Peak, d.Good > 0 && d.HasVoltage) },
            { "能量 / mWh", PowerData.F(d.Mwh, power) },
            { "电压依据", basis },
            { "测试状态", Outcome },
            { "开始时间", d.Started },
            { "测试工况", Notes },
            { "HC32F460", Mcu },
            { "H21E Server", Server },
            { "H21E Client", Client },
            { "固件版本来源", Origin },
            { "被测节点", Device },
            { "上位机版本", "v" + typeof(Viewer).Assembly.GetName().Version.ToString(3) },
            { "功耗仪", "PM9817D  ·  " + (Port ?? "串口未记录") + "  ·  " + d.Baud + " 8N1  ·  站号 " + d.Slave },
            { "仪表刷新周期", d.Refresh > 0 ? d.Refresh + " ms" : "未知" },
            { "轮询时长 / s", PowerData.F(d.Elapsed / 1000) },
            { "有效积分时长 / s", PowerData.F(d.Covered / 1000) },
            { "成功 / 失败", d.Good + " / " + (d.Count - d.Good) },
            { "断点数", d.Gaps.ToString() },
            { "仪表零电压次数", d.Zeros.ToString() },
            { "积分覆盖率", d.Elapsed > 0 ? PowerData.F(100 * d.Covered / d.Elapsed) + "%" : "—" },
            { "原始文件", Source ?? "samples.csv" },
            { "报表生成时间", DateTimeOffset.Now.ToString("yyyy-MM-dd HH:mm:ss zzz") }
        };
        var html =
            new StringBuilder(@"<!doctype html><html lang='zh-CN'><meta charset='utf-8'><title>J232 功耗测试报告</title>
<style>body{max-width:940px;margin:3% auto;color:#193546;font:14px/1.5 'Microsoft YaHei UI',sans-serif;padding:0 18px}
header{border-top:5px solid #007f83;padding-top:16px;letter-spacing:2px;color:#007377}h1{margin:5px 0;font-size:28px}
section{display:grid;grid-template-columns:repeat(4,1fr);gap:10px;margin:16px 0}article{border:1px solid #cddfe6;padding:9px 12px}
b{display:block;color:#007377;font-size:21px}img{width:100%}table{border-collapse:collapse;width:100%;table-layout:fixed}
td,th{text-align:left;padding:6px 8px;border-bottom:1px solid #dce7ec;overflow-wrap:anywhere}th{width:16%;color:#527182}
footer{color:#526c7c;margin-top:16px}button{float:right;cursor:pointer;padding:7px 16px;background:white;border:1px solid #91acb5}
.paper{display:none}
@page{size:A4;margin:25.4mm 31.75mm}
@media print{
 header,body>h1,button,strong{display:none}body{padding:0;margin:0;color:black;font:10.5pt/1.5 'Times New Roman',SimSun,serif}
 .paper{display:block}.cover,nav{break-after:page}.cover{height:233mm;position:relative;text-align:center}
 .cover h1{margin:0;padding-top:29mm;font-size:22pt}.cover table{position:absolute;top:164mm}
 .cover td,.cover th{color:black;font-size:12pt;border:.5pt solid black;height:7.5mm;text-align:center;font-weight:normal}
 .cover th{width:33%}.cover tr:last-child td{height:13mm}
 nav{text-align:center}nav a{display:block;text-align:left;color:black;text-decoration:none;margin-top:5mm}
 h2{font-size:15pt;margin:4mm 0 2mm;break-after:avoid}article,tr,img{break-inside:avoid}
 section{grid-template-columns:repeat(4,minmax(0,1fr));gap:4px}article{overflow-wrap:anywhere;padding:4px}
 td,th{padding:2px 4px}b{font-size:12pt}footer{font-size:9pt}
}</style>
<div class='paper cover'><h1>J232 功耗测试报告</h1><table>
<tr><th>编制人</th><td></td></tr><tr><th>审核人</th><td></td></tr>
<tr><th>日期</th><td>").Append(DateTime.Today.ToString("yyyy/MM/dd", System.Globalization.CultureInfo.InvariantCulture))
            .Append(@"</td></tr><tr><th>版本</th><td>V1.0</td></tr>
<tr><th>修订记录</th><td>首次编制，记录测试条件、电流趋势及统计结果。</td></tr></table></div>
<nav class='paper'>目录<a href='#results'>1　测试结果</a><a href='#trend'>2　电流趋势</a><a href='#setup'>3　测试条件与版本</a></nav>
<h2 class='paper' id='results'>1　测试结果</h2>
<header><button onclick='window.print()'>打印 / 保存 PDF</button>J232　 /　 PM9817D</header><h1>功耗测试报告</h1>");
        html.Append(WebUtility.HtmlEncode(d.Started + "　 ·　 " + basis + "　 ·　 " + Outcome));
        html.Append("<section>");
        var csv = new StringBuilder("项目,结果\r\n");
        for (int j = 0; j < rows.GetLength(0); j++)
        {
            string label = rows[j, 0], value = string.IsNullOrWhiteSpace(rows[j, 1]) ? "未记录" : rows[j, 1];
            csv.Append(TraceBook.Cell(label) + "," + TraceBook.Cell(value) + "\r\n");
            string v = WebUtility.HtmlEncode(value);
            if (j < 8)
                html.Append("<article>" + label + "<b>" + v + "</b></article>");
            else
            {
                if (j == 8)
                {
                    html.Append("</section><h2 class='paper' id='trend'>2　电流趋势（mA）</h2><strong>电流趋势　 /　 mA</strong>");
                    using (var bmp = new Bitmap(1100, 240)) using (var g = Graphics.FromImage(bmp)) using (
                        var stream = new MemoryStream()) using (var font = new Font("Segoe UI", 11))
                    {
                        Chart(g, font, bmp.Width, bmp.Height, d);
                        bmp.Save(stream, ImageFormat.Png);
                        html.Append("<img alt='电流趋势' src='data:image/png;base64," +
                                    Convert.ToBase64String(stream.ToArray()) + "'>");
                    }
                    html.Append("<h2 class='paper' id='setup'>3　测试条件与版本</h2><table>");
                }
                if (j % 2 == 0) html.Append("<tr>");
                html.Append("<th>" + label + "</th><td>" + v + "</td>");
                if (j % 2 == 1) html.Append("</tr>");
            }
        }
        html.Append("</table><footer>按相邻有效读数的时间间隔做梯形积分，失败或间隔超过 " + d.MaxGap +
                    (" ms " +
                     "时断开。平均值以有效积分时长为分母。轮询可能多次读到同一刷新值，峰值仅代表已读数据。横线表示数" +
                     "据不足。</footer></html>"));
        File.WriteAllText(Path.Combine(dir, "summary.csv"), csv.ToString(), new UTF8Encoding(true));
        File.WriteAllText(Path.Combine(dir, "report.html"), html.ToString(), new UTF8Encoding(false));
    }
}
}
