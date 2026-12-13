using System.Collections.ObjectModel;
using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media.Imaging;
using Microsoft.Win32;

namespace FreeFalcon.Setup;

public partial class MainWindow : Window
{
    private readonly ObservableCollection<Check> rows = [];
    private readonly CancellationTokenSource updateChecks = new();
    private CancellationTokenSource? running;
    private Report? report;
    private LauncherUpdate? availableUpdate;
    private ShortcutInfo? shortcutInfo;
    private string? stageMessage;
    private bool staging, closeAfterCleanup;

    public MainWindow()
    {
        InitializeComponent();
#if LOCAL_CREST
        LocalCrest.Source = new BitmapImage(new Uri("pack://application:,,,/FreeFalcon-Central-Setup;component/Assets/LocalCrest.png"));
        Wings.Visibility = Visibility.Collapsed;
        Crest.Visibility = Visibility.Visible;
#endif
        Height = Math.Min(Height, SystemParameters.WorkArea.Height);
        Width = Math.Min(Width, SystemParameters.WorkArea.Width);
        Rows.ItemsSource = rows;
        TargetPath.Text = @"C:\Games\FreeFalcon6";
        SourcePath.Text = Environment.GetCommandLineArgs().Skip(1).FirstOrDefault()
            ?? Media.Discover(AppContext.BaseDirectory) ?? "";
        Reset();
        Closing += (_, e) =>
        {
            updateChecks.Cancel();
            if (staging)
            {
                e.Cancel = closeAfterCleanup = true;
                Cancel();
            }
            else running?.Cancel();
        };
        Closed += (_, _) => updateChecks.Dispose();
        Loaded += async (_, _) => await CheckForUpdateAsync();
        string local = Path.TrimEndingDirectorySeparator(AppContext.BaseDirectory);
        if (File.Exists(Path.Combine(local, Deployment.Marker)))
            Loaded += async (_, _) => await OpenGame(local, false);
        else
        {
            try
            {
                var registered = Installation.ReadRegistry().FirstOrDefault(g => g.Version == "4.1");
                var game = registered?.BaseDir ?? TargetPath.Text;
                if (Deployment.HasMarker(game))
                {
                    Loaded += async (_, _) => await OpenGame(game, false);
                    return;
                }
            }
            catch { /* Preflight reports unreadable registry paths. */ }
            if (SourcePath.Text.Length > 0) Loaded += CheckClicked;
        }
    }

    private void Reset()
    {
        report = null;
        stageMessage = null;
        Install.Visibility = Visibility.Collapsed;
        Run.Style = (Style)FindResource("Primary");
        Run.ClearValue(MinWidthProperty);
        ViewReport.IsEnabled = Copy.IsEnabled = false;
        Copy.Content = "Copy report";
        CheckCount.Text = "NOT RUN";
        CheckCount.Foreground = (System.Windows.Media.Brush)FindResource("Muted");
        Summary.Text = "Drop a folder, Source.FF5, FF6d.7z or the original installer to select media.";
        AddOnHint.Visibility = Visibility.Visible;
        AddOnHint.Text = "Checks the media folder for theaters and replacement music.";
        Choices.Children.Clear();
        rows.Clear();
        rows.Add(new(Stage.Media, Status.Waiting, "Verify the original files by SHA-256"));
        rows.Add(new(Stage.Registry, Status.Waiting, "Locate Falcon 4.0 and FreeFalcon"));
        rows.Add(new(Stage.Destination, Status.Waiting, "Check isolation, space and access"));
        rows.Add(new(Stage.Release, Status.Waiting, "Verify the required game patch on GitHub"));
    }

    private void InputChanged(object sender, TextChangedEventArgs e)
    {
        // Only shorten the unfocused preview. Editing, checks and reports use the full path.
        var field = (TextBox)sender;
        var path = field.Text;
        var end = path.LastIndexOf('\\');
        if (path.Length > 35 && end > 3 && path[1] == ':' && path[2] == '\\')
        {
            int parent = path.LastIndexOf('\\', end - 1);
            if (parent > 2 && path.Length - parent <= 30) end = parent;
            path = path[..3] + "…" + path[end..];
        }
        field.Tag = path;
        if (IsLoaded) Reset();
    }

