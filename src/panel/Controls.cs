using System.Globalization;
using System.Numerics;
using Microsoft.UI;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Windows.UI;
using Path = Microsoft.UI.Xaml.Shapes.Path;

namespace Umc22Panel;

/// <summary>Anything the 30 fps meter loop can drive.</summary>
public interface IMeterView
{
    void Set(float peak, float rms, uint clips);
}

/// <summary>
/// LED-ladder look shared by the bar meters: a fixed green/amber/red gradient (colours mean absolute
/// levels) behind a static grille that splits it into segments. A frame only rescales one cover,
/// a compositor property, so metering costs no XAML layout.
/// </summary>
internal static class Ladder
{
    public static LinearGradientBrush Gradient(bool vertical)
    {
        var g = new LinearGradientBrush
        {
            StartPoint = vertical ? new Windows.Foundation.Point(0, 1) : new Windows.Foundation.Point(0, 0),
            EndPoint = vertical ? new Windows.Foundation.Point(0, 0) : new Windows.Foundation.Point(1, 0),
        };
        g.GradientStops.Add(new GradientStop { Color = Theme.Green, Offset = 0 });
        g.GradientStops.Add(new GradientStop { Color = Theme.Green, Offset = 0.69 });
        g.GradientStops.Add(new GradientStop { Color = Theme.Yellow, Offset = 0.7 });
        g.GradientStops.Add(new GradientStop { Color = Theme.Yellow, Offset = 0.89 });
        g.GradientStops.Add(new GradientStop { Color = Theme.Red, Offset = 0.9 });
        return g;
    }

    /// <summary>Dark segment gaps every `pitch` px along the bar.</summary>
    public static StackPanel Grille(bool vertical, double length, double pitch = 4)
    {
        var s = new StackPanel { Orientation = vertical ? Orientation.Vertical : Orientation.Horizontal, Spacing = pitch - 1, IsHitTestVisible = false };
        for (int i = 0; i < (int)(length / pitch); i++)
            s.Children.Add(new Rectangle { Width = vertical ? double.NaN : 1, Height = vertical ? 1 : double.NaN, Fill = Theme.Solid(Theme.Well) });
        return s;
    }
}

/// <summary>Thin horizontal LED meter with a dB readout, for the home tiles.</summary>
public sealed partial class HMeter : Grid, IMeterView
{
    private readonly Rectangle _cover, _peak;
    private readonly TextBlock _db;
    private float _shownPeak;
    private int _lastDb = int.MinValue;

    public HMeter(string label, double width = 200)
    {
        ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(58) });
        ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(width) });
        ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(44) });
        ColumnSpacing = 8;
        var name = Theme.Legend(label, 10, 0.65);
        name.VerticalAlignment = VerticalAlignment.Center;
        name.CharacterSpacing = 80;
        Children.Add(name);

        var track = new Grid { Height = 8, CornerRadius = new CornerRadius(2), VerticalAlignment = VerticalAlignment.Center, Background = Theme.Solid(Theme.Well) };
        track.Children.Add(new Rectangle { Fill = Ladder.Gradient(vertical: false) });
        _cover = new Rectangle { Fill = Theme.Solid(Color.FromArgb(255, 20, 21, 23)) };
        _peak = new Rectangle { Width = 2, Fill = Theme.Solid(Theme.Ivory), HorizontalAlignment = HorizontalAlignment.Left, Opacity = 0.9 };
        track.Children.Add(_cover);
        track.Children.Add(Ladder.Grille(vertical: false, width));
        track.Children.Add(_peak);
        SetColumn(track, 1);
        Children.Add(track);
        track.SizeChanged += (_, e) => _cover.CenterPoint = new Vector3((float)e.NewSize.Width, 4, 0);

        _db = new TextBlock { FontSize = 11, Foreground = Theme.Solid(Theme.Ivory), Opacity = 0.75, HorizontalAlignment = HorizontalAlignment.Right, VerticalAlignment = VerticalAlignment.Center, FontFamily = new FontFamily("Cascadia Mono, Consolas") };
        SetColumn(_db, 2);
        Children.Add(_db);
        Set(0, 0, 0);
    }

    public void Set(float peak, float rms, uint clips)
    {
        float frac = LevelMeter.ToFraction(rms);
        _cover.Scale = new Vector3(1 - frac, 1, 1); // shrinks towards the right edge
        _shownPeak = Math.Max(LevelMeter.ToFraction(peak), _shownPeak - 0.02f);
        var width = (float)(_cover.ActualWidth > 0 ? _cover.ActualWidth : 200);
        _peak.Translation = new Vector3(_shownPeak * (width - 2), 0, 0);
        int db = peak > 0.000001f ? (int)MathF.Round(20 * MathF.Log10(peak)) : -99;
        if (db != _lastDb)
        {
            _lastDb = db;
            _db.Text = db <= -60 ? "-∞" : $"{db} dB";
        }
    }
}

