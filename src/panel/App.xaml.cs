using Microsoft.UI.Xaml;

namespace Umc22Panel;

public partial class App : Application
{
    private MainWindow? _window;

    public App()
    {
        InitializeComponent();
        if (Environment.GetEnvironmentVariable("UMC22_PANEL_TRACE") == "1")
            AppDomain.CurrentDomain.FirstChanceException += (_, e) => Log(e.Exception);
        // A control-panel glitch must never take the panel down silently: log it and carry on.
        UnhandledException += (_, e) =>
        {
            Log(e.Exception);
            e.Handled = true;
        };
    }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        try
        {
            if (Environment.GetEnvironmentVariable("UMC22_PANEL_MIN") == "1")
            {
                var w = new Window { Content = new Microsoft.UI.Xaml.Controls.TextBlock { Text = "minimal" } };
                w.Activate();
                return;
            }
            _window = new MainWindow();
            _window.Activate();
        }
        catch (Exception ex)
        {
            Log(ex);
            throw;
        }
    }

    public static void Log(Exception ex)
    {
        try
        {
            var dir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "umc22");
            Directory.CreateDirectory(dir);
            File.AppendAllText(Path.Combine(dir, "panel.log"), $"{DateTime.Now:yyyy-MM-dd HH:mm:ss} {ex}\n\n");
        }
        catch (IOException) { }
    }
}
