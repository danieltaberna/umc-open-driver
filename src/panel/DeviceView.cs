using Microsoft.UI;
using Microsoft.UI.Text;
using Microsoft.UI.Xaml;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Windows.Foundation;
using Windows.UI;
using FontWeight = Windows.UI.Text.FontWeight;

namespace Umc22Panel;

public enum LinkState { Offline, Ready, Running }

/// <summary>
/// Vector drawing of the UMC22 front panel, drawn from the hardware layout (no logo artwork),
/// mounted as the top unit of the Home rack. Live parts: the CLIP / -6 / -30 ladders follow the engine's
/// input peaks; the STATUS light (where the unit has POWER) shows the engine state and opens the
/// diagnostics; RESTART and SETTINGS are real push buttons. Gain, output, direct monitor and +48 V
/// are analog on the unit, so they are shown (with explanations on hover) but not driven.
/// </summary>
public sealed partial class DeviceView : Grid
{
    private const double W = 1640, H = 360;
    private readonly Canvas _c = new() { Width = W, Height = H };
    private readonly Led[] _ladder1, _ladder2;
    private readonly Led _statusLed;
    private readonly Ellipse _statusHit;
    private readonly TextBlock _status;
    private string _statusTip = "";

    public event Action? StatusClicked;
    public Button RestartButton { get; }
    public Button SettingsButton { get; }

    // Working controls on the faceplate. The analog parts of the real unit can't be read or driven
    // over USB, so each one drives the engine's nearest digital control (see the tooltips).
    public HwKnob Gain1 { get; }
    public HwKnob Gain2 { get; }
    public HwKnob Output { get; }
    public HwKnob MonitorLevel { get; }
    public HwSwitch DirectMonitor { get; }
    public HwSwitch Mute { get; }
    public HwSwitch Dim { get; }
    public HwSwitch Mono1 { get; }
    public HwSwitch Mono2 { get; }

    private static readonly Color Ink = Color.FromArgb(255, 222, 224, 228);