    private void PickMedia(object sender, RoutedEventArgs e)
    {
        var dialog = new OpenFileDialog
        {
            Title = "Select original FreeFalcon media",
            Filter = "FreeFalcon media|Source.FF5;FF6d.7z;FreeFalcon6.0_Installer.exe|All files|*.*"
        };
        if (dialog.ShowDialog(this) == true) SourcePath.Text = dialog.FileName;
    }

    private void PickTarget(object sender, RoutedEventArgs e)
    {
        var dialog = new OpenFolderDialog { Title = "Choose an empty game folder or edit the path after selection" };
        if (dialog.ShowDialog(this) == true)
            TargetPath.Text = dialog.FolderName;
    }

    private void MediaDropped(object sender, DragEventArgs e)
    {
        if (running == null && PreflightPanel.IsVisible && e.Data.GetData(DataFormats.FileDrop) is string[] { Length: 1 } files)
            SourcePath.Text = files[0];
    }

    private async void CheckClicked(object sender, RoutedEventArgs e)
    {
        if (running != null)
        {
            Cancel();
            return;
        }

        Reset();
        using var cancellation = new CancellationTokenSource();
        running = cancellation;
        Inputs.IsEnabled = false;
        Run.Content = "Cancel";
        Summary.Text = "Checking your setup…";
        CheckCount.Text = "CHECKING";
        CheckCount.Foreground = (System.Windows.Media.Brush)FindResource("Gold");
        var progress = new Progress<Check>(check =>
        {
            if (running == cancellation) rows[(int)check.Stage] = check;
        });
        string source = SourcePath.Text.Trim().Trim('"');
        string target = TargetPath.Text.Trim('"');
        try
        {
            report = await Task.Run(() => Preflight.RunAsync(source, target, progress, cancellation.Token));
            cancellation.Token.ThrowIfCancellationRequested();
            foreach (var check in report.Checks) rows[(int)check.Stage] = check;
            CheckCount.Text = $"{rows.Count(c => c.Status == Status.Passed)} OF {rows.Count} PASSED";
            CheckCount.Foreground = (System.Windows.Media.Brush)FindResource(report.Ready ? "Pass" : "Gold");
            if (report.CanStage)
            {
                var folder = report.CanPatch ? Central.FolderFor(target) : Staging.FolderFor(target);
                bool existing = Directory.Exists(folder);
                SetInstallAction(report);
                Install.Visibility = Visibility.Visible;
                Run.ClearValue(StyleProperty);
                Run.MinWidth = 108;
                Summary.Text = report.CanPatch ? $"Install {report.Patch!.Tag}, radio voices and the launcher. Windows will ask to register Falcon 4.1. Falcon 4.0 stays unchanged."
                    : existing ? $"Check the existing files at {folder}. No files will be replaced."
                    : $"Only base staging is available at {folder}. The Central patch needs a compatible release.";
            }
            else Summary.Text = "Resolve the blocked checks before staging.";
            AddOnHint.Text = report.ExtrasWarning ?? (report.Extras.Count == 0
                ? "No theater or music packages detected beside verified media."
                : "");
            if (AddOnHint.Text.Length == 0) AddOnHint.Visibility = Visibility.Collapsed;
            if (ModManager.Available && report.CanPatch)
            {
                AddOnHint.Visibility=Visibility.Visible;
                AddOnHint.Text="Includes Central Edition with China War, railways and the enhanced 4K cockpit. Change profiles in Mods.";
            }
            foreach (var extra in report.Extras)
            {
                var box = new CheckBox
                {
                    Content = extra.Name, Tag = extra, ToolTip = extra.Note + "\n" + extra.Location
                };
                Choices.Children.Add(box);
            }
            ViewReport.IsEnabled = Copy.IsEnabled = true;
        }
        catch (OperationCanceledException)
        {
            Reset();
            Summary.Text = "Checks cancelled. Nothing installed.";
        }
        catch (Exception ex)
        {
            Reset();
            Summary.Text = $"Check failed. {ex.Message}";
        }
        finally
        {
            Inputs.IsEnabled = Run.IsEnabled = true;
            Run.Content = "Run checks";
            running = null;
        }
    }

