// SPDX-License-Identifier: BSD-2-Clause-Patent
// Remote control for the Mi 10: televisions, TV boxes, air conditioners and more through the infrared transmitter
// (driver irspi, IOCTL_IR_TRANSMIT of Microsoft's irclass_ioctl.h). The remotes are in remotes.dat next to the program,
// made by pack.py, and the air conditioners with full control in ac.dat, made by pack_ac.py. "Remote.exe "TVs\Samsung\MODEL" Power" sends one code without a window.
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Shell;
using System.Windows.Threading;
using System.Text;
using Microsoft.Win32;
using Microsoft.Win32.SafeHandles;

static class Native
{
    [DllImport("dwmapi")] public static extern int DwmSetWindowAttribute(IntPtr h, int what, ref int value, int size);
    [StructLayout(LayoutKind.Sequential)] struct Accent { public int State, Flags; public uint Color; public int Animation; }
    [StructLayout(LayoutKind.Sequential)] struct Attribute { public int Id; public IntPtr Data; public int Size; }
    [DllImport("user32")] static extern int SetWindowCompositionAttribute(IntPtr h, ref Attribute a);
    // Acrylic blur with a tint (0xAABBGGRR). The backdrop of DwmSetWindowAttribute stays plain grey for a tool panel like this.
    public static void Blur(IntPtr h, uint tint)
    {
        var accent = new Accent { State = 4, Flags = 2, Color = tint };
        var data = GCHandle.Alloc(accent, GCHandleType.Pinned);
        var a = new Attribute { Id = 19, Data = data.AddrOfPinnedObject(), Size = Marshal.SizeOf(accent) };
        SetWindowCompositionAttribute(h, ref a);
        data.Free();
    }
    public static void Set(IntPtr h, int what, int value) { DwmSetWindowAttribute(h, what, ref value, 4); }
}

static class Theme
{
    public static bool Light(string name)
    {
        object v = Registry.GetValue(@"HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize", name, 0);
        return v is int && (int)v != 0;
    }
    public static bool LightApps { get { return Light("AppsUseLightTheme"); } }
    public static Brush Text { get { return LightApps ? Brushes.Black : Brushes.White; } }
    public static Brush Soft { get { return Tone(LightApps ? 0x99 : 0xB0); } }
    public static Brush Tile { get { return Tone(LightApps ? 0x18 : 0x26); } }
    public static Brush Accent { get { var c = SystemParameters.WindowGlassColor; c.A = 255; return new SolidColorBrush(c); } }
    public static Brush OnAccent
    {
        get { var c = SystemParameters.WindowGlassColor; return c.R * 0.3 + c.G * 0.59 + c.B * 0.11 > 150 ? Brushes.Black : Brushes.White; }
    }
    static Brush Tone(int alpha)
    {
        byte v = LightApps ? (byte)0 : (byte)255;
        return new SolidColorBrush(Color.FromArgb((byte)alpha, v, v, v));
    }
    public static readonly FontFamily Icons = new FontFamily("Segoe Fluent Icons, Segoe MDL2 Assets");
}

