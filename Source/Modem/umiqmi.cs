// umiqmi.exe - test tool for the modem (service port of qcipcmux.sys, administrators only).
//   umiqmi status             SIM, radio, network state; identities (IMEI, IMSI, ICCID, numbers) are never printed
//   umiqmi activate           tells the modem to use the SIM (first app of the first card), like Android does at start
//   umiqmi data [APN|- [MUX]]         opens a data session for a moment and closes it; addresses are shown shortened
//   umiqmi raw SVC MSG [HEX]  one request; prints result and the numbers and sizes of the fields only
//   umiqmi show SVC MSG [HEX] the same with contents: may show identities
using System;
using System.Collections.Generic;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using Microsoft.Win32.SafeHandles;

class Qmi : IDisposable
{
    [DllImport("kernel32", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern SafeFileHandle CreateFile(string n, uint a, uint s, IntPtr x, uint c, uint f, IntPtr t);
    [DllImport("kernel32", SetLastError = true)]
    static extern bool DeviceIoControl(SafeFileHandle h, uint c, byte[] i, int il, byte[] o, int ol, out int r,
                                       IntPtr v);
    [DllImport("kernel32", SetLastError = true)]
    static extern bool ReadFile(SafeFileHandle h, byte[] b, int n, out int r, IntPtr v);
    [DllImport("kernel32", SetLastError = true)]
    static extern bool WriteFile(SafeFileHandle h, byte[] b, int n, out int r, IntPtr v);
    SafeFileHandle h;
    ushort txn;
    public Queue<byte[]> Ind = new Queue<byte[]>();

    public Qmi(uint svc)
    {
        h = CreateFile(@"\\.\QcIpcMux", 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);
        if (h.IsInvalid)
            throw new Exception("port: error " + Marshal.GetLastWin32Error());
        int r;
        if (svc != 0 && !DeviceIoControl(h, 0x222004, BitConverter.GetBytes(svc), 4, null, 0, out r, IntPtr.Zero))
            throw new Exception("service " + svc + ": error " + Marshal.GetLastWin32Error());
    }

    public byte[] Services()
    {
        var o = new byte[4096];
        int r;
        if (!DeviceIoControl(h, 0x222008, null, 0, o, o.Length, out r, IntPtr.Zero))
            throw new Exception("list: error " + Marshal.GetLastWin32Error());
        Array.Resize(ref o, r);
        return o;
    }

    public byte[] Next(int ms)
    {
        var b = new byte[8192];
        int r, t = Environment.TickCount;
        do {
            if (!ReadFile(h, b, b.Length, out r, IntPtr.Zero))
                throw new Exception("read: error " + Marshal.GetLastWin32Error());
            if (r > 0) {
                Array.Resize(ref b, r);
                return b;
            }
            Thread.Sleep(5);
        } while (Environment.TickCount - t < ms);
        return null;
    }

    public byte[] Ask(ushort msg, byte[] tlv = null, int ms = 5000)
    {
        tlv = tlv ?? new byte[0];
        var q = new byte[7 + tlv.Length];
        int r, t = Environment.TickCount;
        txn++;
        q[1] = (byte)txn;
        q[2] = (byte)(txn >> 8);
        q[3] = (byte)msg;
        q[4] = (byte)(msg >> 8);
        q[5] = (byte)tlv.Length;
        q[6] = (byte)(tlv.Length >> 8);
        tlv.CopyTo(q, 7);
        if (!WriteFile(h, q, q.Length, out r, IntPtr.Zero))
            throw new Exception("write: error " + Marshal.GetLastWin32Error());
        while (Environment.TickCount - t < ms) {
            var a = Next(200);
            if (a == null)
                continue;
            if ((a[0] & 2) != 0 && a[1] == q[1] && a[2] == q[2])
                return a;
            if ((a[0] & 4) != 0)
                Ind.Enqueue(a);
        }
        return null;
    }

    public static byte[] Tlv(byte[] m, int id)
    {
        if (m == null)
            return null;
        for (int o = 7; o + 3 <= m.Length;) {
            int n = m[o + 1] | m[o + 2] << 8;
            if (m[o] == id) {
                var v = new byte[n];
                Array.Copy(m, o + 3, v, 0, n);
                return v;
            }
            o += 3 + n;
        }
        return null;
    }

    public static string Result(byte[] m)
    {
        if (m == null)
            return "no answer";
        var v = Tlv(m, 2);
        if (v == null)
            return "no result";
        int e = v[2] | v[3] << 8;
        return (v[0] | v[1] << 8) == 0 ? "OK" : "error 0x" + e.ToString("x2");
    }

    public void Dispose()
    {
        h.Dispose();
    }
}

class P
{
    static byte[] Hex(string s)
    {
        s = s.Replace(" ", "");
        var b = new byte[s.Length / 2];
        for (int i = 0; i < b.Length; i++)
            b[i] = Convert.ToByte(s.Substring(2 * i, 2), 16);
        return b;
    }

    static void Do(string n, Action a)
    {
        try {
            a();
        } catch (Exception e) {
            Console.WriteLine(n + ": " + e.Message);
        }
    }

    static string At(string[] a, int i)
    {
        return i < a.Length ? a[i] : i.ToString();
    }

    static void Status()
    {
        Do("services", () =>
                       {
                           using (var q = new Qmi(0))
                           {
                               var b = q.Services();
                               var l = new List<string>();
                               for (int i = 0; i < b.Length; i += 16)
                                   l.Add(BitConverter.ToUInt32(b, i) + "@" + BitConverter.ToUInt32(b, i + 8));
                               Console.WriteLine("services " + l.Count + ": " + string.Join(" ", l));
                           }
                       });
        Do("DMS",
           () =>
           {
               using (var q = new Qmi(2))
               {
                   var m = q.Ask(0x2D);
                   var v = Qmi.Tlv(m, 1);
                   Console.WriteLine(
                       "radio mode: " + Qmi.Result(m) +
                       (v == null ? ""
                                  : " " + At(new[] { "online", "low power", "factory test", "offline", "resetting",
                                                     "shutting down", "persistent low power", "mode only low power" },
                                             v[0])));
                   var h = Qmi.Tlv(m, 0x11);
                   if (h != null)
                       Console.WriteLine("  switched off by hardware: " + h[0]);
                   var o = Qmi.Tlv(m, 0x10);
                   if (o != null)
                       Console.WriteLine("  offline reason mask " + BitConverter.ToString(o));
                   m = q.Ask(0x23);
                   v = Qmi.Tlv(m, 1);
                   Console.WriteLine("modem version: " + (v == null ? Qmi.Result(m) : Encoding.ASCII.GetString(v)));
                   m = q.Ask(0x25);
                   Console.WriteLine("IMEI: " + (Qmi.Tlv(m, 0x11) != null && Qmi.Tlv(m, 0x11).Length > 10
                                                     ? "present (not shown)"
                                                     : "MISSING, " + Qmi.Result(m)));
               }
           });
        Do("UIM", () =>
                  {
                      using (var q = new Qmi(11))
                      {
                          var m = q.Ask(0x2F);
                          var v = Qmi.Tlv(m, 0x10);
                          Console.WriteLine("SIM: " + Qmi.Result(m));
                          if (v == null)
                              return;
                          int o = 8, cards = v[o++];
                          for (int c = 0; c < cards; c++) {
                              int st = v[o], pin = v[o + 1], err = v[o + 4], apps = v[o + 5];
                              o += 6;
                              Console.WriteLine("  slot " + (c + 1) + ": " +
                                                At(new[] { "no card", "card present", "card error" }, st) +
                                                ", error code " + err + ", " + apps + " app(s)");
                              for (int a = 0; a < apps; a++) {
                                  int type = v[o], state = v[o + 1];
                                  int aid = v[o + 6];
                                  o += 7 + aid;
                                  int upin = v[o], p1 = v[o + 1], left = v[o + 2];
                                  o += 7;
                                  Console.WriteLine(
                                      "    " + At(new[] { "unknown", "SIM", "USIM", "RUIM", "CSIM", "ISIM" }, type) +
                                      ": " +
                                      At(new[] { "unknown", "detected", "needs PIN", "needs PUK", "personalisation",
                                                 "PIN blocked", "illegal", "ready" },
                                         state) +
                                      ", PIN " +
                                      At(new[] { "unknown", "enabled, not verified", "enabled, verified", "disabled",
                                                 "blocked", "permanently blocked" },
                                         p1) +
                                      ", tries left " + left);
                              }
                          }
                      }
                  });
        Do("NAS", () =>
                  {
                      using (var q = new Qmi(3))
                      {
                          var m = q.Ask(0x24);
                          var v = Qmi.Tlv(m, 1);
                          Console.WriteLine("network: " + Qmi.Result(m));
                          if (v != null)
                              Console.WriteLine(
                                  "  " +
                                  At(new[] { "not registered", "REGISTERED", "searching", "denied", "unknown" }, v[0]) +
                                  ", voice " + At(new[] { "unknown", "attached", "detached" }, v[1]) + ", data " +
                                  At(new[] { "unknown", "attached", "detached" }, v[2]) + ", radio " +
                                  (v[4] > 0 ? At(new[] { "none", "CDMA", "HDR", "AMPS", "GSM", "UMTS", "6", "7", "LTE",
                                                         "9", "10", "11", "5G" },
                                                 v[5])
                                            : "none"));
                          v = Qmi.Tlv(m, 0x12);
                          if (v != null)
                              Console.WriteLine("  operator " + (v[0] | v[1] << 8) + "-" + (v[2] | v[3] << 8));
                          v = Qmi.Tlv(m, 0x10);
                          if (v != null)
                              Console.WriteLine("  roaming " + (v[0] == 0));
                          m = q.Ask(0x4F);
                          v = Qmi.Tlv(m, 0x14);
                          if (v != null)
                              Console.WriteLine("  LTE signal: RSSI " + (sbyte)v[0] + " dBm, RSRQ " + (sbyte)v[1] +
                                                " dB, RSRP " + BitConverter.ToInt16(v, 2) + " dBm");
                          else
                              Console.WriteLine("  signal: " + Qmi.Result(m) + ", no LTE value");
                          m = q.Ask(0x34);
                          v = Qmi.Tlv(m, 0x11);
                          Console.WriteLine("  allowed radio modes " +
                                            (v == null ? Qmi.Result(m) : "mask 0x" + (v[0] | v[1] << 8).ToString("x")));
                      }
                  });
        foreach (var s in new[] { new[] { 5, 0 }, new[] { 9, 0 }, new[] { 1, 0 }, new[] { 26, 0 }, new[] { 18, 0 } })
            Do("service " + s[0], () =>
                                  {
                                      using (var q = new Qmi((uint)s[0]))
                                          Console.WriteLine("service " + s[0] + " (" +
                                                            (s[0] == 5    ? "SMS"
                                                             : s[0] == 9  ? "voice"
                                                             : s[0] == 1  ? "data"
                                                             : s[0] == 26 ? "data format"
                                                                          : "IMS") +
                                                            "): opens");
                                  });
    }

    // UIM "change provisioning session": primary network session on, with the slot and application id from the card status
    static void Activate()
    {
        using (var q = new Qmi(11))
        {
            var v = Qmi.Tlv(q.Ask(0x2F), 0x10);
            if (v == null) {
                Console.WriteLine("no card status");
                return;
            }
            int o = 8, cards = v[o++];
            for (int c = 0; c < cards; c++) {
                int apps = v[o + 5];
                o += 6;
                for (int a = 0; a < apps; a++) {
                    int type = v[o], n = v[o + 6];
                    if (type == 1 || type == 2) {
                        var t = new byte[10 + n];
                        t[0] = 0x01; // session: primary GSM/LTE, activate
                        t[1] = 2;
                        t[4] = 1;
                        t[5] = 0x10; // application
                        t[6] = (byte)(2 + n);
                        t[8] = (byte)(c + 1);
                        t[9] = (byte)n;
                        Array.Copy(v, o + 7, t, 10, n);
                        Console.WriteLine("activate slot " + (c + 1) + ": " + Qmi.Result(q.Ask(0x38, t, 15000)));
                        return;
                    }
                    o += 7 + n + 7;
                }
            }
            Console.WriteLine("no SIM application");
        }
    }

    static byte[] Join(params byte[][] parts)
    {
        var l = new List<byte>();
        foreach (var p in parts)
            l.AddRange(p);
        return l.ToArray();
    }

    // one field: id, length, contents
    static byte[] F(int id, params byte[] v)
    {
        return Join(new[] { (byte)id, (byte)v.Length, (byte)(v.Length >> 8) }, v);
    }

    static byte[] U32(params uint[] v)
    {
        var b = new byte[4 * v.Length];
        Buffer.BlockCopy(v, 0, b, 0, b.Length);
        return b;
    }

    static string Ip(byte[] v)
    {
        return v == null ? "none" : v[3] + "." + v[2] + ".x.x";
    }

    static void Data(string apn, byte mux)
    {
        var ep = U32(3, 4); // PCIe, interface 4: the modem's data port to the main system
        using (var w = new Qmi(26))
        {
            var m = w.Ask(0x20, Join(F(0x10, 0), F(0x11, U32(2)), F(0x12, U32(5)), F(0x13, U32(5)), F(0x15, U32(32)),
                                     F(0x16, U32(16384)), F(0x17, ep)));
            Console.WriteLine("data format: " + Qmi.Result(m));
            for (int i = 0x10; i < 0x20; i++) {
                var v = Qmi.Tlv(m, i);
                if (v != null)
                    Console.WriteLine("  field " + i.ToString("x") + ": " + BitConverter.ToString(v));
            }
        }
        using (var q = new Qmi(1))
        {
            Console.WriteLine("bind: " + Qmi.Result(q.Ask(0xA2, Join(F(0x10, ep), F(0x11, mux), F(0x13, U32(1))))));
            Console.WriteLine("IPv4: " + Qmi.Result(q.Ask(0x4D, F(1, 4))));
            var at = q.Ask(0x85);
            for (int i = 0x10; i < 0x14; i++) {
                var v = Qmi.Tlv(at, i);
                if (v != null)
                    Console.WriteLine("  attach field " + i.ToString("x") + ": " +
                                      (v.Length > 3 ? Encoding.ASCII.GetString(v) : BitConverter.ToString(v)));
            }
            var t = F(0x19, 4);
            if (apn != null)
                t = Join(F(0x14, Encoding.ASCII.GetBytes(apn)), t);
            var m = q.Ask(0x20, t, 40000);
            Console.WriteLine("connect: " + Qmi.Result(m));
            var why = Qmi.Tlv(m, 0x11);
            if (why != null)
                Console.WriteLine("  reason type " + BitConverter.ToUInt16(why, 0) + " code " +
                                  BitConverter.ToUInt16(why, 2));
            var h = Qmi.Tlv(m, 1);
            if (h == null || Qmi.Result(m) != "OK")
                return;
            m = q.Ask(0x2D, F(0x10, U32(0xffffffff)));
            Console.WriteLine("settings: " + Qmi.Result(m) + ", address " + Ip(Qmi.Tlv(m, 0x1E)) + ", gateway " +
                              Ip(Qmi.Tlv(m, 0x20)) + ", DNS " + Ip(Qmi.Tlv(m, 0x15)) + ", MTU " +
                              (Qmi.Tlv(m, 0x29) == null ? "?" : BitConverter.ToUInt32(Qmi.Tlv(m, 0x29), 0).ToString()));
            Console.WriteLine("disconnect: " + Qmi.Result(q.Ask(0x21, F(1, h))));
        }
    }

    static void Main(string[] a)
    {
        try {
            if (a.Length == 0 || a[0] == "status") {
                Status();
                return;
            }
            if (a[0] == "activate") {
                Activate();
                return;
            }
            if (a[0] == "data") {
                Data(a.Length > 1 && a[1] != "-" ? a[1] : null, a.Length > 2 ? byte.Parse(a[2]) : (byte)0x81);
                return;
            }
            using (var q = new Qmi(uint.Parse(a[1])))
            {
                var m = q.Ask(Convert.ToUInt16(a[2], 16), a.Length > 3 ? Hex(a[3]) : null, 15000);
                Console.WriteLine(Qmi.Result(m));
                if (m == null)
                    return;
                q.Next(500);
                for (int o = 7; o + 3 <= m.Length;) {
                    int n = m[o + 1] | m[o + 2] << 8;
                    Console.WriteLine("  field " + m[o].ToString("x2") + " size " + n +
                                      (a[0] == "show" ? ": " + BitConverter.ToString(m, o + 3, n) : ""));
                    o += 3 + n;
                }
            }
        } catch (Exception e) {
            Console.WriteLine(e.Message);
        }
    }
}
