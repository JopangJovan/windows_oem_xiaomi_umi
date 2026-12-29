// SPDX-License-Identifier: BSD-2-Clause-Patent
// Scrolling that keeps up with a 90 Hz screen. WPF's own ScrollViewer moves its content whenever a touch message comes in,
// between two frames, and lays it out again each time: about 50 frames a second on this phone. Here the finger is read
// once per frame and finished content is only shifted.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;

class Scroller : Grid
{
    const double Slack = 8;          // a finger that moves less than this taps
    const double Follow = 0.006;     // seconds, evens out the steps of the touch panel
    const double Glide = 0.35;       // seconds, how slowly the movement fades after letting go
    const double Spring = 13;        // per second, how fast the list springs back from beyond its end
    const double Stretch = 0.5;      // how willingly it lets itself be pulled there
    readonly Canvas room = new Canvas();
    readonly Border bar = new Border { Width = 4, CornerRadius = new CornerRadius(2), HorizontalAlignment = HorizontalAlignment.Right, VerticalAlignment = VerticalAlignment.Top, IsHitTestVisible = false,
        Background = new SolidColorBrush(Color.FromArgb(0x80, 0x80, 0x80, 0x80)) };
    readonly TranslateTransform shift = new TranslateTransform(), barShift = new TranslateTransform();
    readonly Stopwatch clock = Stopwatch.StartNew();
    readonly List<KeyValuePair<double, double>> trail = new List<KeyValuePair<double, double>>(); // time, finger
    readonly FrameworkElement content;
    protected double Offset;
    double target, speed, last, startFinger, startOffset;
    bool down, dragging, stopped, running, wheel;
    TouchDevice finger;

    public Scroller(FrameworkElement what)
    {
        content = what;
        ClipToBounds = true;
        Background = Brushes.Transparent;
        content.RenderTransform = shift;
        bar.RenderTransform = barShift;
        room.Children.Add(content);
        Children.Add(room);
        Children.Add(bar);
        Stylus.SetIsPressAndHoldEnabled(this, false);
        Stylus.SetIsFlicksEnabled(this, false);
        SizeChanged += (s, e) => { content.Width = Math.Max(0, ActualWidth - 8); Move(Clamp(Offset)); };
        content.SizeChanged += (s, e) => {
            // drawn once and then only moved, unless it is too high for one picture; RowList does this for each row
            if (content.CacheMode == null && !(content is Canvas) && PresentationSource.FromVisual(this) != null) {
                double scale = PresentationSource.FromVisual(this).CompositionTarget.TransformToDevice.M22;
                if (content.ActualHeight * scale < 8000)
                    content.CacheMode = new BitmapCache(scale) { SnapsToDevicePixels = true };
            }
            Move(Clamp(Offset));
        };
        Unloaded += (s, e) => Run(false);

        // Windows sends every touch a second time as a mouse; those carry a StylusDevice
        TouchDown += (s, e) => { e.Handled = true; finger = e.TouchDevice; CaptureTouch(finger); Begin(e.GetTouchPoint(this).Position); }; // the newest finger counts: a lost TouchUp must not block the list
        TouchMove += (s, e) => { e.Handled = true; if (e.TouchDevice == finger) To(e.GetTouchPoint(this).Position); };
        TouchUp += (s, e) => { e.Handled = true; if (e.TouchDevice == finger) { finger = null; ReleaseTouchCapture(e.TouchDevice); End(e.GetTouchPoint(this).Position); } };
        LostTouchCapture += (s, e) => { if (e.TouchDevice == finger) { finger = null; down = false; Run(true); } };
        MouseLeftButtonDown += (s, e) => { if (e.StylusDevice == null && CaptureMouse()) Begin(e.GetPosition(this)); };
        MouseMove += (s, e) => { if (IsMouseCaptured) To(e.GetPosition(this)); };
        MouseLeftButtonUp += (s, e) => { if (IsMouseCaptured) { ReleaseMouseCapture(); End(e.GetPosition(this)); } };
        MouseWheel += (s, e) => { speed = 0; target = Clamp((wheel ? target : Offset) - e.Delta * 0.9); wheel = true; Run(true); };
    }