/// <summary>Vertical LED ladder with a clip lamp, for the Advanced pages.</summary>
public sealed partial class LevelMeter : Grid, IMeterView
{
    private const float FloorDb = -60f;
    private readonly Rectangle _rms, _cover, _peak;
    private readonly Theme.Lamp _clip = new(7);
    private float _shownPeak;
    private bool _clipShown;

    public LevelMeter(string label, double height = 150)
    {
        Width = 48;
        RowDefinitions.Add(new RowDefinition { Height = new GridLength(20) });
        RowDefinitions.Add(new RowDefinition { Height = new GridLength(height) });
        RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });

        Children.Add(_clip);
        _clip.Set(Color.FromArgb(255, 70, 30, 28), false);

        var track = new Grid { Width = 10, CornerRadius = new CornerRadius(2), Background = Theme.Solid(Theme.Well) };
        _rms = new Rectangle { Fill = Ladder.Gradient(vertical: true), VerticalAlignment = VerticalAlignment.Stretch };
        _cover = new Rectangle { Fill = Theme.Solid(Color.FromArgb(255, 20, 21, 23)), VerticalAlignment = VerticalAlignment.Stretch };
        _peak = new Rectangle { Height = 2, Fill = Theme.Solid(Theme.Ivory), VerticalAlignment = VerticalAlignment.Bottom, Opacity = 0.9 };
        track.Children.Add(_rms);
        track.Children.Add(_cover);
        track.Children.Add(Ladder.Grille(vertical: true, height));
        track.Children.Add(_peak);
        SetRow(track, 1);
        Children.Add(track);

        var name = Theme.Legend(label, 10, 0.7);
        name.CharacterSpacing = 40;
        name.HorizontalAlignment = HorizontalAlignment.Center;
        name.Margin = new Thickness(0, 6, 0, 0);
        SetRow(name, 2);
        Children.Add(name);

        // UIElement.Scale/Translation are applied by the compositor without a layout pass.
        track.SizeChanged += (_, e) =>
        {
            _cover.CenterPoint = new Vector3((float)e.NewSize.Width / 2, 0, 0); // shrink towards the top
            Set(0, 0, 0);
        };
    }

    internal static float ToFraction(float linear)
    {
        if (linear <= 0) return 0;
        var db = 20f * MathF.Log10(linear);
        return Math.Clamp((db - FloorDb) / -FloorDb, 0, 1);
    }

    public void Set(float peak, float rms, uint clips)
    {
        var height = (float)(_rms.ActualHeight > 0 ? _rms.ActualHeight : 150);
        _cover.Scale = new Vector3(1, 1 - ToFraction(rms), 1);
        _shownPeak = Math.Max(ToFraction(peak), _shownPeak - 0.02f); // falls ~36 dB/s at 30 fps
        _peak.Translation = new Vector3(0, -_shownPeak * (height - 2), 0);
        if ((clips > 0) != _clipShown)
        {
            _clipShown = clips > 0;
            _clip.Set(_clipShown ? Theme.Red : Color.FromArgb(255, 70, 30, 28), _clipShown);
        }
    }
}

/// <summary>
/// Needle VU meter on a warm backlit face. Reads the engine's ~300 ms RMS (VU-like integration)
/// with 0 VU = -18 dBFS, and spaces the scale by voltage as a real VU does. The needle moves by
/// a compositor rotation, so a frame costs no layout. The red lamp is a peak (over -1 dBFS) warning.
/// </summary>
public sealed partial class VuMeter : Grid, IMeterView
{
    private const double Swing = 47;
    private readonly Rectangle _needle;
    private readonly Theme.Lamp _peakLamp = new(5);
    private double _shown = -Swing;
    private int _peakHold;
    private readonly TextBlock _readout;
    private int _frame, _shownTenths = int.MinValue;