static class Infrared
{
    static Guid id = new Guid("5d0c7a3b-6a0e-4f0b-9b57-3c1f6e8250a1");
    [DllImport("cfgmgr32", CharSet = CharSet.Unicode)] static extern int CM_Get_Device_Interface_List_SizeW(out int size, ref Guid g, string dev, int flags);
    [DllImport("cfgmgr32", CharSet = CharSet.Unicode)] static extern int CM_Get_Device_Interface_ListW(ref Guid g, string dev, char[] buffer, int size, int flags);
    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)] static extern SafeFileHandle CreateFileW(string name, uint access, int share, IntPtr sec, int create, int flags, IntPtr template);
    [DllImport("kernel32", SetLastError = true)] static extern bool DeviceIoControl(SafeFileHandle h, uint code, long[] input, int inSize, byte[] output, int outSize, out int done, IntPtr o);

    // times in microseconds: light, pause, light, ... ; period = length of one carrier wave
    public static void Send(IList<int> times, int period)
    {
        int size;
        CM_Get_Device_Interface_List_SizeW(out size, ref id, null, 0);
        var names = new char[Math.Max(1, size)];
        CM_Get_Device_Interface_ListW(ref id, null, names, names.Length, 0);
        string name = new string(names).Split('\0')[0];
        if (name == "")
            throw new IOException("No infrared transmitter");
        var chunk = new byte[24 + times.Count * 4]; // next chunk, repeats, bytes, data
        BitConverter.GetBytes((long)times.Count * 4).CopyTo(chunk, 16);
        for (int i = 0; i < times.Count; i++)
            BitConverter.GetBytes(i % 2 == 0 ? times[i] : -times[i]).CopyTo(chunk, 24 + i * 4);
        using (var h = CreateFileW(name, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero)) {
            int done;
            if (h.IsInvalid)
                throw new Win32Exception();
            const uint transmit = 0x0F60u << 16 | 2u << 14 | 5u << 2 | 1u;
            if (!DeviceIoControl(h, transmit, new long[] { 1, period, 0, 0 }, 32, chunk, chunk.Length, out done, IntPtr.Zero))
                throw new Win32Exception();
        }
    }
}

class Key
{
    public string Name, Code;
    // the well-known keys have many names in the recordings
    static readonly Dictionary<string, string> known = new Dictionary<string, string>();
    static Key()
    {
        foreach (var s in new[] { "power power pwr poweronoff onoff powertoggle togglepower powerbutton powerbtn standby on/off", "mute mute muting volmute volumemute",
            "source source input inputs tvinput inputselect sourceselect inputsource src",
            "volup volup vol+ volumeup volume+ volu", "voldown voldn vol- voldown volumedown volume- volumedn vold",
            "chup chnext ch+ chup channelup channel+ chanup programup prog+ p+ channelnext", "chdown chprev ch- chdown chdn channeldown channel- chandown programdown prog- p- channelprev",
            "up up arrowup cursorup navup uparrow dpadup", "down down arrowdown cursordown navdown downarrow dpaddown",
            "left left arrowleft cursorleft navleft leftarrow dpadleft", "right right arrowright cursorright navright rightarrow dpadright",
            "ok ok enter select center okenter enterok", "back back return", "home home smarthome smarthub" }) {
            var w = s.Split(' ');
            foreach (var n in w.Skip(1))
                known[n] = w[0];
        }
    }
    public string Id
    {
        get {
            string r, n = Name.ToLowerInvariant().Replace(" ", "").Replace(".", "");
            return known.TryGetValue(n, out r) ? r : null;
        }
    }
}

class Device
{
    public string Kind, Brand, Model;
    public List<Key> Keys = new List<Key>();
    public string Ac; // name of the table in ac.dat: full control instead of single buttons
    public Key First; // its signal to try
    public string Sub { get { return Ac != null ? "Full control" : Keys.Count + (Keys.Count == 1 ? " button" : " buttons"); } }
    public string Path { get { return Kind + "\\" + Brand + "\\" + Model; } }
    public string Title { get { return Brand + " " + Model; } }
    Dictionary<string, Key> pad;
    public Dictionary<string, Key> Pad // well-known keys, the first of each
    {
        get {
            if (pad == null) {
                pad = new Dictionary<string, Key>();
                foreach (var k in Keys)
                    if (k.Id != null && !pad.ContainsKey(k.Id))
                        pad[k.Id] = k;
            }
            return pad;
        }
    }
    // the key to try when looking for the right remote
    public Key Test
    {
        get {
            Key k;
            if (First != null)
                return First;
            if (Pad.TryGetValue("power", out k))
                return k;
            return Keys.FirstOrDefault(x => x.Name.StartsWith("power", StringComparison.OrdinalIgnoreCase))
                ?? Keys.FirstOrDefault(x => x.Name.StartsWith("off", StringComparison.OrdinalIgnoreCase))
                ?? Keys.FirstOrDefault(x => x.Name.StartsWith("on", StringComparison.OrdinalIgnoreCase));
        }
    }
}

