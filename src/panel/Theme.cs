using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Shapes;
using Windows.Foundation;
using Windows.UI;

namespace Umc22Panel;

/// <summary>
/// The "modern analog" look: dark anodized faceplates with screws, ivory legends, amber lamps and
/// LCD readouts. Also theme resource lookups that fall back instead of throwing when a key is missing.
/// </summary>
public static partial class Theme
{
    public static readonly Color Ivory = Color.FromArgb(255, 233, 227, 211);
    public static readonly Color Amber = Color.FromArgb(255, 242, 165, 65);
    public static readonly Color AmberLcd = Color.FromArgb(255, 255, 184, 77);
    public static readonly Color Green = Color.FromArgb(255, 61, 220, 132);
    public static readonly Color Yellow = Color.FromArgb(255, 242, 193, 78);
    public static readonly Color Red = Color.FromArgb(255, 255, 77, 61);
    public static readonly Color PlateTop = Color.FromArgb(255, 36, 37, 40);
    public static readonly Color PlateBottom = Color.FromArgb(255, 25, 26, 28);
    public static readonly Color PlateEdge = Color.FromArgb(255, 48, 50, 54);
    public static readonly Color Well = Color.FromArgb(255, 10, 10, 11);

    public static Brush Brush(string key, Color fallback) =>
        Application.Current.Resources.TryGetValue(key, out var v) && v is Brush b ? b : new SolidColorBrush(fallback);

    public static Style? Style(string key) =>
        Application.Current.Resources.TryGetValue(key, out var v) ? v as Style : null;

    public static SolidColorBrush Solid(Color c) => new(c);

    public static LinearGradientBrush Vertical(Color top, Color bottom)
    {
        var b = new LinearGradientBrush { StartPoint = new Point(0, 0), EndPoint = new Point(0, 1) };
        b.GradientStops.Add(new GradientStop { Color = top, Offset = 0 });
        b.GradientStops.Add(new GradientStop { Color = bottom, Offset = 1 });
        return b;
    }

    /// <summary>Printed legend: small ivory capitals with wide letter spacing.</summary>
    public static TextBlock Legend(string text, double size = 11, double opacity = 0.7) => new()
    {
        Text = text.ToUpperInvariant(),
        FontSize = size,
        CharacterSpacing = 160,
        FontWeight = Microsoft.UI.Text.FontWeights.SemiBold,
        Foreground = Solid(Ivory),
        Opacity = opacity,
    };

    /// <summary>
    /// Anodized faceplate with a screw in each corner. The content sits in a padded grid so the
    /// screws never overlap it.
    /// </summary>
    public static Border Plate(UIElement content, Thickness padding, double radius = 10, bool screws = true)
    {
        var grid = new Grid();
        grid.Children.Add(new Border { Child = content, Padding = padding });
        if (screws)
            foreach (var (h, v) in new[] { (HorizontalAlignment.Left, VerticalAlignment.Top), (HorizontalAlignment.Right, VerticalAlignment.Top),
                                           (HorizontalAlignment.Left, VerticalAlignment.Bottom), (HorizontalAlignment.Right, VerticalAlignment.Bottom) })
                grid.Children.Add(Screw(h, v));
        return new Border
        {
            Child = grid,
            CornerRadius = new CornerRadius(radius),
            Background = Vertical(PlateTop, PlateBottom),
            BorderBrush = Vertical(Color.FromArgb(255, 62, 64, 69), Color.FromArgb(255, 20, 21, 23)),
            BorderThickness = new Thickness(1),
        };
    }

