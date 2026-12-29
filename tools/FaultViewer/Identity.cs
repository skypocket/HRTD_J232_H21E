using System;
using System.Drawing;
using System.IO;
using System.Threading;
using System.Threading.Tasks;
using System.Text.RegularExpressions;
using System.Windows.Forms;

namespace J232
{
internal sealed class DeviceId
{
    internal readonly byte Node;
    internal readonly ushort Group, Device;
    internal readonly uint Revision;
    internal DeviceId(byte node, ushort group, ushort device, uint revision)
    {
        if (node < 1 || node > 3 || group == 0 || device == 0)
            throw new InvalidDataException("相别、组号或设备编号无效");
        Node = node;
        Group = group;
        Device = device;
        Revision = revision;
    }
    public override string ToString()
    {
        return "组 " + Group + "   /   " + (char)('A' + Node - 1) + " 相   /   设备 " + Device;
    }
    internal bool Matches(DeviceId other)
    {
        return other != null && other.Node == Node && other.Group == Group && other.Device == Device;
    }
    byte[] Encode() { return Wire.Words(1U | ((uint)Node << 8) | ((uint)Group << 16), Device, Revision); }
    static DeviceId Decode(byte[] data)
    {
        if (data.Length != 12 || data[0] != 1 || BitConverter.ToUInt16(data, 6) != 0)
            throw new InvalidDataException("设备身份应答格式错误");
        return new DeviceId(data[1], BitConverter.ToUInt16(data, 2), BitConverter.ToUInt16(data, 4), Wire.U(data, 8));
    }
    internal static DeviceId Read(Wire w, int attempts = 3)
    {
        var id = Decode(w.Call(0x4d, new byte[0], attempts));
        if (id.Node != w.Node) throw new InvalidDataException("相别切换中，请等待设备重新连接");
        return id;
    }
    internal DeviceId Save(Wire w, DeviceId next)
    {
        if (Node != w.Node) throw new InvalidDataException("读取后目标相别已改变");
        var bytes = new byte[20];
        Encode().CopyTo(bytes, 0);
        Array.Copy(next.Encode(), 0, bytes, 12, 8);
        var saved = Decode(w.Call(0x4e, bytes, 2));
        if (!saved.Matches(next) || saved.Revision != (Matches(next) ? Revision : unchecked(Revision + 1)))
            throw new InvalidDataException("设备回执不一致，请重新读取");
        return saved;
    }
    internal static string ParseGroup(string text)
    {
        var m = Regex.Match(text, @"\+GROUP:(\d{1,5},\d{1,5},\d{1,5},\d{1,5})\r\nOK\r\n");
        return m.Success ? m.Groups[1].Value : null;
    }
    internal static ushort[] Hub(Wire w)
    {
        string result = w.ClientCommand("AT+GROUP?", ParseGroup);
        if (result == null) throw new IOException("未读到汇集组，请检查 Client 版本和串口");
        ushort[] values = Array.ConvertAll(result.Split(','), ushort.Parse);
        if (values[0] == 0) throw new InvalidDataException("汇集组无效");
        return values;
    }
    internal void CheckPeers(ushort[] peers, DeviceId next)
    {
        if (peers[0] != Group || peers[Node] != Device)
            throw new InvalidDataException("当前连接与读取值不符，请重新查询");
        if (next.Group != Group || Matches(next)) return;
        for (int i = 1; i <= 3; i++)
            if (i != Node && peers[i] != 0 && (i == next.Node || peers[i] == next.Device))
                throw new InvalidDataException("本组已有在线设备占用该相别或编号");
    }
}

internal sealed partial class Viewer
{
    readonly Panel identityTab = new Panel();
    readonly ComboBox nextPhase = Choices(82);
    readonly NumericUpDown nextDevice = Number(1, 65535, 1, 1), nextGroup = Number(1, 65535, 1, 1),
                           hubGroup = Number(1, 65535, 1, 1);
    readonly Button readId = Btn("读取设备"), saveId = Btn("保存并重启设备"), readHub = Btn("查询汇集组"),
                    changeHub = Btn("切换汇集组"), rescueButton = Btn("串口救援");
    readonly Label hubInfo = Line(), idInfo = Line(), idHint = Line();
    readonly Label[] peers = { Line(), Line(), Line() };
    DeviceId selectedId;