    protected virtual double Extent { get { return content.ActualHeight; } }
    protected virtual void Moved() { }
    double Clamp(double o) { return Math.Max(0, Math.Min(o, Extent - ActualHeight)); }
    // beyond the end the list follows the finger less and less, and never further than half a page
    double Pull(double o)
    {
        double edge = Clamp(o), over = Math.Abs(o - edge), most = ActualHeight * 0.5;
        return over == 0 ? o : edge + Math.Sign(o - edge) * most * Stretch * over / (most + Stretch * over);
    }
    double Unpull(double o)
    {
        double edge = Clamp(o), most = ActualHeight * 0.5, over = Math.Min(Math.Abs(o - edge), most * 0.95);
        return over == 0 ? o : edge + Math.Sign(o - edge) * most * over / (Stretch * (most - over));
    }

    protected void Move(double o)
    {
        double view = ActualHeight, all = Extent;
        Offset = o;
        double inside = Clamp(o);
        var source = PresentationSource.FromVisual(this);
        double scale = source == null ? 1 : source.CompositionTarget.TransformToDevice.M22;
        shift.Y = -Math.Round(Offset * scale) / scale; // whole pixels keep the text sharp
        bar.Visibility = all > view + 1 && view > 0 ? Visibility.Visible : Visibility.Collapsed;
        if (bar.Visibility == Visibility.Visible) {
            bar.Height = Math.Max(10, Math.Max(24, view * view / all) - Math.Abs(o - inside));
            barShift.Y = inside / (all - view) * (view - bar.Height);
        }
        Moved();
    }

    void Begin(Point p)
    {
        stopped = Math.Abs(speed) > 60; // a tap on a gliding list only stops it
        speed = 0;
        wheel = false;
        down = true;
        dragging = false;
        startFinger = p.Y;
        target = Offset;
        startOffset = Unpull(Offset);
        trail.Clear();
        To(p);
    }
    void To(Point p)
    {
        if (!down)
            return;
        double now = clock.Elapsed.TotalSeconds;
        trail.Add(new KeyValuePair<double, double>(now, p.Y));
        trail.RemoveAll(t => now - t.Key > 0.09);
        if (!dragging && Math.Abs(p.Y - startFinger) > Slack) {
            dragging = true;
            startFinger = p.Y; // no jump by the slack
            Run(true);
        }
        if (dragging)
            target = Pull(startOffset + startFinger - p.Y);
    }
    void End(Point p)
    {
        To(p);
        down = false;
        Run(true); // glides on, or springs back
        if (!dragging) {
            if (!stopped)
                Tap(p);
            return;
        }
        double time = trail.Last().Key - trail[0].Key;
        speed = time > 0.01 ? (trail[0].Value - trail.Last().Value) / time : 0;
        if (Math.Abs(speed) < 60 || Offset != Clamp(Offset))
            speed = 0;
    }
    void Tap(Point p)
    {
        var hit = VisualTreeHelper.HitTest(this, p);
        for (var o = hit == null ? null : hit.VisualHit as DependencyObject; o != null && o != this; o = VisualTreeHelper.GetParent(o)) {
            var action = o is FrameworkElement ? ((FrameworkElement)o).Tag as Action : null;
            if (action != null) {
                Dispatcher.BeginInvoke(action); // it may replace this very list
                return;
            }
        }
    }

