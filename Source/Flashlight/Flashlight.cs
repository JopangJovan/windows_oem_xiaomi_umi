// SPDX-License-Identifier: BSD-2-Clause-Patent
// Flashlight for the Mi 10: switches the Windows lamp (Windows.Devices.Lights.Lamp).
// A tap on the taskbar icon turns the light on or off. The panel (Start menu, or right click on the icon) adds the
// brightness; it uses Windows' own acrylic blur and accent color. "/tray" starts with the icon only.
using System;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Shell;
using Microsoft.Win32;
using Windows.Devices.Lights;
using Windows.Foundation;
using D = System.Drawing;
using F = System.Windows.Forms;

static class Native
{
    [DllImport("dwmapi")] public static extern int DwmSetWindowAttribute(IntPtr h, int what, ref int value, int size);
    [DllImport("user32")] public static extern bool AllowSetForegroundWindow(int process);
    [DllImport("user32")] public static extern bool DestroyIcon(IntPtr icon);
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

// A wide bar that follows the finger from anywhere on it. Keyboard and screen readers work as with any slider.
class Bar : Slider
{
    int? finger;

    public Bar()
    {
        Height = 48;
        Focusable = true;
        FocusVisualStyle = null;
        Template = null;
        Stylus.SetIsPressAndHoldEnabled(this, false);
        Stylus.SetIsFlicksEnabled(this, false);
        Stylus.SetIsTapFeedbackEnabled(this, false);
        ValueChanged += (s, e) => InvalidateVisual();
    }

    void Follow(System.Windows.Point p)
    {
        double part = Math.Max(0, Math.Min(1, p.X / Math.Max(1, ActualWidth)));
        Value = Minimum + (Maximum - Minimum) * part;
    }

    protected override void OnPreviewTouchDown(TouchEventArgs e)
    {
        if (finger == null && CaptureTouch(e.TouchDevice)) {
            finger = e.TouchDevice.Id;
            Follow(e.GetTouchPoint(this).Position);
        }
        e.Handled = true;
    }
    protected override void OnPreviewTouchMove(TouchEventArgs e)
    {
        if (finger == e.TouchDevice.Id)
            Follow(e.GetTouchPoint(this).Position);
        e.Handled = true;
    }
    protected override void OnPreviewTouchUp(TouchEventArgs e)
    {
        if (finger == e.TouchDevice.Id)
            ReleaseTouchCapture(e.TouchDevice);
        e.Handled = true;
    }
    protected override void OnLostTouchCapture(TouchEventArgs e) { finger = null; base.OnLostTouchCapture(e); }

    protected override void OnPreviewMouseLeftButtonDown(MouseButtonEventArgs e)
    {
        Focus();
        if (CaptureMouse())
            Follow(e.GetPosition(this));
        e.Handled = true;
    }
    protected override void OnMouseMove(MouseEventArgs e) { if (IsMouseCaptured) Follow(e.GetPosition(this)); }
    protected override void OnPreviewMouseLeftButtonUp(MouseButtonEventArgs e) { ReleaseMouseCapture(); e.Handled = true; }