    private static Grid Screw(HorizontalAlignment h, VerticalAlignment v)
    {
        var g = new Grid { Width = 9, Height = 9, Margin = new Thickness(7), HorizontalAlignment = h, VerticalAlignment = v, IsHitTestVisible = false };
        g.Children.Add(new Ellipse { Fill = Vertical(Color.FromArgb(255, 120, 123, 128), Color.FromArgb(255, 44, 46, 50)), Stroke = Solid(Color.FromArgb(255, 12, 12, 13)), StrokeThickness = 1 });
        // Slots at varied angles, as real screws are.
        var slot = new Rectangle { Width = 6, Height = 1.4, Fill = Solid(Color.FromArgb(255, 22, 23, 25)), HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
        slot.RenderTransform = new RotateTransform { Angle = (int)h * 37 + (int)v * 61, CenterX = 3, CenterY = 0.7 };
        g.Children.Add(slot);
        return g;
    }

    // --- 19" rack ------------------------------------------------------------------------------

    /// <summary>Width of a rack rail, and of the ear a unit bolts to it with.</summary>
    public const double RailWidth = 40;

    /// <summary>
    /// A rack: two punched rails with the units stacked between them, their ears screwed onto the
    /// rails. The rails are Canvases (no desired height), so the units alone set the rack's height.
    /// </summary>
    public static Grid Rack(params UIElement[] units)
    {
        var rack = new Grid
        {
            CornerRadius = new CornerRadius(4),
            Background = Solid(Color.FromArgb(255, 9, 9, 10)),
            BorderBrush = Vertical(Color.FromArgb(255, 40, 41, 44), Color.FromArgb(255, 14, 14, 15)),
            BorderThickness = new Thickness(1),
        };
        rack.Children.Add(Rail(HorizontalAlignment.Left));
        rack.Children.Add(Rail(HorizontalAlignment.Right));
        var stack = new StackPanel { Spacing = 3, Padding = new Thickness(0, 12, 0, 12) };
        foreach (var u in units) stack.Children.Add(u);
        rack.Children.Add(stack);
        return rack;
    }

    private static Border Rail(HorizontalAlignment side)
    {
        var holes = new Canvas { IsHitTestVisible = false };
        // EIA spacing: three holes per unit height, drawn far enough for any rack this app builds.
        for (int i = 0; i < 90; i++)
        {
            var hole = new Rectangle { Width = 9, Height = 9, RadiusX = 1.5, RadiusY = 1.5, Fill = Solid(Color.FromArgb(255, 6, 6, 7)), Stroke = Solid(Color.FromArgb(255, 26, 27, 29)), StrokeThickness = 1 };
            Canvas.SetLeft(hole, RailWidth / 2 - 4.5);
            Canvas.SetTop(hole, 6 + (i / 3) * 44 + (i % 3) * 14);
            holes.Children.Add(hole);
        }
        var rail = new Border
        {
            Width = RailWidth,
            HorizontalAlignment = side,
            Background = new LinearGradientBrush
            {
                StartPoint = new Point(0, 0), EndPoint = new Point(1, 0),
                GradientStops =
                {
                    new GradientStop { Color = Color.FromArgb(255, 58, 60, 64), Offset = 0 },
                    new GradientStop { Color = Color.FromArgb(255, 84, 87, 92), Offset = 0.5 },
                    new GradientStop { Color = Color.FromArgb(255, 48, 50, 54), Offset = 1 },
                },
            },
            Child = holes,
        };
        rail.SizeChanged += (_, e) => holes.Clip = new RectangleGeometry { Rect = new Rect(0, 0, e.NewSize.Width, e.NewSize.Height) };
        return rail;
    }

    /// <summary>
    /// A rack unit: one faceplate the full width of the rack, its ears over the rails with a rack
    /// screw each (two on tall units), and the content between the ears.
    /// </summary>
    public static Border RackUnit(UIElement content, Thickness padding, bool tall = true)
    {
        var grid = new Grid();
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(RailWidth) });
        grid.ColumnDefinitions.Add(new ColumnDefinition());
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(RailWidth) });
        var body = new Border { Child = content, Padding = padding };
        Grid.SetColumn(body, 1);
        grid.Children.Add(body);
        foreach (var col in new[] { 0, 2 })
        {
            var ear = new Grid { IsHitTestVisible = false };
            // The bend line where the ear meets the front.
            ear.Children.Add(new Rectangle
            {
                Width = 1, HorizontalAlignment = col == 0 ? HorizontalAlignment.Right : HorizontalAlignment.Left,
                Fill = Solid(Color.FromArgb(255, 14, 14, 15)),
            });
            ear.Children.Add(new Rectangle
            {
                Width = 1, HorizontalAlignment = col == 0 ? HorizontalAlignment.Right : HorizontalAlignment.Left,
                Margin = col == 0 ? new Thickness(0, 0, 1, 0) : new Thickness(1, 0, 0, 0),
                Fill = Solid(Color.FromArgb(28, 255, 255, 255)),
            });
            if (tall)
            {
                ear.Children.Add(RackScrew(VerticalAlignment.Top));
                ear.Children.Add(RackScrew(VerticalAlignment.Bottom));
            }
            else
            {
                ear.Children.Add(RackScrew(VerticalAlignment.Center));
            }
            Grid.SetColumn(ear, col);
            grid.Children.Add(ear);
        }
        return new Border
        {
            Child = grid,
            CornerRadius = new CornerRadius(3),
            Background = Vertical(PlateTop, PlateBottom),
            BorderBrush = Vertical(Color.FromArgb(255, 70, 72, 77), Color.FromArgb(255, 16, 16, 18)),
            BorderThickness = new Thickness(1),
        };
    }

    /// <summary>Cross-head rack screw with a nylon washer.</summary>
    private static Grid RackScrew(VerticalAlignment v)
    {
        var g = new Grid { Width = 16, Height = 16, Margin = new Thickness(0, 12, 0, 12), HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = v };
        g.Children.Add(new Ellipse { Fill = Solid(Color.FromArgb(255, 12, 12, 13)) });
        g.Children.Add(new Ellipse { Margin = new Thickness(1.5), Fill = Vertical(Color.FromArgb(255, 176, 179, 184), Color.FromArgb(255, 70, 73, 78)), Stroke = Solid(Color.FromArgb(255, 20, 20, 22)), StrokeThickness = 0.8 });
        double angle = v switch { VerticalAlignment.Top => 12, VerticalAlignment.Bottom => -23, _ => 34 };
        foreach (var a in new[] { angle, angle + 90 })
            g.Children.Add(new Rectangle
            {
                Width = 7.5, Height = 1.6, Fill = Solid(Color.FromArgb(255, 40, 42, 46)),
                HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center,
                RenderTransform = new RotateTransform { Angle = a, CenterX = 3.75, CenterY = 0.8 },
            });
        return g;
    }

    /// <summary>Thin engraved line between the sections of one rack unit.</summary>
    public static Grid Groove() => new()
    {
        Width = 2,
        Margin = new Thickness(0, 4, 0, 4),
        Children =
        {
            new Rectangle { Width = 1, HorizontalAlignment = HorizontalAlignment.Left, Fill = Solid(Color.FromArgb(255, 12, 12, 13)) },
            new Rectangle { Width = 1, HorizontalAlignment = HorizontalAlignment.Right, Fill = Solid(Color.FromArgb(22, 255, 255, 255)) },
        },
    };

    /// <summary>Recessed LCD window with amber text.</summary>
    public static Border Lcd(UIElement content, Thickness? padding = null) => new()
    {
        Child = content,
        Padding = padding ?? new Thickness(12, 8, 12, 8),
        CornerRadius = new CornerRadius(6),
        Background = Vertical(Color.FromArgb(255, 6, 6, 6), Color.FromArgb(255, 17, 16, 13)),
        BorderBrush = Vertical(Color.FromArgb(255, 0, 0, 0), Color.FromArgb(255, 58, 60, 64)),
        BorderThickness = new Thickness(1),
    };

    public static TextBlock LcdText(string text = "–", double size = 15) => new()
    {
        Text = text,
        FontSize = size,
        FontFamily = new FontFamily("Cascadia Mono, Consolas"),
        Foreground = Solid(AmberLcd),
    };

    /// <summary>Round status lamp with a soft glow.</summary>
    public sealed partial class Lamp : Grid
    {
        private readonly Ellipse _glow, _lamp;
        private Color _color;

        public Lamp(double size = 10)
        {
            Width = Height = size * 2.6;
            _glow = new Ellipse { Width = size * 2.6, Height = size * 2.6, IsHitTestVisible = false };
            _lamp = new Ellipse { Width = size, Height = size, Stroke = Solid(Color.FromArgb(255, 0, 0, 0)), StrokeThickness = 1 };
            Children.Add(_glow);
            Children.Add(_lamp);
            Set(Color.FromArgb(255, 110, 110, 110), false);
        }

        public void Set(Color c, bool glow)
        {
            if (c == _color && (_glow.Opacity > 0) == glow) return;
            _color = c;
            _lamp.Fill = new RadialGradientBrush
            {
                GradientOrigin = new Point(0.35, 0.3),
                GradientStops =
                {
                    new GradientStop { Color = Color.FromArgb(255, (byte)Math.Min(255, c.R + 70), (byte)Math.Min(255, c.G + 70), (byte)Math.Min(255, c.B + 70)), Offset = 0 },
                    new GradientStop { Color = c, Offset = 0.55 },
                    new GradientStop { Color = Color.FromArgb(255, (byte)(c.R / 2), (byte)(c.G / 2), (byte)(c.B / 2)), Offset = 1 },
                },
            };
            var g = new RadialGradientBrush();
            g.GradientStops.Add(new GradientStop { Color = Color.FromArgb(120, c.R, c.G, c.B), Offset = 0 });
            g.GradientStops.Add(new GradientStop { Color = Color.FromArgb(0, c.R, c.G, c.B), Offset = 1 });
            _glow.Fill = g;
            _glow.Opacity = glow ? 1 : 0;
        }
    }

    /// <summary>Hardware-style push button: dark cap, ivory legend, optional icon.</summary>
    public static Button HardButton(string text, string? glyph = null)
    {
        var content = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
        if (glyph is not null) content.Children.Add(new FontIcon { Glyph = glyph, FontSize = 13 });
        content.Children.Add(new TextBlock { Text = text.ToUpperInvariant(), FontSize = 11, CharacterSpacing = 120, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold, VerticalAlignment = VerticalAlignment.Center });
        var b = new Button
        {
            Content = content,
            Padding = new Thickness(14, 8, 14, 8),
            CornerRadius = new CornerRadius(6),
            Foreground = Solid(Ivory),
        };
        StyleCap(b.Resources);
        return b;
    }

    /// <summary>Lightweight styling shared by HardButton and the lamp toggles.</summary>
    public static void StyleCap(ResourceDictionary r)
    {
        var cap = Vertical(Color.FromArgb(255, 52, 54, 58), Color.FromArgb(255, 33, 34, 37));
        var capHover = Vertical(Color.FromArgb(255, 62, 64, 69), Color.FromArgb(255, 40, 41, 45));
        var capPressed = Vertical(Color.FromArgb(255, 26, 27, 29), Color.FromArgb(255, 36, 37, 40));
        var edge = Vertical(Color.FromArgb(255, 78, 80, 85), Color.FromArgb(255, 14, 14, 15));
        foreach (var prefix in new[] { "Button", "ToggleButton" })
        {
            r[prefix + "Background"] = cap;
            r[prefix + "BackgroundPointerOver"] = capHover;
            r[prefix + "BackgroundPressed"] = capPressed;
            r[prefix + "BorderBrush"] = edge;
            r[prefix + "BorderBrushPointerOver"] = edge;
            r[prefix + "BorderBrushPressed"] = edge;
            r[prefix + "Foreground"] = Solid(Ivory);
            r[prefix + "ForegroundPointerOver"] = Solid(Ivory);
            r[prefix + "ForegroundPressed"] = Solid(Ivory);
        }
        // Checked = the same cap, pressed in, with its lamp lit (the lamp is in the content).
        var checkedCap = Vertical(Color.FromArgb(255, 30, 31, 33), Color.FromArgb(255, 42, 43, 46));
        var checkedEdge = Vertical(Color.FromArgb(255, 10, 10, 11), Color.FromArgb(255, 70, 72, 76));
        foreach (var state in new[] { "Checked", "CheckedPointerOver", "CheckedPressed" })
        {
            r["ToggleButtonBackground" + state] = checkedCap;
            r["ToggleButtonBorderBrush" + state] = checkedEdge;
            r["ToggleButtonForeground" + state] = Solid(Ivory);
        }
    }
}