static class Library
{
    public static readonly List<Device> All = new List<Device>();
    public static void Load()
    {
        string kind = "", brand = "";
        using (var f = File.OpenRead(Path.Combine(AppDomain.CurrentDomain.BaseDirectory, "remotes.dat")))
        using (var z = new GZipStream(f, CompressionMode.Decompress))
        using (var r = new StreamReader(z, Encoding.UTF8)) {
            for (string l = r.ReadLine(); l != null; l = r.ReadLine()) {
                string v = l.Substring(1);
                switch (l[0]) {
                case 'C': kind = v; break;
                case 'B': brand = v; break;
                case 'M': All.Add(new Device { Kind = kind, Brand = brand, Model = v }); break;
                case 'K':
                    int tab = v.IndexOf('\t');
                    All[All.Count - 1].Keys.Add(new Key { Name = v.Substring(0, tab), Code = v.Substring(tab + 1) });
                    break;
                }
            }
        }
    }
    public const string Air = "Air conditioners";
    public static void LoadAc()
    {
        if (!File.Exists(AcTable.File))
            return;
        var list = new List<Device>();
        foreach (var l in AcTable.Read("index")) {
            var w = l.Split('\t'); // name, brand, models, mode of the signal, signal
            list.Add(new Device { Kind = Air, Ac = w[0], Brand = w[1], Model = w[2], First = new Key { Name = w[3] + " 24\u00B0", Code = w[4] } });
        }
        All.InsertRange(Math.Max(0, All.FindIndex(d => d.Kind == Air)), list);
    }
    static bool toggle;
    public static void Send(string code, bool again)
    {
        if (!again)
            toggle = !toggle;
        var s = Signal.From(code, toggle);
        foreach (var part in s.Parts(450000)) {
            Infrared.Send(part.Key, s.Period);
            if (part.Value > 0)
                Thread.Sleep(part.Value / 1000);
        }
    }
}

class Remote : Window
{
    const string Settings = @"HKEY_CURRENT_USER\Software\UMI\Remote";
    const string Hint = "Point the top edge of the phone at the device";
    readonly TextBlock title = new TextBlock { FontSize = 18, FontWeight = FontWeights.SemiBold, VerticalAlignment = VerticalAlignment.Center, TextTrimming = TextTrimming.CharacterEllipsis };
    readonly TextBlock state = new TextBlock { FontSize = 13, Margin = new Thickness(4, 10, 4, 0), TextWrapping = TextWrapping.Wrap };
    readonly TextBlock back, star;
    readonly Grid page = new Grid { Focusable = true, FocusVisualStyle = null };
    readonly Stack<Action> pages = new Stack<Action>();
    readonly DispatcherTimer repeat = new DispatcherTimer();
    List<string> mine;
    Device shown;
    Border heldTile;
    string held;
    bool busy;

    static string[] Saved(string name) { return Registry.GetValue(Settings, name, null) as string[] ?? new string[0]; }

    // ---- sending
    async void Send(string code, bool again)
    {
        if (busy)
            return;
        busy = true;
        string error = await Task.Run(() => { try { Library.Send(code, again); return ""; } catch (Exception e) { return e.Message; } });
        state.Text = error == "" ? Hint : "Not sent: " + error;
        busy = false;
    }
    void Press(Border tile, string code, bool repeats)
    {
        Release();
        held = code;
        heldTile = tile;
        Paint(tile, true);
        if (shown != null)
            Registry.SetValue(Settings, "Last", shown.Path);
        Send(code, false);
        if (repeats) {
            repeat.Interval = TimeSpan.FromMilliseconds(450);
            repeat.Start();
        }
    }
    void Release()
    {
        repeat.Stop();
        held = null;
        if (heldTile != null)
            Paint(heldTile, false);
        heldTile = null;
    }
    static void Paint(Border tile, bool on)
    {
        tile.Background = on ? Theme.Accent : Theme.Tile;
        ((TextBlock)tile.Child).Foreground = on ? Theme.OnAccent : Theme.Text;
    }

