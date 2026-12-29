// Small call window for Windows on phones: accept, decline, end, mute, loudspeaker, hold, keypad.
// Calls go through the official Windows.ApplicationModel.Calls functions, mute and loudspeaker through umi-audio. Waits hidden until there is a call.
using System; using System.Collections.Generic; using System.IO; using System.Linq; using System.Runtime.InteropServices; using System.Threading; using System.Threading.Tasks;
using System.Windows; using System.Windows.Controls; using System.Windows.Input; using System.Windows.Media; using System.Windows.Media.Imaging; using System.Windows.Threading;
using Windows.ApplicationModel.Calls;

static class Wait
{   // lets "await" work on Windows' own operations
    public static System.Runtime.CompilerServices.TaskAwaiter<T> GetAwaiter<T>(this Windows.Foundation.IAsyncOperation<T> o)
    {
        var t = new TaskCompletionSource<T>();
        o.Completed = delegate(Windows.Foundation.IAsyncOperation<T> a, Windows.Foundation.AsyncStatus s) { try { t.TrySetResult(a.GetResults()); } catch (Exception e) { t.TrySetException(e); } };
        return t.Task.GetAwaiter();
    }
}

// Mute and loudspeaker of the running call are done by the phone's sound driver (umi-audio).
static class SoundDriver
{
    const int Mute = 1, Loudspeaker = 2;
    static readonly Guid props = new Guid("8e3b7c52-4a1d-4f0b-9c86-6d2f51a07e11"), topology = new Guid("dda54a40-1e4c-11d1-a050-405705c10000");
    static string path;
    [StructLayout(LayoutKind.Sequential)] struct Prop { public Guid set; public int id, flags; }
    [DllImport("cfgmgr32.dll", CharSet = CharSet.Unicode)] static extern int CM_Get_Device_Interface_List_SizeW(out int len, ref Guid g, string id, int flags);
    [DllImport("cfgmgr32.dll", CharSet = CharSet.Unicode)] static extern int CM_Get_Device_Interface_ListW(ref Guid g, string id, char[] buf, int len, int flags);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern Microsoft.Win32.SafeHandles.SafeFileHandle CreateFileW(string n, uint access, int share, IntPtr sec, int disp, int flags, IntPtr t);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool DeviceIoControl(Microsoft.Win32.SafeHandles.SafeFileHandle h, int code, ref Prop i, int il, ref int o, int ol, out int got, IntPtr ov);

    static int Ask(string p, int id, bool set, ref int value) // 0 or the Windows error
    {
        using (var h = CreateFileW(p, 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero))
        {
            if (h.IsInvalid) return Marshal.GetLastWin32Error();
            var q = new Prop { set = props, id = id, flags = set ? 2 : 1 }; int got;
            return DeviceIoControl(h, 0x2F0003, ref q, Marshal.SizeOf(typeof(Prop)), ref value, 4, out got, IntPtr.Zero) ? 0 : Marshal.GetLastWin32Error();
        }
    }
    public static int LastError;
    static bool Do(int id, bool set, ref int value)
    {
        if (path == null)
        {
            var g = topology; int len; CM_Get_Device_Interface_List_SizeW(out len, ref g, null, 0); var buf = new char[len + 1]; CM_Get_Device_Interface_ListW(ref g, null, buf, len, 0);
            foreach (var p in new string(buf).Split(new[] { '\0' }, StringSplitOptions.RemoveEmptyEntries)) { int v = 0; LastError = Ask(p, 3, false, ref v); if (LastError == 0) { path = p; break; } }
            if (path == null) return false;
        }
        LastError = Ask(path, id, set, ref value); if (LastError != 0) path = null; return LastError == 0;
    }
    public static bool Muted { get { int v = 0; return Do(Mute, false, ref v) && v != 0; } }
    public static bool Loud { get { int v = 0; return Do(Loudspeaker, false, ref v) && v != 0; } }
    public static bool SetMuted(bool on) { int v = on ? 1 : 0; return Do(Mute, true, ref v); }
    public static bool SetLoud(bool on) { int v = on ? 1 : 0; return Do(Loudspeaker, true, ref v); }
}

