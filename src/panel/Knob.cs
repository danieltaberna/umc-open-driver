using Microsoft.UI;
using Microsoft.UI.Input;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Windows.Foundation;
using Windows.UI;
using Path = Microsoft.UI.Xaml.Shapes.Path;

namespace Umc22Panel;

/// <summary>
/// Rotary knob, analog style: printed scale with an amber value arc, knurled skirt, metal cap,
/// ivory pointer, and the value in a small LCD.
/// Drag up/down (Shift for fine), scroll the wheel, or double-click to reset.
/// Keyboard: arrows / Page Up/Down / Home / End.
/// </summary>
public sealed partial class Knob : Grid
{
    private const double StartAngle = -135, Sweep = 270;
    private readonly double _size;
    private readonly Path _arc;
    private readonly RotateTransform _pointer = new();
    private readonly TextBlock _value, _label;
    private double _min, _max, _default, _v;
    private Point _dragStart;
    private double _dragValue;
    private bool _dragging;

    public Func<double, string> Format { get; set; } = v => v.ToString("0.0");
    public event Action<double>? ValueChanged;

    public Knob(string label, double min, double max, double value, double defaultValue, double size = 110)
    {
        _size = size;
        _min = min;
        _max = max;
        _default = defaultValue;
        IsTabStop = true;
        UseSystemFocusVisuals = true;
        RowDefinitions.Add(new RowDefinition { Height = new GridLength(size) });
        RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });

        var face = new Grid { Width = size, Height = size, Background = new SolidColorBrush(Colors.Transparent) };
        double c = size / 2, rArc = size / 2 - 3, rTick = size * 0.445, rSkirt = size * 0.36, rCap = size * 0.25;

        // Scale: dark track with the amber value arc, then printed ticks inside it.
        face.Children.Add(new Path { Data = ArcGeometry(c, rArc, StartAngle, Sweep), Stroke = Theme.Solid(Color.FromArgb(255, 34, 35, 38)), StrokeThickness = 3, StrokeStartLineCap = PenLineCap.Round, StrokeEndLineCap = PenLineCap.Round });
        _arc = new Path { Stroke = Theme.Solid(Theme.Amber), StrokeThickness = 3, StrokeStartLineCap = PenLineCap.Round, StrokeEndLineCap = PenLineCap.Round };
        face.Children.Add(_arc);
        for (int i = 0; i <= 10; i++)
            face.Children.Add(Radial(c, rTick, i % 5 == 0 ? 2 : 1.2, size * (i % 5 == 0 ? 0.05 : 0.035), StartAngle + Sweep * i / 10, Color.FromArgb((byte)(i % 5 == 0 ? 200 : 130), Theme.Ivory.R, Theme.Ivory.G, Theme.Ivory.B)));

        // Knob: shadow, knurled black skirt, brushed metal cap.
        face.Children.Add(new Ellipse { Width = 2 * rSkirt + 6, Height = 2 * rSkirt + 6, Fill = new SolidColorBrush(Color.FromArgb(160, 0, 0, 0)), Margin = new Thickness(0, 4, 0, 0) });
        face.Children.Add(new Ellipse { Width = 2 * rSkirt, Height = 2 * rSkirt, Fill = Theme.Vertical(Color.FromArgb(255, 48, 49, 52), Color.FromArgb(255, 12, 12, 13)), Stroke = new SolidColorBrush(Color.FromArgb(255, 0, 0, 0)), StrokeThickness = 1 });
        for (int i = 0; i < 36; i++)
            face.Children.Add(Radial(c, rSkirt - 1, 1, size * 0.05, i * 10, Color.FromArgb(34, 255, 255, 255)));
        var cap = new RadialGradientBrush { GradientOrigin = new Point(0.35, 0.28), Center = new Point(0.45, 0.4), RadiusX = 0.75, RadiusY = 0.75 };
        cap.GradientStops.Add(new GradientStop { Color = Color.FromArgb(255, 128, 131, 137), Offset = 0 });
        cap.GradientStops.Add(new GradientStop { Color = Color.FromArgb(255, 58, 60, 64), Offset = 0.55 });
        cap.GradientStops.Add(new GradientStop { Color = Color.FromArgb(255, 26, 27, 29), Offset = 1 });
        face.Children.Add(new Ellipse { Width = 2 * rCap, Height = 2 * rCap, Fill = cap, Stroke = new SolidColorBrush(Color.FromArgb(255, 8, 8, 9)), StrokeThickness = 1 });

        // Pointer: an ivory line across the skirt, the only part that moves.
        var pointer = new Rectangle { Width = 2.5, Height = rSkirt * 0.62, RadiusX = 1.25, RadiusY = 1.25, Fill = Theme.Solid(Theme.Ivory), HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Top, Margin = new Thickness(0, c - rSkirt + 3, 0, 0) };
        _pointer.CenterX = 1.25;
        _pointer.CenterY = rSkirt - 3;
        pointer.RenderTransform = _pointer;
        face.Children.Add(pointer);
        Children.Add(face);

        // Small knobs (the rack's channel strip) get a smaller readout so a row of them stays narrow.
        bool small = size < 70;
        _value = Theme.LcdText("", small ? 9.5 : 12);
        var lcd = Theme.Lcd(_value, small ? new Thickness(5, 1, 5, 1) : new Thickness(8, 2, 8, 2));
        lcd.HorizontalAlignment = HorizontalAlignment.Center;
        lcd.Margin = new Thickness(0, small ? 2 : 4, 0, 0);
        _label = Theme.Legend(label, small ? 9 : 11, 0.75);
        _label.CharacterSpacing = small ? 80 : 160;
        _label.HorizontalAlignment = HorizontalAlignment.Center;
        _label.Margin = new Thickness(0, small ? 4 : 7, 0, 0);
        SetRow(lcd, 1);
        SetRow(_label, 2);
        Children.Add(lcd);
        Children.Add(_label);

        PointerPressed += OnPressed;
        PointerMoved += OnMoved;
        PointerReleased += (_, e) => { _dragging = false; ReleasePointerCapture(e.Pointer); };
        PointerCaptureLost += (_, _) => _dragging = false;
        PointerWheelChanged += (_, e) =>
        {
            var d = e.GetCurrentPoint(this).Properties.MouseWheelDelta;
            Step(d > 0 ? 1 : -1, e.KeyModifiers.HasFlag(Windows.System.VirtualKeyModifiers.Shift));
            e.Handled = true;
        };
        DoubleTapped += (_, _) => SetValue(_default, notify: true);
        KeyDown += OnKey;
        ProtectedCursor = InputSystemCursor.Create(InputSystemCursorShape.SizeNorthSouth);
        SetValue(value, notify: false);
    }

    public double Value => _v;

    public void SetValue(double v, bool notify)
    {
        v = Math.Clamp(v, _min, _max);
        _v = v;
        double frac = _max > _min ? (v - _min) / (_max - _min) : 0;
        _arc.Data = frac > 0.002 ? ArcGeometry(_size / 2, _size / 2 - 3, StartAngle, Sweep * frac) : null;
        _pointer.Angle = StartAngle + Sweep * frac;
        _value.Text = Format(v);
        if (notify) ValueChanged?.Invoke(v);
    }

    private void Step(int direction, bool fine) => SetValue(_v + direction * (_max - _min) / (fine ? 200 : 40), notify: true);

    private void OnPressed(object sender, PointerRoutedEventArgs e)
    {
        Focus(FocusState.Pointer);
        _dragging = true;
        _dragStart = e.GetCurrentPoint(this).Position;
        _dragValue = _v;
        CapturePointer(e.Pointer);
        e.Handled = true;
    }

    private void OnMoved(object sender, PointerRoutedEventArgs e)
    {
        if (!_dragging) return;
        var p = e.GetCurrentPoint(this).Position;
        // 200 px of travel covers the full range; Shift = 5x finer.
        double perPixel = (_max - _min) / 200 / (e.KeyModifiers.HasFlag(Windows.System.VirtualKeyModifiers.Shift) ? 5 : 1);
        SetValue(_dragValue + (_dragStart.Y - p.Y) * perPixel, notify: true);
    }

    private void OnKey(object sender, KeyRoutedEventArgs e)
    {
        switch (e.Key)
        {
            case Windows.System.VirtualKey.Up: case Windows.System.VirtualKey.Right: Step(1, true); break;
            case Windows.System.VirtualKey.Down: case Windows.System.VirtualKey.Left: Step(-1, true); break;
            case Windows.System.VirtualKey.PageUp: Step(1, false); break;
            case Windows.System.VirtualKey.PageDown: Step(-1, false); break;
            case Windows.System.VirtualKey.Home: SetValue(_min, true); break;
            case Windows.System.VirtualKey.End: SetValue(_max, true); break;
            default: return;
        }
        e.Handled = true;
    }

    /// <summary>A short radial mark at radius r (outer end), drawn at the top and rotated into place.</summary>
    private static Rectangle Radial(double c, double r, double width, double length, double angle, Color color)
    {
        var mark = new Rectangle { Width = width, Height = length, Fill = new SolidColorBrush(color), HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Top, Margin = new Thickness(0, c - r, 0, 0), IsHitTestVisible = false };
        mark.RenderTransform = new RotateTransform { Angle = angle, CenterX = width / 2, CenterY = r };
        return mark;
    }

    private static Point Polar(double c, double r, double angleDeg)
    {
        double a = (angleDeg - 90) * Math.PI / 180; // 0 deg = 12 o'clock, clockwise
        return new Point(c + r * Math.Cos(a), c + r * Math.Sin(a));
    }

    private static Geometry ArcGeometry(double c, double r, double start, double sweep)
    {
        var fig = new PathFigure { StartPoint = Polar(c, r, start), IsClosed = false, IsFilled = false };
        fig.Segments.Add(new ArcSegment
        {
            Point = Polar(c, r, start + sweep),
            Size = new Size(r, r),
            SweepDirection = SweepDirection.Clockwise,
            IsLargeArc = sweep > 180,
        });
        var g = new PathGeometry();
        g.Figures.Add(fig);
        return g;
    }
}