    // ---- building blocks
    Border Tile(string text, bool icon, string name)
    {
        var t = new Border { Height = 54, CornerRadius = new CornerRadius(8), Margin = new Thickness(4), Background = Theme.Tile, Cursor = Cursors.Hand,
            Child = new TextBlock { Text = text, FontSize = icon ? 22 : 14, FontFamily = icon ? Theme.Icons : FontFamily, Foreground = Theme.Text, Margin = new Thickness(6, 0, 6, 0),
                TextAlignment = TextAlignment.Center, TextWrapping = TextWrapping.Wrap, TextTrimming = TextTrimming.CharacterEllipsis, MaxHeight = 40,
                HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center } };
        System.Windows.Automation.AutomationProperties.SetName(t.Child, name);
        return t;
    }
    // reacts to the finger coming down, repeats while held
    Border Hold(string text, bool icon, string name, Key key, bool repeats)
    {
        var t = Tile(text, icon, name);
        if (key == null) {
            t.Opacity = 0.3;
            return t;
        }
        Stylus.SetIsPressAndHoldEnabled(t, false);
        Stylus.SetIsTapFeedbackEnabled(t, false);
        // Windows sends a touch a second time as a mouse, but only when the finger is lifted; those carry a StylusDevice
        t.TouchDown += (s, e) => { e.Handled = true; if (t.CaptureTouch(e.TouchDevice)) Press(t, key.Code, repeats); };
        t.TouchUp += (s, e) => { e.Handled = true; t.ReleaseTouchCapture(e.TouchDevice); };
        t.LostTouchCapture += (s, e) => { if (heldTile == t) Release(); };
        t.MouseLeftButtonDown += (s, e) => { e.Handled = true; if (e.StylusDevice == null && t.CaptureMouse()) Press(t, key.Code, repeats); };
        t.MouseLeftButtonUp += (s, e) => t.ReleaseMouseCapture();
        t.LostMouseCapture += (s, e) => { if (heldTile == t) Release(); };
        return t;
    }
    // inside a Scroller: reacts to a tap, so that dragging sends nothing
    Border Tap(string text, Action action)
    {
        var t = Tile(text, false, text);
        t.Tag = (Action)(async () => { action(); Paint(t, true); await Task.Delay(180); Paint(t, false); });
        return t;
    }
    static UIElement List(IEnumerable<Row> rows) { return new RowList(rows); }
    static Row Next(string text, string sub, Action open) { return new Row { Title = text, Sub = sub, Icon = "\uE76C", Open = open }; }
    static string Count(int n, string what) { return n + " " + what + (n == 1 ? "" : "s"); }

    // ---- pages
    void Go(Action p) { pages.Push(p); p(); }
    void Back()
    {
        if (pages.Count > 1) {
            pages.Pop();
            pages.Peek()();
        }
    }
    void Show(string text, UIElement content, Device device)
    {
        Release();
        shown = device;
        title.Text = text;
        back.Visibility = pages.Count > 1 ? Visibility.Visible : Visibility.Collapsed;
        star.Visibility = device != null ? Visibility.Visible : Visibility.Collapsed;
        star.Text = device != null && mine.Contains(device.Path) ? "\uE735" : "\uE734";
        state.Text = Hint;
        page.Children.Clear();
        page.Children.Add(content);
        page.Focus(); // not the search box: that would open the keyboard
    }
    Row Open(Device d) { return Next(d.Title, d.Kind + ", " + d.Sub.ToLowerInvariant(), () => Go(() => Device(d))); }