    public DeviceView()
    {
        // The unit sits on its rack faceplate (Theme.RackUnit), like a desktop box on a rack adapter.
        var outer = new Canvas { Width = W + 12, Height = H + 12 };
        outer.Children.Add(_c);
        Canvas.SetLeft(_c, 6);
        Canvas.SetTop(_c, 6);
        Children.Add(new Viewbox { Stretch = Stretch.Uniform, Child = outer });

        // Chassis: brushed-silver rim around a black face, with a soft contact shadow.
        var shade = new Rectangle { Width = W + 8, Height = H + 8, RadiusX = 44, RadiusY = 44, Fill = new SolidColorBrush(Color.FromArgb(90, 0, 0, 0)) };
        Canvas.SetLeft(shade, 2);
        Canvas.SetTop(shade, 6);
        outer.Children.Insert(0, shade);
        Add(new Rectangle { Width = W, Height = H, RadiusX = 40, RadiusY = 40, Fill = Vertical("#E4E7EB", "#7B8088") }, 0, 0);
        Add(new Rectangle { Width = W - 16, Height = H - 16, RadiusX = 33, RadiusY = 33, Fill = Vertical("#25282D", "#0E0F11") }, 8, 8);
        Add(new Rectangle { Width = W - 80, Height = 2, Fill = new SolidColorBrush(Color.FromArgb(40, 255, 255, 255)) }, 40, 10);

        Text("U-PHORIA   UMC22", 70, 34, 36, FontWeights.SemiBold);
        _status = Text("", 760, 46, 18, FontWeights.SemiBold, 420, TextAlignment.Right);
        _status.Opacity = 0.65;

        // Push buttons on the faceplate, styled like DIRECT MONITOR.
        RestartButton = PushButton("RESTART", "", 1230, 26, "Force restart: reopens the UMC22 and restarts the audio engine and computer sound. Music apps stay connected; use it if audio crackles or stops.");
        SettingsButton = PushButton("SETTINGS", "", 1392, 26, "Mixer, microphone and speaker settings, computer sound, start-up and troubleshooting");

        // MIC/LINE 1: XLR/TRS combo with flange and two screws.
        ComboJack(150, 206);
        Caption("MIC/LINE 1", 150);
        Tip(150, 206, 84, "Input 1 · XLR microphone or 1/4\" TRS line. Phantom power (+48 V) is the switch on the rear panel.");

        // INST 2: hi-Z instrument jack.
        Jack(322, 214, 46);
        Caption("INST 2", 322);
        Tip(322, 214, 48, "Input 2 · 1/4\" hi-Z instrument input for guitar or bass.");

        _ladder1 = Ladder(422);
        Gain1 = new HwKnob(this, 600, 214, 58, Caption("GAIN 1", 600),
            "GAIN 1 · drag, scroll or double-click: extra digital gain for the FX path (computer apps and monitoring), after the analog gain.\nTurn the real GAIN knob so -30 lights while you play and CLIP never does.");

        const string monoTip = "MONO · puts this input in the middle: both ears, and both sides of the mic apps hear.\n" +
                               "Off: input 1 is only on the left and input 2 only on the right (for a stereo source on both jacks).\n" +
                               "The inputs are never mixed into each other; your DAW always gets each input on its own.";
        Mono1 = new HwSwitch(this, "MONO", 418, 262, 116, 44, 10, monoTip);

        Divider(708);
        _ladder2 = Ladder(736);
        Mono2 = new HwSwitch(this, "MONO", 732, 262, 116, 44, 10, monoTip);
        Gain2 = new HwKnob(this, 904, 214, 58, Caption("GAIN 2", 904),
            "GAIN 2 · drag, scroll or double-click: extra digital gain for the FX path (computer apps and monitoring), after the analog gain.");

        // DIRECT MONITOR: hears the inputs through the engine (the real button is analog and can't
        // be read). While it is on, a small LEVEL knob appears under it.
        Divider(1006);
        var dmLabel = Text("DIRECT\nMONITOR", 1022, 118, 20, FontWeights.SemiBold, 120, TextAlignment.Center);
        DirectMonitor = new HwSwitch(this, "", 1041, 173, 82, 82, 14,
            "MONITOR · hear your mic and instrument, with their effects. The small knob under it sets the level.\nThe real DIRECT MONITOR button on the unit is the zero-delay alternative, without effects.");
        MonitorLevel = new HwKnob(this, 1082, 298, 20, dmLabel, "Monitor level · drag, scroll or double-click.");
        DirectMonitor.Changed += on => MonitorLevel.Visible = on;
        MonitorLevel.Visible = false;

        Output = new HwKnob(this, 1212, 214, 58, Caption("OUTPUT", 1212),
            "OUTPUT · drag, scroll or double-click: volume of the speakers and headphones (the UMC22's own digital volume).\nThe real OUTPUT knob on the unit comes after it.");

        Mute = new HwSwitch(this, "MUTE", 1300, 150, 104, 50, 10, "Mute the speakers and headphones.");
        Dim = new HwSwitch(this, "DIM", 1300, 216, 104, 50, 10, "Dim: make everything quieter for a moment, e.g. to talk.");

        Text("STATUS", 1412, 130, 20, FontWeights.SemiBold, 100, TextAlignment.Center);
        _statusLed = new Led(this, 1462, 175, Theme.Red);
        _statusHit = new Ellipse { Width = 56, Height = 56, Fill = new SolidColorBrush(Colors.Transparent) };
        _statusHit.Tapped += (_, _) => StatusClicked?.Invoke();
        Add(_statusHit, 1434, 147);
        Text("+48 V", 1417, 210, 20, FontWeights.SemiBold, 90, TextAlignment.Center);
        new Led(this, 1462, 255, Color.FromArgb(255, 235, 60, 50)).Set(false);
        Tip(1462, 255, 20, "+48 V · lights when the rear phantom-power switch is on. It is a hardware switch, so this app cannot read it.");

        Jack(1560, 214, 38);
        Text("", 1542, 288, 26, FontWeights.Normal, 36, TextAlignment.Center, "Segoe Fluent Icons");
        Tip(1560, 214, 40, "Headphones · 1/4\" stereo, level set by OUTPUT.");
    }