    private void SetInstallAction(Report current)
    {
        var hasStage = Directory.Exists(Staging.FolderFor(current.Target));
        Install.Content = current.CanPatch
            ? "Install"
            : hasStage ? "Verify stage" : "Stage base";
    }

    private void Cancel()
    {
        running?.Cancel();
        Run.IsEnabled = false;
        Summary.Text = staging ? "Cancelling and cleaning up temporary files…" : "Cancelling…";
    }

    private async void InstallClicked(object sender, RoutedEventArgs e)
    {
        if (report is not { CanStage: true } current || running != null) return;
        using var cancellation = new CancellationTokenSource();
        running = cancellation;
        staging = true;
        Inputs.IsEnabled = ViewReport.IsEnabled = Choices.IsEnabled = CreateShortcut.IsEnabled = false;
        Install.Visibility = Visibility.Collapsed;
        Run.Content = "Cancel";
        StageBar.Visibility = Visibility.Visible;
        StageBar.IsIndeterminate = true;
        Summary.Text = "Rechecking local paths…";
        IProgress<StageProgress> progress = new Progress<StageProgress>(p =>
        {
            if (running != cancellation || cancellation.IsCancellationRequested) return;
            StageBar.IsIndeterminate = p.Percent == null;
            StageBar.Value = p.Percent ?? 0;
            Summary.Text = p.Percent == null ? p.Message : $"{p.Message}   {p.Percent}%";
        });
        try
        {
            if (current.CanPatch)
            {
                var target = await Task.Run(() => Deployment.InstallAsync(current, progress.Report, cancellation.Token));
                staging = false;
                running = null;
                string? shortcutWarning = null;
                if (CreateShortcut.IsChecked == true)
                {
                    try { DesktopShortcut.Create(target, overwrite: false); }
                    catch (Exception ex) { shortcutWarning = ex.Message; }
                }
                var selected = Choices.Children.OfType<CheckBox>().Where(c => c.IsChecked == true).Select(c => ((Extra)c.Tag).Name).ToArray();
                var media = Path.GetDirectoryName(current.Source);
                try { if (media != null) AddonsWindow.Remember(media); }
                catch (IOException) { /* The user can still browse for media. */ }
                catch (UnauthorizedAccessException) { }
                await OpenGame(target, !closeAfterCleanup);
                if (shortcutWarning != null && registered && !closeAfterCleanup) PlayStatus.Text = $"Ready to play. {shortcutWarning}";
                if (registered && selected.Length > 0 && !closeAfterCleanup) ShowExtras(media, selected);
            }
            else
            {
                var result = await Task.Run(() => Staging.PrepareAsync(current, progress.Report, cancellation.Token));
                stageMessage = result.Summary;
            }
        }
        catch (OperationCanceledException)
        {
            stageMessage = "Setup cancelled. Completed stages are preserved.";
        }
        catch (Exception ex)
        {
            stageMessage = $"Setup failed. {ex.Message}";
            closeAfterCleanup = false;
        }
        finally
        {
            staging = false;
            running = null;
            StageBar.Visibility = Visibility.Collapsed;
            StageBar.IsIndeterminate = false;
            Run.Content = "Run checks";
            Inputs.IsEnabled = ViewReport.IsEnabled = Choices.IsEnabled = CreateShortcut.IsEnabled = Run.IsEnabled = true;
            SetInstallAction(current);
            Install.Visibility = Visibility.Visible;
            Summary.Text = stageMessage;
            if (closeAfterCleanup) Close();
        }
    }

    private string installed = "";
    private void ShowBuild()
    {
        var plan = ModManager.Current(installed);
        ModsButton.IsEnabled=ModManager.Available;
        BuildName.Text = $"v{Release.CurrentVersion}   /   {plan.Profile}";
        ScenarioName.Text = ModPlan.Scenarios[plan.Scenario];
    }

    private async Task CheckForUpdateAsync()
    {
        try
        {
            var update = await Task.Run(() => Release.CheckUpdateAsync(updateChecks.Token));
            if (update == null || updateChecks.IsCancellationRequested || !IsLoaded) return;
            availableUpdate = update;
            UpdateText.Text = $"Update available: FreeFalcon Central {update.Tag}";
            UpdateBanner.Visibility = Visibility.Visible;
        }
        catch (Exception) { /* Keep setup and Play available offline. */ }
    }