// Black, touch-proof screen while the phone is at the ear. The display itself stays on: switching it off would put Windows into standby.
class EarScreen
{
    [DllImport("kernel32.dll")] static extern uint SetThreadExecutionState(uint f);
    readonly Action<string> log; readonly Dispatcher ui; readonly Window black; Windows.Devices.Sensors.ProximitySensor sensor;
    bool wanted, listening, searching, near, lifted; int taps; DateTime firstTap;
    public int Readings;
    public EarScreen(Dispatcher d, Action<string> l)
    {
        ui = d; log = l;
        black = new Window { Title = "Phone at the ear", WindowStyle = WindowStyle.None, ResizeMode = ResizeMode.NoResize, Background = Brushes.Black, Topmost = true, ShowInTaskbar = false, ShowActivated = false, Cursor = Cursors.None };
        black.Closing += delegate(object s, System.ComponentModel.CancelEventArgs e) { e.Cancel = true; };
        // way out if the sensor ever gets stuck: four quick taps
        black.PreviewMouseDown += delegate { if ((DateTime.Now - firstTap).TotalSeconds > 1.5) { taps = 0; firstTap = DateTime.Now; } if (++taps >= 4) { taps = 0; lifted = true; log("black screen tapped away"); Show(); } };
    }
    // keeps Windows from going to standby during a call
    public static void KeepAwake(bool on) { SetThreadExecutionState(on ? 0x80000003u : 0x80000000u); }
    public async void Want(bool on)
    {
        if (on == wanted && (!on || listening || searching)) return; wanted = on;
        try
        {
            if (on && sensor == null && !searching)
            {
                searching = true;
                var all = await Windows.Devices.Enumeration.DeviceInformation.FindAllAsync(Windows.Devices.Sensors.ProximitySensor.GetDeviceSelector());
                if (all.Count > 0) sensor = Windows.Devices.Sensors.ProximitySensor.FromId(all[0].Id);
                if (sensor == null) { log("no proximity sensor"); return; }
            }
            searching = false;
            if (sensor == null) return;
            if (wanted && !listening) { sensor.ReadingChanged += Reading; listening = true; log("proximity on"); }
            if (!wanted && listening) { sensor.ReadingChanged -= Reading; listening = false; near = lifted = false; log("proximity off"); }
        }
        catch (Exception e) { searching = false; log("proximity failed 0x" + e.HResult.ToString("x8")); }
        Show();
    }
    void Reading(Windows.Devices.Sensors.ProximitySensor s, Windows.Devices.Sensors.ProximitySensorReadingChangedEventArgs a)
    {
        bool d = a.Reading.IsDetected; uint? mm = a.Reading.DistanceInMillimeters;
        ui.BeginInvoke((Action)(() => { Readings++; bool n = d && (mm == null || mm < 40); if (n != near) { log((n ? "near" : "far") + " (" + mm + " mm)"); lifted = false; } near = n; Show(); }));
    }
    void Show()
    {
        bool on = wanted && listening && near && !lifted;
        if (on == black.IsVisible) return;
        if (on) { black.Left = black.Top = 0; black.Width = SystemParameters.PrimaryScreenWidth; black.Height = SystemParameters.PrimaryScreenHeight; black.Show(); black.Topmost = false; black.Topmost = true; } else black.Hide();
        log(on ? "screen black" : "screen back");
    }
}