    string words = "";
    void Home()
    {
        var all = new DockPanel();
        var box = new TextBox { Text = words, FontSize = 15, Padding = new Thickness(10, 9, 10, 9), Margin = new Thickness(4, 0, 4, 6), Background = Theme.Tile, Foreground = Theme.Text, CaretBrush = Theme.Text, BorderThickness = new Thickness(0) };
        System.Windows.Automation.AutomationProperties.SetName(box, "Search");
        var hint = new TextBlock { Text = "Search brand, model or kind", FontSize = 15, Foreground = Theme.Soft, Margin = new Thickness(17, 9, 0, 0), IsHitTestVisible = false };
        var top = new Grid();
        top.Children.Add(box);
        top.Children.Add(hint);
        DockPanel.SetDock(top, Dock.Top);
        all.Children.Add(top);
        var room = new Grid();
        all.Children.Add(room);
        Action fill = () => {
            words = box.Text;
            hint.Visibility = words == "" ? Visibility.Visible : Visibility.Collapsed;
            var w = words.Split(new[] { ' ' }, StringSplitOptions.RemoveEmptyEntries);
            IEnumerable<Row> rows;
            if (w.Length > 0)
                rows = Library.All.Where(d => w.All(x => d.Path.IndexOf(x, StringComparison.OrdinalIgnoreCase) >= 0)).Select(Open);
            else {
                string last = Registry.GetValue(Settings, "Last", "") as string;
                rows = mine.Concat(mine.Contains(last) ? new string[0] : new[] { last }).Select(p => Library.All.FirstOrDefault(d => d.Path == p)).Where(d => d != null)
                    .Select(d => { var r = Open(d); r.Sub = d.Kind; r.Icon = d.Path == last && !mine.Contains(last) ? "\uE81C" : "\uE735"; return r; })
                    .Concat(Library.All.GroupBy(d => d.Kind).Select(g => Next(g.Key, Count(g.Count(), "remote"), () => Go(() => Kind(g.Key)))));
            }
            room.Children.Clear();
            room.Children.Add(List(rows));
        };
        box.TextChanged += (s, e) => fill();
        fill();
        Show("Remote Control", all, null);
    }
    void Kind(string kind)
    {
        var d = Library.All.Where(x => x.Kind == kind).ToList();
        var brands = d.GroupBy(x => x.Brand, StringComparer.OrdinalIgnoreCase).OrderBy(g => g.Key == "No brand").ThenBy(g => g.Key, StringComparer.OrdinalIgnoreCase).ToList();
        if (brands.Count == 1) {
            Brand(kind, brands[0].Key);
            return;
        }
        Show(kind, List(new[] { Next("Find my remote", "Try the codes of all brands one by one", () => { var at = new[] { -1 }; Go(() => Find(kind, d, at)); }) }
            .Concat(brands.Select(g => Next(g.Key, Count(g.Count(), "remote"), () => Go(() => Brand(kind, g.Key)))))), null);
    }
    void Brand(string kind, string brand)
    {
        var d = Library.All.Where(x => x.Kind == kind && x.Brand.Equals(brand, StringComparison.OrdinalIgnoreCase)).ToList();
        var rows = d.Select(x => Next(x.Model, x.Sub, () => Go(() => Device(x))));
        if (d.Count > 1)
            rows = new[] { Next("Find my remote", "Try the codes one by one", () => { var at = new[] { -1 }; Go(() => Find(brand, d, at)); }) }.Concat(rows);
        Show(brand == "No brand" ? kind : brand, List(rows), null);
    }

    // at: the code in use, -1 before the first; kept outside so that it survives a look at a remote
    void Find(string name, List<Device> devices, int[] at)
    {
        var tries = devices.Where(d => d.Test != null).GroupBy(d => Signal.Data(d.Test.Code)).OrderByDescending(g => g.Any(d => d.Ac != null)).ThenByDescending(g => g.Count()).ToList();
        var p = new StackPanel { Margin = new Thickness(4) };
        var what = new TextBlock { FontSize = 15, Foreground = Theme.Text, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(4, 4, 4, 12), MinHeight = 66 };
        p.Children.Add(what);
        if (tries.Count == 0) {
            what.Text = "None of these remotes has a power button to try.";
            Show(name, p, null);
            return;
        }
        Border send = Tile("Send again", false, "Send again"), next = Tile("Send first code", false, "Next code"), prev = Tile("Previous", false, "Previous"),
            yes = Tile("The device reacted", false, "The device reacted");
        next.Height = 72;
        Action text = () => {
            int n = at[0];
            send.Opacity = yes.Opacity = n >= 0 ? 1 : 0.3;
            prev.Opacity = n > 0 ? 1 : 0.3;
            next.Opacity = n < tries.Count - 1 ? 1 : 0.3;
            ((TextBlock)next.Child).Text = n < 0 ? "Send first code" : "Next code";
            what.Text = n < 0 ? Count(tries.Count, "code") + " to try, the most common first. Go on until the device reacts."
                : "Code " + (n + 1) + " of " + tries.Count + ": " + tries[n].First().Test.Name + "\n" + tries[n].First().Title
                + (tries[n].Count() > 1 ? " and " + (tries[n].Count() - 1) + " more" : "");
        };
        // moves only when nothing is being sent, so that no code is skipped unseen
        Action<Border, int> step = (tile, by) => tile.MouseLeftButtonUp += (s, e) => {
            if (busy || at[0] + by < 0 || at[0] + by >= tries.Count)
                return;
            at[0] += by;
            text();
            Send(tries[at[0]].First().Test.Code, false);
        };
        step(send, 0);
        step(next, 1);
        step(prev, -1);
        yes.MouseLeftButtonUp += (s, e) => {
            if (at[0] < 0)
                return;
            var found = tries[at[0]].ToList();
            if (found.Count == 1)
                Go(() => Device(found[0]));
            else
                Go(() => Show("Matching remotes", List(found.OrderByDescending(d => d.Ac != null).ThenByDescending(d => d.Keys.Count).Select(Open)), null));
        };
        var two = new UniformGrid { Columns = 2 };
        two.Children.Add(prev);
        two.Children.Add(send);
        p.Children.Add(next);
        p.Children.Add(two);
        p.Children.Add(yes);
        text();
        Show(name, p, null);
    }