    public VuMeter(string label, double width = 128)
    {
        double fw = width - 8, fh = Math.Round(fw * 0.6);
        double px = fw / 2, py = fh * 1.32, r = fh * 1.12; // pivot below the window, as in a real meter
        var face = new Canvas { Width = fw, Height = fh, Clip = new RectangleGeometry { Rect = new Windows.Foundation.Rect(0, 0, fw, fh) } };
        var light = new RadialGradientBrush { Center = new Windows.Foundation.Point(0.5, 0.15), GradientOrigin = new Windows.Foundation.Point(0.5, 0.1), RadiusX = 0.9, RadiusY = 1.1 };
        light.GradientStops.Add(new GradientStop { Color = Color.FromArgb(255, 250, 238, 205), Offset = 0 });
        light.GradientStops.Add(new GradientStop { Color = Color.FromArgb(255, 226, 205, 158), Offset = 0.7 });
        light.GradientStops.Add(new GradientStop { Color = Color.FromArgb(255, 178, 156, 112), Offset = 1 });
        face.Background = light;

        var ink = Color.FromArgb(255, 42, 36, 30);
        var red = Color.FromArgb(255, 196, 40, 32);
        foreach (var vu in new[] { -20, -10, -7, -5, -3, -2, -1, 0, 1, 2, 3 })
        {
            double a = AngleOf(vu) * Math.PI / 180;
            bool major = vu is -20 or -10 or -5 or 0 or 3;
            double r1 = r * (major ? 0.83 : 0.86), r2 = r * 0.91;
            face.Children.Add(new Line
            {
                X1 = px + r1 * Math.Sin(a), Y1 = py - r1 * Math.Cos(a),
                X2 = px + r2 * Math.Sin(a), Y2 = py - r2 * Math.Cos(a),
                Stroke = Theme.Solid(vu > 0 ? red : ink), StrokeThickness = major ? 1.6 : 1,
            });
            if (!major) continue;
            var t = new TextBlock { Text = vu > 0 ? $"+{vu}" : vu.ToString(CultureInfo.InvariantCulture), FontSize = fw / 15, Foreground = Theme.Solid(vu > 0 ? red : ink), FontWeight = Microsoft.UI.Text.FontWeights.SemiBold, Width = 28, TextAlignment = TextAlignment.Center };
            Canvas.SetLeft(t, px + r * 0.72 * Math.Sin(a) - 14);
            Canvas.SetTop(t, py - r * 0.72 * Math.Cos(a) - fw / 28);
            face.Children.Add(t);
        }
        // Scale arc, red from 0 VU up.
        face.Children.Add(new Path { Data = Arc(px, py, r * 0.91, AngleOf(-20), AngleOf(0)), Stroke = Theme.Solid(ink), StrokeThickness = 1 });
        face.Children.Add(new Path { Data = Arc(px, py, r * 0.925, AngleOf(0), AngleOf(3)), Stroke = Theme.Solid(red), StrokeThickness = 3.5 });

        var vuText = new TextBlock { Text = "VU", FontSize = fw / 10, FontWeight = Microsoft.UI.Text.FontWeights.Bold, Foreground = Theme.Solid(ink), Width = 40, TextAlignment = TextAlignment.Center };
        Canvas.SetLeft(vuText, px - 20);
        Canvas.SetTop(vuText, fh * 0.5);
        face.Children.Add(vuText);
        var name = new TextBlock { Text = label, FontSize = fw / 13, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold, Foreground = Theme.Solid(Color.FromArgb(170, 42, 36, 30)) };
        Canvas.SetLeft(name, 6);
        Canvas.SetTop(name, fh - fw / 13 - 7);
        face.Children.Add(name);
        // Exact reading of the needle, in the scale's own units (0 = 0 VU = -18 dBFS).
        _readout = new TextBlock { FontSize = fw / 12, FontFamily = new FontFamily("Cascadia Mono, Consolas"), Foreground = Theme.Solid(ink), Width = fw * 0.5, TextAlignment = TextAlignment.Center, Text = "–" };
        Canvas.SetLeft(_readout, fw * 0.25);
        Canvas.SetTop(_readout, fh - fw / 12 - 7);
        face.Children.Add(_readout);
        ToolTipService.SetToolTip(this, "The number is what the needle shows, in dB on the VU scale. 0 = -18 dBFS (a healthy level); the red lamp lights near clipping.");
        Canvas.SetLeft(_peakLamp, fw - _peakLamp.Width - 1);
        Canvas.SetTop(_peakLamp, fh - _peakLamp.Height - 1);
        face.Children.Add(_peakLamp);
        _peakLamp.Set(Color.FromArgb(255, 120, 60, 50), false);

        _needle = new Rectangle { Width = 1.6, Height = r * 0.97, Fill = Theme.Solid(Color.FromArgb(255, 24, 22, 20)) };
        Canvas.SetLeft(_needle, px - 0.8);
        Canvas.SetTop(_needle, py - r * 0.97);
        _needle.CenterPoint = new Vector3(0.8f, (float)(r * 0.97), 0);
        _needle.Rotation = (float)_shown;
        face.Children.Add(_needle);

        // Glass: a soft reflection across the top.
        var glass = new Rectangle { Width = fw, Height = fh * 0.45, Fill = Theme.Vertical(Color.FromArgb(46, 255, 255, 255), Color.FromArgb(0, 255, 255, 255)), IsHitTestVisible = false };
        face.Children.Add(glass);

        Children.Add(new Border
        {
            Child = face,
            Padding = new Thickness(4),
            CornerRadius = new CornerRadius(6),
            Background = Theme.Vertical(Color.FromArgb(255, 44, 45, 49), Color.FromArgb(255, 16, 16, 17)),
            BorderBrush = Theme.Solid(Color.FromArgb(255, 0, 0, 0)),
            BorderThickness = new Thickness(1),
        });
        HorizontalAlignment = HorizontalAlignment.Center;
    }

