using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.Text.RegularExpressions;

namespace J232
{
internal sealed class PowerData
{
    internal struct Bucket
    {
        internal double Ms, Low, High;
        internal bool Break;
    }
    internal List<Bucket> Points = new List<Bucket>();
    internal PowerData ChartSnapshot()
    {
        lock (this)
        {
            var copy = (PowerData)MemberwiseClone();
            copy.Points = new List<Bucket>(Points);
            return copy;
        }
    }
    internal double Supply;
    internal string Started, LastError;
    internal int Count, Good, Zeros, Gaps, Refresh, Baud, Slave;
    internal double Elapsed, Covered, Low, High, Peak, Current, Voltage;
    double charge, energy, volts;
    bool previous;
    int group = 1, used;
    internal PowerData(double supply) { Supply = supply; }
    internal bool HasVoltage
    {
        get {
            return Supply > 0 || Good > Zeros;
        }
    }
    internal double Mean
    {
        get {
            return charge / Covered;
        }
    }
    internal double MeanV
    {
        get {
            return Supply > 0 ? Supply : volts / Covered;
        }
    }
    internal double MeanPower
    {
        get {
            return Supply > 0 ? Mean * Supply : energy / Covered;
        }
    }
    internal double Mah
    {
        get {
            return charge / 3600000;
        }
    }
    internal double Mwh
    {
        get {
            return Supply > 0 ? Mah * Supply : energy / 3600000;
        }
    }
    internal int MaxGap
    {
        get {
            return Math.Max(1000, 2 * Refresh);
        }
    }
    internal static string F(double x, bool ok = true)
    {
        return ok && !double.IsNaN(x) && !double.IsInfinity(x) ? x.ToString("0.######", CultureInfo.InvariantCulture)
                                                               : "—";
    }
    internal void Add(Meter.Sample sample)
    {
        double dt = sample.ElapsedMs - Elapsed;
        Refresh = sample.RefreshMs;
        Elapsed = sample.ElapsedMs;
        Count++;
        LastError = sample.Error;
        if (LastError != null)
        {
            previous = false;
            return;
        }
        double i = 1000.0 * sample.Current;
        double v = sample.Voltage;
        if (v == 0) Zeros++;
        bool join = previous && dt > 0 && dt <= MaxGap;
        if (join)
        {
            Covered += dt;
            charge += (i + Current) * dt / 2;
            volts += (v + Voltage) * dt / 2;
            energy += (v * i + Voltage * Current) * dt / 2;
        }
        else if (Good > 0)
            Gaps++;
        Low = Good == 0 ? i : Math.Min(Low, i);
        High = Good == 0 ? i : Math.Max(High, i);
        Peak = Good == 0 ? v * i : Math.Max(Peak, v * i);
        Good++;
        Current = i;
        Voltage = v;
        previous = true;
        AddPoint(i, !join);
    }
    // Bound display memory while preserving extrema. Never draw across a missing interval.
    void AddPoint(double i, bool gap)
    {
        if (used >= group || gap || Points.Count == 0)
        {
            if (Points.Count >= 2048)
            {
                for (int a = 0; a < 1024; ++a)
                {
                    var left = Points[2 * a];
                    var right = Points[2 * a + 1];
                    left.Low = Math.Min(left.Low, right.Low);
                    left.High = Math.Max(left.High, right.High);
                    left.Break |= right.Break;
                    Points[a] = left;
                }
                Points.RemoveRange(1024, 1024);
                group = Math.Min(1048576, group * 2);
            }
            Points.Add(new Bucket { Ms = Elapsed, Low = i, High = i, Break = gap });
            used = 1;
        }
        else
        {
            var b = Points[Points.Count - 1];
            b.Low = Math.Min(i, b.Low);
            b.High = Math.Max(i, b.High);
            Points[Points.Count - 1] = b;
            used++;
        }
    }
    static float Value(string s)
    {
        float v;
        if (!float.TryParse(s, NumberStyles.Float, CultureInfo.InvariantCulture, out v) || float.IsInfinity(v) ||
            float.IsNaN(v))
            throw new InvalidDataException("电压或电流无效");
        return v;
    }
    static readonly Regex ErrorCode =
        new Regex(@"^(timeout|write_timeout|crc_error|invalid_value|modbus_exception_[A-Fa-f0-9]{2})$");
    internal static PowerData Load(string file, double supply)
    {
        var data = new PowerData(supply);
        using (var r = new StreamReader(file))
        {
            if (r.ReadLine() != Meter.CsvHeader) throw new InvalidDataException("请选择 PM9817D 原始 CSV");
            string line;
            while ((line = r.ReadLine()) != null)
            {
                var a = line.Split(',');
                int seq, baud, slave, refresh = 0;
                double ms;
                DateTimeOffset start;
                if (a.Length != 12 || !int.TryParse(a[0], out seq) || seq != data.Count + 1 ||
                    !DateTimeOffset.TryParseExact(a[1], "yyyy-MM-dd HH:mm:ss.fff zzz", CultureInfo.InvariantCulture,
                                                  DateTimeStyles.None, out start) ||
                    !double.TryParse(a[4], NumberStyles.AllowDecimalPoint, CultureInfo.InvariantCulture, out ms) ||
                    ms <= data.Elapsed || ms > int.MaxValue * 1000.0 || !int.TryParse(a[9], out baud) || baud < 1200 ||
                    baud > 921600 || !int.TryParse(a[10], out slave) || slave < 1 || slave > 247 ||
                    (a[11] != "" && (!int.TryParse(a[11], out refresh) || refresh < 0 || refresh > 5000)) ||
                    (data.Count > 0 &&
                     (data.Started != a[1] || data.Baud != baud || data.Slave != slave || data.Refresh != refresh)) ||
                    (a[8] != "ok" && !ErrorCode.IsMatch(a[8])))
                    throw new InvalidDataException("采集记录无效或不连续，行号 " + (data.Count + 2));
                data.Started = a[1];
                data.Baud = baud;
                data.Slave = slave;
                var s = new Meter.Sample { Sequence = seq, ElapsedMs = ms, RefreshMs = refresh };
                if (a[8] == "ok")
                {
                    s.Voltage = Value(a[6]);
                    s.Current = Value(a[7]);
                }
                else
                    s.Error = a[8];
                data.Add(s);
            }
        }
        if (data.Count == 0) throw new InvalidDataException("文件中没有轮询记录");
        return data;
    }
}
}
