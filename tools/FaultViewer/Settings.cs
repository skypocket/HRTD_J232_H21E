using System;
using System.Drawing;
using System.IO;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace J232
{
internal sealed class Parameters
{
    internal static readonly string[] Keys = { "Dead_tm",     "Sam_rate",      "Latch_dth",      "Coc_value",
                                               "Cdc_value",   "Trigger_uplim", "Trigger_offlim", "Send_interval",
                                               "Volt_vpp",    "Curr_vpp",      "Volt_abr",       "Curr_abr",
                                               "Trigger_mask" };
    internal static readonly string[] Titles = { "触发死区",       "主采样率",       "锁存深度",     "晶振修正值",
                                                 "时钟偏差修正值", "触发参考上限",   "触发参考下限", "状态上报间隔",
                                                 "电场峰峰值",     "暂态电流峰峰值", "电场突变量",   "暂态电流突变量",
                                                 "软件触发来源" };
    internal static readonly string[] Notes = { "秒，软件触发最短间隔 250 ms",
                                                "S/s，由固件决定",
                                                "旧板锁存，仅保存",
                                                "Hz，旧时钟，仅保存",
                                                "旧时钟，仅保存",
                                                "0.01 V，旧 PWM，仅保存",
                                                "0.01 V，旧 PWM，仅保存",
                                                "分钟，PPS 锁定时按时隙上报",
                                                "ADC 原码，软件触发确认",
                                                "ADC 原码，软件触发确认",
                                                "ADC 原码，比较前一周波",
                                                "ADC 原码，比较前一周波",
                                                "0 关闭，1 电场，2 暂态，3 两者" };
    internal static readonly uint[] Min = { 0, 12800, 1, 25000001, 0, 2, 1, 1, 0, 0, 1, 1, 0 };
    internal static readonly uint[] Max = { 3600, 1000000, 65535, 26999999, uint.MaxValue, 329, 328,
                                            30,   4095,    4095,  4095,     4095,          3 };
    internal readonly uint Revision, Flags;
    internal readonly uint[] Values = new uint[13];
    internal Parameters(byte[] data)
    {
        if (data.Length != 64 || Wire.U(data, 0) != 1) throw new InvalidDataException("参数响应长度或格式版本错误");
        Revision = Wire.U(data, 4);
        Flags = Wire.U(data, 8);
        for (int i = 0; i < Values.Length; i++)
            Values[i] = Wire.U(data, 12 + i * 4);
        Check(Values);
    }
    internal static void Check(uint[] values)
    {
        if (values.Length != Keys.Length) throw new InvalidDataException("参数数量不符");
        for (int i = 0; i < values.Length; i++)
            if (values[i] < Min[i] || values[i] > Max[i]) throw new InvalidDataException(Titles[i] + "超出范围");
        if (values[5] <= values[6]) throw new InvalidDataException("触发参考上限应大于下限");
    }
    internal static Parameters Read(Wire link) { return new Parameters(link.Call(0x46, new byte[0], 3)); }
    internal Parameters Apply(Wire link, uint[] values, uint action)
    {
        Check(values);
        var request = new uint[16];
        request[0] = 1;
        request[1] = Revision;
        request[2] = action;
        Array.Copy(values, 0, request, 3, values.Length);
        var reply = link.Call(0x47, Wire.Words(request), 2);
        var actual = link.Call(0x46, new byte[0], 3);
        if (!System.Linq.Enumerable.SequenceEqual(reply, actual))
            throw new InvalidDataException("写入应答和读回不一致，请重新读取");
        var result = new Parameters(actual);
        if (action < 2 && !System.Linq.Enumerable.SequenceEqual(values, result.Values))
            throw new InvalidDataException("设备值与提交值不一致");
        if ((action & 1) != 0 && (result.Flags & 1) == 0) throw new InvalidDataException("设备尚未确认持久化");
        if (action >= 2 && (result.Flags & 2) == 0) throw new InvalidDataException("设备未恢复默认值");
        return result;
    }
}
internal sealed partial class Viewer
{
    readonly Panel settingsTab = new Panel();
    readonly DataGridView fields = new DataGridView();
    readonly Button readSettings = Btn("读取参数"), applySettings = Btn("临时应用"), saveSettings = Btn("写入并保存"),
                    restoreSettings = Btn("恢复出厂参数");
    readonly Label settingsInfo = Line();
    Parameters config;
    void SetupSettings()
    {
        var panel = Stack(46, 38, 0, 39);
        settingsTab.Controls.Add(panel);
        Primary(readSettings);
        panel.Controls.Add(Strip(readSettings, applySettings, saveSettings, restoreSettings));
        settingsInfo.BackColor = Color.FromArgb(232, 246, 245);
        settingsInfo.ForeColor = Teal;
        settingsInfo.Padding = new Padding(10, 0, 0, 0);
        panel.Controls.Add(settingsInfo);
        fields.Dock = DockStyle.Fill;
        fields.BorderStyle = BorderStyle.None;
        fields.BackgroundColor = Color.White;
        fields.RowHeadersVisible = false;
        fields.AllowUserToResizeRows = false;
        fields.AllowUserToDeleteRows = fields.AllowUserToAddRows = false;
        fields.EnableHeadersVisualStyles = false;
        fields.ColumnHeadersDefaultCellStyle.BackColor = Color.FromArgb(236, 242, 247);
        fields.ColumnHeadersHeightSizeMode = DataGridViewColumnHeadersHeightSizeMode.DisableResizing;
        fields.ColumnHeadersHeight = 34;
        fields.RowTemplate.Height = 34;
        fields.GridColor = Color.FromArgb(219, 230, 236);
        fields.CellBorderStyle = DataGridViewCellBorderStyle.SingleHorizontal;
        fields.DefaultCellStyle.SelectionBackColor = Color.FromArgb(209, 237, 237);
        fields.DefaultCellStyle.SelectionForeColor = Ink;
        fields.EditMode = DataGridViewEditMode.EditOnEnter;
        int[] weights = { 136, 142, 100, 109, 163, 310 };
        int column = 0;
        foreach (string label in new[] { "参数", "协议字段", "设备值", "待写值", "允许范围", "用途与单位" })
        {
            var c = new DataGridViewTextBoxColumn { HeaderText = label, ReadOnly = column != 3,
                                                    SortMode = DataGridViewColumnSortMode.NotSortable,
                                                    AutoSizeMode = DataGridViewAutoSizeColumnMode.Fill,
                                                    FillWeight = weights[column++] };
            fields.Columns.Add(c);
        }
        fields.Columns[3].DefaultCellStyle.BackColor = Color.FromArgb(239, 249, 249);
        for (int i = 0; i < Parameters.Keys.Length; i++)
        {
            fields.Rows.Add(Parameters.Titles[i], Parameters.Keys[i], "—", "",
                            i == 1 ? "只读" : Parameters.Min[i] + " – " + Parameters.Max[i], Parameters.Notes[i]);
        }
        fields.Rows[1].Cells[3].ReadOnly = true;
        fields.Rows[1].Cells[3].Style.BackColor = Color.WhiteSmoke;
        panel.Controls.Add(fields);
        var hint = Line();
        hint.Text = "先读取当前相别，再编辑待写值。临时应用在复位后失效。保存可能短暂停采，恢复出厂参数会同时保存。";
        panel.Controls.Add(hint);
        readSettings.Click += async (s, e) => await SettingsTask(-1);
        applySettings.Click += async (s, e) => await SettingsTask(0);
        saveSettings.Click += async (s, e) => await SettingsTask(1);
        restoreSettings.Click += async (s, e) => await SettingsTask(3);
        phase.SelectedIndexChanged += (s, e) => InvalidateSettings();
        com.TextChanged += (s, e) => InvalidateSettings();
        baud.TextChanged += (s, e) => InvalidateSettings();
        InvalidateSettings();
    }
    void InvalidateSettings()
    {
        config = null;
        foreach (DataGridViewRow row in fields.Rows)
        {
            row.Cells[2].Value = "—";
            row.Cells[3].Value = "";
        }
        settingsInfo.Text = "尚未读取设备参数。旧板专用字段可保存，当前硬件不会执行。";
        SettingsEnabled();
    }
    void SettingsEnabled()
    {
        readSettings.Enabled = stop == null;
        fields.Enabled = applySettings.Enabled = saveSettings.Enabled = restoreSettings.Enabled =
            stop == null && config != null;
    }
    void ShowSettings(Parameters data, string source)
    {
        config = data;
        for (int i = 0; i < data.Values.Length; i++)
            fields.Rows[i].Cells[2].Value = fields.Rows[i].Cells[3].Value = data.Values[i].ToString();
        settingsInfo.Text = source + "    ·    " + phase.Text + "    ·    修订号 " + data.Revision + "    ·    " +
                            ((data.Flags & 1) != 0 ? "已保存到设备" : "当前运行值未写入 Flash") +
                            ((data.Flags & 2) != 0 ? "    ·    出厂值" : "");
        fields.ClearSelection();
        SettingsEnabled();
    }
    async Task SettingsTask(int action)
    {
        if (stop != null || action >= 0 && config == null) return;
        var previous = config;
        var values = new uint[13];
        if (action == 0 || action == 1)
        {
            if (!fields.EndEdit()) return;
            try
            {
                for (int i = 0; i < values.Length; i++)
                {
                    if (!uint.TryParse(Convert.ToString(fields.Rows[i].Cells[3].Value), out values[i]))
                        throw new InvalidDataException(Parameters.Titles[i] + "需要非负整数");
                }
                Parameters.Check(values);
            }
            catch (Exception ex)
            {
                Report(ex.Message);
                return;
            }
        }
        if (action == 3) values = previous.Values;
        if (action == 1 || action == 3)
        {
            string text = action == 3 ? "恢复出厂参数并写入 Flash" : "写入参数到 Flash";
            if (MessageBox.Show(this, phase.Text + "  " + text + "，可能短暂停止采样。继续吗？", "确认设备参数",
                                MessageBoxButtons.YesNo, MessageBoxIcon.Warning,
                                MessageBoxDefaultButton.Button2) != DialogResult.Yes)
                return;
        }
        InvalidateSettings();
        bool verified = false;
        Action<Wire, string, CancellationToken> task = (wire, dir, token) =>
        {
            var result = action < 0 ? Parameters.Read(wire) : previous.Apply(wire, values, (uint)action);
            Invoke((Action)(() =>
                            {
                                verified = true;
                                ShowSettings(result, action < 0 ? "读取完成" : "读回一致");
                                Report(phase.Text + "   " + settingsInfo.Text);
                            }));
        };
        await Run(null, job: task, title: action < 0 ? "参数读取" : "参数写入");
        if (!verified && action >= 0) settingsInfo.Text = "写入结果未确认。请重新读取后核对设备值。";
    }
}
}