    private static double AngleOf(double vu)
    {
        double v = Math.Pow(10, Math.Clamp(vu, -22, 4) / 20);
        double lo = Math.Pow(10, -20.0 / 20), hi = Math.Pow(10, 3.0 / 20);
        return -Swing + 2 * Swing * (v - lo) / (hi - lo);
    }

    private static PathGeometry Arc(double cx, double cy, double r, double from, double to)
    {
        static Windows.Foundation.Point P(double cx, double cy, double r, double deg) =>
            new(cx + r * Math.Sin(deg * Math.PI / 180), cy - r * Math.Cos(deg * Math.PI / 180));
        var fig = new PathFigure { StartPoint = P(cx, cy, r, from), IsClosed = false, IsFilled = false };
        fig.Segments.Add(new ArcSegment { Point = P(cx, cy, r, to), Size = new Windows.Foundation.Size(r, r), SweepDirection = SweepDirection.Clockwise });
        var g = new PathGeometry();
        g.Figures.Add(fig);
        return g;
    }

    public void Set(float peak, float rms, uint clips)
    {
        double vu = rms > 1e-7f ? 20 * Math.Log10(rms) + 18 : -30;
        double target = AngleOf(vu);
        _shown += (target - _shown) * 0.45; // needle mass
        _needle.Rotation = (float)_shown;
        // The number changes a few times a second (readable, and no layout work every frame).
        if (++_frame % 5 == 0)
        {
            int tenths = (int)Math.Round(Math.Clamp(vu, -99, 9) * 10);
            if (tenths != _shownTenths)
            {
                _shownTenths = tenths;
                _readout.Text = vu < -20 ? "<-20" : (tenths / 10.0).ToString("+0.0;-0.0;0.0", CultureInfo.InvariantCulture);
            }
        }
        if (peak > 0.891f) _peakHold = 15; // -1 dBFS, held for half a second
        else if (_peakHold > 0) _peakHold--;
        _peakLamp.Set(_peakHold > 0 ? Theme.Red : Color.FromArgb(255, 120, 60, 50), _peakHold > 0);
    }
}

/// <summary>Parameter metadata from the service's "info" reply.</summary>
public sealed record ParamInfo(string Id, double Min, double Max, double Default, string Unit)
{
    public bool IsBool => Unit == "bool";
    public string[]? EnumNames => Unit.StartsWith("enum:", StringComparison.Ordinal) ? Unit[5..].Split(',') : null;
}

/// <summary>Builds bound controls for engine parameters and pushes changes to the service.</summary>
public sealed class ParamBinder
{
    private readonly ServiceClient _client;
    private readonly Dictionary<string, ParamInfo> _info = new();
    private readonly Dictionary<string, double> _values = new();
    private readonly Dictionary<string, Action<double>> _refreshers = new();
    private readonly Dictionary<string, string> _alias = new(); // refresher key -> parameter id
    private bool _updating;