    Label InstallTitle(string text)
    {
        var l = Line();
        l.Text = text;
        l.Font = new Font(Font.FontFamily, 12, FontStyle.Bold);
        return l;
    }
    void SetupIdentity()
    {
        var p = Stack(39, 45, 70, 38, 45, 40, 47, 40, 0, 35);
        identityTab.Controls.Add(p);
        hubGroup.ThousandsSeparator = nextDevice.ThousandsSeparator = nextGroup.ThousandsSeparator = false;
        nextPhase.Items.AddRange(new object[] { "A 相", "B 相", "C 相" });
        nextPhase.SelectedIndex = 0;
        Primary(readId);
        p.Controls.Add(InstallTitle("汇集端   /   H21E Client"));
        p.Controls.Add(
            Strip(readHub, LabelOf("目标组号"), hubGroup, changeHub, LabelOf("切换会重启汇集端并断开当前组的连接")));
        var band = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 3, RowCount = 1 };
        for (int i = 0; i < 3; i++)
        {
            band.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100f / 3));
            var l = peers[i];
            l.Padding = new Padding(12, 0, 0, 0);
            l.BackColor = Color.FromArgb(237, 246, 247);
            l.Font = new Font(Font.FontFamily, 11, FontStyle.Bold);
            l.Cursor = Cursors.Hand;
            int index = i;
            l.Click += (s, e) =>
            {
                if (phase.Enabled) phase.SelectedIndex = index;
            };
            band.Controls.Add(l);
        }
        p.Controls.Add(band);
        p.Controls.Add(hubInfo);
        p.Controls.Add(InstallTitle("采集端   /   HC32F460 + H21E Server"));
        idInfo.ForeColor = Teal;
        p.Controls.Add(idInfo);
        p.Controls.Add(Strip(readId, LabelOf("新相别"), nextPhase, LabelOf("设备编号"), nextDevice, LabelOf("组号"),
                             nextGroup, saveId, rescueButton));
        idHint.Text = "编号和组号均为 1 至 65535。同组相别和设备编号应分别唯一。保存前请核对离线设备和目标组。";
        p.Controls.Add(idHint);
        var notes = Line();
        notes.Text = "首次配置请逐台上电。新板为组 1、A 相，编号由芯片生成。请先读取，再设置现场编号。" +
                     "\r\n\r\n跨组迁移后，可继续配置旧组的其他设备。切换汇集组后，选择新相别重新读取以核对配置。";
        notes.BackColor = Color.FromArgb(246, 249, 251);
        notes.Padding = new Padding(12, 5, 8, 5);
        p.Controls.Add(notes);
        var foot = Line();
        foot.Text = "升级保留采集端身份。串口救援需先关闭串口，再选择直连 MCU 的端口，按提示复位。";
        p.Controls.Add(foot);
        com.TextChanged += (s, e) => ClearIdentity();
        baud.TextChanged += (s, e) => ClearIdentity();
        phase.SelectedIndexChanged += (s, e) => InvalidateDevice();
        readHub.Click += async (s, e) => await ReadInstallation(false);
        readId.Click += async (s, e) => await ReadInstallation(true);
        changeHub.Click += async (s, e) => await SwitchHub();
        saveId.Click += async (s, e) => await SaveInstallation();
        ClearIdentity();
    }
    void EnableIdentity()
    {
        bool free = stop == null && !powerWorking;
        rescueButton.Enabled = free && terminal == null;
        readId.Enabled = readHub.Enabled = hubGroup.Enabled = changeHub.Enabled = free;
        nextDevice.Enabled = nextPhase.Enabled = nextGroup.Enabled = saveId.Enabled = free && selectedId != null;
    }
    void InvalidateDevice()
    {
        selectedId = null;
        idInfo.Text = "请在顶部选择设备当前相别，然后读取设备。";
        EnableIdentity();
    }
    void ClearIdentity()
    {
        InvalidateDevice();
        hubInfo.Text = "尚未查询汇集组";
        for (int i = 0; i < 3; i++)
            peers[i].Text = (char)('A' + i) + " 相    ·    未查询";
    }
    void ShowHub(ushort[] values)
    {
        hubGroup.Value = values[0];
        hubInfo.Text = "当前组号  " + values[0] + "      查询时间  " + DateTime.Now.ToString("HH:mm:ss") +
                       "      单击上方相别可选择通信目标";
        for (int i = 0; i < 3; i++)
        {
            peers[i].Text =
                (char)('A' + i) + " 相    ·    " + (values[i + 1] == 0 ? "未连接" : "设备 " + values[i + 1]);
            peers[i].ForeColor = values[i + 1] == 0 ? Color.SlateGray : Teal;
        }
    }
    void ShowIdentity(DeviceId id, string source)
    {
        selectedId = id;
        nextPhase.SelectedIndex = id.Node - 1;
        nextDevice.Value = id.Device;
        nextGroup.Value = id.Group;
        idInfo.Text = source + "    ·    " + id + "    ·    修订号 " + id.Revision;
        EnableIdentity();
    }
    void OnInstallUpdate(Action action) { Invoke(action); }
    async Task ReadInstallation(bool device)
    {
        ClearIdentity();
        Action<Wire, string, CancellationToken> job = (wire, dir, token) =>
        {
            var values = DeviceId.Hub(wire);
            OnInstallUpdate(() =>
                            {
                                ShowHub(values);
                                status.Text = "已查询汇集端当前连接";
                            });
            if (!device) return;
            var id = DeviceId.Read(wire);
            id.CheckPeers(values, id);
            OnInstallUpdate(() =>
                            {
                                ShowIdentity(id, "设备读回");
                                status.Text = "已核对汇集端连接与采集端身份";
                            });
        };
        await Run(null, job: job, title: "查询设备配置");
    }
    async Task SwitchHub()
    {
        ushort group = (ushort)hubGroup.Value;
        if (MessageBox.Show("将汇集端切换到组 " + group +
                                "。换组时会重启 Client 并断开当前连接，采集端配置保持不变。继续吗？",
                            "切换汇集组", MessageBoxButtons.YesNo, MessageBoxIcon.Warning,
                            MessageBoxDefaultButton.Button2) != DialogResult.Yes)
            return;
        ClearIdentity();
        ClearVersions();
        InvalidateSettings();
        Action<Wire, string, CancellationToken> job = (wire, dir, token) =>
        {
            if (DeviceId.Hub(wire)[0] != group)
            {
                string ok = wire.ClientCommand("AT+GROUP=" + group,
                                               t => t.Contains("+GROUP:" + group + "\r\nOK\r\n") ? "OK" : null);
                if (ok == null) throw new IOException("切组未确认，请重新查询汇集组");
                Invoke((Action)(() => status.Text = "正在等待 Client 重启…"));
                token.WaitHandle.WaitOne(2400);
                token.ThrowIfCancellationRequested();
                wire.EnterData();
            }
            var values = DeviceId.Hub(wire);
            if (values[0] != group) throw new IOException("切组后读回不一致，请检查汇集端");
            OnInstallUpdate(() =>
                            {
                                ShowHub(values);
                                status.Text = "汇集组已核对，请等各相建链后重新查询";
                            });
        };
        await Run(null, job: job, title: "切换汇集组");
    }
    async Task SaveInstallation()
    {
        var old = selectedId;
        if (old == null) return;
        var next =
            new DeviceId((byte)(nextPhase.SelectedIndex + 1), (ushort)nextGroup.Value, (ushort)nextDevice.Value, 0);
        if (next.Matches(old))
        {
            status.Text = "设备身份没有变化";
            return;
        }
        if (MessageBox.Show("当前    " + old + "\r\n改为    " + next +
                                "\r\n\r\n请确认目标组没有相别或编号冲突。写入后设备自动重启，采样短暂中断。继续吗？",
                            "保存设备身份", MessageBoxButtons.YesNo, MessageBoxIcon.Warning,
                            MessageBoxDefaultButton.Button2) != DialogResult.Yes)
            return;
        ClearIdentity();
        ClearVersions();
        InvalidateSettings();
        Action<Wire, string, CancellationToken> job = (wire, dir, token) =>
        {
            old.CheckPeers(DeviceId.Hub(wire), next);
            var current = DeviceId.Read(wire);
            if (!current.Matches(old) || current.Revision != old.Revision)
                throw new InvalidDataException("设备已变化，请重新读取");
            OnInstallUpdate(() =>
                            { idInfo.Text = "尚未确认写入结果。若应答丢失，请分别查询原地址和目标地址。"; });
            var saved = old.Save(wire, next);
            OnInstallUpdate(() =>
                            {
                                phase.SelectedIndex = saved.Node - 1;
                                idInfo.Text = "已保存    " + saved + "    ·    等待重启后核对";
                                status.Text = saved.Group == old.Group
                                                  ? "已收到写入回执，等待重启建链…"
                                                  : "已保存，请切换到组 " + saved.Group + " 后重新读取";
                                hubGroup.Value = saved.Group;
                            });
            if (saved.Group != old.Group) return;
            wire.VerifyRestart(saved);
            var values = DeviceId.Hub(wire);
            saved.CheckPeers(values, saved);
            OnInstallUpdate(() =>
                            {
                                ShowHub(values);
                                ShowIdentity(saved, "重启核对通过");
                                status.Text = "设备身份已保存并核对";
                            });
        };
        await Run(null, job: job, title: "修改设备身份");
    }
}
}
