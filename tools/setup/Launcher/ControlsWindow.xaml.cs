using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Input;
using System.Xml.Linq;

namespace FreeFalcon.Setup;

public partial class ControlsWindow : Window
{
    private readonly string game;
    private Bindings model = null!;
    private List<ControlRow> rows = [];
    private List<XElement> current = [];
    private bool loading;
    private HashSet<string>? exact;
    private ControlRow? Row => Table.SelectedItem as ControlRow;
    private InputDevice? Input => Device.SelectedItem as InputDevice;
    private XElement? Previous => current.ElementAtOrDefault(Existing.SelectedIndex);

    internal ControlsWindow(string root)
    {
        game = root;
        InitializeComponent();
        WindowState = WindowState.Maximized;
        State.ItemsSource = new[] { "All bindings", "Assigned", "Unassigned", "Conflicts" };
        State.SelectedIndex = 0;
        LoadControls();
        Closing += (_, e) => e.Cancel = !Discard();
    }

    private bool Discard() => model.Pending == 0 || MessageBox.Show(this,
        "Discard your unsaved binding changes?", "Controls", MessageBoxButton.YesNo, MessageBoxImage.Question,
        MessageBoxResult.No) == MessageBoxResult.Yes;

    private void LoadControls()
    {
        List<InputDevice> attached;
        string? warning = null;
        try { attached = InputDevice.Attached(); }
        catch (SharpDX.SharpDXException) { attached = []; warning = "DirectInput unavailable. Showing saved bindings."; }
        var next = new Bindings(game, attached);
        loading = true;
        model = next;
        rows = model.Rows();
        Connected.Text = warning ?? $"{attached.Count} controllers connected    /    {model.Devices.Count - 1 - attached.Count} offline    /    Shared across pilots";
        exact = null;
        Search.Clear();
        Groups.ItemsSource = new[] { "All commands", "HOTAS", "Left panel", "Center panel", "Right panel" }
            .Concat(rows.Select(r => r.Group).Distinct().Order()).Distinct().ToList();
        Groups.SelectedIndex = 0;
        Scope.ItemsSource = new[] { "All devices" }.Concat(model.Devices.Select(d => d.Title)).ToList();
        Scope.SelectedIndex = 0;
        Device.ItemsSource = model.Devices;
        Device.SelectedIndex = 0;
        Table.FrozenColumnCount = 0;
        Table.Columns.Clear();
        void Column(string title, string prop, double weight, double min)
        {
            var style = new Style(typeof(TextBlock));
            style.Setters.Add(new Setter(TextBlock.TextTrimmingProperty, TextTrimming.CharacterEllipsis));
            style.Setters.Add(new Setter(ToolTipProperty, new Binding(prop)));
            var caption = new TextBlock { Text = title.Replace("  ·  ", "\n"), TextTrimming = TextTrimming.CharacterEllipsis, ToolTip = title };
            Table.Columns.Add(new DataGridTextColumn { Header = caption, Binding = new Binding(prop), ElementStyle = style,
                CanUserSort = !prop.StartsWith("Cells"),
                Width = new DataGridLength(weight, DataGridLengthUnitType.Star), MinWidth = min, SortMemberPath = prop });
        }
        Column("Command", "Label", 1.7, 230);
        Column("Group", "Group", 0.85, 142);
        for (int i = 0; i < model.Devices.Count; i++)
            Column(model.Devices[i].Title, $"Cells[{i}]", 1, 180);
        Table.FrozenColumnCount = 1;
        loading = false;
        RefreshRows();
    }

    private void Filter(object sender, RoutedEventArgs e)
    {
        if (loading || model == null) return;
        if (sender == Search || sender == Scope || sender == Groups || sender == State) exact = null;
        string query = Search.Text.Trim();
        Hint.Visibility = Search.Text.Length == 0 ? Visibility.Visible : Visibility.Collapsed;
        int idx = Scope.SelectedIndex - 1;
        var terms = query.Split(' ', StringSplitOptions.RemoveEmptyEntries);
        var result = rows.Where(r =>
        {
            if (exact != null) return exact.Contains(r.Function);
            if (Groups.SelectedIndex > 0 && r.Group != (string)Groups.SelectedItem) return false;
            bool bound = idx < 0 ? r.Bound : r.Cells[idx].Length != 0;
            if (State.SelectedIndex == 1 && !bound || State.SelectedIndex == 2 && bound ||
                State.SelectedIndex == 3 && !r.Conflict || idx >= 0 && State.SelectedIndex == 0 && !bound) return false;
            string text = $"{r.Function} {r.Label} {r.Group} " + (idx < 0 ? string.Join(" ", r.Cells) : r.Cells[idx]);
            return terms.All(t => text.Contains(t, StringComparison.OrdinalIgnoreCase));
        }).ToArray();
        Table.ItemsSource = result;
        Table.SelectedIndex = result.Length == 0 ? -1 : 0;
        if (sender == Scope && idx >= 0) Device.SelectedIndex = idx;
        Count.Text = $"{result.Length:N0} of {rows.Count:N0} commands    ·    {result.Count(r => r.Conflict)} with conflicts    ·    Double-click a cell to assign";
        UpdateSelected();
    }