    protected override void OnRender(DrawingContext g)
    {
        var all = new System.Windows.Rect(0, 0, ActualWidth, ActualHeight);
        double part = (Value - Minimum) / (Maximum - Minimum);
        g.PushClip(new RectangleGeometry(all, 8, 8));
        g.DrawRectangle(Theme.Tile, null, all);
        g.DrawRectangle(Theme.Accent, null, new System.Windows.Rect(0, 0, ActualWidth * part, ActualHeight));
        var icon = new FormattedText("\uE706", CultureInfo.InvariantCulture, FlowDirection.LeftToRight,
            new Typeface(Theme.Icons, FontStyles.Normal, FontWeights.Normal, FontStretches.Normal), 20,
            ActualWidth * part > 30 ? Theme.OnAccent : Theme.Text);
        g.DrawText(icon, new System.Windows.Point(15, (ActualHeight - icon.Height) / 2));
        g.Pop();
    }
}

class Panel : Window
{
    readonly Border tile = new Border { Width = 64, Height = 64, CornerRadius = new CornerRadius(8), Cursor = Cursors.Hand };
    readonly TextBlock icon = new TextBlock { Text = "\uE754", FontFamily = Theme.Icons, FontSize = 28,
        HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
    readonly TextBlock title = new TextBlock { Text = "Flashlight", FontSize = 18, FontWeight = FontWeights.SemiBold };
    readonly TextBlock state = new TextBlock { FontSize = 14, Margin = new Thickness(0, 2, 0, 0) };
    readonly StackPanel body = new StackPanel { Margin = new Thickness(20) };
    public readonly Bar Level = new Bar { Minimum = 0, Maximum = 100, SmallChange = 5, LargeChange = 10, Margin = new Thickness(0, 18, 0, 0) };

    public Panel(Action toggle)
    {
        Title = "Flashlight";
        Width = 360;
        SizeToContent = SizeToContent.Height;
        WindowStyle = WindowStyle.None;
        ResizeMode = ResizeMode.NoResize;
        ShowInTaskbar = false;
        Topmost = true;
        FontFamily = new FontFamily("Segoe UI Variable Text, Segoe UI");
        Background = Brushes.Transparent;
        WindowChrome.SetWindowChrome(this, new WindowChrome { GlassFrameThickness = new Thickness(0), CaptionHeight = 0,
            ResizeBorderThickness = new Thickness(0) });

        tile.Child = icon;
        var text = new StackPanel { Margin = new Thickness(16, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center };
        text.Children.Add(title);
        text.Children.Add(state);
        var top = new DockPanel { Background = Brushes.Transparent };
        top.Children.Add(tile);
        top.Children.Add(text);
        top.MouseLeftButtonUp += (s, e) => toggle();
        Stylus.SetIsPressAndHoldEnabled(top, false);
        body.Children.Add(top);
        body.Children.Add(Level);
        body.RenderTransform = new TranslateTransform();
        Content = body;

        SourceInitialized += (s, e) => {
            var source = (HwndSource)PresentationSource.FromVisual(this);
            source.CompositionTarget.BackgroundColor = Colors.Transparent;
            Native.Set(source.Handle, 20, Theme.LightApps ? 0 : 1); // dark or light glass
            Native.Set(source.Handle, 33, 2);                       // round corners
            Native.Blur(source.Handle, Theme.LightApps ? 0x99F3F3F3 : 0x99202020);
        };
        SizeChanged += (s, e) => Place();
        Deactivated += (s, e) => Hide(); // like the control center
        KeyDown += (s, e) => { if (e.Key == Key.Escape) Hide(); else if (e.Key == Key.Space || e.Key == Key.Enter) toggle(); };
    }

    void Place()
    {
        var area = SystemParameters.WorkArea;
        Left = area.Right - ActualWidth - 12;
        Top = area.Bottom - ActualHeight - 12;
    }

    public void Open()
    {
        Show();
        Place();
        Activate();
        var ease = new CubicEase { EasingMode = EasingMode.EaseOut };
        body.RenderTransform.BeginAnimation(TranslateTransform.YProperty, new DoubleAnimation(40, 0, TimeSpan.FromMilliseconds(200)) { EasingFunction = ease });
    }

    public void Refresh(bool on, string error)
    {
        title.Foreground = Theme.Text;
        state.Foreground = Theme.Soft;
        tile.Background = on ? Theme.Accent : Theme.Tile;
        icon.Foreground = on ? Theme.OnAccent : Theme.Text;
        state.Text = error != "" ? error : (on ? "On" : "Off") + ", " + Math.Round(Level.Value) + " %";
    }
}

static class Program
{
    static Lamp lamp; // open only while the light is on: one program at a time can use it
    static bool busy;
    static int sent;
    static string error = "";
    static Panel panel;
    static F.NotifyIcon tray;
    static D.Icon iconOff, iconOn;

    static Task<Lamp> OpenLamp()
    {
        var done = new TaskCompletionSource<Lamp>();
        Lamp.GetDefaultAsync().Completed = (o, state) => {
            try { done.TrySetResult(o.GetResults()); } catch (Exception e) { done.TrySetException(e); }
        };
        return done.Task;
    }

    static D.Icon Draw(D.Color color)
    {
        using (var b = new D.Bitmap(32, 32))
        using (var g = D.Graphics.FromImage(b))
        using (var f = new D.Font("Segoe Fluent Icons", 28, D.GraphicsUnit.Pixel))
        using (var c = new D.SolidBrush(color))
        using (var center = new D.StringFormat { Alignment = D.StringAlignment.Center, LineAlignment = D.StringAlignment.Center }) {
            g.TextRenderingHint = D.Text.TextRenderingHint.AntiAlias;
            g.DrawString("\uE754", f, c, new D.RectangleF(-8, -8, 48, 50), center);
            return D.Icon.FromHandle(b.GetHicon());
        }
    }

    static void Refresh()
    {
        tray.Icon = lamp != null ? iconOn : iconOff;
        tray.Text = "Flashlight: " + (error != "" ? error : lamp != null ? "on" : "off");
        panel.Refresh(lamp != null, error);
    }

    // the driver has 12 steps; the lowest one stays on at the left end of the bar
    static int Step { get { return Math.Max(1, (int)Math.Ceiling(panel.Level.Value * 12 / 100 - 0.001)); } }

    static void SendLevel()
    {
        if (lamp == null || sent == Step)
            return;
        sent = Step;
        lamp.BrightnessLevel = sent / 12f;
    }

    static void Off()
    {
        if (lamp == null)
            return;
        try { lamp.IsEnabled = false; } catch (Exception) { }
        lamp.Dispose();
        lamp = null;
    }

    static async void Toggle()
    {
        if (busy)
            return;
        busy = true;
        error = "";
        if (lamp != null)
            Off();
        else
            try {
                lamp = await OpenLamp();
                if (lamp == null)
                    error = "No light found";
                else {
                    sent = 0;
                    SendLevel();
                    lamp.IsEnabled = true;
                }
            } catch (Exception) {
                Off();
                error = "In use by another app";
            }
        busy = false;
        Refresh();
    }

    [STAThread]
    static void Main(string[] args)
    {
        bool first;
        using (var open = new EventWaitHandle(false, EventResetMode.AutoReset, "Local\\UmiFlashlight", out first)) {
            if (!first) { // already running: it shows its panel
                Native.AllowSetForegroundWindow(-1);
                open.Set();
                return;
            }
            var app = new Application { ShutdownMode = ShutdownMode.OnExplicitShutdown };
            iconOff = Draw(Theme.Light("SystemUsesLightTheme") ? D.Color.Black : D.Color.White);
            iconOn = Draw(D.Color.Gold);
            panel = new Panel(Toggle);
            panel.Level.Value = 50;
            panel.Level.ValueChanged += (s, e) => {
                try { SendLevel(); } catch (Exception) { Off(); error = "In use by another app"; }
                Refresh();
            };
            tray = new F.NotifyIcon();
            tray.MouseClick += (s, e) => { if (e.Button == F.MouseButtons.Left) Toggle(); };
            tray.ContextMenu = new F.ContextMenu(new[] {
                new F.MenuItem("Brightness", (s, e) => panel.Open()), new F.MenuItem("Exit", (s, e) => app.Shutdown()) });
            Refresh();
            tray.Visible = true;
            ThreadPool.RegisterWaitForSingleObject(open, (s, t) => app.Dispatcher.BeginInvoke(new Action(panel.Open)), null, -1, false);
            if (args.Length == 0 || args[0] != "/tray")
                app.Dispatcher.BeginInvoke(new Action(panel.Open));
            app.Run();
            Off();
            tray.Dispose();
            Native.DestroyIcon(iconOn.Handle);
            Native.DestroyIcon(iconOff.Handle);
        }
    }
}