    /// <summary>Live state. Levels are linear peaks (0..1); tip explains the STATUS light.</summary>
    public void Update(LinkState state, float in1, float in2, string status, string tip)
    {
        bool connected = state != LinkState.Offline;
        _statusLed.SetColor(state switch { LinkState.Running => Theme.Green, LinkState.Ready => Theme.Amber, _ => Theme.Red });
        if (_statusTip != tip)
        {
            _statusTip = tip;
            ToolTipService.SetToolTip(_statusHit, tip + "\nClick for troubleshooting.");
        }
        SetLadder(_ladder1, connected ? in1 : 0);
        SetLadder(_ladder2, connected ? in2 : 0);
        if (_status.Text != status) _status.Text = status;
    }

    /// <summary>Dark cap colours shared by the push buttons and the latching switches.</summary>
    private static void StyleCap(ResourceDictionary r, string prefix)
    {
        var cap = Vertical("#3A3E45", "#17191C");
        r[prefix + "Background"] = cap;
        r[prefix + "BackgroundPointerOver"] = Vertical("#474C54", "#1E2024");
        r[prefix + "BackgroundPressed"] = Vertical("#141518", "#25282D");
        r[prefix + "BackgroundDisabled"] = cap;
        foreach (var k in new[] { "BorderBrush", "BorderBrushPointerOver", "BorderBrushPressed", "BorderBrushDisabled" })
            r[prefix + k] = new SolidColorBrush(Color.FromArgb(255, 8, 8, 9));
        foreach (var k in new[] { "Foreground", "ForegroundPointerOver", "ForegroundPressed" })
            r[prefix + k] = new SolidColorBrush(Ink);
        r[prefix + "ForegroundDisabled"] = new SolidColorBrush(Color.FromArgb(140, Ink.R, Ink.G, Ink.B));
        if (prefix != "ToggleButton") return;
        // Latched: the cap sits pressed in.
        foreach (var state in new[] { "Checked", "CheckedPointerOver", "CheckedPressed" })
        {
            r["ToggleButtonBackground" + state] = Vertical("#141518", "#2A2D33");
            r["ToggleButtonBorderBrush" + state] = new SolidColorBrush(Color.FromArgb(255, 8, 8, 9));
            r["ToggleButtonForeground" + state] = new SolidColorBrush(Ink);
        }
    }

