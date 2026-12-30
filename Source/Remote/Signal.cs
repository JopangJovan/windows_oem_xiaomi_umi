// SPDX-License-Identifier: BSD-2-Clause-Patent
// Turns a code of remotes.dat into light and pause times in microseconds. A code is "PROTOCOL ADDRESS COMMAND" with hex
// numbers as Flipper Zero stores them, or "HERTZ time time time ..." for a recorded signal.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Linq;

class Signal
{
    public int Period = 26;                    // length of one carrier wave
    public List<int> Times = new List<int>();  // light, pause, light, ...

    void Bits(ulong v, int count, int light0, int dark0, int light1, int dark1)
    {
        for (int i = 0; i < count; i++) {
            bool one = (v >> i & 1) != 0;
            Times.Add(one ? light1 : light0);
            Times.Add(one ? dark1 : dark0);
        }
    }
    // pulse distance: a lead-in, then short pause = 0, long pause = 1, one last pulse
    void Distance(int light, int dark, ulong v, int count, int unit, int dark0, int dark1)
    {
        Times.Add(light);
        Times.Add(dark);
        Bits(v, count, unit, dark0, unit, dark1);
        Times.Add(unit);
    }
    // every bit has a light and a dark half; equal neighbours melt together
    void Halves(IEnumerable<KeyValuePair<bool, int>> halves)
    {
        bool light = false;
        foreach (var h in halves) {
            if (Times.Count == 0 && !h.Key)
                continue; // starts with light
            if (Times.Count > 0 && h.Key == light)
                Times[Times.Count - 1] += h.Value;
            else
                Times.Add(h.Value);
            light = h.Key;
        }
        if (!light)
            Times.RemoveAt(Times.Count - 1);
    }
    void Again(int copies, Func<int, int> gap)
    {
        var one = Times.ToList();
        for (; copies > 0; copies--) {
            Times.Add(gap(one.Sum()));
            Times.AddRange(one);
        }
    }
    static IEnumerable<int> Upward(uint v, int count) { return Enumerable.Range(0, count).Select(i => (int)(v >> (count - 1 - i) & 1)); }

