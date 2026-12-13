using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using Microsoft.Win32;

namespace FreeFalcon.Setup;

public partial class AddonsWindow : Window
{
    private readonly string game;
    private readonly Dictionary<CheckBox, (TheaterPack Pack, string? Source, bool WasEnabled)> options = new();
    private CancellationTokenSource? job;
    private bool scanned;
    internal static string? LastFolder => File.Exists(Settings) ? File.ReadAllText(Settings) : null;
    private static string Settings => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "FreeFalcon Central", "media.txt");
    internal static void Remember(string path)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(Settings)!);
        File.WriteAllText(Settings, path);
    }
    internal AddonsWindow(MainWindow owner, string root, string? media, string[]? selected = null)
    {
        Owner = owner;
        Resources = owner.Resources;
        InitializeComponent();
        game = root;
        Source.Text = media ?? (File.Exists(Settings) ? File.ReadAllText(Settings) : "");
        Loaded += async (_, _) => await Refresh(selected);
        Closing += (_, e) => { if (job != null) { e.Cancel = true; job.Cancel(); } };
    }

    private void SourceChanged(object sender, TextChangedEventArgs e)
    {
        scanned = false;
        if (Apply != null) Apply.IsEnabled = false;
        if (Status != null) Status.Text = "Scan the folder to refresh available packages.";
    }

    private void Busy(bool busy)
    {
        Source.IsEnabled = Pick.IsEnabled = Scan.IsEnabled = Packages.IsEnabled = !busy;
        Bar.Visibility = busy ? Visibility.Visible : Visibility.Collapsed;
        Cancel.Content = busy ? "Cancel" : "Close";
        Apply.IsEnabled = !busy && scanned && (options.Any(o => o.Key.IsChecked != o.Value.WasEnabled));
    }

    private async Task Refresh(string[]? selected = null)
    {
        var folder = Source.Text.Trim().Trim('"');
        Busy(true);
        Status.Text = "Checking packages…";
        scanned = false;
        options.Clear();
        Packages.Children.Clear();
        List<Extra> found = [];
        string? warning = null;
        try
        {
            if (folder.Length > 0)
            {
                found = await Task.Run(() =>
                {
                    if (!Directory.Exists(folder)) throw new DirectoryNotFoundException("Media folder unavailable. Browse to a different folder.");
                    return Extra.Discover(folder);
                });
                if (found.Count != 0) Remember(folder);
            }
        }
        catch (Exception error) { warning = error.Message; }
        try
        {
            void Add(TheaterPack pack)
            {
                string name = pack.Name;
                var media = found.FirstOrDefault(f => f.Name == name);
                bool active = pack.Enabled(game);
                bool available = active || media != null || pack.Installed(game) == true;
                var check = new CheckBox { Content = name, IsChecked = active || (available && selected?.Contains(name) == true),
                    IsEnabled = available, FontSize = 16, FontWeight = FontWeights.SemiBold };
                check.Checked += Changed;
                check.Unchecked += Changed;
                options.Add(check, (pack, media?.Location, active));
                string detail = active ? "Enabled" : !available ? "Media required" : pack.Installed(game) == true ? "Installed, disabled" : "Available";
                if (pack.ZipDir is "ZipsITO" or "ZipsTaiwan") detail += "   ·   Includes compatibility fix";
                if (pack.Definitions.Length > 1) detail += "   ·   Three theater entries";
                var panel = new StackPanel();
                panel.Children.Add(check);
                panel.Children.Add(new TextBlock { Text = detail, Foreground = active ? Brushes.LightGreen : Brushes.LightSteelBlue,
                    Margin = new Thickness(22, 3, 0, 10), FontSize = 13, TextWrapping = TextWrapping.Wrap });
                Packages.Children.Add(new Border { Child = panel, BorderBrush = (Brush)FindResource("Rule"), BorderThickness = new Thickness(0, 0, 0, 1) });
            }
            foreach (var pack in TheaterPack.All) Add(pack);
            scanned = true;
            Status.Text = warning ?? "Choose changes and apply. Switch active theaters in the game.";
        }
        catch (Exception error) { scanned = false; Status.Text = error.Message; }
        finally { Busy(false); }
    }

    private void Changed(object sender, RoutedEventArgs e) => Busy(false);
    private async void ScanClick(object sender, RoutedEventArgs e) => await Refresh();
    private async void Browse(object sender, RoutedEventArgs e)
    {
        var dialog = new OpenFolderDialog { Title = "Select your FreeFalcon media folder" };
        if (dialog.ShowDialog(this) == true) { Source.Text = dialog.FolderName; await Refresh(); }
    }
    private void CancelClick(object sender, RoutedEventArgs e)
    {
        if (job != null) job.Cancel();
        else Close();
    }
    private async void ApplyClick(object sender, RoutedEventArgs e)
    {
        if (job != null || !scanned) return;
        using var cancel = new CancellationTokenSource();
        job = cancel;
        Busy(true);
        var changes = options.Where(p => p.Key.IsChecked != p.Value.WasEnabled).Select(p => p.Value).ToArray();
        int completed = 0;
        IProgress<string> progress = new Progress<string>(message => { if (job == cancel) Status.Text = message; });
        string result;
        try
        {
            await Task.Run(() =>
            {
                Deployment.CheckLocation(game);
                GameFiles.RequireClosed();
                ModLibrary.RequireExclusive(game);
                foreach (var (pack, source, active) in changes)
                {
                    cancel.Token.ThrowIfCancellationRequested();
                    pack.Change(game, source, !active, progress.Report, cancel.Token);
                    completed++;
                }
            });
            result = $"Applied {completed} changes. Your game is ready.";
        }
        catch (Exception error) { result = $"Completed {completed} changes. " + (cancel.IsCancellationRequested ? "Cancelled." : error.Message); }
        finally { job = null; }
        await Refresh();
        Status.Text = result;
    }
}