    void Run(bool on)
    {
        if (on == running)
            return;
        running = on;
        if (!on)
            wheel = false;
        last = clock.Elapsed.TotalSeconds;
        if (on)
            CompositionTarget.Rendering += Frame;
        else
            CompositionTarget.Rendering -= Frame;
    }
    void Frame(object s, EventArgs e)
    {
        double now = clock.Elapsed.TotalSeconds, dt = Math.Min(now - last, 0.05);
        if (dt < 0.002)
            return; // the same frame again
        last = now;
        if (down || wheel) {
            if (down && !dragging)
                return;
            double o = Offset + (target - Offset) * (1 - Math.Exp(-dt / Follow));
            if (!down && Math.Abs(target - o) < 0.3) {
                Move(target);
                Run(false);
            } else
                Move(o);
            return;
        }
        double edge = Clamp(Offset), over = Offset - edge;
        if (over != 0) {
            // a damped spring that swings back once without overshooting; a fast glide first carries on into it
            double a = speed + Spring * over, fade = Math.Exp(-Spring * dt), next = (over + a * dt) * fade;
            speed = (speed - a * Spring * dt) * fade;
            if (next * over <= 0 || Math.Abs(next) < 0.3 && Math.Abs(speed) < 20) {
                speed = 0;
                Move(edge);
                Run(false);
            } else
                Move(edge + next);
        } else if (Math.Abs(speed) < 15) {
            speed = 0;
            Move(Offset);
            Run(false);
        } else {
            double fade = Math.Exp(-dt / Glide);
            Move(Offset + speed * Glide * (1 - fade));
            speed *= fade;
            if (Offset != Clamp(Offset))
                speed = Math.Max(-3000, Math.Min(speed, 3000));
        }
    }
}

class Row
{
    public string Title, Sub, Icon;
    public Action Open;
}

// Long lists: only as many rows exist as fit on the screen, and they are filled again when they come around.
class RowList : Scroller
{
    const double High = 60;
    class Slot { public Border Box; public TextBlock Title, Sub, Icon; public int Index = -1; }
    readonly List<Row> rows;
    readonly Canvas canvas;
    readonly List<Slot> slots = new List<Slot>();

    public RowList(IEnumerable<Row> all) : this(all.ToList(), new Canvas()) { }
    RowList(List<Row> all, Canvas c) : base(c) { rows = all; canvas = c; }
    protected override double Extent { get { return rows == null ? 0 : rows.Count * High; } }

    Slot Make()
    {
        var s = new Slot {
            Title = new TextBlock { FontSize = 15, Foreground = Theme.Text, TextTrimming = TextTrimming.CharacterEllipsis },
            Sub = new TextBlock { FontSize = 12, Foreground = Theme.Soft, TextTrimming = TextTrimming.CharacterEllipsis },
            Icon = new TextBlock { FontSize = 14, Foreground = Theme.Soft, FontFamily = Theme.Icons, VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(8, 0, 0, 0) } };
        var text = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        text.Children.Add(s.Title);
        text.Children.Add(s.Sub);
        var line = new DockPanel();
        DockPanel.SetDock(s.Icon, Dock.Right);
        line.Children.Add(s.Icon);
        line.Children.Add(text);
        double scale = PresentationSource.FromVisual(this) == null ? 1 : PresentationSource.FromVisual(this).CompositionTarget.TransformToDevice.M22;
        s.Box = new Border { Height = High - 6, CornerRadius = new CornerRadius(8), Padding = new Thickness(14, 0, 14, 0), Background = Theme.Tile, Child = line,
            CacheMode = new BitmapCache(scale) { SnapsToDevicePixels = true } }; // moving it then costs no drawing
        Canvas.SetLeft(s.Box, 4);
        canvas.Children.Add(s.Box);
        slots.Add(s);
        return s;
    }

    protected override void Moved()
    {
        if (rows == null || ActualHeight == 0 || canvas.Width <= 4)
            return;
        int count = Math.Min(rows.Count, (int)Math.Ceiling(ActualHeight / High) + 1), first = Math.Max(0, (int)(Offset / High));
        while (slots.Count < count) {
            Make();
            foreach (var s in slots)
                s.Index = -1; // a new size deals the rows out differently
        }
        for (int i = first; i < Math.Min(rows.Count, first + slots.Count); i++) {
            var s = slots[i % slots.Count];
            if (s.Box.Width != canvas.Width - 4)
                s.Box.Width = canvas.Width - 4;
            if (s.Index == i)
                continue;
            s.Index = i;
            var r = rows[i];
            s.Title.Text = r.Title;
            s.Sub.Text = r.Sub;
            s.Sub.Visibility = string.IsNullOrEmpty(r.Sub) ? Visibility.Collapsed : Visibility.Visible;
            s.Icon.Text = r.Icon;
            s.Box.Tag = r.Open;
            Canvas.SetTop(s.Box, i * High + 3);
        }
    }
}
