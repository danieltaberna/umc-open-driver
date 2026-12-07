using System.Diagnostics;
using System.Text.Json;
using Microsoft.UI;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Controls.Primitives;
using Microsoft.UI.Xaml.Media;
using Microsoft.UI.Xaml.Media.Imaging;
using Microsoft.Win32;
using Windows.UI;
using Path = System.IO.Path;

namespace Umc22Panel;

/// <summary>
/// Control panel window. Built in code (no per-page XAML) so it stays small and NativeAOT-friendly.
///  * Home: one rack: the live device drawing, the everyday controls and a status strip.
///  * Settings: the NavigationView pages (mixer, mic & instrument, speakers, computer sound, general, troubleshooting).
/// Meters and live counters refresh at 30 fps only while the window is visible.
/// </summary>
public sealed partial class MainWindow : Window
{
    private readonly ServiceClient _client = new();
    private readonly ParamBinder _params;
    private SharedState? _shared;
    private readonly DispatcherQueueTimer _meterTimer;
    private readonly DispatcherQueueTimer _statusTimer;
    private readonly Border _main = new();          // hosts either the home page or the advanced view
    private readonly Grid _advanced = new();
    private readonly NavigationView _nav = new();
    // The banner lives above the page host and is never re-parented (adding one element to two
    // pages is what made every tab after the first fail with 0x800F1000).
    private readonly InfoBar _banner = new() { IsClosable = false, Margin = new Thickness(28, 16, 28, 0) };
    private readonly Border _pageHost = new();
    private DeviceView? _device;
    private HomeStats? _homeStats;
    private readonly List<(IMeterView Meter, int Index)> _meters = [];
    private readonly List<(IMeterView Meter, int Left, int Right)> _stereoMeters = []; // one needle for a stereo pair
    private readonly Dictionary<string, Func<FrameworkElement>> _pages = new();
    private StackPanel? _clientStrips;
    private TextBlock? _diagText;
    private TextBlock? _winPlayState, _winRecState, _winHomeState, _micHomeState;
    private FrameworkElement? _micHomeTip;
    private string _lastClients = "";
    private int _pageFailures;
    private LinkState _deviceState;
    private string _deviceStatus = "";
    private string _deviceTip = "";
    private string _winPlayId = "";
    private bool _onHome;

    private sealed record HomeStats(TextBlock Rate, TextBlock Buffer, TextBlock Latency, TextBlock Apps, TextBlock Dropouts);

    private static readonly Brush Backdrop = Theme.Vertical(Color.FromArgb(255, 21, 22, 24), Color.FromArgb(255, 11, 11, 12));