    private void RefreshRows()
    {
        var id = Row?.Function;
        rows = model.Rows();
        Filter(this, new RoutedEventArgs());
        if (Table.Items.OfType<ControlRow>().FirstOrDefault(x => x.Function == id) is { } item)
        {
            Table.SelectedItem = item;
            Table.ScrollIntoView(item);
        }
        Undo.IsEnabled = Save.IsEnabled = model.Pending > 0;
        UpdateSelected();
    }

    private void Reload(object sender, RoutedEventArgs e)
    {
        try { if (Discard()) LoadControls(); }
        catch (Exception error) { Status.Text = error.Message; }
    }

    private void UpdateSelected()
    {
        if (loading || model == null || Input == null) return;
        Selected.Text = Row == null ? "No matching commands" : $"{Row.Label}   ·   {Row.Function}";
        Selected.ToolTip = Selected.Text;
        current = Row == null ? [] : model.For(Input.Id, Row.Function).DistinctBy(Gesture.Id).ToList();
        Existing.ItemsSource = current.Select(Gesture.Describe).Append("New binding").ToList();
        Existing.SelectedIndex = 0;
        Assign.IsEnabled = Existing.IsEnabled = Row != null;
        Clear.IsEnabled = Previous != null;
        Status.Text = Row?.Conflict == true ? "Conflicting input. Review assignments before saving."
            : model.Pending > 0 ? "Unsaved changes. Save to apply and back up the previous files." : "Choose a device and an assignment, or add a new one.";
    }

    private void ChangeDevice(object sender, SelectionChangedEventArgs e) => UpdateSelected();
    private void SelectRow(object sender, SelectionChangedEventArgs e) => UpdateSelected();
    private void ChangeExisting(object sender, SelectionChangedEventArgs e) => Clear.IsEnabled = Previous != null;
    private void CellChanged(object sender, EventArgs e)
    {
        if (!loading && Table.CurrentColumn is { DisplayIndex: >= 2 } column) Device.SelectedIndex = column.DisplayIndex - 2;
    }
    private void EditCell(object sender, MouseButtonEventArgs e)
    {
        if (e.OriginalSource is DependencyObject element && ItemsControl.ContainerFromElement(Table, element) is DataGridRow)
            AssignClick(sender, e);
    }

    private void ClearClick(object sender, RoutedEventArgs e)
    {
        if (Row == null || Input == null || Previous == null) return;
        model.Edit(Input.Id, Row.Function, Previous, null, false);
        RefreshRows();
    }

    private void AssignClick(object sender, RoutedEventArgs e)
    {
        if (Row == null || Input == null) return;
        try
        {
            var dialog = new CaptureWindow(Input, Row.Label) { Owner = this };
            if (dialog.ShowDialog() != true || dialog.Result == null) return;
            if (Previous != null && Gesture.Id(Previous) == Gesture.Id(dialog.Result)) return;
            if (Input.Keyboard && Gesture.Number(dialog.Result, "k1") is int prefix && prefix > 0)
            {
                int mods = Gesture.Number(dialog.Result, "m1");
                if (!model.For("keyboard", "CommandsSetKeyCombo").Any(k => Gesture.Id(k) == Gesture.Id(Gesture.Key(prefix, mods))) &&
                    !model.Rows().Any(r => model.For("keyboard", r.Function).Any(k => Gesture.Number(k, "k1") == prefix && Gesture.Number(k, "m1") == mods)))
                    throw new InvalidDataException("Choose an existing prefix or assign it to Key Combination first.");
            }
            var collision = model.Conflict(Input.Id, dialog.Result, Previous);
            if (collision != null && MessageBox.Show(this,
                $"{Gesture.Describe(collision)} already belongs to {(string?)collision.Attribute("function")}. Move it to {Row.Label}?",
                "Binding in use", MessageBoxButton.YesNo, MessageBoxImage.Question, MessageBoxResult.No) != MessageBoxResult.Yes) return;
            model.Edit(Input.Id, Row.Function, Previous, dialog.Result, true);
            RefreshRows();
        }
        catch (Exception error) { Status.Text = error.Message; }
    }

    private void SaveClick(object sender, RoutedEventArgs e)
    {
        try
        {
            model.Save();
            RefreshRows();
            Status.Text = "Saved. Original files are available under Backups.";
        }
        catch (Exception error) { Status.Text = error.Message; }
    }

    private void FindClick(object sender, RoutedEventArgs e)
    {
        if (Input == null) return;
        var device = Input;
        var capture = new CaptureWindow(device, "Find assigned commands") { Owner = this };
        if (capture.ShowDialog() != true || capture.Result == null) return;
        loading = true;
        State.SelectedIndex = Groups.SelectedIndex = 0;
        Scope.SelectedIndex = Device.SelectedIndex + 1;
        Search.Text = Gesture.Describe(capture.Result);
        loading = false;
        exact = model.Matches(device.Id, capture.Result);
        Filter(this, e);
        Status.Text = exact.Count == 0 ? "This input is unassigned. Clear the search to choose a command." : "Clear the search to show all commands.";
    }

    private void UndoClick(object sender, RoutedEventArgs e)
    {
        model.Undo();
        RefreshRows();
    }

    private void Backups(object sender, RoutedEventArgs e)
    {
        try
        {
            var folder = GameFiles.PathIn(game, @"Central Backups\Bindings");
            if (!Directory.Exists(folder)) { Status.Text = "No saved changes yet."; return; }
            Process.Start(new ProcessStartInfo(folder) { UseShellExecute = true });
        }
        catch (Exception error) { Status.Text = error.Message; }
    }
}