    public ParamBinder(ServiceClient client) => _client = client;

    public void Load()
    {
        using (var info = _client.RequestJson("info"))
        {
            if (info is not null)
                foreach (var p in info.RootElement.EnumerateArray())
                {
                    var pi = new ParamInfo(p.GetProperty("id").GetString()!, p.GetProperty("min").GetDouble(),
                                           p.GetProperty("max").GetDouble(), p.GetProperty("def").GetDouble(),
                                           p.GetProperty("unit").GetString()!);
                    _info[pi.Id] = pi;
                }
        }
        RefreshValues();
    }

    /// <summary>Re-reads every value (after a scene load or a change made from the tray).</summary>
    public void RefreshValues()
    {
        using var values = _client.RequestJson("params");
        if (values is null) return;
        foreach (var kv in values.RootElement.EnumerateObject()) _values[kv.Name] = kv.Value.GetDouble();
        _updating = true;
        foreach (var (key, refresh) in _refreshers)
            if (_values.TryGetValue(_alias.TryGetValue(key, out var id) ? id : key, out var v)) refresh(v);
        _updating = false;
    }

    public double Get(string id) => _values.TryGetValue(id, out var v) ? v : 0;

    public void Set(string id, double value)
    {
        _values[id] = value;
        if (_updating) return;
        _client.Request(string.Create(CultureInfo.InvariantCulture, $"set {id} {value}"));
        // Other controls bound to the same parameter (e.g. the Monitoring switch and the routing A
        // button) follow at once; _updating stops them from sending it again.
        _updating = true;
        foreach (var (key, refresh) in _refreshers)
            if ((_alias.TryGetValue(key, out var target) ? target : key) == id) refresh(value);
        _updating = false;
    }

    public ParamInfo Info(string id) => _info.TryGetValue(id, out var p) ? p : new ParamInfo(id, 0, 1, 0, "");

    public string FormatValue(string id, double v) => Format(Info(id), v);

    /// <summary>
    /// Keeps a custom control in step with a parameter (refreshes, and changes made elsewhere).
    /// `tag` tells several controls of the same parameter apart.
    /// </summary>
    public void Bind(string id, string tag, Action<double> refresh)
    {
        _refreshers[id + "#" + tag] = refresh;
        _alias[id + "#" + tag] = id;
        refresh(Get(id));
    }

    private static string Format(ParamInfo p, double v) => p.Unit switch
    {
        "dB" => v <= p.Min && p.Min <= -60 ? "-∞ dB" : $"{v:+0.0;-0.0;0.0} dB",
        "Hz" => v >= 1000 ? $"{v / 1000:0.0#} kHz" : $"{v:0} Hz",
        "ms" => $"{v:0.#} ms",
        "ratio" => $"{v:0.#}:1",
        "Q" => $"Q {v:0.0#}",
        "pan" => Math.Abs(v) < 0.01 ? "C" : v < 0 ? $"L{-v * 100:0}" : $"R{v * 100:0}",
        _ => $"{v:0.##} {p.Unit}",
    };

    public FrameworkElement Toggle(string id, string label)
    {
        var t = new ToggleSwitch { Header = label, IsOn = Get(id) >= 0.5, MinWidth = 0 };
        t.Toggled += (_, _) => Set(id, t.IsOn ? 1 : 0);
        _refreshers[id] = v => t.IsOn = v >= 0.5;
        return t;
    }

    public FrameworkElement Slider(string id, string label, double width = 240)
    {
        var p = _info.TryGetValue(id, out var pi) ? pi : new ParamInfo(id, 0, 1, 0, "");
        var value = new TextBlock { Opacity = 0.75, FontSize = 12, Text = Format(p, Get(id)) };
        var s = new Slider
        {
            Minimum = p.Min,
            Maximum = p.Max,
            Value = Get(id),
            StepFrequency = p.Unit is "Hz" ? 1 : p.Unit is "dB" ? 0.5 : (p.Max - p.Min) / 200,
            Width = width,
            IsThumbToolTipEnabled = false,
        };
        s.ValueChanged += (_, e) =>
        {
            value.Text = Format(p, e.NewValue);
            Set(id, e.NewValue);
        };
        // Double-click returns to the default, as on hardware mixers.
        s.DoubleTapped += (_, _) => s.Value = p.Default;
        _refreshers[id] = v => { s.Value = v; value.Text = Format(p, v); };
        var header = new Grid();
        header.ColumnDefinitions.Add(new ColumnDefinition());
        header.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        header.Children.Add(new TextBlock { Text = label, FontSize = 13 });
        Grid.SetColumn(value, 1);
        header.Children.Add(value);
        return new StackPanel { Spacing = 0, Width = width, Children = { header, s } };
    }