    private Button PushButton(string text, string glyph, double x, double y, string tip)
    {
        // A metal bezel around a dark cap, as on the unit; the cap is a real Button (hover, press, keyboard).
        Add(new Rectangle { Width = 150, Height = 58, RadiusX = 12, RadiusY = 12, Fill = Vertical("#9DA2A9", "#3D4148") }, x, y);
        var content = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 10 };
        content.Children.Add(new FontIcon { Glyph = glyph, FontSize = 18 });
        content.Children.Add(new TextBlock { Text = text, FontSize = 16, CharacterSpacing = 120, FontWeight = FontWeights.SemiBold, VerticalAlignment = VerticalAlignment.Center });
        var b = new Button { Content = content, Width = 140, Height = 48, CornerRadius = new CornerRadius(8), Padding = new Thickness(0), Foreground = new SolidColorBrush(Ink) };
        StyleCap(b.Resources, "Button");
        ToolTipService.SetToolTip(b, tip);
        return Add(b, x + 5, y + 5);
    }

    /// <summary>
    /// Latching push button in a metal bezel, with a lamp that lights amber while it is on.
    /// </summary>
    public sealed class HwSwitch
    {
        private readonly ToggleButton _button;
        private readonly Ellipse _lamp, _glow;
        private static readonly Color Lit = Color.FromArgb(255, 255, 178, 60);

        /// <summary>The user flipped it (not raised by Set).</summary>
        public event Action<bool>? Toggled;
        /// <summary>Its state changed, from the user or from Set.</summary>
        public event Action<bool>? Changed;

        internal HwSwitch(DeviceView v, string text, double x, double y, double w, double h, double radius, string tip)
        {
            v.Add(new Rectangle { Width = w, Height = h, RadiusX = radius, RadiusY = radius, Fill = Vertical("#9DA2A9", "#3D4148") }, x, y);
            var content = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 9, HorizontalAlignment = HorizontalAlignment.Center };
            var lamp = new Grid { Width = 26, Height = 26 };
            _glow = new Ellipse { Width = 26, Height = 26, Opacity = 0, Fill = Glow(Lit) };
            _lamp = new Ellipse { Width = 10, Height = 10, Stroke = new SolidColorBrush(Color.FromArgb(255, 0, 0, 0)), StrokeThickness = 1 };
            lamp.Children.Add(_glow);
            lamp.Children.Add(_lamp);
            content.Children.Add(lamp);
            if (text.Length > 0)
                content.Children.Add(new TextBlock { Text = text, FontSize = 16, CharacterSpacing = 120, FontWeight = FontWeights.SemiBold, VerticalAlignment = VerticalAlignment.Center });
            _button = new ToggleButton
            {
                Content = content, Width = w - 10, Height = h - 10, Padding = new Thickness(0),
                CornerRadius = new CornerRadius(radius - 4), Foreground = new SolidColorBrush(Ink),
                HorizontalContentAlignment = HorizontalAlignment.Center,
            };
            StyleCap(_button.Resources, "ToggleButton");
            ToolTipService.SetToolTip(_button, tip);
            _button.Click += (_, _) =>
            {
                bool on = _button.IsChecked == true;
                Show(on);
                Toggled?.Invoke(on);
            };
            v.Add(_button, x + 5, y + 5);
            Show(false);
        }

        public bool IsOn => _button.IsChecked == true;

        public void Set(bool on)
        {
            if ((_button.IsChecked == true) == on && _lamp.Fill is not null) return;
            _button.IsChecked = on;
            Show(on);
        }

        private void Show(bool on)
        {
            _lamp.Fill = new SolidColorBrush(on ? Lit : Color.FromArgb(255, 74, 62, 44));
            _glow.Opacity = on ? 1 : 0;
            Changed?.Invoke(on);
        }
    }

    /// <summary>
    /// A knob on the faceplate that works: drag up/down (Shift = fine), scroll, double-click for the
    /// default. Only the pointer moves (a render transform). While it is used, its caption shows the
    /// value for a moment.
    /// </summary>
    public sealed class HwKnob
    {
        private const double Range = 150; // degrees each side of 12 o'clock, as the tick ring
        private readonly RotateTransform _turn;
        private readonly List<UIElement> _parts;
        private readonly TextBlock _caption;
        private readonly string _captionText;
        private readonly DispatcherQueueTimer _restore;
        private double _min, _max = 1, _default, _v;
        private bool _dragging;
        private double _dragY, _dragValue;

        public Func<double, string> Format { get; set; } = v => v.ToString("0.0");
        /// <summary>The user turned it (not raised by SetValue).</summary>
        public event Action<double>? Changed;

        internal HwKnob(DeviceView v, double cx, double cy, double r, TextBlock caption, string tip)
        {
            int before = v._c.Children.Count;
            var pointer = v.DrawKnob(cx, cy, r);
            _parts = v._c.Children.Skip(before).ToList();
            _turn = new RotateTransform { CenterX = pointer.Width / 2, CenterY = cy - Canvas.GetTop(pointer) };
            pointer.RenderTransform = _turn;
            _caption = caption;
            _captionText = caption.Text;
            _restore = DispatcherQueue.GetForCurrentThread().CreateTimer();
            _restore.Interval = TimeSpan.FromSeconds(1.2);
            _restore.IsRepeating = false;
            _restore.Tick += (_, _) => _caption.Text = _captionText;

            // The hit area covers the knob and its tick ring.
            var hit = new Ellipse { Width = 2 * (r + 18), Height = 2 * (r + 18), Fill = new SolidColorBrush(Colors.Transparent) };
            ToolTipService.SetToolTip(hit, tip);
            hit.PointerPressed += (_, e) =>
            {
                _dragging = true;
                _dragY = e.GetCurrentPoint(null).Position.Y;
                _dragValue = _v;
                hit.CapturePointer(e.Pointer);
                e.Handled = true;
            };
            hit.PointerMoved += (_, e) =>
            {
                if (!_dragging) return;
                // 200 screen px of travel covers the full range; Shift = 5x finer.
                double perPixel = (_max - _min) / 200 / (e.KeyModifiers.HasFlag(Windows.System.VirtualKeyModifiers.Shift) ? 5 : 1);
                Turn(_dragValue + (_dragY - e.GetCurrentPoint(null).Position.Y) * perPixel);
            };
            hit.PointerReleased += (_, e) => { _dragging = false; hit.ReleasePointerCapture(e.Pointer); };
            hit.PointerCaptureLost += (_, _) => _dragging = false;
            hit.PointerWheelChanged += (_, e) =>
            {
                int d = e.GetCurrentPoint(hit).Properties.MouseWheelDelta > 0 ? 1 : -1;
                bool fine = e.KeyModifiers.HasFlag(Windows.System.VirtualKeyModifiers.Shift);
                Turn(_v + d * (_max - _min) / (fine ? 200 : 40));
                e.Handled = true;
            };
            hit.DoubleTapped += (_, _) => Turn(_default);
            v.Add(hit, cx - r - 18, cy - r - 18);
            _parts.Add(hit);
        }

        public bool Visible
        {
            set { foreach (var p in _parts) p.Visibility = value ? Visibility.Visible : Visibility.Collapsed; }
        }

        public void Configure(double min, double max, double defaultValue)
        {
            _min = min;
            _max = max > min ? max : min + 1;
            _default = defaultValue;
            SetValue(_v);
        }

        public void SetValue(double v)
        {
            _v = Math.Clamp(v, _min, _max);
            _turn.Angle = -Range + 2 * Range * (_v - _min) / (_max - _min);
        }

        private void Turn(double v)
        {
            SetValue(v);
            _caption.Text = Format(_v);
            _restore.Stop();
            _restore.Start();
            Changed?.Invoke(_v);
        }
    }

    private static void SetLadder(Led[] l, float peak)
    {
        l[2].Set(peak > 0.0316f); // -30 dBFS
        l[1].Set(peak > 0.501f);  // -6 dBFS
        l[0].Set(peak > 0.944f);  // -0.5 dBFS: clipping
    }

    // --- drawing --------------------------------------------------------------------------

    private Led[] Ladder(double x)
    {
        string[] labels = ["CLIP", "-6", "-30"];
        Color[] colors = [Color.FromArgb(255, 255, 60, 50), Color.FromArgb(255, 255, 205, 40), Color.FromArgb(255, 60, 235, 110)];
        var leds = new Led[3];
        for (int i = 0; i < 3; i++)
        {
            double y = 150 + i * 42;
            Text(labels[i], x, y - 13, 20, FontWeights.SemiBold, 64, TextAlignment.Right);
            leds[i] = new Led(this, x + 84, y, colors[i]);
        }
        Tip(x + 50, 192, 60, "Level lights (live from the engine): -30 = signal present, -6 = loud, CLIP = too hot, turn GAIN down.");
        return leds;
    }

    private T Add<T>(T e, double x, double y) where T : UIElement
    {
        Canvas.SetLeft(e, x);
        Canvas.SetTop(e, y);
        _c.Children.Add(e);
        return e;
    }

    private TextBlock Text(string text, double x, double y, double size, FontWeight weight, double width = 0,
                           TextAlignment align = TextAlignment.Left, string? font = null)
    {
        var t = new TextBlock { Text = text, FontSize = size, FontWeight = weight, CharacterSpacing = 40, Foreground = new SolidColorBrush(Ink), TextAlignment = align, LineHeight = size * 1.15 };
        if (width > 0) t.Width = width;
        if (font is not null) t.FontFamily = new FontFamily(font);
        return Add(t, x, y);
    }

    private TextBlock Caption(string text, double cx) => Text(text, cx - 100, 300, 22, FontWeights.SemiBold, 200, TextAlignment.Center);

    private static Color Hex(string h) => Color.FromArgb(255, Convert.ToByte(h[1..3], 16), Convert.ToByte(h[3..5], 16), Convert.ToByte(h[5..7], 16));

    private static LinearGradientBrush Vertical(string top, string bottom)
    {
        var b = new LinearGradientBrush { StartPoint = new Point(0, 0), EndPoint = new Point(0, 1) };
        b.GradientStops.Add(new GradientStop { Color = Hex(top), Offset = 0 });
        b.GradientStops.Add(new GradientStop { Color = Hex(bottom), Offset = 1 });
        return b;
    }

    private Ellipse Circle(double cx, double cy, double r, Brush fill, Brush? stroke = null, double thickness = 0) =>
        Add(new Ellipse { Width = 2 * r, Height = 2 * r, Fill = fill, Stroke = stroke, StrokeThickness = thickness }, cx - r, cy - r);

    private void Jack(double cx, double cy, double r)
    {
        Circle(cx, cy, r + 4, new SolidColorBrush(Color.FromArgb(255, 8, 8, 10)));
        Circle(cx, cy, r, Vertical("#F2F4F6", "#7D828A"));
        Circle(cx, cy, r * 0.74, Vertical("#2B2E33", "#0C0D0F"));
        Circle(cx, cy, r * 0.5, new SolidColorBrush(Color.FromArgb(255, 4, 4, 5)));
    }

    private void Screw(double cx, double cy)
    {
        Circle(cx, cy, 13, Vertical("#EEF0F2", "#8A8F96"));
        Add(new Rectangle { Width = 14, Height = 3, Fill = new SolidColorBrush(Color.FromArgb(255, 70, 74, 80)) }, cx - 7, cy - 1.5);
        Add(new Rectangle { Width = 3, Height = 14, Fill = new SolidColorBrush(Color.FromArgb(255, 70, 74, 80)) }, cx - 1.5, cy - 7);
    }

    private void ComboJack(double cx, double cy)
    {
        Circle(cx, cy, 92, Vertical("#F0F2F4", "#80858D"));
        Screw(cx - 74, cy - 74);
        Screw(cx + 74, cy + 74);
        Circle(cx, cy, 78, Vertical("#33363B", "#0D0E10"), new SolidColorBrush(Color.FromArgb(255, 60, 63, 68)), 2);
        Circle(cx, cy, 58, new SolidColorBrush(Color.FromArgb(255, 20, 21, 24)));
        Circle(cx, cy, 20, new SolidColorBrush(Color.FromArgb(255, 3, 3, 4)));      // 1/4" TRS
        foreach (var (dx, dy) in new[] { (-34.0, -18.0), (34.0, -18.0), (0.0, 38.0) }) // XLR pins
            Circle(cx + dx, cy + dy, 10, new SolidColorBrush(Color.FromArgb(255, 3, 3, 4)));
    }

    /// <summary>Draws a knob (r = 58 is the unit's big knobs) and returns its pointer.</summary>
    private Rectangle DrawKnob(double cx, double cy, double r)
    {
        double k = r / 58;
        // Tick ring around the knob, as on the unit.
        for (int i = 0; i <= 20; i++)
        {
            if (k < 0.5 && i % 2 == 1) continue; // small knobs: fewer ticks
            double a = (-150 + 300.0 * i / 20 - 90) * Math.PI / 180;
            _c.Children.Add(new Line
            {
                X1 = cx + (r + 8 * k) * Math.Cos(a), Y1 = cy + (r + 8 * k) * Math.Sin(a),
                X2 = cx + (r + 16 * Math.Max(k, 0.6)) * Math.Cos(a), Y2 = cy + (r + 16 * Math.Max(k, 0.6)) * Math.Sin(a),
                Stroke = new SolidColorBrush(Color.FromArgb(200, 225, 228, 232)), StrokeThickness = i % 5 == 0 ? 3 : 2,
            });
        }
        Circle(cx, cy, r + 5 * k, new SolidColorBrush(Color.FromArgb(255, 6, 6, 8)));
        Circle(cx, cy, r, Vertical("#4C5159", "#121316"), new SolidColorBrush(Color.FromArgb(255, 95, 99, 106)), 2);
        Circle(cx, cy, r * 0.8, Vertical("#2A2D32", "#16181B"));
        double w = Math.Max(3, 7 * k), h = 38 * k;
        return Add(new Rectangle { Width = w, Height = h, RadiusX = w / 2, RadiusY = w / 2, Fill = new SolidColorBrush(Colors.White) }, cx - w / 2, cy - r + 8 * k);
    }

    private static RadialGradientBrush Glow(Color c)
    {
        var glow = new RadialGradientBrush();
        glow.GradientStops.Add(new GradientStop { Color = Color.FromArgb(170, c.R, c.G, c.B), Offset = 0 });
        glow.GradientStops.Add(new GradientStop { Color = Color.FromArgb(0, c.R, c.G, c.B), Offset = 1 });
        return glow;
    }

    private void Divider(double x) =>
        Add(new Rectangle { Width = 2, Height = 210, Fill = new SolidColorBrush(Color.FromArgb(90, 255, 255, 255)) }, x, 110);

    private void Tip(double cx, double cy, double r, string text)
    {
        // Invisible hit area so hovering any part of the drawing explains it.
        var hit = new Ellipse { Width = 2 * r, Height = 2 * r, Fill = new SolidColorBrush(Colors.Transparent) };
        ToolTipService.SetToolTip(hit, text);
        Add(hit, cx - r, cy - r);
    }

    private sealed class Led
    {
        private readonly Ellipse _glow, _lamp;
        private readonly Brush _on, _off;
        private bool? _state;
        private Color _color;

        public Led(DeviceView v, double cx, double cy, Color color)
        {
            _on = new SolidColorBrush(color);
            _off = new SolidColorBrush(Color.FromArgb(255, (byte)(color.R / 5 + 18), (byte)(color.G / 5 + 18), (byte)(color.B / 5 + 18)));
            var glow = new RadialGradientBrush();
            glow.GradientStops.Add(new GradientStop { Color = Color.FromArgb(170, color.R, color.G, color.B), Offset = 0 });
            glow.GradientStops.Add(new GradientStop { Color = Color.FromArgb(0, color.R, color.G, color.B), Offset = 1 });
            _glow = v.Circle(cx, cy, 24, glow);
            _glow.Opacity = 0;
            _lamp = v.Circle(cx, cy, 8, _off, new SolidColorBrush(Color.FromArgb(255, 0, 0, 0)), 1.5);
        }

        public void Set(bool on)
        {
            if (_state == on) return;
            _state = on;
            _lamp.Fill = on ? _on : _off;
            _glow.Opacity = on ? 1 : 0;
        }

        /// <summary>Always lit, in a colour that carries meaning (the STATUS light).</summary>
        public void SetColor(Color c)
        {
            if (_state == true && _color == c) return;
            _state = true;
            _color = c;
            _lamp.Fill = new SolidColorBrush(c);
            var glow = new RadialGradientBrush();
            glow.GradientStops.Add(new GradientStop { Color = Color.FromArgb(170, c.R, c.G, c.B), Offset = 0 });
            glow.GradientStops.Add(new GradientStop { Color = Color.FromArgb(0, c.R, c.G, c.B), Offset = 1 });
            _glow.Fill = glow;
            _glow.Opacity = 1;
        }
    }
}