    public MainWindow()
    {
        var off = Environment.GetEnvironmentVariable("UMC22_PANEL_NO") ?? ""; // debugging aid
        Title = "UMC22 Control"; // the ASIO driver and the tray find an open panel by this title
        if (!off.Contains("titlebar")) ExtendsContentIntoTitleBar = true;
        if (!off.Contains("resize"))
        {
            // 1100 x 720 at the display's scale (Resize takes physical pixels).
            double scale = GetDpiForWindow(Microsoft.UI.Win32Interop.GetWindowFromWindowId(AppWindow.Id)) / 96.0;
            if (scale <= 0) scale = 1;
            AppWindow.Resize(new Windows.Graphics.SizeInt32((int)(1100 * scale), (int)(720 * scale)));
        }
        var icon = Path.Combine(AppContext.BaseDirectory, "umc22.ico");
        if (File.Exists(icon)) AppWindow.SetIcon(icon);
        _params = new ParamBinder(_client);

        // Title bar: app icon + name (the drag region).
        var titleBar = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 10, Margin = new Thickness(14, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center };
        var png = Path.Combine(AppContext.BaseDirectory, "umc22-64.png");
        if (File.Exists(png)) titleBar.Children.Add(new Image { Source = new BitmapImage(new Uri(png)), Width = 18, Height = 18 });
        titleBar.Children.Add(new TextBlock { Text = "UMC22 Control", FontSize = 12, Opacity = 0.8, VerticalAlignment = VerticalAlignment.Center });

        // Advanced view: sidebar pages with a back button to Home.
        _nav.IsSettingsVisible = false;
        _nav.PaneDisplayMode = NavigationViewPaneDisplayMode.Left;
        _nav.IsBackButtonVisible = NavigationViewBackButtonVisible.Visible;
        _nav.IsBackEnabled = true;
        _nav.BackRequested += (_, _) => ShowHome();
        _nav.OpenPaneLength = 230;
        _nav.PaneTitle = "Settings";
        // Plain names, in the order a new user needs them. Indices are used by ShowAdvanced().
        AddPage("Mixer", "\uE9E9", BuildMixer);
        AddPage("Mic & instrument", "\uE720", BuildInputs);
        AddPage("Speakers & headphones", "\uE7F5", BuildOutput);
        AddPage("Computer sound", "\uE7F4", BuildWindows);
        AddPage("General", "\uE713", BuildSettings);
        AddPage("Troubleshooting", "\uE90F", BuildDiagnostics);
        _nav.SelectionChanged += (_, e) =>
        {
            if (_onHome || e.SelectedItem is not NavigationViewItem item || !_pages.TryGetValue((string)item.Tag, out var build)) return;
            try
            {
                ResetPageState(); // before build(): building registers this page's meters
                ShowPage(build());
            }
            catch (Exception ex)
            {
                App.Log(ex);
                _pageFailures++;
                Report(null, $"This page failed to load: {ex.Message}");
            }
        };
        var host = new Grid();
        host.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        host.RowDefinitions.Add(new RowDefinition());
        host.Children.Add(_banner);
        Grid.SetRow(_pageHost, 1);
        host.Children.Add(_pageHost);
        _nav.Content = host;
        _advanced.Children.Add(_nav);

        var root = new Grid { RequestedTheme = ElementTheme.Dark, Background = Backdrop };
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(36) });
        root.RowDefinitions.Add(new RowDefinition());
        root.Children.Add(titleBar);
        Grid.SetRow(_main, 1);
        root.Children.Add(_main);
        Content = root;
        if (!off.Contains("titlebar")) SetTitleBar(titleBar);

        _meterTimer = DispatcherQueue.CreateTimer();
        _meterTimer.Interval = TimeSpan.FromMilliseconds(33);
        _meterTimer.Tick += (_, _) => Guard(UpdateMeters);
        _statusTimer = DispatcherQueue.CreateTimer();
        _statusTimer.Interval = TimeSpan.FromSeconds(1);
        _statusTimer.Tick += (_, _) => Guard(UpdateStatus);

        // Only animate while someone can see it: minimised or hidden = zero work here and no
        // metering in the engine (the heartbeat goes stale).
        if (!off.Contains("timers"))
        {
            Activated += (_, _) => StartTimers();
            root.Loaded += (_, _) => StartTimers(); // opened behind the DAW (ASIO "show panel"): no activation yet
        }
        VisibilityChanged += (_, e) => { if (e.Visible) StartTimers(); else StopTimers(); };
        Closed += (_, _) =>
        {
            StopTimers();
            var shared = _shared;
            _shared = null; // a tick already queued must not touch the disposed view
            shared?.Dispose();
            _client.Dispose();
        };

        if (!off.Contains("connect")) Connect();
        var start = Environment.GetEnvironmentVariable("UMC22_PANEL_START"); // debugging aid: "home" or advanced page index
        if (int.TryParse(start, out var page)) ShowAdvanced(page); else ShowHome();
        if (Environment.GetEnvironmentVariable("UMC22_PANEL_SELFTEST") == "1")
            root.Loaded += (_, _) => SelfTest();
    }

    /// <summary>
    /// UMC22_PANEL_SELFTEST=1: Home, then every advanced page, then Home again, twice (as a user
    /// would), writes "selftest: N failures" to panel.log and closes.
    /// </summary>
    private void SelfTest()
    {
        int step = 0, pages = _nav.MenuItems.Count + 1;
        var timer = DispatcherQueue.CreateTimer();
        timer.Interval = TimeSpan.FromMilliseconds(600);
        timer.Tick += (_, _) =>
        {
            if (++step > pages * 2)
            {
                timer.Stop();
                App.Log(new Exception($"selftest: {_pageFailures} failures over {step - 1} page switches"));
                Close();
                return;
            }
            int i = step % pages;
            if (i == 0) ShowHome(); else ShowAdvanced(i - 1);
        };
        timer.Start();
    }

    // Dispatcher callbacks (timers, Loaded) bypass Application.UnhandledException: an exception
    // there would end the process, so log it instead.
    private static void Guard(Action action)
    {
        try { action(); }
        catch (Exception ex) { App.Log(ex); }
    }

    private void AddPage(string name, string glyph, Func<FrameworkElement> build)
    {
        _pages[name] = build;
        _nav.MenuItems.Add(new NavigationViewItem { Content = name, Tag = name, Icon = new FontIcon { Glyph = glyph } });
    }

    private void Connect()
    {
        if (_client.Connect())
        {
            _params.Load();
            _shared = SharedState.Open(_client);
        }
        UpdateBanner();
    }

    private void StartTimers()
    {
        if (!_meterTimer.IsRunning) _meterTimer.Start();
        if (!_statusTimer.IsRunning) _statusTimer.Start();
    }

    private void StopTimers()
    {
        _meterTimer.Stop();
        _statusTimer.Stop();
    }

    // -------------------------------------------------------------------------------------------
    // Home <-> Advanced

    private void ShowHome()
    {
        try
        {
            _onHome = true;
            ResetPageState();
            _main.Child = BuildHome();
            _params.RefreshValues();
            UpdateStatus();
        }
        catch (Exception ex)
        {
            App.Log(ex);
            _pageFailures++;
        }
    }

    private void ShowAdvanced(int page)
    {
        _onHome = false;
        ResetPageState();
        _main.Child = _advanced;
        var item = _nav.MenuItems[Math.Clamp(page, 0, _nav.MenuItems.Count - 1)];
        if (ReferenceEquals(_nav.SelectedItem, item))
        {
            // Same page as last time: SelectionChanged will not fire, so rebuild it here.
            if (item is NavigationViewItem nvi && _pages.TryGetValue((string)nvi.Tag, out var build)) ShowPage(build());
        }
        else
        {
            _nav.SelectedItem = item;
        }
    }

    // -------------------------------------------------------------------------------------------
    // Layout helpers

    private void ResetPageState()
    {
        _meters.Clear();
        _stereoMeters.Clear();
        _clientStrips = null;
        _diagText = null;
        _winPlayState = _winRecState = _winHomeState = _micHomeState = null;
        _micHomeTip = null;
        _fxBody = null;
        _device = null;
        _homeStats = null;
    }

    private void ShowPage(FrameworkElement content)
    {
        var page = new StackPanel { Padding = new Thickness(28, 12, 28, 28), Spacing = 16 };
        page.Children.Add(content);
        _pageHost.Child = new ScrollViewer { Content = page };
        if (_banner.Title == "Failed") _banner.IsOpen = false; // a stale error from the last page
        // Rebuilding a page re-registers its controls: pull fresh values from the service.
        _params.RefreshValues();
        UpdateBanner();
        UpdateStatus();
    }

    /// <summary>An Advanced-page section: a faceplate with a printed legend.</summary>
    private static Border Card(string title, UIElement body, string? subtitle = null)
    {
        var stack = new StackPanel { Spacing = 12 };
        stack.Children.Add(Theme.Legend(title, 12, 0.9));
        if (subtitle is not null)
            stack.Children.Add(new TextBlock { Text = subtitle, Opacity = 0.6, TextWrapping = TextWrapping.Wrap, FontSize = 13, Margin = new Thickness(0, -4, 0, 0) });
        stack.Children.Add(body);
        return Theme.Plate(stack, new Thickness(24, 20, 24, 22));
    }

    private static StackPanel Row(params UIElement[] items)
    {
        var s = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 24 };
        foreach (var i in items) s.Children.Add(i);
        return s;
    }

    private static StackPanel Column(params UIElement[] items)
    {
        var s = new StackPanel { Spacing = 10 };
        foreach (var i in items) s.Children.Add(i);
        return s;
    }

    private LevelMeter Meter(string label, int index)
    {
        var m = new LevelMeter(label);
        _meters.Add((m, index));
        return m;
    }

    private HMeter HBar(string label, int index, double width = 130)
    {
        var m = new HMeter(label, width);
        _meters.Add((m, index));
        return m;
    }

    private FrameworkElement Vu(string label, int index)
    {
        var m = new VuMeter(label);
        _meters.Add((m, index));
        return new Viewbox { Child = m, Stretch = Stretch.Uniform, MaxWidth = 128 };
    }

    private static TextBlock Header(string text)
    {
        var t = Theme.Legend(text, 20, 0.95);
        t.CharacterSpacing = 220;
        t.Margin = new Thickness(0, 6, 0, 2);
        return t;
    }

    // -------------------------------------------------------------------------------------------
    // Home page

    /// <summary>Design width of the Home rack. A Viewbox scales it down when the window is smaller.</summary>
    private const double RackWidth = 1040;

    /// <summary>
    /// One section of a rack unit: the printed legend with a plain-words note beside it (one line, so
    /// the units stay short), an optional control on the right of that line, then the body.
    /// </summary>
    private static StackPanel Section(string title, string subtitle, string tip, UIElement? headerRight, params UIElement[] body)
    {
        var header = new Grid { Margin = new Thickness(0, 0, 0, 8), MinHeight = 26 };
        header.ColumnDefinitions.Add(new ColumnDefinition());
        header.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        var legend = Theme.Legend(title, 11.5, 0.92);
        legend.VerticalAlignment = VerticalAlignment.Center;
        var words = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 10, VerticalAlignment = VerticalAlignment.Center };
        words.Children.Add(legend);
        if (subtitle.Length > 0)
            words.Children.Add(new TextBlock { Text = subtitle, FontSize = 11, Opacity = 0.5, VerticalAlignment = VerticalAlignment.Center });
        header.Children.Add(words);
        if (headerRight is FrameworkElement hr)
        {
            hr.VerticalAlignment = VerticalAlignment.Center;
            hr.Margin = new Thickness(10, 0, 0, 0);
            Grid.SetColumn(hr, 1);
            header.Children.Add(hr);
        }
        var s = new StackPanel { Padding = new Thickness(14, 0, 14, 0) };
        s.Children.Add(header);
        foreach (var b in body) s.Children.Add(b);
        if (tip.Length > 0) ToolTipService.SetToolTip(header, tip);
        return s;
    }

    private static StackPanel Pills(params FrameworkElement[] items)
    {
        var s = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6 };
        foreach (var i in items) s.Children.Add(i);
        return s;
    }

    private static FrameworkElement Centered(FrameworkElement e)
    {
        e.HorizontalAlignment = HorizontalAlignment.Center;
        return e;
    }

    /// <summary>Sections side by side, separated by engraved grooves. Weights share out spare width.</summary>
    private static Grid Sections(params (UIElement Part, double Weight)[] parts)
    {
        var g = new Grid();
        for (int i = 0; i < parts.Length; i++)
        {
            if (i > 0)
            {
                g.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
                var groove = Theme.Groove();
                Grid.SetColumn(groove, g.ColumnDefinitions.Count - 1);
                g.Children.Add(groove);
            }
            g.ColumnDefinitions.Add(new ColumnDefinition { Width = parts[i].Weight > 0 ? new GridLength(parts[i].Weight, GridUnitType.Star) : GridLength.Auto });
            Grid.SetColumn((FrameworkElement)parts[i].Part, g.ColumnDefinitions.Count - 1);
            g.Children.Add(parts[i].Part);
        }
        return g;
    }

    private FrameworkElement BuildHome()
    {
        // Unit 1: the UMC22 itself, with working knobs and buttons.
        var device = new DeviceView();
        _device = device;
        device.RestartButton.Click += (_, _) => ForceRestart(device.RestartButton);
        device.SettingsButton.Click += (_, _) => ShowAdvanced(0);
        device.StatusClicked += () => ShowAdvanced(5); // Troubleshooting
        BindKnob(device.Gain1, "in1.trim");
        BindKnob(device.Gain2, "in2.trim");
        BindKnob(device.Output, "out.volume");
        BindKnob(device.MonitorLevel, "mon.level");
        BindSwitch(device.DirectMonitor, "mon.on");
        BindSwitch(device.Mute, "out.mute");
        BindSwitch(device.Dim, "out.dim");
        BindMono(device.Mono1, device.Mono2);

        var rack = Theme.Rack(
            Theme.RackUnit(device, new Thickness(6, 4, 6, 4)),
            Theme.RackUnit(FxUnit(), new Thickness(4, 10, 4, 10)),
            Theme.RackUnit(OutputUnit(), new Thickness(4, 10, 4, 10)),
            Theme.RackUnit(StatusUnit(), new Thickness(14, 6, 14, 6), tall: false));
        rack.Width = RackWidth;

        // The rack scales down as a whole (so every unit stays the same width) but never up.
        var fit = new Viewbox { Child = rack, Stretch = Stretch.Uniform, StretchDirection = StretchDirection.DownOnly, VerticalAlignment = VerticalAlignment.Top };
        return new Border { Child = fit, Padding = new Thickness(18, 2, 18, 18) }; // the window backdrop shows through
    }

    private void BindKnob(DeviceView.HwKnob knob, string id)
    {
        var p = _params.Info(id);
        knob.Configure(p.Min, p.Max, p.Default);
        knob.Format = v => _params.FormatValue(id, v);
        // dB knobs move in 0.5 dB steps so a drag sends a handful of updates, not hundreds.
        knob.Changed += v => _params.Set(id, p.Unit == "dB" ? Math.Round(v * 2) / 2 : v);
        _params.Bind(id, "device", knob.SetValue);
    }

    private void BindSwitch(DeviceView.HwSwitch s, string id)
    {
        s.Toggled += on => _params.Set(id, on ? 1 : 0);
        _params.Bind(id, "device", v => s.Set(v >= 0.5));
    }

    /// <summary>
    /// The two MONO buttons share input.mode: 1 = both (mono-sum), 2 = input 1 centred,
    /// 3 = input 2 centred, 0 = neither.
    /// </summary>
    private void BindMono(DeviceView.HwSwitch mono1, DeviceView.HwSwitch mono2)
    {
        void Push()
        {
            bool a = mono1.IsOn, b = mono2.IsOn;
            _params.Set("input.mode", a && b ? 1 : a ? 2 : b ? 3 : 0);
        }
        mono1.Toggled += _ => Push();
        mono2.Toggled += _ => Push();
        _params.Bind("input.mode", "device", v =>
        {
            int m = (int)Math.Round(v);
            mono1.Set(m is 1 or 2);
            mono2.Set(m is 1 or 3);
        });
    }

    // --- Unit 2: Mic FX, the channel strip for computer apps -------------------------------------

    private int _fxChannel = 1;
    private Border? _fxBody;

    /// <summary>A latching cap with a lamp that isn't bound to a parameter (the channel selector).</summary>
    private static (ToggleButton Button, Action<bool> Light) LampButton(string label)
    {
        var lamp = new Theme.Lamp(6);
        var b = new ToggleButton
        {
            Content = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 4, Children = { lamp, new TextBlock { Text = label, FontSize = 10.5, CharacterSpacing = 100, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold, VerticalAlignment = VerticalAlignment.Center } } },
            Padding = new Thickness(7, 4, 10, 4), MinWidth = 0, CornerRadius = new CornerRadius(5),
        };
        Theme.StyleCap(b.Resources);
        void Light(bool on)
        {
            b.IsChecked = on;
            lamp.Set(on ? Theme.Amber : Color.FromArgb(255, 74, 62, 44), on);
        }
        return (b, Light);
    }

    private FrameworkElement FxUnit()
    {
        // Left: what this unit is, and which input it shows.
        var (ch1, light1) = LampButton("1 MIC");
        var (ch2, light2) = LampButton("2 INST");
        void Select(int ch)
        {
            _fxChannel = ch;
            light1(ch == 1);
            light2(ch == 2);
            FillFx();
        }
        ch1.Click += (_, _) => Select(1);
        ch2.Click += (_, _) => Select(2);
        light1(_fxChannel == 1);
        light2(_fxChannel == 2);
        var title = new StackPanel { Spacing = 8, Padding = new Thickness(14, 0, 10, 0), VerticalAlignment = VerticalAlignment.Center };
        title.Children.Add(Theme.Legend("Mic FX", 13, 0.95));
        title.Children.Add(new TextBlock { Text = "for computer apps", FontSize = 11, Opacity = 0.5 });
        title.Children.Add(new StackPanel { Spacing = 6, Children = { ch1, ch2 } });
        ToolTipService.SetToolTip(title, "Effects for the mic that computer apps (Discord, games, OBS) and your monitoring hear. Your DAW records the clean input (Settings → Mic & instrument).");

        _fxBody = new Border { VerticalAlignment = VerticalAlignment.Center };
        FillFx();

        // Right: send the processed mic to Windows apps, and exactly which device to pick there.
        var micState = Theme.LcdText("–", 10.5);
        micState.TextWrapping = TextWrapping.Wrap;
        _micHomeState = micState;
        // A fixed width: a longer message wraps instead of squeezing the knobs.
        var send = Section("To apps", "", "", _params.Pill("win.rec.on", "On"),
            new Border { Child = Theme.Lcd(micState, new Thickness(8, 5, 8, 5)), MinHeight = 58 });
        send.Width = 176;
        _micHomeTip = send;

        return Sections((title, 0), (_fxBody, 1), (send, 0));
    }

    /// <summary>The knobs of the selected input's strip: low cut, noise gate, compressor, EQ.</summary>
    private void FillFx()
    {
        if (_fxBody is null) return;
        var p = $"in{_fxChannel}";
        FrameworkElement K(string id, string label) => _params.Knob(id, label, 44);
        StackPanel Block(string name, string onId, string tip, params FrameworkElement[] knobs)
        {
            var row = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 2, HorizontalAlignment = HorizontalAlignment.Center };
            foreach (var k in knobs) row.Children.Add(k);
            return Section(name, "", tip, _params.Pill(onId, "In"), row);
        }
        // In a Viewbox that only shrinks: if the row is ever wider than its space (long values, larger
        // system text), it scales down a little instead of cutting off the EQ.
        _fxBody.Child = new Viewbox { Stretch = Stretch.Uniform, StretchDirection = StretchDirection.DownOnly, HorizontalAlignment = HorizontalAlignment.Left, Child = Sections(
            (Block("Low cut", $"{p}.hpf.on", "Removes rumble, desk bumps and handling noise below the frequency you set.",
                K($"{p}.hpf.freq", "Freq")), 0),
            (Block("Noise gate", $"{p}.gate.on", "Noise reduction: silences the mic while you are not talking (keyboard, fan, room). Raise the threshold until the noise is gone between words.",
                K($"{p}.gate.threshold", "Thresh")), 0),
            (Block("Compressor", $"{p}.comp.on", "Evens out loud and quiet speech. Lower the threshold for more, then bring the level back with Gain. Attack and release are under Settings → Mic & instrument.",
                K($"{p}.comp.threshold", "Thresh"), K($"{p}.comp.ratio", "Ratio"), K($"{p}.comp.makeup", "Gain")), 0),
            (Block("EQ", $"{p}.eq.on", "Tone. The frequencies are under Settings → Mic & instrument.",
                K($"{p}.eq.low.gain", "Bass"), K($"{p}.eq.mid.gain", "Mid"), K($"{p}.eq.high.gain", "Treble")), 0)) };
        _params.RefreshValues();
    }

    // --- Unit 3: levels, output and computer sound ----------------------------------------------

    private FrameworkElement OutputUnit()
    {
        var levels = Section("Levels", "", "Your inputs after the FX. Set GAIN on the UMC22 so -30 lights while you play and CLIP never does.", null,
            new StackPanel { Spacing = 10, Margin = new Thickness(0, 6, 0, 0), Children = { HBar("1 Mic", 0, 96), HBar("2 Inst", 1, 96) } });

        // Volume, MUTE, DIM and monitoring are on the UMC22 unit; this section only meters, one
        // needle per source so you can see what is loud: your DAW, the computer, and everything you hear.
        var vus = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
        foreach (var (name, l, r) in new[] { ("DAW", 2, 3), ("Computer", 6, 7), ("All", 4, 5) })
        {
            var vu = new VuMeter("", 96);
            _stereoMeters.Add((vu, l, r));
            var legend = Theme.Legend(name, 9, 0.7);
            legend.HorizontalAlignment = HorizontalAlignment.Center;
            vus.Children.Add(new StackPanel { Spacing = 4, Children = { vu, legend } });
        }
        var output = Section("Output", "",
            "DAW = your music apps, Computer = browser, games and system sounds, All = everything you hear on the speakers and headphones. " +
            "Volume, MUTE and DIM are on the UMC22 above. MONO checks how a mix sounds on one speaker.",
            _params.Pill("out.mono", "Mono"), vus);

        var winStatus = Theme.LcdText("–", 10.5);
        winStatus.TextTrimming = TextTrimming.CharacterEllipsis;
        winStatus.MaxWidth = 150;
        _winHomeState = winStatus;
        var computer = Section("Computer sound", "browser, games",
            "Plays the computer's own sound through the UMC22, next to your music apps. Set it up once under Settings → Computer sound.", null,
            new StackPanel
            {
                Orientation = Orientation.Horizontal, Spacing = 12,
                Children =
                {
                    _params.Knob("win.level", "Level", 56),
                    new StackPanel
                    {
                        Spacing = 8, VerticalAlignment = VerticalAlignment.Center,
                        Children = { Pills(_params.Pill("win.on", "On"), _params.Pill("win.mute", "Mute")), Theme.Lcd(winStatus, new Thickness(8, 3, 8, 3)) },
                    },
                },
            });

        return Sections((levels, 240), (output, 330), (computer, 300));
    }

    // --- Unit 4: the session at a glance on one LCD strip ---------------------------------------

    private double _lastRate = 48000;

    private FrameworkElement StatusUnit()
    {
        var cells = new Grid { ColumnSpacing = 8 };
        TextBlock Cell(string label, string tip, FrameworkElement? valueHost = null, TextBlock? value = null)
        {
            value ??= Theme.LcdText("–", 15);
            var l = Theme.Legend(label, 9, 0.45);
            l.Foreground = Theme.Solid(Theme.AmberLcd);
            cells.ColumnDefinitions.Add(new ColumnDefinition());
            var cell = new StackPanel { Spacing = 3, Children = { l, valueHost ?? value } };
            ToolTipService.SetToolTip(cell, tip);
            Grid.SetColumn(cell, cells.ColumnDefinitions.Count - 1);
            cells.Children.Add(cell);
            return value;
        }
        var rate = Cell("Sample rate", "Set by your music app while it plays.");
        var bufferValue = Theme.LcdText("–", 15);
        var buffer = Cell("Buffer · click to change",
            "Smaller = less delay, larger = fewer clicks and dropouts. Your music app is asked to restart its audio at the new size; with none open it is the size it will be offered.",
            BufferButton(bufferValue), bufferValue);
        var latency = Cell("Delay in / out", "How long sound takes into and out of the computer.");
        var apps = Cell("Music apps", "Music apps (DAWs) using the UMC22 right now. They can all play at once.");
        var drops = Cell("Dropouts", "Gaps in the sound since the engine started. If this climbs, make the buffer larger.");
        _homeStats = new HomeStats(rate, buffer, latency, apps, drops);
        return Theme.Lcd(cells, new Thickness(18, 6, 18, 6));
    }

    /// <summary>The buffer readout is a button: a click drops down every size with its delay.</summary>
    private Button BufferButton(TextBlock value)
    {
        var b = new Button
        {
            Content = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8, Children = { value, new FontIcon { Glyph = "", FontSize = 11, Foreground = Theme.Solid(Theme.AmberLcd) } } },
            Padding = new Thickness(6, 0, 8, 0), Margin = new Thickness(-6, -2, 0, -2), MinWidth = 0,
        };
        var clear = Theme.Solid(Colors.Transparent);
        foreach (var k in new[] { "ButtonBackground", "ButtonBorderBrush", "ButtonBorderBrushPointerOver", "ButtonBorderBrushPressed" })
            b.Resources[k] = clear;
        b.Resources["ButtonBackgroundPointerOver"] = Theme.Solid(Color.FromArgb(36, 255, 184, 77));
        b.Resources["ButtonBackgroundPressed"] = Theme.Solid(Color.FromArgb(70, 255, 184, 77));
        var menu = new MenuFlyout();
        menu.Opening += (_, _) =>
        {
            menu.Items.Clear();
            foreach (var n in new[] { 32, 64, 128, 256, 512, 1024, 2048 })
            {
                var item = new ToggleMenuFlyoutItem { Text = $"{n} samples  ·  {n * 1000 / _lastRate:0.0} ms", IsChecked = n == _bufferShown };
                item.Click += (_, _) => SetBuffer(n);
                menu.Items.Add(item);
            }
        };
        b.Flyout = menu;
        return b;
    }

    /// <summary>
    /// Plain-words routing: one on/off button per source for one destination. The ids are the
    /// engine's A bus (UMC22 output) or B bus (Windows mic) routes.
    /// </summary>
    private FrameworkElement RouteButtons(params (string Id, string Label, string Tip)[] routes)
    {
        var wrap = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 8 };
        foreach (var (id, label, tip) in routes)
        {
            var b = _params.Pill(id, label);
            ToolTipService.SetToolTip(b, tip);
            wrap.Children.Add(b);
        }
        return wrap;
    }

    private int _bufferShown = 256;

    private void SetBuffer(int next)
    {
        if (next == _bufferShown || _homeStats is not { } h) return;
        _bufferShown = next;
        h.Buffer.Text = $"{next}…"; // until the engine runs at it
        var queue = DispatcherQueue;
        Task.Run(() =>
        {
            var r = _client.Request($"buffer {next}", out var err);
            queue.TryEnqueue(() => Guard(() =>
            {
                if (r is null) Report(null, err);
                UpdateStatus();
            }));
        });
    }

    private void ForceRestart(Button button)
    {
        var label = (TextBlock)((StackPanel)button.Content).Children[^1];
        button.IsEnabled = false;
        label.Text = "RESTARTING…";
        var queue = DispatcherQueue;
        Task.Run(() =>
        {
            var r = _client.Request("restart", out var err);
            queue.TryEnqueue(() => Guard(() =>
            {
                label.Text = r is null ? "FAILED" : "RESTARTED";
                if (r is null) ToolTipService.SetToolTip(button, err);
                var back = queue.CreateTimer();
                back.Interval = TimeSpan.FromSeconds(2.5);
                back.IsRepeating = false;
                back.Tick += (_, _) => { label.Text = "RESTART"; button.IsEnabled = true; };
                back.Start();
                UpdateStatus();
            }));
        });
    }

    private void UpdateHomeStats(JsonElement s)
    {
        if (_homeStats is not { } h) return;
        bool running = s.GetProperty("state").GetString() == "running";
        double rate = s.GetProperty("rate").GetDouble();
        int clients = s.GetProperty("clients").GetArrayLength();
        if (rate > 0) _lastRate = rate;
        h.Rate.Text = rate > 0 ? $"{rate / 1000:0.#} kHz" : "–";
        if (Math.Abs(rate - 44100) < 1)
        {
            h.Rate.Text += " ⚠";
            ToolTipService.SetToolTip(h.Rate, "44.1 kHz can crackle on the UMC22 (its USB stream drops out now and then). Set your DAW to 48 kHz for clean sound.");
        }
        else ToolTipService.SetToolTip(h.Rate, null);
        // Shown: a change in progress, else what the engine runs at, else what a DAW will be offered.
        int pending = s.TryGetProperty("pendingBlock", out var pb) ? pb.GetInt32() : 0;
        int preferred = s.TryGetProperty("preferredBlock", out var pf) ? pf.GetInt32() : 256;
        _bufferShown = pending > 0 ? pending : running ? s.GetProperty("block").GetInt32() : preferred;
        h.Buffer.Text = pending > 0 ? $"{pending}…" : $"{_bufferShown}";
        h.Latency.Text = running && rate > 0
            ? $"{s.GetProperty("inLatency").GetDouble() * 1000 / rate:0.0}/{s.GetProperty("outLatency").GetDouble() * 1000 / rate:0.0} ms" : "–";
        h.Apps.Text = clients.ToString();
        h.Dropouts.Text = s.GetProperty("xruns").GetInt32().ToString();
    }

    /// <summary>
    /// The recording side of a VB-CABLE style device, which is what apps pick as their microphone:
    /// "CABLE-A Input (VB-Audio Cable A)" -> "CABLE-A Output".
    /// </summary>
    private static string RecordingSide(string name)
    {
        var cut = name.IndexOf(" (", StringComparison.Ordinal);
        if (cut > 0) name = name[..cut];
        int i = name.LastIndexOf("Input", StringComparison.Ordinal);
        if (i >= 0) return name[..i] + "Output" + name[(i + 5)..];
        if (name.StartsWith("CABLE In", StringComparison.Ordinal)) return "CABLE Output";
        return name;
    }

    /// <summary>
    /// The Windows mic in plain words: a short line for the Home LCD and a full explanation, naming
    /// exactly which device to pick in Discord, Valorant or OBS (and which one not to).
    /// </summary>
    private static (string Short, string Long) MicText(JsonElement windows, bool on, bool builtin)
    {
        var rec = windows.GetProperty("rec");
        var play = windows.GetProperty("play");
        var playName = play.GetProperty("name").GetString() ?? "";
        var notThis = playName.Length > 0
            ? $" Don't pick '{RecordingSide(playName)}': that one carries your computer sound (that's the echo or game sound you hear)."
            : "";
        if (!on) return ("Off · press ON", "Off. Press ON to send your mic, with its FX, to Discord, games and other apps.");
        return rec.GetProperty("state").GetString() switch
        {
            "running" => ($"Pick in apps:\n{RecordingSide(rec.GetProperty("name").GetString() ?? "")}",
                          $"In Discord, Valorant, OBS or any app, choose '{RecordingSide(rec.GetProperty("name").GetString() ?? "")}' as the microphone.{notThis}"),
            "no-endpoint" when builtin => ("Needs VB-CABLE\n(free, see Settings)",
                              "Not working yet: the mic needs the free VB-CABLE. Install it from Settings → Computer sound, restart Windows, then pick 'CABLE Output' as the microphone in your apps."),
            "no-endpoint" => ("Needs a 2nd cable\n(see Settings)",
                              "Not working yet: your virtual cable carries computer sound, so an app that picks " +
                              $"'{(playName.Length > 0 ? RecordingSide(playName) : "CABLE Output")}' hears your computer, not your mic. " +
                              "Press 'Use this' on 'Simple · free' under Settings → Computer sound: computer sound then uses your PC's built-in output and the cable is free for your mic."),
            "error" => ("Problem · hover", rec.GetProperty("error").GetString() ?? ""),
            "starting" => ("Starting…", "Starting…"),
            _ => ("Off", "Off."),
        };
    }

    private static string Plural(int n, string word) => $"{n} {word}{(n == 1 ? "" : "s")}";

    /// <summary>One line for a bridge direction ("play" or "rec" of the status "windows" object).</summary>
    private static string WinStateText(JsonElement d, bool play)
    {
        var name = d.GetProperty("name").GetString() ?? "";
        var cut = name.IndexOf(" (", StringComparison.Ordinal);
        if (cut > 0) name = name[..cut]; // "CABLE Input (VB-Audio Virtual Cable)" -> "CABLE Input"
        return d.GetProperty("state").GetString() switch
        {
            "running" => $"{name} · {d.GetProperty("rate").GetInt32() / 1000.0:0.#} kHz",
            "no-endpoint" => play ? "No virtual output device" : "No VB-CABLE found",
            "error" => $"{(name.Length > 0 ? name + ": " : "")}{d.GetProperty("error").GetString()}",
            "starting" => "Starting…",
            _ => "Off",
        };
    }

    // -------------------------------------------------------------------------------------------
    // Advanced pages

    private FrameworkElement BuildMixer()
    {
        var meters = Row(Meter("In 1", 0), Meter("In 2", 1), Meter("PC L", 6), Meter("PC R", 7), Meter("Out L", 4), Meter("Out R", 5));
        meters.Spacing = 10;
        _clientStrips = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 24 };
        _lastClients = "";
        UpdateClientStrips();
        var hear = RouteButtons(
            ("mon.on", "Mic & instrument", "Hear your mic and instrument, with their effects. The same as DIRECT MONITOR on the overview."),
            ("route.win.a", "Computer sound", "Browser, games and system sounds. Computer sound must also be on (overview)."),
            ("route.daw.a", "Music apps", "Your DAW and any other app using the UMC22 driver."));
        var monitor = Row(_params.Slider("mon.level", "Level"), _params.Slider("mon.pan1", "Mic 1 left / right", 160),
                          _params.Slider("mon.pan2", "Inst 2 left / right", 160));
        return Column(
            Header("Mixer"),
            Card("What you hear", hear, "Choose what plays on your speakers and headphones."),
            Card("Levels", meters, "In = your mic and instrument, PC = computer sound, Out = everything you hear."),
            Card("Music apps", _clientStrips, "Every music app using the UMC22 gets its own fader. They can all play at once."),
            Card("Hearing yourself", monitor, "How loud your mic and instrument are in your headphones, and where they sit from left to right."));
    }

    private void UpdateClientStrips()
    {
        if (_clientStrips is null) return;
        using var status = _client.RequestJson("status");
        var clients = status?.RootElement.TryGetProperty("clients", out var c) == true ? c.GetRawText() : "[]";
        if (clients == _lastClients) return;
        _lastClients = clients;
        _clientStrips.Children.Clear();
        using var doc = JsonDocument.Parse(clients);
        foreach (var cl in doc.RootElement.EnumerateArray())
        {
            int slot = cl.GetProperty("slot").GetInt32() + 1;
            var name = cl.GetProperty("name").GetString() ?? "client";
            var running = cl.GetProperty("state").GetString() == "running";
            _clientStrips.Children.Add(Column(
                new TextBlock { Text = name, FontWeight = Microsoft.UI.Text.FontWeights.SemiBold },
                new TextBlock { Text = running ? "playing" : "open", Opacity = 0.6, FontSize = 12 },
                _params.Slider($"client{slot}.level", "Level", 180),
                _params.Toggle($"client{slot}.mute", "Mute")));
        }
        if (_clientStrips.Children.Count == 0)
            _clientStrips.Children.Add(new TextBlock { Text = "No music app is using the UMC22 right now.", Opacity = 0.6 });
        _params.RefreshValues();
    }

    private FrameworkElement Strip(int ch)
    {
        var p = $"in{ch}";
        return Column(
            Theme.Legend(ch == 1 ? "Input 1 · Mic" : "Input 2 · Instrument", 15, 0.95),
            Row(Meter($"In {ch}", ch - 1), Column(_params.Slider($"{p}.trim", "Extra gain (trim)"), _params.Toggle($"{p}.phase", "Invert polarity"))),
            Card("Low cut", Column(_params.Toggle($"{p}.hpf.on", "On"), _params.Slider($"{p}.hpf.freq", "Below")),
                 "Removes rumble and handling noise."),
            Card("Noise gate", Column(_params.Toggle($"{p}.gate.on", "On"), _params.Slider($"{p}.gate.threshold", "Opens above")),
                 "Silences the input while you are not playing or talking."),
            Card("Compressor", Column(
                _params.Toggle($"{p}.comp.on", "On"),
                _params.Slider($"{p}.comp.threshold", "Threshold"), _params.Slider($"{p}.comp.ratio", "Ratio"),
                _params.Slider($"{p}.comp.attack", "Attack"), _params.Slider($"{p}.comp.release", "Release"),
                _params.Slider($"{p}.comp.makeup", "Make-up gain")),
                "Evens out the loud and quiet parts."),
            Card("EQ", Column(
                _params.Toggle($"{p}.eq.on", "On"),
                _params.Slider($"{p}.eq.low.gain", "Bass"), _params.Slider($"{p}.eq.low.freq", "Bass frequency"),
                _params.Slider($"{p}.eq.mid.gain", "Middle"), _params.Slider($"{p}.eq.mid.freq", "Middle frequency"),
                _params.Slider($"{p}.eq.mid.q", "Middle width"),
                _params.Slider($"{p}.eq.high.gain", "Treble"), _params.Slider($"{p}.eq.high.freq", "Treble frequency")),
                "Tone: bass, middle and treble."));
    }

    private FrameworkElement BuildInputs()
    {
        var both = new Grid { ColumnSpacing = 24 };
        both.ColumnDefinitions.Add(new ColumnDefinition());
        both.ColumnDefinitions.Add(new ColumnDefinition());
        var s1 = Strip(1);
        var s2 = Strip(2);
        Grid.SetColumn(s2, 1);
        both.Children.Add(s1);
        both.Children.Add(s2);
        return Column(
            Header("Mic & instrument"),
            Card("Who gets the effects", Column(
                    _params.Toggle("daw.raw", "Music apps (DAW) record the clean input"),
                    _params.Toggle("route.in.b.raw", "Computer apps get the clean input too (no effects)")),
                "With the first switch on, your DAW records the dry mic on 'In 1 / In 2' and the effects stay for computer apps (Discord, games, OBS) and monitoring."),
            Card("Inputs your DAW can choose", Column(
                    _params.Toggle("daw.both", "Also offer the other version (In 1 FX / In 2 FX)"),
                    _params.Toggle("loopback.on", "Also offer loopback (everything you hear, for recording a stream or call)")),
                "Off: your DAW only lists In 1 and In 2, so picking the mic is simple. Each switch adds a pair, and the DAW lists every mono and stereo combination of them. " +
                "Restart your DAW's audio (or the DAW) after changing these."),
            Card("Mono or stereo", Row(_params.Choice("input.mode", "Channels"), _params.Toggle("input.link", "Link stereo dynamics")),
                 "Mono puts a single mic or guitar in both ears. The same as the MONO buttons on the overview. The input level itself is the GAIN knob on the UMC22."),
            both);
    }

    private FrameworkElement BuildOutput()
    {
        return Column(
            Header("Speakers & headphones"),
            Card("Volume", Column(
                Row(Meter("Out L", 4), Meter("Out R", 5),
                    Column(_params.Slider("out.volume", "Volume", 300),
                           Row(_params.Toggle("out.mute", "Mute"), _params.Toggle("out.dim", "Dim (quieter)")),
                           _params.Slider("out.dim.level", "Dim amount")))),
                "Uses the UMC22's own volume control, so it costs no CPU. The OUTPUT knob on the unit comes after it."),
            Card("Listening checks", Row(_params.Toggle("out.mono", "Mono"), _params.Toggle("out.swap", "Swap left and right")),
                 "Hear how your mix sounds in mono, or check that left and right are the right way round."),
            Card("Safety limiter", Row(_params.Toggle("out.limiter.on", "On"), _params.Slider("out.limiter.ceiling", "Ceiling")),
                 "Stops sudden loud peaks from hurting your ears or your headphones."));
    }

    /// <summary>Endpoint picker for one bridge direction: "Automatic" plus every Windows output device.</summary>
    private ComboBox EndpointBox(string verb, string header, List<(string Id, string Name)> endpoints, string current)
    {
        var box = new ComboBox { Header = header, MinWidth = 340 };
        box.Items.Add("Automatic");
        foreach (var e in endpoints) box.Items.Add(e.Name);
        int index = endpoints.FindIndex(e => e.Id == current);
        box.SelectedIndex = index + 1;
        box.SelectionChanged += (_, _) =>
        {
            if (box.SelectedIndex < 0) return;
            var id = box.SelectedIndex == 0 ? "auto" : endpoints[box.SelectedIndex - 1].Id;
            Report(_client.Request($"win {verb} {id}", out var e), e);
        };
        return box;
    }

    private FrameworkElement BuildWindows()
    {
        var endpoints = new List<(string Id, string Name)>();
        using (var list = _client.RequestJson("win list"))
            if (list is not null)
                foreach (var e in list.RootElement.EnumerateArray())
                    endpoints.Add((e.GetProperty("id").GetString() ?? "", e.GetProperty("name").GetString() ?? ""));
        string playCfg = "", recCfg = "";
        using (var st = _client.RequestJson("win status"))
            if (st is not null)
            {
                var p = st.RootElement.GetProperty("play");
                var r = st.RootElement.GetProperty("rec");
                if (!p.GetProperty("auto").GetBoolean()) playCfg = p.GetProperty("id").GetString() ?? "";
                if (!r.GetProperty("auto").GetBoolean()) recCfg = r.GetProperty("id").GetString() ?? "";
            }

        _winPlayState = Theme.LcdText("–", 13);
        _winRecState = Theme.LcdText("–", 13);
        var makeDefault = Theme.HardButton("Make it Windows' output", "");
        makeDefault.Click += (_, _) =>
        {
            if (_winPlayId.Length == 0) { Report(null, "Turn computer sound on first, so a device is chosen."); return; }
            Report(_client.Request($"win default {_winPlayId}", out var e), e);
        };
        ToolTipService.SetToolTip(makeDefault, "Sends every app's sound to the virtual device this app listens to.");
        var soundSettings = Theme.HardButton("Windows sound settings", "");
        soundSettings.Click += (_, _) => Process.Start(new ProcessStartInfo("ms-settings:sound") { UseShellExecute = true });
        // A plain button: HyperlinkButton.NavigateUri needs a packaged-app feature and crashes this
        // unpackaged app inside XAML (0x80040111, LimitedAccessFeatures).
        var cable = Theme.HardButton("Get VB-CABLE (free)", "");
        cable.Click += (_, _) => Process.Start(new ProcessStartInfo("https://vb-audio.com/Cable/") { UseShellExecute = true });

        var micApps = RouteButtons(
            ("route.in.b", "Mic & instrument", "Your voice or instrument, with its effects."),
            ("route.win.b", "Computer sound", "What the computer plays, e.g. to share a video in a call."),
            ("route.daw.b", "Music apps", "Your DAW, e.g. to play a backing track into a stream."));

        bool builtinNow = _params.Get("win.via") >= 0.5;
        FrameworkElement Option(bool builtin, string title, string body)
        {
            bool active = builtin == builtinNow;
            var lamp = new Theme.Lamp(7);
            lamp.Set(active ? Theme.Amber : Color.FromArgb(255, 74, 62, 44), active);
            var legend = Theme.Legend(title, 12, 0.95);
            legend.VerticalAlignment = VerticalAlignment.Center;
            var head = new StackPanel { Orientation = Orientation.Horizontal, Spacing = 6, Children = { lamp, legend } };
            var use = Theme.HardButton(active ? "In use · set up again" : "Use this");
            use.Click += (_, _) => { use.IsEnabled = false; ApplySetup(builtin); };
            var plate = Theme.Plate(new StackPanel
            {
                Spacing = 10,
                Children = { head, new TextBlock { Text = body, TextWrapping = TextWrapping.Wrap, Opacity = 0.75, FontSize = 13 }, use },
            }, new Thickness(18, 14, 18, 16));
            plate.Width = 360;
            return plate;
        }

        return Column(
            Header("Computer sound"),
            Card("Set up in one click", Column(
                    Row(Option(true, "Simple · free",
                            "Computer sound goes through your PC's built-in output (e.g. Realtek) and the UMC22 picks it up there. " +
                            "Your one free VB-CABLE then carries your mic to Discord and games. The PC's own speakers are muted while this runs and unmuted when it stops. " +
                            "If it sounds muffled, turn off 'Audio enhancements' and 'Spatial sound' for that output in Windows sound settings."),
                        Option(false, "Virtual cables",
                            "Computer sound plays into a virtual cable. Your mic for apps then needs a second cable (for example VB-CABLE A+B, which is donationware).")),
                    new TextBlock
                    {
                        TextWrapping = TextWrapping.Wrap, Opacity = 0.75, FontSize = 13,
                        Text = "Both use the free VB-CABLE for the mic. Your DAW keeps using the UMC22 ASIO driver either way. Using Voicemeeter? Close it, or you'll hear everything twice.",
                    },
                    Row(cable, soundSettings)),
                "Music apps (ASIO) talk to the UMC22 directly. Windows apps can't, so their sound and your mic go through Windows devices that this app connects to the UMC22."),
            Card("Play computer sound through the UMC22", Column(
                    Row(_params.Toggle("win.on", "Play computer sound"), _params.Toggle("win.mute", "Mute")),
                    Theme.Lcd(_winPlayState),
                    Row(_params.Slider("win.level", "Level", 300), Meter("PC L", 6), Meter("PC R", 7)),
                    Row(EndpointBox("play", "Device Windows plays into (Automatic follows the setup above)", endpoints, playCfg), makeDefault))),
            Card("Use the UMC22 as a mic in Discord, Valorant or OBS", Column(
                    _params.Toggle("win.rec.on", "Send my mic to computer apps"),
                    Theme.Lcd(_winRecState),
                    Theme.Legend("What the other apps hear", 10, 0.7),
                    micApps,
                    EndpointBox("rec", "Virtual cable for the mic (Automatic is fine)", endpoints, recCfg)),
                "The box above names exactly which microphone to pick in your apps. The mic needs a cable of its own: never the one computer sound plays into, or apps hear your computer instead of you."));
    }

    /// <summary>
    /// One-click setup: the bridge picks both devices automatically for the chosen method, both
    /// directions turn on, and Windows' output moves to the device computer sound is captured from.
    /// </summary>
    private void ApplySetup(bool builtin)
    {
        var queue = DispatcherQueue;
        Task.Run(() =>
        {
            string? err = null;
            foreach (var cmd in new[] { $"set win.via {(builtin ? 1 : 0)}", "win play auto", "win rec auto", "set win.on 1", "set win.rec.on 1" })
                if (_client.Request(cmd, out var e) is null) { err = e ?? cmd + " failed"; break; }
            string id = "";
            for (int i = 0; i < 40 && err is null && id.Length == 0; i++)
            {
                Thread.Sleep(100);
                using var st = _client.RequestJson("win status");
                if (st is not null && st.RootElement.GetProperty("play") is var play && play.GetProperty("state").GetString() == "running")
                    id = play.GetProperty("id").GetString() ?? "";
            }
            if (err is null && id.Length == 0) err = builtin ? "No built-in output device was found." : "No virtual output device was found. Install VB-CABLE first.";
            if (err is null && _client.Request($"win default {id}", out var e2) is null) err = e2;
            queue.TryEnqueue(() => Guard(() =>
            {
                _params.RefreshValues();
                ShowAdvanced(3); // rebuild: the lamps and device choices
                Report(err is null ? "Set up. Windows now plays into the device shown below." : null, err); // after the rebuild, which clears a stale "Failed"
            }));
        });
    }

    private FrameworkElement BuildSettings()
    {
        var blocks = new[] { 32, 64, 128, 256, 512, 1024, 2048 }.Select(b => ($"{b} samples", (double)b)).ToList();
        var asio = Theme.HardButton("Use the UMC22 with this app");
        var windows = Theme.HardButton("Give the UMC22 back to Windows");
        asio.Click += (_, _) => SwitchMode("asio");
        windows.Click += (_, _) => SwitchMode("windows");
        var autostart = new ToggleSwitch { Header = "Start the UMC22 engine when Windows starts", IsOn = AutostartEnabled() };
        autostart.Toggled += (_, _) => SetAutostart(autostart.IsOn);
        var reset = Theme.HardButton("Reset everything to defaults", "");
        reset.Click += (_, _) => { Report(_client.Request("reset", out var e), e); _params.RefreshValues(); };
        return Column(
            Header("General"),
            Card("Start-up", autostart, "Off is fine: music apps start the engine themselves when they open the UMC22."),
            Card("Sound quality & delay", Row(
                    _params.Choice("engine.rate", "Sample rate", [("32 kHz", 32000), ("44.1 kHz", 44100), ("48 kHz", 48000)]),
                    _params.Choice("engine.block", "Buffer", blocks)),
                "Your music app normally picks these while it plays. These are used when nothing else decides, for computer sound and hearing yourself. A smaller buffer means less delay but more risk of clicks."),
            Card("Expert", Row(_params.Choice("engine.profile", "Power"), _params.Choice("dither.mode", "Dither (to 16-bit)")),
                "Power: 'Efficient' saves CPU, 'Low latency' services USB every millisecond. Dither smooths the conversion to the UMC22's 16 bits. Which inputs your DAW sees is under Mic & instrument."),
            Card("Driver", Row(asio, windows),
                 "Everything in this app needs the first one. The second hands the UMC22 back to Windows' own basic driver, without music-app support. Use the first again after plugging the UMC22 into a different USB port. Switching asks for administrator approval."),
            Card("Reset", reset, "Resets the mixer, effects, volume and computer sound levels. Device choices and the driver stay."),
            Card("About this hardware", new TextBlock
            {
                TextWrapping = TextWrapping.Wrap,
                Opacity = 0.75,
                Text = "UMC22 = TI PCM2902 codec: 16-bit, 32 / 44.1 / 48 kHz, 2 in / 2 out, USB full speed. " +
                       "Gain, direct monitoring, output level and +48 V phantom power (rear switch) are analog controls " +
                       "that software cannot read or change. There is no " +
                       "firmware to update. Everything in this app runs in the umc22 engine on your PC.",
            }));
    }

    private FrameworkElement BuildDiagnostics()
    {
        _diagText = new TextBlock { FontFamily = new FontFamily("Cascadia Mono, Consolas"), FontSize = 13, TextWrapping = TextWrapping.Wrap, IsTextSelectionEnabled = true, Foreground = Theme.Solid(Theme.AmberLcd) };
        var report = Theme.HardButton("Create diagnostic report", "");
        var clear = Theme.HardButton("Clear clip indicators");
        var restart = Theme.HardButton("Force restart", "");
        report.Click += (_, _) =>
        {
            var path = _client.Request("diag", out var e);
            if (path is not null && File.Exists(path)) Process.Start(new ProcessStartInfo(path) { UseShellExecute = true });
            else Report(null, e);
        };
        clear.Click += (_, _) => _client.Request("clear-clips");
        restart.Click += (_, _) => Report(_client.Request("restart", out var e) is null ? null : "Engine restarted", e);
        UpdateStatus();
        return Column(
            Header("Troubleshooting"),
            Card("Quick fixes", new TextBlock
            {
                TextWrapping = TextWrapping.Wrap, Opacity = 0.75, FontSize = 13, LineHeight = 22,
                Text = "Clicks or dropouts: make the Buffer larger (the arrows on the overview).\n" +
                       "No sound at all: press RESTART on the overview.\n" +
                       "Red status light: plug the UMC22 in again. In a different USB port, press 'Use the UMC22 with this app' under General.\n" +
                       "Hearing yourself twice or with an echo: switch DIRECT MONITOR off on the overview, or the real button on the unit.",
            }),
            Card("Engine", Theme.Lcd(_diagText, new Thickness(16, 12, 16, 12))),
            Row(report, clear, restart));
    }

    // -------------------------------------------------------------------------------------------
    // Live updates

    private void UpdateMeters()
    {
        if (_shared is null) return;
        _shared.Heartbeat();
        foreach (var (meter, l, r) in _stereoMeters)
        {
            var a = _shared.Meter(l);
            var b = _shared.Meter(r);
            meter.Set(Math.Max(a.Peak, b.Peak), Math.Max(a.Rms, b.Rms), a.Clips + b.Clips);
        }
        foreach (var (meter, index) in _meters)
        {
            var (peak, rms, clips) = _shared.Meter(index);
            meter.Set(peak, rms, clips);
        }
        if (_device is not null)
        {
            var in1 = _shared.Meter(0);
            var in2 = _shared.Meter(1);
            _device.Update(_deviceState, in1.Peak, in2.Peak, _deviceStatus, _deviceTip);
        }
    }

    private void UpdateStatus()
    {
        if (_shared is null && _client.Connect()) { _params.Load(); _shared = SharedState.Open(_client); }
        UpdateBanner();
        UpdateClientStrips();
        if (_diagText is null && _homeStats is null && _winPlayState is null && _winRecState is null && _micHomeState is null) return;
        using var status = _client.RequestJson("status");
        if (status is not null) UpdateHomeStats(status.RootElement);
        if (status is not null && status.RootElement.TryGetProperty("windows", out var w))
        {
            var play = w.GetProperty("play");
            _winPlayId = play.GetProperty("id").GetString() ?? "";
            if (_winPlayState is not null) _winPlayState.Text = WinStateText(play, play: true);
            if (_winHomeState is not null) _winHomeState.Text = WinStateText(play, play: true);
            var (micShort, micLong) = MicText(w, _params.Get("win.rec.on") >= 0.5, _params.Get("win.via") >= 0.5);
            if (_winRecState is not null) _winRecState.Text = micLong;
            if (_micHomeState is not null) _micHomeState.Text = micShort;
            if (_micHomeTip is not null) ToolTipService.SetToolTip(_micHomeTip, micLong);
        }
        if (_diagText is null) return;
        if (status is null) { _diagText.Text = "umc22svc is not running."; return; }
        var s = status.RootElement;
        double rate = s.GetProperty("rate").GetDouble();
        double Ms(string key) => rate > 0 ? s.GetProperty(key).GetDouble() * 1000 / rate : 0;
        var win = s.TryGetProperty("windows", out var ww) ? ww : default;
        string Dir(string d) => win.ValueKind == JsonValueKind.Object
            ? $"{WinStateText(win.GetProperty(d), d == "play")}, {(win.GetProperty(d).TryGetProperty("drops", out var n) ? n.GetInt32() : 0)} dropouts" : "–";
        _diagText.Text =
            $"State           {s.GetProperty("state").GetString()}\n" +
            $"Device          {(s.GetProperty("device").GetBoolean() ? "connected (ASIO mode)" : "not available")}\n" +
            $"Format          {rate:0} Hz, {s.GetProperty("block").GetInt32()} samples\n" +
            $"Latency         in {Ms("inLatency"):0.00} ms, out {Ms("outLatency"):0.00} ms\n" +
            $"Engine load     {s.GetProperty("dspLoad").GetDouble() * 100:0.00} % of one block\n" +
            $"Dropouts        {s.GetProperty("xruns").GetInt32()}\n" +
            $"USB errors      {s.GetProperty("usbErrors").GetInt32()}\n" +
            $"Clients         {s.GetProperty("clients").GetArrayLength()}\n" +
            $"Windows play    {Dir("play")}\n" +
            $"Windows mic     {Dir("rec")}";
    }

    private void UpdateBanner()
    {
        using var status = _client.RequestJson("status");
        if (status is null)
        {
            _banner.Severity = InfoBarSeverity.Error;
            _banner.Title = "Service not running";
            _banner.Message = "umc22svc could not be started. Reinstall the UMC22 driver.";
            _banner.IsOpen = true;
            return;
        }
        var s = status.RootElement;
        bool connected = s.GetProperty("device").GetBoolean();
        bool running = s.GetProperty("state").GetString() == "running";
        double rate = s.GetProperty("rate").GetDouble();
        int clients = s.GetProperty("clients").GetArrayLength();
        _deviceState = !connected ? LinkState.Offline : running ? LinkState.Running : LinkState.Ready;
        _deviceStatus = !connected ? "NOT CONNECTED" : running ? $"ASIO · {rate / 1000:0.#} kHz" : "ASIO · READY";
        _deviceTip = !connected
            ? "Red: not connected. Plug in the UMC22. In a different USB port, press 'Use the UMC22 with this app' under Settings → General."
            : running ? $"Green: running at {rate / 1000:0.#} kHz, {s.GetProperty("block").GetInt32()} samples · {Plural(clients, "music app")}"
            : "Amber: ready. The engine starts by itself when a music app opens the UMC22, or when computer sound or DIRECT MONITOR is on (no CPU until then).";
        if (_banner.Title is "Done" or "Failed" or "Switching driver…") return; // keep a fresh result visible
        if (!connected)
        {
            _banner.Severity = InfoBarSeverity.Warning;
            _banner.Title = "UMC22 not available";
            _banner.Message = "Plug in the UMC22. If it was given back to Windows, press 'Use the UMC22 with this app' under General.";
            _banner.IsOpen = true;
            return;
        }
        _banner.IsOpen = false; // healthy: the status lamp on Home says enough
    }

    private void SwitchMode(string mode)
    {
        _banner.Severity = InfoBarSeverity.Informational;
        _banner.Title = "Switching driver…";
        _banner.Message = "Approve the administrator prompt.";
        _banner.IsOpen = true;
        var queue = DispatcherQueue;
        Task.Run(() =>
        {
            var r = _client.Request($"mode {mode}", out var err);
            queue.TryEnqueue(() => Report(r, err));
        });
    }

    private void Report(string? ok, string? error)
    {
        _banner.Severity = ok is null ? InfoBarSeverity.Error : InfoBarSeverity.Success;
        _banner.Title = ok is null ? "Failed" : "Done";
        _banner.Message = ok is null ? error ?? "" : ok.Length > 0 ? ok : "Saved.";
        _banner.IsOpen = true;
        // Results fade after a few seconds so they never look like the current state.
        var timer = DispatcherQueue.CreateTimer();
        timer.Interval = TimeSpan.FromSeconds(5);
        timer.IsRepeating = false;
        var title = _banner.Title;
        var message = _banner.Message;
        timer.Tick += (_, _) => Guard(() =>
        {
            if (_banner.Title != title || _banner.Message != message) return;
            _banner.Title = "";
            UpdateBanner();
        });
        timer.Start();
    }

    [System.Runtime.InteropServices.DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(IntPtr hwnd);

    private const string RunKey =@"Software\Microsoft\Windows\CurrentVersion\Run";

    private static bool AutostartEnabled()
    {
        using var key = Registry.CurrentUser.OpenSubKey(RunKey);
        return key?.GetValue("umc22svc") is not null;
    }

    private static void SetAutostart(bool on)
    {
        using var key = Registry.CurrentUser.OpenSubKey(RunKey, writable: true);
        if (key is null) return;
        // The panel is published to <bin>\panel, next to or one level below umc22svc.exe.
        var exe = Path.Combine(AppContext.BaseDirectory, "umc22svc.exe");
        if (!File.Exists(exe)) exe = Path.GetFullPath(Path.Combine(AppContext.BaseDirectory, "..", "umc22svc.exe"));
        if (on && File.Exists(exe)) key.SetValue("umc22svc", $"\"{exe}\"");
        else key.DeleteValue("umc22svc", throwOnMissingValue: false);
    }
}