    // toggle: changes with every press for the protocols that tell a new press from a held key
    public static Signal From(string code, bool toggle)
    {
        var p = code.Split(' ');
        var s = new Signal();
        int hz;
        if (int.TryParse(p[0], out hz)) {
            s.Period = (int)Math.Round(1000000.0 / hz);
            s.Times = p.Skip(1).Select(x => int.Parse(x, CultureInfo.InvariantCulture)).ToList();
            return s;
        }
        uint a = uint.Parse(p[1], NumberStyles.HexNumber), c = uint.Parse(p[2], NumberStyles.HexNumber);
        switch (p[0]) {
        case "NEC":
            s.Distance(9000, 4500, (a & 0xFF) | (~a & 0xFF) << 8 | (c & 0xFF) << 16 | (~c & 0xFF) << 24, 32, 560, 560, 1690);
            break;
        case "NECext":
            s.Distance(9000, 4500, (a & 0xFFFF) | c << 16, 32, 560, 560, 1690);
            break;
        case "NEC42":
            s.Distance(9000, 4500, (a & 0x1FFF) | (~a & 0x1FFF) << 13 | (ulong)(c & 0xFF) << 26 | (ulong)(~c & 0xFF) << 34, 42, 560, 560, 1690);
            break;
        case "NEC42ext":
            s.Distance(9000, 4500, (a & 0x3FFFFFF) | (ulong)(c & 0xFFFF) << 26, 42, 560, 560, 1690);
            break;
        case "Samsung32":
            s.Distance(4500, 4500, (a & 0xFF) | (a & 0xFF) << 8 | (c & 0xFF) << 16 | (~c & 0xFF) << 24, 32, 550, 550, 1650);
            break;
        case "RCA":
            s.Distance(4000, 4000, (a & 0xF) | (c & 0xFF) << 4 | (~a & 0xF) << 12 | (~c & 0xFF) << 16, 24, 500, 1000, 2000);
            break;
        case "Pioneer":
            s.Period = 25;
            s.Distance(8500, 4225, (a & 0xFF) | (~a & 0xFF) << 8 | (c & 0xFF) << 16 | (~c & 0xFF) << 24, 32, 500, 500, 1500);
            s.Again(1, sum => 26000);
            break;
        case "Kaseikyo": {
            uint vendor = a >> 8 & 0xFFFF, parity = (vendor ^ vendor >> 8) & 0xFF;
            uint b2 = ((parity ^ parity >> 4) & 0xF) | (a >> 4 & 0xF) << 4;
            uint b3 = (a & 0xF) | (c & 0xF) << 4;
            uint b4 = (a >> 24 & 3) << 6 | (c >> 4 & 0x3F);
            s.Period = 27;
            s.Distance(3456, 1728, vendor | b2 << 16 | (ulong)b3 << 24 | (ulong)b4 << 32 | (ulong)(b2 ^ b3 ^ b4) << 40, 48, 432, 432, 1296);
            break; }
        case "SIRC": case "SIRC15": case "SIRC20": {
            int device = p[0] == "SIRC" ? 5 : p[0] == "SIRC15" ? 8 : 13;
            s.Period = 25;
            s.Times.Add(2400);
            s.Times.Add(600);
            s.Bits((c & 0x7F) | (a & (1u << device) - 1) << 7, 7 + device, 600, 600, 1200, 600);
            s.Times.RemoveAt(s.Times.Count - 1);
            s.Again(2, sum => 45000 - sum);
            break; }
        case "RC5": case "RC5X": {
            var bits = new List<int> { 1, p[0] == "RC5" ? 1 : 0, toggle ? 1 : 0 };
            bits.AddRange(Upward(a, 5));
            bits.AddRange(Upward(c, 6));
            s.Period = 28;
            s.Halves(bits.SelectMany(b => new[] { new KeyValuePair<bool, int>(b == 0, 888), new KeyValuePair<bool, int>(b == 1, 888) }));
            break; }
        case "RC6": {
            var bits = new List<int> { 1, 0, 0, 0, toggle ? 1 : 0 };
            bits.AddRange(Upward(a, 8));
            bits.AddRange(Upward(c, 8));
            s.Period = 28;
            var lead = new[] { new KeyValuePair<bool, int>(true, 2666), new KeyValuePair<bool, int>(false, 889) };
            s.Halves(lead.Concat(bits.SelectMany((b, i) => new[] {
                new KeyValuePair<bool, int>(b == 1, i == 4 ? 888 : 444), new KeyValuePair<bool, int>(b == 0, i == 4 ? 888 : 444) })));
            break; }
        default:
            throw new FormatException("Unknown protocol " + p[0]);
        }
        return s;
    }

    // what a signal says, without the small differences between two recordings of it
    public static string Data(string code)
    {
        var t = From(code, false).Times;
        return new string(t.Where((x, i) => i % 2 == 1).Select(x => x < 850 ? '0' : x < 2700 ? '1' : x < 8000 ? '2' : '3').ToArray());
    }

    // The transmitter takes at most half a second at once: longer signals are cut at a pause. Item: times, then pause after it.
    public IEnumerable<KeyValuePair<List<int>, int>> Parts(int limit)
    {
        int from = 0;
        while (from < Times.Count) {
            int sum = 0, cut = -1, near = -1, i = from;
            for (; i < Times.Count && sum + Times[i] <= limit; i++) {
                sum += Times[i];
                if (i + 1 < Times.Count && (i - from) % 2 == 0 && Times[i + 1] >= 5000)
                    cut = i + 1;
                else if (i + 1 < Times.Count && (i - from) % 2 == 0 && Times[i + 1] >= 4700)
                    near = i + 1; // could also be the pause of a lead-in: only if there is nothing better
            }
            if (i == Times.Count)
                cut = i;
            if (cut < 0)
                cut = near;
            if (cut < 0 && Times.Skip(from).Sum() <= 495000)
                cut = Times.Count; // no pause to cut at, but the transmitter still takes it whole
            if (cut < 0)
                throw new FormatException("Signal too long");
            yield return new KeyValuePair<List<int>, int>(Times.GetRange(from, cut - from), cut < Times.Count ? Times[cut] : 0);
            from = cut + 1;
        }
    }
}