class CallWindow : Window
{
    static string logPath = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "CallWindow.log");
    // never writes names or numbers
    static void Log(string s) { try { if (File.Exists(logPath) && new FileInfo(logPath).Length > 200000) File.Delete(logPath); File.AppendAllText(logPath, DateTime.Now.ToString("HH:mm:ss.fff ") + s + "\r\n"); } catch { } }

    readonly Dictionary<Guid, PhoneLine> lines = new Dictionary<Guid, PhoneLine>();
    PhoneLineWatcher watcher; PhoneCall call; string callId; DateTime? talkingSince; bool busy, again, demo; string lastState = "";
    readonly TextBlock who = Text(26, "#FFFFFF"), state = Text(15, "#B8BCC4"), error = Text(13, "#FFB4AB");
    readonly StackPanel buttons = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Center };
    readonly Grid pad = new Grid { Visibility = Visibility.Collapsed, Margin = new Thickness(0, 14, 0, 0) };
    readonly Button accept, decline, mute, hold, keys, loud, end;
    readonly DispatcherTimer timer = new DispatcherTimer(); readonly EarScreen ear; bool awake;

    static Brush B(string c) { return (Brush)new BrushConverter().ConvertFromString(c); }
    static TextBlock Text(double size, string color) { return new TextBlock { FontSize = size, Foreground = B(color), TextAlignment = TextAlignment.Center, TextTrimming = TextTrimming.CharacterEllipsis, TextWrapping = TextWrapping.Wrap, MaxHeight = size * 3 }; }

    Button Make(string glyph, string label, string color, Func<Task> action)
    {
        var g = new TextBlock { Text = glyph, FontSize = 24, Foreground = B("#FFFFFF"), HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
        if (label != null) g.FontFamily = new FontFamily("Segoe Fluent Icons, Segoe MDL2 Assets");
        var face = new Border { Width = 60, Height = 60, CornerRadius = new CornerRadius(30), Background = B(color), Child = g };
        var stack = new StackPanel(); stack.Children.Add(face);
        if (label != null) stack.Children.Add(new TextBlock { Text = label, FontSize = 12, Foreground = B("#D5D8DE"), HorizontalAlignment = HorizontalAlignment.Center, Margin = new Thickness(0, 6, 0, 0) });
        var t = new ControlTemplate(typeof(Button)); t.VisualTree = new FrameworkElementFactory(typeof(ContentPresenter));
        var b = new Button { Content = stack, Template = t, Margin = new Thickness(6, 0, 6, 0), Width = 66, Cursor = Cursors.Hand, Tag = face, Focusable = true };
        System.Windows.Automation.AutomationProperties.SetName(b, label ?? glyph);
        b.Click += async delegate { b.Opacity = 0.5; error.Text = ""; try { await action(); } catch (Exception e) { Fail(label ?? "keypad", e); } b.Opacity = 1; Refresh(); };
        return b;
    }
    void Fail(string what, Exception e) { Log(what + " failed 0x" + e.HResult.ToString("x8") + " " + e.GetType().Name); error.Text = what + " did not work (0x" + e.HResult.ToString("x8") + ")"; }
    async Task Do(string what, Func<Windows.Foundation.IAsyncOperation<PhoneCallOperationStatus>> f)
    {
        if (call == null) return; var r = await f(); Log(what + " -> " + r);
        if (r != PhoneCallOperationStatus.Succeeded) error.Text = what + " did not work (" + r + ")";
    }

    void Driver(string what, bool ok) { Log(what + (ok ? " -> driver ok" : " -> driver error " + SoundDriver.LastError)); if (!ok) error.Text = what + " did not work (" + SoundDriver.LastError + ")"; }

    CallWindow(bool demoMode)
    {
        demo = demoMode; ear = new EarScreen(Dispatcher, Log); Title = "Phone call"; Width = 372; SizeToContent = SizeToContent.Height; WindowStyle = WindowStyle.None; AllowsTransparency = true; Background = Brushes.Transparent;
        Topmost = true; ResizeMode = ResizeMode.NoResize; ShowActivated = false;
        accept = Make("\uE717", "Accept", "#1E8E4E", () => Do("Accept", () => call.AcceptIncomingAsync()));
        decline = Make("\uE778", "Decline", "#C8372D", () => Do("Decline", () => call.RejectIncomingAsync()));
        mute = Make("\uE74F", "Mute", "#3A3F4A", () => { bool on = !SoundDriver.Muted; Driver(on ? "Mute" : "Unmute", SoundDriver.SetMuted(on)); return Task.FromResult(0); });
        loud = Make("\uE767", "Speaker", "#3A3F4A", () => { bool on = !SoundDriver.Loud; Driver(on ? "Speaker" : "Earpiece", SoundDriver.SetLoud(on)); return Task.FromResult(0); });
        hold = Make("\uE769", "Hold", "#3A3F4A", () => call != null && call.Status == PhoneCallStatus.Held ? Do("Resume", () => call.ResumeFromHoldAsync()) : Do("Hold", () => call.HoldAsync()));
        keys = Make("\uE75F", "Keypad", "#3A3F4A", () => { pad.Visibility = pad.Visibility == Visibility.Visible ? Visibility.Collapsed : Visibility.Visible; return Task.FromResult(0); });
        end = Make("\uE778", "End call", "#C8372D", () => Do("End call", () => call.EndAsync()));
        foreach (var b in new[] { accept, mute, keys, loud, hold, decline }) buttons.Children.Add(b);
        for (int i = 0; i < 3; i++) pad.ColumnDefinitions.Add(new ColumnDefinition());
        string order = "123456789*0#";
        for (int i = 0; i < 12; i++)
        {
            if (i % 3 == 0) pad.RowDefinitions.Add(new RowDefinition());
            char ch = order[i]; var k = ch == '*' ? DtmfKey.Star : ch == '#' ? DtmfKey.Pound : (DtmfKey)(ch - '0');
            var b = Make(ch.ToString(), null, "#2C3039", () => Do("Tone", () => call.SendDtmfKeyAsync(k, DtmfToneAudioPlayback.Play)));
            b.Margin = new Thickness(0, 5, 0, 5); Grid.SetRow(b, i / 3); Grid.SetColumn(b, i % 3); pad.Children.Add(b);
        }
        var all = new StackPanel(); state.Margin = new Thickness(0, 4, 0, 16);
        end.Margin = new Thickness(0, 14, 0, 0); foreach (UIElement e in new UIElement[] { who, state, buttons, pad, end, error }) all.Children.Add(e);
        Content = new Border { CornerRadius = new CornerRadius(20), Background = B("#F21B1E25"), BorderBrush = B("#40FFFFFF"), BorderThickness = new Thickness(1), Padding = new Thickness(12, 20, 12, 18), Child = all };
        MouseLeftButtonDown += delegate(object s, MouseButtonEventArgs e) { if (e.ButtonState == MouseButtonState.Pressed) try { DragMove(); } catch { } };
        SizeChanged += delegate { Place(); };
        Closing += delegate(object s, System.ComponentModel.CancelEventArgs e) { if (!demo) { e.Cancel = true; Hide(); } };
        timer.Tick += delegate { Refresh(); };
    }
    void Place() { var a = SystemParameters.WorkArea; Left = a.Left + (a.Width - ActualWidth) / 2; Top = a.Bottom - ActualHeight - 16; }

    async Task Start()
    {
        PhoneCallManager.CallStateChanged += delegate { Dispatcher.BeginInvoke((Action)Refresh); };
        var store = await PhoneCallManager.RequestStoreAsync(); watcher = store.RequestLineWatcher();
        watcher.LineAdded += delegate(PhoneLineWatcher w, PhoneLineWatcherEventArgs a) { Dispatcher.BeginInvoke((Action)(() => AddLine(a.LineId))); };
        watcher.LineRemoved += delegate(PhoneLineWatcher w, PhoneLineWatcherEventArgs a) { Dispatcher.BeginInvoke((Action)(() => lines.Remove(a.LineId))); };
        watcher.Start(); Log("started"); timer.Interval = TimeSpan.FromSeconds(2); timer.Start();
    }
    async void AddLine(Guid id) { try { lines[id] = await PhoneLine.FromIdAsync(id); Log("line added, " + lines.Count + " known"); Refresh(); } catch (Exception e) { Fail("Phone line", e); } }

    async void Refresh()
    {
        if (demo) return; if (busy) { again = true; return; } busy = true;
        try
        {
            bool active = PhoneCallManager.IsCallActive, incoming = PhoneCallManager.IsCallIncoming; PhoneCall found = null; string info = "";
            if (active || incoming || call != null)
                foreach (var l in lines.Values.ToArray())
                {
                    var r = await l.GetAllActivePhoneCallsAsync(); info += " " + r.OperationStatus + "/" + r.AllActivePhoneCalls.Count;
                    foreach (var c in r.AllActivePhoneCalls)
                        if (c.Status != PhoneCallStatus.Ended && c.Status != PhoneCallStatus.Lost && (found == null || c.Status == PhoneCallStatus.Incoming)) found = c;
                }
            string now = "active " + active + " incoming " + incoming + " calls" + info + " status " + (found == null ? "-" : found.Status.ToString());
            if (now != lastState) { Log(now); lastState = now; }
            bool talking = active || (found != null && (found.Status == PhoneCallStatus.Dialing || found.Status == PhoneCallStatus.Talking || found.Status == PhoneCallStatus.Held));
            if (talking != awake) { awake = talking; EarScreen.KeepAwake(awake); }
            ear.Want(talking && !SoundDriver.Loud);
            if (found == null && !active && !incoming) { call = null; callId = null; talkingSince = null; pad.Visibility = Visibility.Collapsed; error.Text = ""; if (IsVisible) Hide(); timer.Interval = TimeSpan.FromSeconds(2); }
            else
            {
                if (found != null && found.CallId != callId)
                {
                    callId = found.CallId; talkingSince = null; who.Text = "Unknown number";
                    try { var i = await found.GetPhoneCallInfoAsync(); if (i != null) { who.Text = !string.IsNullOrEmpty(i.DisplayName) ? i.DisplayName : !string.IsNullOrEmpty(i.PhoneNumber) ? i.PhoneNumber : "Unknown number"; } } catch (Exception e) { Log("info failed 0x" + e.HResult.ToString("x8")); }
                }
                call = found; if (found == null) { who.Text = "Phone call"; error.Text = "Windows does not give access to this call."; }
                Draw(found == null ? (incoming ? PhoneCallStatus.Incoming : PhoneCallStatus.Talking) : found.Status, SoundDriver.Muted);
                timer.Interval = TimeSpan.FromMilliseconds(500); if (!IsVisible) { Show(); Place(); Log("window shown"); }
            }
        }
        catch (Exception e) { Fail("Reading the call", e); }
        busy = false; if (again) { again = false; Refresh(); }
    }
    void Draw(PhoneCallStatus s, bool muted)
    {
        bool inc = s == PhoneCallStatus.Incoming; if (s == PhoneCallStatus.Talking && talkingSince == null) talkingSince = DateTime.Now;
        accept.Visibility = decline.Visibility = inc ? Visibility.Visible : Visibility.Collapsed;
        mute.Visibility = hold.Visibility = keys.Visibility = loud.Visibility = end.Visibility = inc ? Visibility.Collapsed : Visibility.Visible;
        string time = talkingSince == null ? "" : (DateTime.Now - talkingSince.Value).ToString(@"mm\:ss");
        state.Text = inc ? "Incoming call" : s == PhoneCallStatus.Dialing ? "Calling..." : s == PhoneCallStatus.Held ? "On hold  " + time : (muted ? "Muted  " : "") + time;
        ((Border)mute.Tag).Background = B(muted ? "#4C7DF0" : "#3A3F4A"); ((Border)loud.Tag).Background = B(!demo && SoundDriver.Loud ? "#4C7DF0" : "#3A3F4A"); ((Border)hold.Tag).Background = B(s == PhoneCallStatus.Held ? "#4C7DF0" : "#3A3F4A");
    }
    void Shot(string file)
    {
        UpdateLayout(); var v = (FrameworkElement)Content; var r = new RenderTargetBitmap((int)(v.ActualWidth * 2), (int)(v.ActualHeight * 2), 192, 192, PixelFormats.Pbgra32); r.Render(v);
        var p = new PngBitmapEncoder(); p.Frames.Add(BitmapFrame.Create(r)); using (var f = File.Create(file)) p.Save(f);
    }

    [STAThread] static void Main(string[] args)
    {
        var app = new Application { ShutdownMode = ShutdownMode.OnExplicitShutdown };
        app.DispatcherUnhandledException += delegate(object s, DispatcherUnhandledExceptionEventArgs e) { Log("unexpected " + e.Exception.GetType().Name + " 0x" + e.Exception.HResult.ToString("x8")); e.Handled = true; };
        if (args.Length == 2 && args[0] == "--shot")
        {   // pictures of the window without a call, for checking the layout
            var d = new CallWindow(true); d.who.Text = "+00 000 0000 000"; d.Draw(PhoneCallStatus.Incoming, false); d.Show(); d.Shot(args[1] + "-1.png");
            d.talkingSince = DateTime.Now.AddSeconds(-83); d.Draw(PhoneCallStatus.Talking, true); d.pad.Visibility = Visibility.Visible; d.Shot(args[1] + "-2.png"); app.Shutdown(); return;
        }
        if (args.Length == 1 && args[0] == "--sensor")
        {   // without a call: does the sensor answer?
            var es = new EarScreen(app.Dispatcher, s => Log("test: " + s)); var stop = new DispatcherTimer { Interval = TimeSpan.FromSeconds(12) };
            stop.Tick += delegate { es.Want(false); Log("test: " + es.Readings + " readings"); app.Shutdown(); }; app.Startup += delegate { es.Want(true); stop.Start(); }; app.Run(); return;
        }
        bool first; using (var m = new Mutex(true, "Local\\CallWindow", out first))
        {
            if (!first) return; var w = new CallWindow(false);
            app.Startup += async delegate { try { await w.Start(); } catch (Exception e) { Log("start failed 0x" + e.HResult.ToString("x8") + " " + e.Message); } }; app.Run();
        }
    }
}