    // ---- air conditioners: every press sends the complete setting, as their own remotes do
    string next; // only the newest setting matters
    async void SendLatest(string code)
    {
        next = code;
        if (busy)
            return;
        while (next != null) {
            busy = true;
            string now = next;
            next = null;
            string error = await Task.Run(() => { try { Library.Send(now, false); return ""; } catch (Exception e) { return e.Message; } });
            state.Text = error == "" ? Hint : "Not sent: " + error;
            busy = false;
        }
    }
    void AirConditioner(Device d)
    {
        AcState ac;
        try { ac = new AcState(d); }
        catch (Exception e) {
            Show(d.Brand, new TextBlock { Text = "This table could not be read: " + e.Message, TextWrapping = TextWrapping.Wrap, Foreground = Theme.Text }, d);
            return;
        }
        string store = "AC " + d.Ac;
        ac.Restore(Registry.GetValue(Settings, store, "") as string);
        var all = new DockPanel();
        var degrees = new TextBlock { FontSize = 52, FontWeight = FontWeights.Light, Foreground = Theme.Text, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
        var less = Tile("\u2212", false, "Colder");
        var more = Tile("+", false, "Warmer");
        ((TextBlock)less.Child).FontSize = ((TextBlock)more.Child).FontSize = 26;
        less.Height = more.Height = 84;
        var top = new UniformGrid { Columns = 3 };
        top.Children.Add(less);
        top.Children.Add(degrees);
        top.Children.Add(more);
        var power = Tile("\uE7E8", true, "On or off");
        DockPanel.SetDock(top, Dock.Top);
        DockPanel.SetDock(power, Dock.Top);
        all.Children.Add(top);
        all.Children.Add(power);
        var room = new Grid();
        all.Children.Add(room);
        Action paint = null;
        Action build = () => {
            var list = new StackPanel();
            var marks = new List<Action>();
            Action<string, List<string>, Func<string>, Action<string>> part = (name, choices, now, set) => {
                if (choices.Count < 2)
                    return;
                list.Children.Add(new TextBlock { Text = name, FontSize = 13, Foreground = Theme.Soft, Margin = new Thickness(6, 10, 0, 2) });
                var grid = new UniformGrid { Columns = 3 };
                foreach (var c in choices) {
                    string choice = c;
                    var t = Tile(c, false, name + ": " + c);
                    t.Height = 48;
                    t.Tag = (Action)(() => set(choice));
                    marks.Add(() => Paint(t, now() == choice));
                    grid.Children.Add(t);
                }
                list.Children.Add(grid);
            };
            Action changed = () => {
                Registry.SetValue(Settings, store, ac.Text);
                Registry.SetValue(Settings, "Last", d.Path);
                paint();
                if (ac.On)
                    SendLatest(ac.Code);
            };
            part("Mode", ac.Modes, () => ac.Mode, m => { ac.Set(m, ac.Fan, ac.Swing); changed(); });
            part("Fan", ac.Fans, () => ac.Fan, f => { ac.Set(ac.Mode, f, ac.Swing); changed(); });
            part("Swing", ac.Swings, () => ac.Swing, w => { ac.Set(ac.Mode, ac.Fan, w); changed(); });
            string built = ac.Mode + ac.Fan;
            paint = () => {
                if (built != ac.Mode + ac.Fan && (string.Join("|", ac.Fans) + string.Join("|", ac.Swings)) != (string)room.Tag) {
                    ((Action)all.Tag)(); // other fan speeds in this mode
                    return;
                }
                foreach (var m in marks)
                    m();
                degrees.Text = ac.HasTemp ? ac.Temp.ToString("0.#") + "\u00B0" : "\u2013";
                less.Opacity = ac.Step(-1) == ac.Temp ? 0.3 : 1;
                more.Opacity = ac.Step(1) == ac.Temp ? 0.3 : 1;
                degrees.Opacity = ac.On ? 1 : 0.5;
                Paint(power, ac.On);
            };
            room.Tag = string.Join("|", ac.Fans) + string.Join("|", ac.Swings);
            room.Children.Clear();
            room.Children.Add(new Scroller(list));
            paint();
        };
        all.Tag = build;
        Action<int> warmer = by => {
            double to = ac.Step(by);
            if (to == ac.Temp)
                return;
            ac.Temp = to;
            Registry.SetValue(Settings, store, ac.Text);
            paint();
            if (ac.On)
                SendLatest(ac.Code);
            else
                state.Text = "Switch it on first";
        };
        less.MouseLeftButtonUp += (s, e) => warmer(-1);
        more.MouseLeftButtonUp += (s, e) => warmer(1);
        power.MouseLeftButtonUp += (s, e) => {
            ac.On = !ac.On;
            Registry.SetValue(Settings, store, ac.Text);
            Registry.SetValue(Settings, "Last", d.Path);
            paint();
            SendLatest(ac.On ? ac.OnCode : ac.OffCode);
        };
        build();
        Show(d.Title, all, d);
    }

    void Device(Device d)
    {
        if (d.Ac != null) {
            AirConditioner(d);
            return;
        }
        var all = new DockPanel();
        var pad = new UniformGrid { Columns = 3 };
        var used = new HashSet<Key>();
        Action<string[]> line = ids => {
            if (!ids.Any(i => d.Pad.ContainsKey(i.Split('|')[0])))
                return;
            foreach (var i in ids) {
                var w = i.Split('|'); // key, text, icon?, name, repeats?
                Key k;
                if (d.Pad.TryGetValue(w[0], out k))
                    used.Add(k);
                pad.Children.Add(Hold(w[1], w[2] == "i", w[3], k, w[4] == "r"));
            }
        };
        line(new[] { "power|\uE7E8|i|Power|", "mute|\uE74F|i|Mute|", "source|\uE8AB|i|Source|" });
        line(new[] { "volup|Vol +|t|Volume up|r", "up|\uE70E|i|Up|r", "chup|Ch +|t|Channel up|r" });
        line(new[] { "left|\uE76B|i|Left|r", "ok|OK|t|OK|", "right|\uE76C|i|Right|r" });
        line(new[] { "voldown|Vol \u2212|t|Volume down|r", "down|\uE70D|i|Down|r", "chdown|Ch \u2212|t|Channel down|r" });
        DockPanel.SetDock(pad, Dock.Top);
        all.Children.Add(pad);
        var more = new UniformGrid { Columns = 3, VerticalAlignment = VerticalAlignment.Top };
        foreach (var k in d.Keys.Where(k => !used.Contains(k))) {
            var key = k;
            more.Children.Add(Tap(char.ToUpperInvariant(k.Name[0]) + k.Name.Substring(1), () => {
                Registry.SetValue(Settings, "Last", d.Path);
                Send(key.Code, false);
            }));
        }
        all.Children.Add(new Scroller(more));
        Show(d.Title, all, d);
    }

    TextBlock Button(string icon, string name, Dock side, Action action)
    {
        var t = new TextBlock { Text = icon, FontFamily = Theme.Icons, FontSize = 16, Foreground = Theme.Text, Padding = new Thickness(12, 9, 12, 9), Background = Brushes.Transparent, VerticalAlignment = VerticalAlignment.Center };
        WindowChrome.SetIsHitTestVisibleInChrome(t, true);
        System.Windows.Automation.AutomationProperties.SetName(t, name);
        t.MouseLeftButtonUp += (s, e) => action();
        DockPanel.SetDock(t, side);
        return t;
    }

    public Remote()
    {
        Title = "Remote Control";
        Width = 400;
        Height = Math.Min(720, SystemParameters.WorkArea.Height - 16);
        ResizeMode = ResizeMode.CanMinimize;
        WindowStartupLocation = WindowStartupLocation.CenterScreen;
        FontFamily = new FontFamily("Segoe UI Variable Text, Segoe UI");
        Background = Brushes.Transparent;
        state.Foreground = Theme.Soft;
        title.Foreground = Theme.Text;
        mine = Saved("Mine").ToList();
        WindowChrome.SetWindowChrome(this, new WindowChrome { GlassFrameThickness = new Thickness(0), CaptionHeight = 48, ResizeBorderThickness = new Thickness(0) });

        var body = new DockPanel { Margin = new Thickness(12, 8, 12, 12) };
        var top = new DockPanel { Margin = new Thickness(0, 0, 0, 8), MinHeight = 38 };
        var close = Button("\uE8BB", "Close", Dock.Right, Close);
        close.FontSize = 12;
        back = Button("\uE72B", "Back", Dock.Left, Back);
        star = Button("\uE734", "Keep on the first page", Dock.Right, () => {
            if (!mine.Remove(shown.Path))
                mine.Add(shown.Path);
            star.Text = mine.Contains(shown.Path) ? "\uE735" : "\uE734";
            Registry.SetValue(Settings, "Mine", mine.ToArray(), RegistryValueKind.MultiString);
        });
        title.Margin = new Thickness(6, 0, 6, 0);
        top.Children.Add(close);
        top.Children.Add(star);
        top.Children.Add(back);
        top.Children.Add(title);
        DockPanel.SetDock(top, Dock.Top);
        DockPanel.SetDock(state, Dock.Bottom);
        body.Children.Add(top);
        body.Children.Add(state);
        body.Children.Add(page);
        Content = body;

        repeat.Tick += (s, e) => {
            repeat.Interval = TimeSpan.FromMilliseconds(120);
            if (held != null)
                Send(held, true);
        };
        Go(Home);
        SourceInitialized += (s, e) => {
            var source = (HwndSource)PresentationSource.FromVisual(this);
            source.CompositionTarget.BackgroundColor = Colors.Transparent;
            Native.Set(source.Handle, 20, Theme.LightApps ? 0 : 1);
            Native.Set(source.Handle, 33, 2);
            Native.Blur(source.Handle, Theme.LightApps ? 0x99F3F3F3 : 0x99202020);
        };
    }
}

static class Program
{
    [STAThread]
    static int Main(string[] args)
    {
        try {
            // touch through Windows' pointer messages: with WPF's older way every third frame came late while scrolling
            AppContext.SetSwitch("Switch.System.Windows.Input.Stylus.EnablePointerSupport", true);
            Library.Load();
            Library.LoadAc();
            if (args.Length == 2) {
                var d = Library.All.First(x => x.Path.Equals(args[0], StringComparison.OrdinalIgnoreCase));
                if (d.Ac != null) { // "off" or for example "cool/auto/24"
                    Library.Send(new AcState(d).Line(args[1]), false);
                    return 0;
                }
                Library.Send(d.Keys.First(k => k.Name.Equals(args[1], StringComparison.OrdinalIgnoreCase)).Code, false);
                return 0;
            }
        } catch (Exception e) {
            if (args.Length != 2)
                MessageBox.Show("The list of remotes (remotes.dat) could not be read: " + e.Message, "Remote Control");
            return 1;
        }
        new Application().Run(new Remote());
        return 0;
    }
}
