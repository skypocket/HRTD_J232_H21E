using System;
using System.IO;
using System.IO.Ports;
using System.Collections.Generic;
using System.Diagnostics;
using System.Threading;
using System.Text;
using System.Globalization;

namespace J232
{
internal sealed class Wave
{
    public readonly uint Id, Rate, AuxRate, SlowRate, PhaseTicks;
    public uint Hz(int ch) { return ch == 0 ? Rate : ch <= 2 ? AuxRate : SlowRate; }
    public double PhaseMs(int ch) { return ch == 0 ? 0 : (ch <= 2 ? PhaseTicks % 1250U : PhaseTicks) / 16000.0; }
    public double RelativeMs(int ch, double index)
    {
        return (index - (ch == 0 ? Pre : AuxPre)) * 1000.0 / Hz(ch) + PhaseMs(ch);
    }
    public readonly ulong Tick;
    public string ConfirmWarning;
    public readonly int Count, Pre, AuxCount, AuxPre;
    public readonly byte[] Header, Samples;
    public Wave(byte[] header)
    {
        if (header.Length != 36 && header.Length != 44) throw new InvalidDataException("故障描述长度错误");
        Header = header;
        Id = Wire.U(header, 0);
        Rate = Wire.U(header, 4);
        Count = (int)Wire.U(header, 8);
        Pre = (int)Wire.U(header, 12);
        AuxRate = Wire.U(header, 16);
        AuxCount = (int)Wire.U(header, 20);
        AuxPre = (int)Wire.U(header, 24);
        Tick = BitConverter.ToUInt64(header, 28);
        SlowRate = header.Length == 44 ? Wire.U(header, 36) : AuxRate;
        PhaseTicks = header.Length == 44 ? Wire.U(header, 40) : 0;
        if (header.Length == 44 &&
            (AuxCount != 512 || AuxPre != 128 || AuxRate != 12800 || SlowRate != 1600 || PhaseTicks >= 10000))
            throw new InvalidDataException("分速录波参数错误");
        if (Rate == 0 || Rate > 2000000 || Count <= 0 || Count > 65536 || Pre < 0 || Pre >= Count || AuxCount < 0 ||
            AuxCount > 65536 ||
            (AuxCount != 0 && (AuxRate == 0 || AuxRate > 100000 || AuxPre < 0 || AuxPre >= AuxCount)))
            throw new InvalidDataException("采样参数超限");
        Samples = new byte[2 * (Count + 4 * AuxCount)];
    }
    public int Read(int channel, int index)
    {
        return BitConverter.ToUInt16(Samples, 2 * (channel == 0 ? index : Count + 4 * index + channel - 1));
    }
    public void Export(string path)
    {
        using (var f = new StreamWriter(path, false, new UTF8Encoding(true)))
        {
            f.WriteLine("故障编号,捕获tick,通道,样本序号,相对时间ms,ADC原码");
            for (int ch = 0; ch < 5; ++ch)
                for (int i = 0; i < (ch == 0 ? Count : AuxCount); ++i)
                    f.WriteLine(string.Format(CultureInfo.InvariantCulture, "{0},{1},{2},{3},{4:F6},{5}", Id, Tick,
                                              Names[ch], i, RelativeMs(ch, i), Read(ch, i)));
        }
    }
    public static readonly string[] Names = { "行波电流", "电池电压", "暂态电流", "电场", "工频电流" };
    public static Wave Demo()
    {
        var w = new Wave(Wire.Words(17, 1000000, 7680, 2560, 12800, 512, 128, 432100, 0, 1600, 0));
        for (int j = 0; j < w.Samples.Length / 2; ++j)
        {
            int ch = j < w.Count ? 0 : 1 + (j - w.Count) % 4;
            int i = ch == 0 ? j : (j - w.Count) / 4;
            double t = w.RelativeMs(ch, i);
            double v = ch == 1 ? 3000 + 10 * Math.Sin(t) : 2048 + Math.Sin(t * 0.314 + ch) * (ch == 0 ? 40 : 820);
            if (t >= 0 && ch != 1)
                v += Math.Exp(-t / (ch == 0 ? 0.52 : 6)) * Math.Cos(t * (ch == 0 ? 81 : 3.7)) * (ch == 0 ? 1570 : 720);
            w.Samples[2 * j] = (byte)(int)v;
            w.Samples[2 * j + 1] = (byte)((int)v >> 8);
        }
        return w;
    }
}

internal sealed class Snapshot
{
    internal readonly byte Node, Flags, Reason;
    internal readonly uint Seconds, Frames, Epoch, Restarts, Lost, Faults, Pps, TxErrors, Overruns, ProtocolErrors,
        MainHz, AuxHz;
    internal readonly int[] Values = new int[5];
    internal readonly string Mcu, Server;
    internal bool Valid
    {
        get {
            return (Flags & 4) != 0;
        }
    }
    internal Snapshot(byte[] a, byte expected)
    {
        if (a.Length != 128 || a[0] != 1 || a[1] != expected || expected < 1 || expected > 3)
            throw new InvalidDataException("设备诊断版本、长度或相别错误");
        Node = a[1];
        Flags = a[2];
        Reason = a[3];
        Seconds = Wire.U(a, 4);
        Frames = Wire.U(a, 8);
        Epoch = Wire.U(a, 12);
        Restarts = Wire.U(a, 16);
        Lost = Wire.U(a, 20);
        Faults = Wire.U(a, 24);
        Pps = Wire.U(a, 28);
        TxErrors = Wire.U(a, 32);
        Overruns = Wire.U(a, 36);
        ProtocolErrors = Wire.U(a, 40);
        MainHz = Wire.U(a, 44);
        AuxHz = Wire.U(a, 48);
        for (int i = 0; i < 5; ++i)
        {
            Values[i] = BitConverter.ToUInt16(a, 52 + 2 * i);
            if (Valid && Values[i] > 4095) throw new InvalidDataException("ADC 原码超出 12 位");
        }
        Mcu = Encoding.ASCII.GetString(a, 64, 32).TrimEnd('\0');
        Server = Encoding.ASCII.GetString(a, 96, 32).TrimEnd('\0');
    }
}
internal sealed class Wire : IDisposable
{
    public const uint Target = 0x4a324634;
    readonly SerialPort port;
    readonly byte node;
    internal byte Node { get { return node; } }
    readonly ushort session;
    readonly CancellationToken cancel;
    readonly List<byte> buf = new List<byte>();
    readonly Func<byte[], byte[]> exchange;
    uint seq;
    public static uint U(byte[] a, int i) { return BitConverter.ToUInt32(a, i); }
    static ushort S(byte[] a, int i) { return BitConverter.ToUInt16(a, i); }
    static uint NextId() { return U(Guid.NewGuid().ToByteArray(), 0) | 1U; }
    public static byte[] Words(params uint[] words)
    {
        var data = new byte[words.Length * 4];
        Buffer.BlockCopy(words, 0, data, 0, data.Length);
        return data;
    }
    public static uint Crc(byte[] data, int n, uint poly)
    {
        uint c = 0xffffffff;
        for (int i = 0; i < n; ++i)
        {
            c ^= data[i];
            for (int j = 0; j < 8; ++j)
                c = (c >> 1) ^ ((c & 1) != 0 ? poly : 0);
        }
        return ~c;
    }
    readonly TraceBook trace;
    readonly bool owned;
    public Wire(string com, int baud, byte selected, CancellationToken token, Func<byte[], byte[]> test = null,
                TraceBook log = null, SerialPort shared = null, bool direct = false)
    {
        node = selected;
        cancel = token;
        session = (ushort)NextId();
        seq = NextId();
        exchange = test;
        trace = log;
        if (test != null) return;
        owned = shared == null;
        port = shared ?? OpenPort(com, baud);
        try
        {
            if (!direct) EnterData();
        }
        catch
        {
            Dispose();
            throw;
        }
    }
    internal static SerialPort OpenPort(string name, int baud)
    {
        var result = new SerialPort(name, baud, Parity.None, 8, StopBits.One) { ReadTimeout = 70, WriteTimeout = 1000,
                                                                                ReadBufferSize = 65536 };
        try
        {
            result.Open();
            return result;
        }
        catch
        {
            result.Dispose();
            throw;
        }
    }
    internal static byte[] ReadPort(SerialPort source)
    {
        var bytes = new byte[Math.Min(4096, Math.Max(1, source.BytesToRead))];
        int n = source.Read(bytes, 0, bytes.Length);
        return n == bytes.Length ? bytes : Codec.Bytes(bytes, 0, n);
    }
    void Accept(byte[] bytes)
    {
        buf.AddRange(bytes);
        if (trace != null) trace.Record(false, bytes);
    }
    // Client v0.6.0 的 UART0 按空闲事件交付。长帧分次写串口，协议层仍是一帧。
    internal static void WriteClientFrame(byte[] packet, Action<byte[], int, int> write, Action<int> pause)
    {
        int offset = 0;
        while (packet.Length - offset > 64)
        {
            write(packet, offset, 50);
            offset += 50;
            pause(8);
        }
        write(packet, offset, packet.Length - offset);
    }
    void Send(byte[] packet, bool clientFrame = false)
    {
        if (exchange == null)
        {
            try
            {
                if (clientFrame) WriteClientFrame(packet, port.Write, Thread.Sleep);
                else port.Write(packet, 0, packet.Length);
            }
            catch (TimeoutException ex)
            {
                throw new IOException("串口写入超时，已终止任务。", ex);
            }
        }
        if (trace != null) trace.Record(true, packet);
        if (exchange != null) Accept(exchange(packet));
    }
    public void Dispose()
    {
        if (owned) port.Dispose();
    }
    internal byte[] Frame(byte op, byte[] data)
    {
        do
        {
            ++seq;
        } while ((ushort)seq == 0);
        using (var stream = new MemoryStream()) using (var b = new BinaryWriter(stream))
        {
            b.Write((byte)1);
            b.Write((byte)0x10);
            b.Write(seq);
            b.Write((ushort)(data.Length + 24));
            b.Write(0U);
            b.Write(session);
            b.Write((byte)0);
            b.Write(node);
            b.Write((ushort)seq);
            b.Write((ushort)(12 + data.Length));
            b.Write((byte)1);
            b.Write(op);
            b.Write((ushort)data.Length);
            b.Write(seq);
            b.Write(seq);
            b.Write(data);
            b.Write(Crc(stream.ToArray(), (int)stream.Length, 0x82f63b78));
            return stream.ToArray();
        }
    }
    // 允许 Shell 回显、BOOT、异步 STATUS、断帧与坏 CRC 混入，按长度和 CRC32C 重新同步。
    byte[] Parse(byte expected = 0)
    {
        for (int i = 0; i + 12 <= buf.Count; ++i)
        {
            if (buf[i] != 1 || (expected != 0 ? buf[i + 1] != expected : buf[i + 1] != 0x90 && buf[i + 1] != 0x91)) continue;
            int len = buf[i + 6] + 256 * buf[i + 7];
            if (i + 12 + len > buf.Count || (expected != 0 ? len < 1 || len > 9 : buf[i + 1] == 0x91 ? len != 2 : len < 21 || len > 264)) continue;
            byte[] frame = buf.GetRange(i, 12 + len).ToArray();
            if (Crc(frame, 8 + len, 0x82f63b78) != U(frame, 8 + len)) continue;
            buf.RemoveRange(0, i + len + 12);
            return frame;
        }
        if (buf.Count > 560) buf.RemoveRange(0, buf.Count - 280);
        return null;
    }
    public byte[] Call(byte op, byte[] body, int attempts = 6)
    {
        for (int retry = 0; retry < attempts; ++retry)
        {
            cancel.ThrowIfCancellationRequested();
            var packet = Frame(op, body);
            var clock = Stopwatch.StartNew();
            Send(packet, true);
            // 读块可按偏移重复请求。首次无应答时尽早补发，连续丢失时退回保守时限。
            int limit = op == 0x42 && retry < 2 ? 240 + 200 * retry : (op == 0x40 || op == 0x4c ? 430 : 680);
            while (clock.ElapsedMilliseconds < limit)
            {
                cancel.ThrowIfCancellationRequested();
                byte[] r = Parse();
                if (r == null)
                {
                    if (exchange != null) break;
                    try
                    {
                        Accept(ReadPort(port));
                    }
                    catch (TimeoutException)
                    {
                    }
                    continue;
                }
                if (r[1] == 0x91)
                {
                    if (U(r, 2) == seq && r[8] != 0 && ((op >= 0x44 && op <= 0x47) || op == 0x4d || op == 0x4e))
                        throw new InvalidDataException("Client 未能提交请求，请检查连接与独占任务。");
                    continue;
                }
                if (S(r, 8) != session || r[10] != node || r[11] != 0 || S(r, 14) + 8 != S(r, 6) || r[16] != 1 ||
                    r[17] != (op | 128) || S(r, 18) + 12 != S(r, 14) || U(r, 20) != seq)
                    continue;
                int code = r[28];
                if (code != 0)
                {
                    if (op == 0x4e && code == 4) throw new InvalidDataException("设备身份已变化，请重新读取");
                    if (op == 0x47 && code == 4) throw new InvalidDataException("参数修订号已变化，请重新读取");
                    string[] reasons = Codec.Errors;
                    throw new InvalidDataException(code < reasons.Length ? reasons[code] : "设备拒绝请求 " + code);
                }
                byte[] reply = new byte[S(r, 18) - 1];
                Array.Copy(r, 29, reply, 0, reply.Length);
                return reply;
            }
            if (trace != null)
                trace.Note(
                    string.Format("0x{0:X2} 事务 {1} 未获有效回复   第 {2}/{3} 次", op, seq, retry + 1, attempts));
        }
        throw new TimeoutException("未收到节点回复。检查相别、串口、SLE 连接和接收窗口。");
    }
    internal void EnterData()
    {
        Send(Encoding.ASCII.GetBytes("data\r"));
        Thread.Sleep(180);
    }
    internal void VerifyRestart(DeviceId expected)
    {
        cancel.WaitHandle.WaitOne(2200);
        cancel.ThrowIfCancellationRequested();
        using (var link = new Wire(port.PortName, port.BaudRate, expected.Node, cancel, null, trace, port))
        {
            for (int i = 0; i < 15; ++i)
            {
                DeviceId got = null;
                try { got = DeviceId.Read(link, 1); }
                catch (TimeoutException) { }
                catch (InvalidDataException) { }
                if (got != null)
                {
                    if (got.Matches(expected) && got.Revision == expected.Revision) return;
                    throw new InvalidDataException("重启后读到其他设备或配置不符，请检查同相冲突");
                }
                cancel.WaitHandle.WaitOne(650);
                cancel.ThrowIfCancellationRequested();
            }
        }
        throw new TimeoutException("已收到保存回执，暂未确认重启结果。请等待建链后读取新相别。");
    }
    internal static string ParseClientVersion(string text)
    {
        var match = System.Text.RegularExpressions.Regex.Match(
            text, @"\+STATUS:\r\nHRTD-J232 Client\r\nfw=([ -~]{1,96})\r\n(?:[^\r\n]*\r\n)*?OK\r\n");
        return match.Success ? match.Groups[1].Value.Trim() : null;
    }
    internal string ClientVersion() { return ClientCommand("AT+STATUS?", ParseClientVersion); }
    internal string ClientCommand(string command, Func<string, string> parse)
    {
        try
        {
            Send(Encoding.ASCII.GetBytes("+++"));
            Thread.Sleep(80);
            Send(Encoding.ASCII.GetBytes(command + "\r"));
            var clock = Stopwatch.StartNew();
            var reply = new StringBuilder();
            while (clock.ElapsedMilliseconds < 1400 && reply.Length < 16384)
            {
                cancel.ThrowIfCancellationRequested();
                try
                {
                    byte[] bytes = ReadPort(port);
                    if (trace != null) trace.Record(false, bytes);
                    reply.Append(Encoding.ASCII.GetString(bytes));
                    string text = reply.ToString();
                    string result = parse(text);
                    if (result != null) return result;
                    if (text.Contains("ERROR\r\n")) return null;
                }
                catch (TimeoutException) { }
            }
            return null;
        }
        finally
        {
            EnterData();
        }
    }
    internal Snapshot Monitor(int attempts) { return new Snapshot(Call(0x45, new byte[0], attempts), node); }
    public int Echo(byte[] payload, int count, Action<int, string> show)
    {
        if (payload.Length < 1 || payload.Length > 128 || count < 1 || count > 100)
            throw new ArgumentOutOfRangeException();
        int ok = 0, timeout = 0, diff = 0;
        double total = 0;
        for (int i = 1; i <= count; i++)
        {
            var watch = Stopwatch.StartNew();
            string result;
            try
            {
                var response = Call(0x44, payload, 1);
                double ms = watch.Elapsed.TotalMilliseconds;
                int j = 0;
                while (j < Math.Min(response.Length, payload.Length) && response[j] == payload[j])
                    j++;
                if (j == response.Length && j == payload.Length)
                {
                    ok++;
                    total += ms;
                    result = ms.ToString("F1") + " ms";
                }
                else
                {
                    diff++;
                    result = "不一致，首个差异偏移 " + j + "，返回 " + response.Length + " B";
                }
            }
            catch (TimeoutException)
            {
                timeout++;
                result = "超时";
            }
            string message =
                string.Format("回环 {0}/{1}    {2}    一致 {3}    超时 {4}    差异 {5}    平均往返 {6}", i, count,
                              result, ok, timeout, diff, ok == 0 ? "—" : (total / ok).ToString("F1") + " ms");
            if (trace != null) trace.Note(message);
            show(100 * i / count, message);
        }
        return ok;
    }
    void Release(uint id)
    {
        try
        {
            Call(0x43, Words(id), 1);
        }
        catch (IOException)
        {
        }
        catch (TimeoutException)
        {
        }
        catch (InvalidDataException)
        {
        }
        catch (OperationCanceledException)
        {
        }
    }
    public Wave Fetch(Action<int, string> show)
    {
        show(0, "查询采集端故障记录");
        Wave wave = new Wave(Call(0x40, new byte[0], 12));
        uint id = NextId();
        bool confirmed = false;
        try
        {
            var grant = Call(0x41, Words(id, wave.Id, (uint)wave.Samples.Length));
            if (grant.Length != 0 && (grant.Length != 1 || grant[0] != 1))
                throw new InvalidDataException("未知的录波授权应答");
            for (int offset = 0; offset < wave.Samples.Length; offset += 128)
            {
                var block = Call(0x42, Words(id, wave.Id, (uint)offset));
                int n = Math.Min(128, wave.Samples.Length - offset);
                if (block.Length != n + 12 || U(block, 0) != id || U(block, 4) != wave.Id || U(block, 8) != offset)
                    throw new InvalidDataException("分块身份、长度或偏移不一致");
                Array.Copy(block, 12, wave.Samples, offset, n);
                show(100 * (offset + n) / wave.Samples.Length,
                     "读取故障 " + wave.Id + "   " + (offset + n) + " / " + wave.Samples.Length + " 字节");
            }
            if (grant.Length == 1)
            {
                // Client 提交关闭请求后就会释放路由，丢应答时必须恢复原授权。
                var ack = Words(id, wave.Id, (uint)wave.Tick, (uint)(wave.Tick >> 32));
                try
                {
                    for (int attempt = 0; ; ++attempt)
                    {
                        try
                        {
                            if (attempt != 0)
                            {
                                var again = Call(0x41, Words(id, wave.Id, (uint)wave.Samples.Length), 2);
                                if (again.Length != 1 || again[0] != 1)
                                    throw new InvalidDataException("未恢复完整确认授权");
                            }
                            Call(0x43, ack, 1);
                            confirmed = true;
                            break;
                        }
                        catch (TimeoutException)
                        {
                            if (attempt >= 2) throw;
                        }
                    }
                }
                catch (Exception ex)
                {
                    if (!(ex is IOException || ex is InvalidDataException || ex is TimeoutException ||
                          ex is OperationCanceledException || ex is InvalidOperationException)) throw;
                    wave.ConfirmWarning = "录波已读齐，未能核实设备确认。请保留本次数据并核对 unread。 " + ex.Message;
                    if (trace != null) trace.Note(wave.ConfirmWarning);
                }
            }
            return wave;
        }
        finally
        {
            if (!confirmed) Release(id);
        }
    }
    public static void CheckImage(byte[] img)
    {
        if (img.Length < 1036 || U(img, 1032) != Abi || img.Length > 131072 || img.Length % 4 != 0 || U(img, 1024) != Target ||
            U(img, 1028) != 0x8000 || U(img, 0) <= 0x1fff8000 || U(img, 0) > 0x20027000 || U(img, 0) % 8 != 0 ||
            U(img, 4) < 0x840c || U(img, 4) >= 0x8000 + img.Length || U(img, 4) % 2 == 0)
            throw new InvalidDataException("请选择 HC32F460 的 OTA_App.bin，不能使用直烧镜像、Boot 或 H21E 固件。");
    }
    const uint Abi = 0x4a423037;
    void WriteImage(byte[] img, uint id, uint crc, Func<byte, byte[], byte[]> call, Action<int, string> show)
    {
        var start = call(0x48, Words(id, Target, (uint)img.Length, crc));
        if (start.Length != 4 || U(start, 0) > img.Length ||
            (U(start, 0) != img.Length && U(start, 0) % 128 != 0)) throw new InvalidDataException("暂存区初始偏移错误");
        int offset = (int)U(start, 0);
        if (offset > 0)
        {
            string msg = "已核对断点 " + offset + " / " + img.Length + " 字节";
            if (trace != null) trace.Note(msg);
            show(offset * 95 / img.Length, msg);
        }
        for (int i = offset; i < img.Length; i += 128)
        {
            int n = Math.Min(128, img.Length - i);
            var chunk = new byte[8 + n];
            Array.Copy(Words(id, (uint)i), chunk, 8);
            Array.Copy(img, i, chunk, 8, n);
            var ack = call(0x49, chunk);
            if (ack.Length != 4 || U(ack, 0) != i + n) throw new InvalidDataException("写入进度不一致");
            show((i + n) * 95 / img.Length, "写入 MCU 暂存区  " + (i + n) + " / " + img.Length);
        }
        var seal = call(0x4a, Words(id));
        if (seal.Length != 4 || U(seal, 0) != img.Length) throw new InvalidDataException("校验进度不一致");
        show(96, "校验通过，准备复位。请保持供电");
        cancel.ThrowIfCancellationRequested();
    }
    byte[] Direct(byte op, byte[] body, int attempts, int timeout)
    {
        for (int i = 0; i < attempts; i++)
        {
            cancel.ThrowIfCancellationRequested();
            if (++seq == 0) ++seq;
            byte[] packet = new byte[12 + body.Length];
            packet[0] = 1;
            packet[1] = op;
            Words(seq).CopyTo(packet, 2);
            BitConverter.GetBytes((ushort)body.Length).CopyTo(packet, 6);
            body.CopyTo(packet, 8);
            Words(Crc(packet, packet.Length - 4, 0x82f63b78)).CopyTo(packet, packet.Length - 4);
            Send(packet);
            var clock = Stopwatch.StartNew();
            while (clock.ElapsedMilliseconds < timeout)
            {
                cancel.ThrowIfCancellationRequested();
                var r = Parse((byte)(op | 128));
                if (r == null)
                {
                    if (exchange != null) break;
                    try { Accept(ReadPort(port)); }
                    catch (TimeoutException) { }
                    continue;
                }
                if (U(r, 2) != seq) continue;
                if (r[8] != 0)
                    throw new InvalidDataException(r[8] < Codec.Errors.Length ? Codec.Errors[r[8]] : "救援请求被拒绝");
                return Codec.Bytes(r, 9, S(r, 6) - 1);
            }
        }
        throw new TimeoutException(op == 0x4f ? "未连接引导器，请核对接线、引导器版本并在等待时按复位键。" :
            op == 0x4b ? "未收到复位应答，请先核对实际启动版本。" : "串口救援超时，重新选择同一镜像可续传。");
    }
    public void Rescue(byte[] img, Action<int, string> show)
    {
        CheckImage(img);
        show(0, "等待引导器，请现在按 MCU 复位键");
        var hello = Direct(0x4f, Words(Target, Abi), 140, 160);
        if (hello.Length != 8 || U(hello, 0) != Target || U(hello, 4) != Abi)
            throw new InvalidDataException("引导器与镜像不兼容");
        uint id = NextId();
        WriteImage(img, id, Crc(img, img.Length, 0xedb88320), (op, data) => Direct(op, data, 3, 1800), show);
        var reset = Direct(0x4b, Words(id), 1, 2000);
        if (reset.Length != 4 || U(reset, 0) != img.Length) throw new InvalidDataException("复位应答异常，请核对启动版本");
        show(100, "救援镜像已提交，请在复位后核对运行版本");
    }
    public void Upgrade(byte[] img, Action<int, string> show)
    {
        CheckImage(img);
        uint id = NextId(), crc = Crc(img, img.Length, 0xedb88320);
        var info = Call(0x4c, new byte[0], 12);
        if (info.Length != 17 || U(info, 0) != Target || U(info, 13) != Abi) throw new InvalidDataException("设备或引导版本不兼容，请先用调试器烧录匹配的 OTA_Factory.hex");
        bool committed = false;
        try
        {
            WriteImage(img, id, crc, (op, data) => Call(op, data), show);
            committed = true;
            try
            {
                Call(0x4b, Words(id), 2);
            }
            catch (TimeoutException)
            {
            }
            show(97, "等待复位、重新建链和试运行确认");
            for (int i = 0; i < 90; ++i)
            {
                Thread.Sleep(700);
                try
                {
                    info = Call(0x4c, new byte[0], 1);
                    if (info.Length != 17 || U(info, 0) != Target || U(info, 13) != Abi || U(info, 4) != id || U(info, 8) != crc) continue;
                    if (info[12] == 2)
                    {
                        // 复位后 MCU 会话已清除，Client 仍需按原会话释放路由。
                        Release(id);
                        show(100, "MCU 已确认新应用");
                        return;
                    }
                    if (info[12] == 3)
                    {
                        Release(id);
                        throw new InvalidDataException("试运行失败，已回退");
                    }
                }
                catch (TimeoutException)
                {
                }
            }
            throw new TimeoutException("未取得升级确认，设备状态未知。请检查连接和启动状态。");
        }
        finally
        {
            if (!committed) Release(id);
        }
    }
}
}
