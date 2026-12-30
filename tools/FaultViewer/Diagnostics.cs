using System;
using System.IO;
using System.Text;
using System.Collections.Generic;
using System.Globalization;
using System.Text.RegularExpressions;
using System.Diagnostics;

namespace J232
{
internal static class Codec
{
    internal static string Hex(byte[] a) { return BitConverter.ToString(a).Replace("-", " "); }
    internal static string Text(byte[] a)
    {
        var s = new StringBuilder();
        foreach (char c in Encoding.UTF8.GetString(a))
            s.Append(c == '\r'           ? "\\r"
                     : c == '\n'         ? "\\n"
                     : char.IsControl(c) ? "\\x" + ((int)c).ToString("X2")
                                         : c.ToString());
        return s.ToString();
    }
    internal static byte[] Input(string s, bool hex, int suffix)
    {
        if (!hex) return Encoding.UTF8.GetBytes(s + new[] { "", "\r", "\n", "\r\n" }[suffix]);
        var b = new List<byte>();
        foreach (var token in Regex.Split(s.Trim(), @"[\s,，;]+"))
        {
            if (token.Length == 0) continue;
            var t = token.StartsWith("0x", StringComparison.OrdinalIgnoreCase) ? token.Substring(2) : token;
            if (t.Length == 0 || t.Length % 2 != 0 || !Regex.IsMatch(t, "^[0-9a-fA-F]+$"))
                throw new FormatException("HEX 需要完整的字节，例如 01 00 FF 或 0x01,0x00,0xFF。");
            for (int j = 0; j < t.Length; j += 2)
                b.Add(Convert.ToByte(t.Substring(j, 2), 16));
        }
        return b.ToArray();
    }
    internal static byte[] Bytes(byte[] b, int start, int n)
    {
        byte[] result = new byte[n];
        Buffer.BlockCopy(b, start, result, 0, n);
        return result;
    }
    static ushort U16(byte[] a, int i) { return BitConverter.ToUInt16(a, i); }
    internal static readonly string[] Errors = { "成功",
                                                 "参数错误",
                                                 "通道忙或正在试运行",
                                                 "授权已失效",
                                                 "故障记录已更新，请重读",
                                                 "Flash 写入失败",
                                                 "无完整录波或当前固件不支持 OTA",
                                                 "固件型号、向量或校验不符" };
    static readonly Dictionary<int, string> types = new Dictionary<int, string> {
        { 0x4f, "救援握手" }, { 0xcf, "救援握手应答" }, { 0x48, "救援 BEGIN" }, { 0xc8, "救援 BEGIN 应答" },
        { 0x49, "救援 WRITE" }, { 0xc9, "救援 WRITE 应答" }, { 0x4a, "救援 SEAL" }, { 0xca, "救援 SEAL 应答" },
        { 0x4b, "救援 RESET" }, { 0xcb, "救援 RESET 应答" },
        { 0x10, "DATA_TX" },    { 0x11, "COMPACT_TX" }, { 0x12, "WINDOW_SET" }, { 0x13, "PPS_START" },
        { 0x14, "PPS_STOP" },   { 0x15, "PPS_STATUS" }, { 0x90, "DATA_RX" },    { 0x91, "TX_RESULT" },
        { 0x92, "LINK_STATE" }, { 0x93, "BOOT" },       { 0x94, "RX_OVERRUN" }, { 0x95, "PPS_INFO" },
        { 0x96, "COMPACT_RX" }, { 0x97, "PPS_RESULT" }, { 0x98, "RADIO_INFO" }, { 0x99, "SCAN_DIAG" }
    };
    static readonly Dictionary<int, string> ops =
        new Dictionary<int, string> { { 0x01, "ACK" },          { 0x10, "FAULT" },          { 0x11, "STATUS" },
                                      { 0x23, "VERSION_GET" },  { 0x24, "VERSION_INFO" },   { 0x40, "OFFER 查询录波" },
                                      { 0x41, "GRANT 授权" },   { 0x42, "READ 读块" },      { 0x43, "CLOSE 关闭" },
                                      { 0x44, "ECHO 回环" },    { 0x45, "MONITOR 诊断" },   { 0x46, "GET 读取参数" },
                                      { 0x47, "SET 设置参数" }, { 0x48, "BEGIN 开始升级" }, { 0x49, "WRITE 写块" },
                                      { 0x4d, "ID_GET 读取身份" }, { 0x4e, "ID_SET 保存身份" },
                                      { 0x4a, "SEAL 校验" },    { 0x4b, "RESET 提交复位" }, { 0x4c, "INFO 升级状态" },
                                      { 0x70, "PPS_ARM" } };
    internal static bool Known(byte type) { return types.ContainsKey(type); }
    internal static string Decode(byte[] a, out bool bad)
    {
        bad = false;
        if (a.Length < 12 || a[0] != 1 || !Known(a[1]) || U16(a, 6) + 12 != a.Length) return "串口原始数据";
        int len = U16(a, 6), type = a[1];
        uint crc = Wire.U(a, a.Length - 4), computed = Wire.Crc(a, a.Length - 4, 0x82f63b78);
        bad = crc != computed;
        string name = type == 0x95 && len == 6 ? "WINDOW_STATE" : types[type];
        var s = new StringBuilder(name + "  0x" + type.ToString("X2"));
        if (bad) s.Append("  CRC 错误");
        s.AppendFormat("   token={0}   len={1}   CRC32C={2:X8} {3}", Wire.U(a, 2), len, crc,
                       bad ? "期望 " + computed.ToString("X8") : "通过");
        if (bad) return s.ToString();
        if (type == 0x4f && len == 8 || type == 0xcf && len == 9)
            s.AppendFormat("   型号={0:X8}   ABI={1:X8}", Wire.U(a, len), Wire.U(a, len + 4));
        if (type >= 0xc8 && type <= 0xcb && len > 0)
        {
            s.Append("   状态=" + a[8]);
            if (len == 5) s.Append("   进度=" + Wire.U(a, 9));
        }
        if (type >= 0x48 && type <= 0x4b && len >= 4) s.Append("   任务=" + Wire.U(a, 8));
        if (type == 0x48 && len == 16)
            s.AppendFormat("   型号={0:X8}   长度={1}   CRC32={2:X8}", Wire.U(a, 12), Wire.U(a, 16), Wire.U(a, 20));
        if (type == 0x49 && len >= 8) s.AppendFormat("   偏移={0}   数据={1} B", Wire.U(a, 12), len - 8);
        if (type == 0x12 && len == 13)
            s.AppendFormat("   窗口={0}   方向={1}   开启延迟={2} us   关闭延迟={3} us", Wire.U(a, 8), a[12],
                           Wire.U(a, 13), Wire.U(a, 17));
        if (type == 0x98 && len == 96)
            s.AppendFormat("\r\n广播标志=0x{0:X2}   失败阶段={1}   尝试={2}   成功={3}   失败={4}   " +
                               "状态=0x{5:X8}\r\n写入={6}/{7}   已授权={8}   订阅={9}   版本={10}",
                           a[8], a[9], Wire.U(a, 12), Wire.U(a, 16), Wire.U(a, 20), Wire.U(a, 24), Wire.U(a, 32),
                           Wire.U(a, 28), a[57], a[58], Encoding.ASCII.GetString(a, 72, 32).TrimEnd('\0'));
        if (type == 0x99 && len == 44)
            s.AppendFormat("\r\n扫描就绪={0}   返回码={1:X8}   报告={2}   汇集端={3}   应用={4}   入队={5}   " +
                               "转发={6}\r\n就绪窗口={7}   偏移={8} us   接收窗口={9}   偏移={10} us",
                           Wire.U(a, 8), Wire.U(a, 12), Wire.U(a, 16), Wire.U(a, 20), Wire.U(a, 24), Wire.U(a, 28),
                           Wire.U(a, 32), Wire.U(a, 36), BitConverter.ToInt32(a, 40), Wire.U(a, 44),
                           BitConverter.ToInt32(a, 48));
        if (type == 0x93 && len >= 1) s.AppendFormat("   协议版本={0}", a[8]);
        if (type == 0x91 && len == 2)
            s.AppendFormat("   status={0}   stage={1}   {2}", a[8], a[9], a[8] == 0 ? "模组已受理" : "发送失败");
        if (type == 0x92 && len == 6) s.AppendFormat("   连接={0}   原因={1}   代号={2}", a[8], a[9], Wire.U(a, 10));
        if (type == 0x95 && len == 11)
            s.AppendFormat("   PPS={0}   时域={1}   最近秒号={2}   脉冲数={3}", a[8], U16(a, 9), Wire.U(a, 11),
                           Wire.U(a, 15));
        if (type == 0x95 && len == 6) s.AppendFormat("   窗口={0}   方向={1}   状态={2}", Wire.U(a, 8), a[12], a[13]);
        if (type == 0x97 && len == 2) s.AppendFormat("   请求=0x{0:X2}   状态={1}", a[8], a[9]);
        if (type != 0x10 && type != 0x90) return s.ToString();
        int hdr = type == 0x10 ? 12 : 8, p = 8 + hdr, route = p - 8;
        if (len < hdr + 12 || U16(a, p - 2) != len - hdr || a[p] != 1 || U16(a, p + 2) != len - hdr - 12)
            return s + "   业务头不完整或长度不符";
        int op = a[p + 1] & 0x7f;
        bool resp = (a[p + 1] & 0x80) != 0;
        string label;
        if (ops.TryGetValue(op, out label)) s.Insert(0, label + (resp ? " 应答" : "") + "   ");
        s.AppendFormat("\r\n会话={0:X4}   节点 {1} → {2}   消息号={3}   操作码=0x{4:X2}   事务={5}   计数={6}",
                       U16(a, route), a[route + 2], a[route + 3], U16(a, route + 4), a[p + 1], Wire.U(a, p + 4),
                       Wire.U(a, p + 8));
        int k = p + 12, n = U16(a, p + 2);
        if (resp && n > 0 && op >= 0x40 && op <= 0x4e)
        {
            byte code = a[k++];
            n--;
            s.AppendFormat("\r\n结果={0} {1}", code, code < Errors.Length ? Errors[code] : "未知");
            if (code != 0) return s.ToString();
        }
        if ((op == 0x4d || op == 0x4e) && (resp ? n == 12 : n == 20))
        {
            s.AppendFormat("\r\n相号={0}   组号={1}   设备编号={2}   修订号={3}", a[k+1], U16(a,k+2),
                           U16(a,k+4), Wire.U(a,k+8));
            if (!resp) s.AppendFormat("\r\n新相号={0}   新组号={1}   新设备编号={2}", a[k+13], U16(a,k+14), U16(a,k+16));
        }
        if ((op == 0x46 || op == 0x47) && n == 64)
        {
            s.AppendFormat("\r\n格式={0}   修订号={1}   {2}={3}", Wire.U(a, k), Wire.U(a, k + 4),
                           resp ? "标志" : "动作", Wire.U(a, k + 8));
            for (int j = 0; j < Parameters.Keys.Length; j++)
                s.Append((j % 4 == 0 ? "\r\n" : "   ") + Parameters.Keys[j] + "=" + Wire.U(a, k + 12 + 4 * j));
        }
        if (op == 0x45 && resp && n == 128)
            s.AppendFormat(
                "\r\n版本={0}   节点={1}   标志={2:X2}   采样帧={3}   重启={4}   捕获丢失={5}   故障={6}   PPS={7}",
                a[k], a[k + 1], a[k + 2], Wire.U(a, k + 8), Wire.U(a, k + 16), Wire.U(a, k + 20), Wire.U(a, k + 24),
                Wire.U(a, k + 28));
        if (op == 0x44) s.AppendFormat("\r\n载荷 {0} B   {1}   {2}", n, Hex(Bytes(a, k, n)), Text(Bytes(a, k, n)));
        if (op == 0x40 && resp && (n == 36 || n == 44))
            s.AppendFormat("   记录={0}   ADC1={1} Hz × {2}   ADC2={3} Hz × {4}   tick={5}", Wire.U(a, k),
                           Wire.U(a, k + 4), Wire.U(a, k + 8), Wire.U(a, k + 16), Wire.U(a, k + 20),
                           BitConverter.ToUInt64(a, k + 28));
        if (op == 0x40 && resp && n == 44)
            s.AppendFormat("   电场与工频={0} Hz   首点延迟={1} tick", Wire.U(a, k + 36), Wire.U(a, k + 40));
        if ((op == 0x41 || op == 0x42) && n >= 12)
            s.AppendFormat("   任务={0}   记录={1}   {2}={3}   数据={4} B", Wire.U(a, k), Wire.U(a, k + 4),
                           op == 0x41 ? "总长" : "偏移", Wire.U(a, k + 8), n - 12);
        if (op == 0x41 && resp && n == 1 && a[k] == 1) s.Append("   支持完整读回确认");
        if (op == 0x43 && !resp && n == 16)
            s.AppendFormat("   完整读回确认   记录={0}   tick={1}", Wire.U(a, k + 4), BitConverter.ToUInt64(a, k + 8));
        if (type == 0x10) s.Append("   窗口=" + Wire.U(a, 8));
        if (!resp && op >= 0x43 && op <= 0x4b && (op == 0x43 || op >= 0x48) && n >= 4)
            s.Append("   任务=" + Wire.U(a, k));
        if (op == 0x48 && !resp && n == 16)
            s.AppendFormat("   型号={0:X8}   长度={1}   CRC32={2:X8}", Wire.U(a, k + 4), Wire.U(a, k + 8),
                           Wire.U(a, k + 12));
        if (op == 0x49 && !resp && n >= 8) s.AppendFormat("   偏移={0}   数据={1} B", Wire.U(a, k + 4), n - 8);
        if (resp && op >= 0x48 && op <= 0x4b && n == 4) s.Append("   进度=" + Wire.U(a, k));
        if (resp && op == 0x4c && (n == 13 || n == 17))
            s.AppendFormat("   型号={0:X8}   任务={1}   CRC32={2:X8}   状态={3}", Wire.U(a, k), Wire.U(a, k + 4),
                           Wire.U(a, k + 8), a[k + 12]);
        if (resp && op == 0x4c && n == 17) s.AppendFormat("   ABI={0:X8}", Wire.U(a, k + 13));
        return s.ToString();
    }
}
internal sealed class TraceRow
{
    internal readonly string Time = DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss.fff", CultureInfo.InvariantCulture);
    internal readonly string Direction, Description;
    internal readonly byte[] Data;
    internal readonly bool Bad;
    internal TraceRow(string dir, byte[] data, string note = null)
    {
        Direction = dir;
        Data = data;
        Description = note ?? Codec.Decode(data, out Bad);
    }
    internal string Detail
    {
        get {
            return Time + "   " + Direction + "   " + Data.Length + " B    " + Description +
                   (Data.Length == 0 ? "" : "\r\nHEX   " + Codec.Hex(Data) + "\r\nUTF-8   " + Codec.Text(Data));
        }
    }
}
// 串口每次读取的边界与帧边界无关。原始文件逐字节保留，列表按协议长度拆帧。
internal sealed class TraceBook : IDisposable
{
    internal const int Limit = 3000;
    readonly Queue<TraceRow> rows = new Queue<TraceRow>(), pending = new Queue<TraceRow>();
    readonly List<byte> waiting = new List<byte>();
    readonly object gate = new object();
    readonly Stopwatch idle = Stopwatch.StartNew();
    FileStream tx, rx;
    StreamWriter csv;
    internal string Folder { get; private set; }
    long sent, received, bad;
    public string Failure { get; private set; }
    internal static string Home
    {
        get {
            return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), "J232");
        }
    }
    static string FileTime()
    {
        return DateTime.Now.ToString("yyyyMMdd_HHmmss_fff") + "_" + Guid.NewGuid().ToString("N").Substring(0, 5);
    }
    internal void StartReports(string parent)
    {
        lock (gate)
        {
            Stop();
            Folder = Path.Combine(parent, FileTime());
            Directory.CreateDirectory(Folder);
            Failure = null;
        }
    }
    internal void Start(string parent)
    {
        lock (gate)
        {
            Stop();
            string dir = Path.Combine(parent, FileTime());
            Directory.CreateDirectory(dir);
            try
            {
                tx = File.Create(Path.Combine(dir, "TX.bin"));
                rx = File.Create(Path.Combine(dir, "RX.bin"));
                csv = OpenCsv(dir);
                Folder = dir;
                Failure = null;
            }
            catch
            {
                Stop();
                throw;
            }
        }
    }
    static StreamWriter OpenCsv(string dir)
    {
        var w = new StreamWriter(Path.Combine(dir, "traffic.csv"), false, new UTF8Encoding(true));
        try
        {
            w.AutoFlush = true;
            w.WriteLine("本机时间,方向,字节数,指令及字段,HEX,UTF-8");
            return w;
        }
        catch
        {
            w.Dispose();
            throw;
        }
    }
    internal static string Cell(string s)
    {
        s = s.Replace("\r\n", " | ").Replace("\"", "\"\"");
        if (s.TrimStart().Length != 0 && "=+-@".IndexOf(s.TrimStart()[0]) >= 0) s = "'" + s;
        return "\"" + s + "\"";
    }
    static void Write(StreamWriter w, TraceRow r)
    {
        w.WriteLine(r.Time + "," + r.Direction + "," + r.Data.Length + "," + Cell(r.Description) + "," +
                    Cell(Codec.Hex(r.Data)) + "," + Cell(Codec.Text(r.Data)));
    }
    internal string Export(string parent)
    {
        TraceRow[] snapshot;
        lock (gate)
        {
            var copy = new List<TraceRow>(rows);
            if (waiting.Count > 0) copy.Add(new TraceRow("RX", waiting.ToArray()));
            if (copy.Count > Limit) copy.RemoveAt(0);
            snapshot = copy.ToArray();
        }
        string dir = Path.Combine(parent, FileTime());
        Directory.CreateDirectory(dir);
        using (var log = OpenCsv(dir)) using (var t = File.Create(Path.Combine(dir, "TX.bin"))) using (
            var r = File.Create(Path.Combine(dir, "RX.bin"))) foreach (var row in snapshot)
        {
            Write(log, row);
            (row.Direction == "TX" ? t : r).Write(row.Data, 0, row.Data.Length);
        }
        return dir;
    }
    void Add(TraceRow r)
    {
        if (rows.Count == Limit) rows.Dequeue();
        if (pending.Count == Limit) pending.Dequeue();
        rows.Enqueue(r);
        pending.Enqueue(r);
        if (r.Bad) ++bad;
        if (csv != null) try
            {
                Write(csv, r);
            }
            catch (Exception ex)
            {
                Fail(ex);
            }
    }
    internal void Note(string text) { lock (gate) Add(new TraceRow("INFO", new byte[0], text)); }
    void Consume(int n)
    {
        Add(new TraceRow("RX", waiting.GetRange(0, n).ToArray()));
        waiting.RemoveRange(0, n);
    }
    internal void Record(bool send, byte[] data)
    {
        if (data.Length == 0) return;
        lock (gate)
        {
            if (send)
                sent += data.Length;
            else
                received += data.Length;
            if (csv != null) try
                {
                    var f = send ? tx : rx;
                    f.Write(data, 0, data.Length);
                    f.Flush();
                }
                catch (Exception ex)
                {
                    Fail(ex);
                }
            if (send)
            {
                Add(new TraceRow("TX", data));
                return;
            }
            waiting.AddRange(data);
            idle.Restart();
            while (waiting.Count > 0)
            {
                // 合并连续的非帧数据，避免含大量 01 的透传流触发逐字节写盘。
                int start = 0;
                while (start < waiting.Count)
                {
                    if (waiting[start] == 1 &&
                        (start + 1 == waiting.Count ||
                         (Codec.Known(waiting[start + 1]) &&
                          (start + 8 > waiting.Count || waiting[start + 6] + 256 * waiting[start + 7] <= 268))))
                        break;
                    ++start;
                }
                if (start != 0) Consume(start);
                if (waiting.Count < 8) break;
                int count = 12 + waiting[6] + 256 * waiting[7];
                if (waiting.Count < count) break;
                Consume(count);
            }
        }
    }
    internal void Flush() { lock (gate) if (waiting.Count > 0) Consume(waiting.Count); }
    internal TraceRow[] Drain(out string stats)
    {
        lock (gate)
        {
            if (idle.ElapsedMilliseconds > 350) Flush();
            stats = string.Format("TX  {0:N0} B     RX  {1:N0} B     CRC 错误  {2}", sent, received, bad);
            var a = pending.ToArray();
            pending.Clear();
            return a;
        }
    }
    internal void Clear()
    {
        lock (gate)
        {
            Flush();
            rows.Clear();
            pending.Clear();
            sent = received = bad = 0;
        }
    }
    void Fail(Exception ex)
    {
        Failure = "保存失败，已停止写盘。" + ex.Message;
        Stop();
    }
    internal void Stop()
    {
        lock (gate)
        {
            var streams = new IDisposable[] { csv, tx, rx };
            csv = null;
            tx = rx = null;
            foreach (var f in streams)
                if (f != null) try
                    {
                        f.Dispose();
                    }
                    catch (Exception ex)
                    {
                        Failure = ex.Message;
                    }
        }
    }
    public void Dispose()
    {
        Flush();
        Stop();
    }
}
internal static class Archive
{
    internal static void Save(Wave wave, string path)
    {
        int offset = 4 + wave.Header.Length;
        byte[] data = new byte[offset + wave.Samples.Length];
        Encoding.ASCII.GetBytes(offset == 40 ? "J23W" : "J23D").CopyTo(data, 0);
        wave.Header.CopyTo(data, 4);
        wave.Samples.CopyTo(data, offset);
        using (var f = new BinaryWriter(File.Create(path)))
        {
            f.Write(data);
            f.Write(Wire.Crc(data, data.Length, 0x82f63b78));
        }
    }
    internal static Wave Load(string path)
    {
        if (new FileInfo(path).Length > 655412) throw new InvalidDataException("录波文件过大");
        byte[] a = File.ReadAllBytes(path);
        string tag = a.Length >= 4 ? Encoding.ASCII.GetString(a, 0, 4) : "";
        int offset = tag == "J23W" ? 40 : 48;
        if (a.Length < offset + 4 || (tag != "J23W" && tag != "J23D") ||
            Wire.U(a, a.Length - 4) != Wire.Crc(a, a.Length - 4, 0x82f63b78))
            throw new InvalidDataException("录波文件格式或 CRC32C 校验错误");
        var wave = new Wave(Codec.Bytes(a, 4, offset - 4));
        if (wave.Samples.Length + offset + 4 != a.Length) throw new InvalidDataException("录波长度不符");
        Array.Copy(a, offset, wave.Samples, 0, wave.Samples.Length);
        return wave;
    }
}
}
