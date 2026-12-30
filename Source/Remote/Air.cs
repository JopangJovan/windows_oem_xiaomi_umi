// SPDX-License-Identifier: BSD-2-Clause-Patent
// Air conditioners: ac.dat holds a table for each, from mode, fan, swing and temperature to a complete signal.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;

class AcRow
{
    public string Mode, Fan, Swing;
    public SortedList<double, int> At = new SortedList<double, int>(); // temperature -> signal
    public int Any = -1; // signal without a temperature
}

class AcTable
{
    public static readonly string File = Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "ac.dat");
    public int[] Times;
    public List<string> Signals = new List<string>(); // one letter for each time
    public List<AcRow> Rows = new List<AcRow>();
    public int Off = -1, On = -1;

    public static List<string> Read(string name)
    {
        var lines = new List<string>();
        using (var f = System.IO.File.OpenRead(File))
        using (var z = new ZipArchive(f, ZipArchiveMode.Read))
        using (var r = new StreamReader(z.GetEntry(name).Open(), Encoding.UTF8))
            for (string l = r.ReadLine(); l != null; l = r.ReadLine())
                lines.Add(l);
        return lines;
    }
    public AcTable(string name)
    {
        foreach (var l in Read(name)) {
            if (l[0] == 'S')
                Signals.Add(l.Substring(1));
            else if (l[0] == 'T')
                Times = l.Substring(1).Split(' ').Select(int.Parse).ToArray();
            else if (l.StartsWith("off\t"))
                Off = int.Parse(l.Substring(4));
            else if (l.StartsWith("on\t"))
                On = int.Parse(l.Substring(3));
            else {
                var w = l.Split('\t');
                var row = new AcRow { Mode = w[1], Fan = w[2], Swing = w[3] };
                foreach (var p in w[4].Split(' ')) {
                    int c = p.IndexOf(':'), signal = int.Parse(p.Substring(c + 1));
                    if (p[0] == '*')
                        row.Any = signal;
                    else
                        row.At[double.Parse(p.Substring(0, c), CultureInfo.InvariantCulture)] = signal;
                }
                Rows.Add(row);
            }
        }
    }
    public string Code(int signal) { return "38000 " + string.Join(" ", Signals[signal].Select(c => Times[c - 33].ToString(CultureInfo.InvariantCulture)).ToArray()); }
}

// what the remote currently shows
class AcState
{
    readonly AcTable table;
    AcRow row;
    public bool On;
    public double Temp = 24;
    public AcState(Device d)
    {
        table = new AcTable(d.Ac);
        Set("Cool", "Auto", "");
    }
    static readonly string[] Usual = { "Cool", "Heat", "Dry", "Fan", "Auto" }; // the others after them
    public string Mode { get { return row.Mode; } }
    public string Fan { get { return row.Fan; } }
    public string Swing { get { return row.Swing; } }
    public List<string> Modes { get { return table.Rows.Select(r => r.Mode).Distinct().OrderBy(m => (Array.IndexOf(Usual, m) + 9) % 9).ToList(); } }
    public List<string> Fans { get { return table.Rows.Where(r => r.Mode == Mode).Select(r => r.Fan).Distinct().ToList(); } }
    public List<string> Swings { get { return table.Rows.Where(r => r.Mode == Mode && r.Fan == Fan).Select(r => r.Swing).Distinct().ToList(); } }

    static bool Same(string a, string b) { return a.Equals(b, StringComparison.OrdinalIgnoreCase); }
    // the nearest row the table has: the mode counts most, then the fan
    public void Set(string mode, string fan, string swing)
    {
        row = table.Rows.OrderByDescending(r => (Same(r.Mode, mode) ? 8 : 0) + (Same(r.Fan, fan) ? 4 : 0) + (Same(r.Swing, swing) ? 2 : 0) + (r.Fan == "Auto" ? 1 : 0)).First();
        Temp = Nearest(Temp);
    }
    double Nearest(double t) { return row.At.Count == 0 ? t : row.At.Keys.OrderBy(x => Math.Abs(x - t)).First(); }
    // some modes ignore the temperature: all signals are the same then
    public bool HasTemp { get { return row.At.Values.Distinct().Count() > 1; } }
    public double Step(int by)
    {
        if (!HasTemp)
            return Temp;
        int i = row.At.IndexOfKey(Temp) + by;
        return i < 0 || i >= row.At.Count ? Temp : row.At.Keys[i];
    }
    public int Number { get { return row.At.Count > 0 ? row.At[Nearest(Temp)] : row.Any; } }
    public string Code
    {
        get { return table.Code(Number); }
    }
    // a few need their own signal to switch on; the setting follows after a pause
    public string OnCode { get { return table.On < 0 ? Code : table.Code(table.On) + " 100000 " + Code.Substring(Code.IndexOf(' ') + 1); } }
    public string OffCode { get { return table.Code(table.Off); } }

    public string Text { get { return string.Join("|", new[] { Mode, Fan, Swing, Temp.ToString(CultureInfo.InvariantCulture), On ? "on" : "off" }); } }
    public void Restore(string text)
    {
        var w = (text ?? "").Split('|');
        double t;
        if (w.Length != 5 || !double.TryParse(w[3], NumberStyles.Float, CultureInfo.InvariantCulture, out t))
            return;
        Temp = t;
        Set(w[0], w[1], w[2]);
        On = w[4] == "on";
    }
    public string Line(string order)
    {
        if (Same(order, "off"))
            return OffCode;
        var w = order.Split('/');
        if (w.Length != 3)
            throw new FormatException("mode/fan/temperature");
        Temp = double.Parse(w[2], CultureInfo.InvariantCulture);
        Set(w[0], w[1], "");
        return Code;
    }
}