    private void OpenUpdateClicked(object sender, RoutedEventArgs e)
    {
        if (availableUpdate == null) return;
        try { Process.Start(new ProcessStartInfo(availableUpdate.Url) { UseShellExecute = true }); }
        catch (Exception error)
        {
            if (PlayPanel.IsVisible) PlayStatus.Text = error.Message;
            else Summary.Text = error.Message;
        }
    }

    private void DismissUpdateClicked(object sender, RoutedEventArgs e) => UpdateBanner.Visibility = Visibility.Collapsed;

    private void RefreshShortcut()
    {
        try
        {
            shortcutInfo = DesktopShortcut.Inspect(installed);
            if (shortcutInfo.State == ShortcutState.Present)
            {
                ShortcutStatus.Text = "Desktop shortcut ready";
                ShortcutStatus.Foreground = (System.Windows.Media.Brush)FindResource("Muted");
                ShortcutButton.Visibility = Visibility.Collapsed;
            }
            else if (shortcutInfo.State == ShortcutState.DifferentTarget)
            {
                ShortcutStatus.Text = "Desktop shortcut points to another folder";
                ShortcutStatus.Foreground = (System.Windows.Media.Brush)FindResource("Gold");
                ShortcutButton.Content = "Update desktop shortcut";
                ShortcutButton.Visibility = Visibility.Visible;
            }
            else
            {
                ShortcutStatus.Text = "No desktop shortcut";
                ShortcutStatus.Foreground = (System.Windows.Media.Brush)FindResource("Muted");
                ShortcutButton.Content = "Create desktop shortcut";
                ShortcutButton.Visibility = Visibility.Visible;
            }
        }
        catch (Exception)
        {
            shortcutInfo = null;
            ShortcutStatus.Text = "";
            ShortcutButton.Visibility = Visibility.Collapsed;
        }
    }

    private void ShortcutClicked(object sender, RoutedEventArgs e)
    {
        try
        {
            bool updating = shortcutInfo?.State == ShortcutState.DifferentTarget;
            DesktopShortcut.Create(installed, overwrite: updating);
            RefreshShortcut();
            PlayStatus.Text = updating ? "Desktop shortcut updated." : "Desktop shortcut created.";
        }
        catch (Exception error) { PlayStatus.Text = error.Message; }
    }

    private bool registered;

    private async Task OpenGame(string target, bool register)
    {
        installed = target;
        Title = "FreeFalcon Central";
        PreflightPanel.Visibility = Visibility.Collapsed;
        PlayPanel.Visibility = Visibility.Visible;
        InstalledPath.Text = target;
        BuildName.Text = Release.Supported.Tag + "   /   Windows x64";
        GameTools.IsEnabled = Play.IsEnabled = Verify.IsEnabled = false;
        PlayStatus.Text = "Checking the installation…";
        FilesStatus.Text = "Checking game files and radio voices…";
        RegistryStatus.Text = "";
        ShortcutStatus.Text = "";
        ShortcutButton.Visibility = Visibility.Collapsed;
        try
        {
            await Task.Run(() =>
            {
                Deployment.CheckLocation(target);
                Deployment.CheckFiles(target);
                RuntimeCheck.Validate(target);
                ModManager.Verify(target);
            });
            FilesStatus.Text = "Game and runtime checked   ·   31,322 radio clips";
            ShowBuild();
            RefreshShortcut();
            registered = Registration.IsRegistered(target);
            if (!registered)
            {
                Play.Content = "Finish setup";
                RegistryStatus.Text = "Falcon 4.1 registration pending";
                PlayStatus.Text = "Windows approval is required to register this game folder.";
                Play.IsEnabled = !register;
                if (!register) return;
                await Registration.CompleteAsync(target);
                registered = true;
            }
            RegistryStatus.Text = "Falcon 4.1 registered   ·   32-bit registry view";
            PlayStatus.Text = "Ready to play.";
            Play.Content = "Play";
            GameTools.IsEnabled = Play.IsEnabled = true;
        }
        catch (Exception error)
        {
            PlayStatus.Text = error.Message;
            if (register && !registered && RegistryStatus.Text.Length != 0) Play.IsEnabled = true;
        }
        finally { Verify.IsEnabled = true; }
    }