    public FrameworkElement Choice(string id, string label, IReadOnlyList<(string Text, double Value)> options)
    {
        var c = new ComboBox { Header = label, MinWidth = 180 };
        foreach (var o in options) c.Items.Add(o.Text);
        void Select(double v)
        {
            for (int i = 0; i < options.Count; i++)
                if (Math.Abs(options[i].Value - v) < 0.5) c.SelectedIndex = i;
        }
        Select(Get(id));
        c.SelectionChanged += (_, _) => { if (c.SelectedIndex >= 0) Set(id, options[c.SelectedIndex].Value); };
        _refreshers[id] = Select;
        return c;
    }

    /// <summary>Rotary knob bound to a parameter (see Knob).</summary>
    public Knob Knob(string id, string label, double size = 110)
    {
        var p = _info.TryGetValue(id, out var pi) ? pi : new ParamInfo(id, 0, 1, 0, "");
        var k = new Knob(label, p.Min, p.Max, Get(id), p.Default, size) { Format = v => Format(p, v) };
        k.SetValue(Get(id), notify: false); // re-run formatting with the real Format
        // dB knobs move in 0.5 dB steps so a drag sends a handful of updates, not hundreds.
        k.ValueChanged += v => Set(id, p.Unit == "dB" ? Math.Round(v * 2) / 2 : v);
        _refreshers[id + "#knob"] = v => k.SetValue(v, notify: false);
        _alias[id + "#knob"] = id;
        return k;
    }

    /// <summary>Bare on/off switch (no header text) for tile headers.</summary>
    public FrameworkElement Switch(string id)
    {
        var t = new ToggleSwitch { IsOn = Get(id) >= 0.5, OnContent = "", OffContent = "", MinWidth = 0 };
        t.Toggled += (_, _) => Set(id, t.IsOn ? 1 : 0);
        _refreshers[id + "#switch"] = v => t.IsOn = v >= 0.5;
        _alias[id + "#switch"] = id;
        return t;
    }

    /// <summary>Compact toggle button with an icon, for the most-used switches.</summary>
    /// <summary>Latching hardware button with a lamp that lights amber while it is on.</summary>
    public FrameworkElement Pill(string id, string label)
    {
        var lamp = new Theme.Lamp(6);
        var content = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4 };
        content.Children.Add(lamp);
        content.Children.Add(new TextBlock { Text = label.ToUpperInvariant(), FontSize = 10.5, CharacterSpacing = 100, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold, VerticalAlignment = VerticalAlignment.Center });
        var b = new ToggleButton { Content = content, IsChecked = Get(id) >= 0.5, Padding = new Thickness(7, 5, 10, 5), MinWidth = 0, CornerRadius = new CornerRadius(5) };
        Theme.StyleCap(b.Resources);
        void Light(bool on) => lamp.Set(on ? Theme.Amber : Color.FromArgb(255, 74, 62, 44), on);
        Light(b.IsChecked == true);
        b.Click += (_, _) =>
        {
            Light(b.IsChecked == true);
            Set(id, b.IsChecked == true ? 1 : 0);
        };
        _refreshers[id + "#pill"] = v => { b.IsChecked = v >= 0.5; Light(v >= 0.5); };
        _alias[id + "#pill"] = id;
        return b;
    }

    private static string DisplayName(string n) => n switch
    {
        "tpdf" => "TPDF",
        "shaped" => "Noise-shaped",
        "in1-both" => "Input 1 centred",
        "in2-both" => "Input 2 centred",
        "mono-sum" => "Both centred (mono)",
        "stereo" => "Stereo pair (1 left, 2 right)",
        "low-latency" => "Low latency",
        _ => char.ToUpperInvariant(n[0]) + n[1..].Replace('-', ' '),
    };

    public FrameworkElement Choice(string id, string label)
    {
        var names = _info.TryGetValue(id, out var p) ? p.EnumNames ?? [] : [];
        var opts = names.Select((n, i) => (DisplayName(n), (double)i)).ToList();
        return Choice(id, label, opts);
    }
}