    private async void VerifyClicked(object sender, RoutedEventArgs e) => await OpenGame(installed, false);

    private void ControlsClick(object sender, RoutedEventArgs e)
    {
        try { new ControlsWindow(installed) { Owner = this }.ShowDialog(); }
        catch (Exception error) { PlayStatus.Text = error.GetBaseException().Message; }
    }

    private void ModsClick(object sender,RoutedEventArgs e)
    {
        try { new ModsWindow(this,installed).ShowDialog(); ShowBuild(); }
        catch(Exception ex){PlayStatus.Text=ex.GetBaseException().Message;}
    }
    private void SettingsClick(object sender,RoutedEventArgs e) => ShowTools(false);
    private void UtilitiesClick(object sender,RoutedEventArgs e) => ShowTools(true);
    private void ShowTools(bool utilities)
    {
        try { new ToolsWindow(this,installed,utilities).ShowDialog(); }
        catch(Exception ex){PlayStatus.Text=ex.GetBaseException().Message;}
    }

    private void ExtrasClick(object sender, RoutedEventArgs e) => ShowExtras(null, null);
    private void ShowExtras(string? media, string[]? selected)
    {
        try
        {
            if (selected == null || selected.Any(name=>name!="Music replacement"))
                new AddonsWindow(this, installed, media, selected).ShowDialog();
            if (selected?.Contains("Music replacement")==true)
                new ModsWindow(this,installed,media,true).ShowDialog();
            ShowBuild();
        }
        catch (Exception error) { PlayStatus.Text = error.GetBaseException().Message; }
    }

    private void FolderClicked(object sender, RoutedEventArgs e)
    {
        try { Process.Start(new ProcessStartInfo(installed) { UseShellExecute = true }); }
        catch (Exception error) { PlayStatus.Text = error.Message; }
    }

    private async void PlayClicked(object sender, RoutedEventArgs e)
    {
        if (!registered) { await OpenGame(installed, true); return; }
        GameTools.IsEnabled = Play.IsEnabled = Verify.IsEnabled = false;
        try
        {
            using var game = Deployment.Start(installed, Windowed.IsChecked == true);
            PlayStatus.Text = "FreeFalcon is running.";
            await game.WaitForExitAsync();
            PlayStatus.Text = game.ExitCode == 0 ? "Ready to play." : $"Game exited with code {game.ExitCode}. Check FFDebug.log in the game folder.";
        }
        catch (Exception error) { PlayStatus.Text = error.Message; }
        finally { GameTools.IsEnabled = Play.IsEnabled = Verify.IsEnabled = true; }
    }

    private void ShowReport(object sender, RoutedEventArgs e)
    {
        if (report == null) return;
        var selected = Choices.Children.OfType<CheckBox>().Where(box => box.IsChecked == true)
            .Select(box => (Extra)box.Tag);
        ReportText.Text = (stageMessage == null ? "" : stageMessage + "\n\n") + report.Describe(selected);
        ReportText.ScrollToHome();
        CopyHint.Text = "This report includes local file paths.";
        Copy.Content = "Copy report";
        PreflightPanel.Visibility = Visibility.Collapsed;
        ReportPanel.Visibility = Visibility.Visible;
        Copy.Focus();
    }

    private void HideReport(object sender, RoutedEventArgs e)
    {
        ReportPanel.Visibility = Visibility.Collapsed;
        PreflightPanel.Visibility = Visibility.Visible;
        ViewReport.Focus();
    }

    private void CopyClicked(object sender, RoutedEventArgs e)
    {
        try
        {
            Clipboard.SetText(ReportText.Text);
            Copy.Content = "Copied";
            CopyHint.Text = "Report copied to the clipboard.";
        }
        catch (System.Runtime.InteropServices.ExternalException)
        {
            CopyHint.Text = "Clipboard busy. Try copying again.";
        }
    }
}
