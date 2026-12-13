using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Threading;
using System.Xml.Linq;
using SharpDX.DirectInput;
using Key = System.Windows.Input.Key;
using Keyboard = System.Windows.Input.Keyboard;

namespace FreeFalcon.Setup;

internal sealed class CaptureWindow : Window
{
    internal XElement? Result { get; private set; }
    private readonly TextBlock preview = new() { FontSize = 22, Foreground = Brushes.Orange, Margin = new Thickness(0, 18, 0, 18) };
    private readonly Button accept = new() { Content = "Use input", IsEnabled = false, Padding = new Thickness(16, 6, 16, 6) };
    private readonly CheckBox sequence = new() { Content = "Two-step keyboard shortcut", Foreground = Brushes.White };
    private readonly ComboBox choices = new() { Height = 31, VerticalContentAlignment = VerticalAlignment.Center };
    private readonly DispatcherTimer poll = new() { Interval = TimeSpan.FromMilliseconds(40) };
    private DirectInput? input;
    private Joystick? stick;
    private JoystickState? last;
    private int first, firstMods;

    internal CaptureWindow(InputDevice device, string label)
    {
        Title = "Assign input";
        Width = 480;
        SizeToContent = SizeToContent.Height;
        ResizeMode = ResizeMode.NoResize;
        WindowStartupLocation = WindowStartupLocation.CenterOwner;
        Background = new SolidColorBrush(Color.FromRgb(26, 31, 39));
        Foreground = Brushes.White;
        FontSize = 14;
        var panel = new StackPanel { Margin = new Thickness(24) };
        Content = panel;
        panel.Children.Add(new TextBlock { Text = label, TextWrapping = TextWrapping.Wrap, FontSize = 20, FontWeight = FontWeights.SemiBold });
        panel.Children.Add(new TextBlock { Text = device.Title, Margin = new Thickness(0, 8, 0, 15), TextWrapping = TextWrapping.Wrap });
        if (device.Keyboard)
        {
            panel.Children.Add(sequence);
            sequence.Click += (_, _) => { first = 0; Result = null; preview.Text = "Press a key…"; accept.IsEnabled = false; };
            preview.Text = "Press a key or combination…";
            PreviewKeyDown += Capture;
        }
        else
        {
            var options = Enumerable.Range(0, device.Buttons).Select(Gesture.Button)
                .Concat(Enumerable.Range(0, device.Hats).SelectMany(h => Enumerable.Range(0, 8).Select(d => Gesture.Hat(h, d)))).ToArray();
            choices.ItemsSource = options.Select(Gesture.Describe).ToArray();
            choices.SelectionChanged += (_, _) => { if (choices.SelectedIndex >= 0) ShowChoice(options[choices.SelectedIndex]); };
            panel.Children.Add(choices);
            preview.Text = device.Instance == null ? "Select a button or hat" : "Press a button or move a hat…";
            if (device.Instance.HasValue) Loaded += (_, _) => StartCapture(device.Instance.Value);
        }
        panel.Children.Add(preview);
        var buttons = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
        var cancel = new Button { Content = "Cancel", IsCancel = true, Margin = new Thickness(0, 0, 10, 0), Padding = new Thickness(16, 6, 16, 6) };
        buttons.Children.Add(cancel);
        buttons.Children.Add(accept);
        accept.Click += (_, _) => DialogResult = true;
        panel.Children.Add(buttons);
        Closed += (_, _) => StopCapture();
    }

    private void ShowChoice(XElement choice)
    {
        Result = choice;
        preview.Text = Gesture.Describe(choice);
        accept.IsEnabled = true;
    }
    private void Capture(object sender, KeyEventArgs e)
    {
        var key = e.Key == Key.System ? e.SystemKey : e.Key;
        if (key == Key.Escape) { DialogResult = false; return; }
        if (key == Key.F4 && Keyboard.Modifiers.HasFlag(ModifierKeys.Alt)) return;
        e.Handled = true;
        if (e.IsRepeat || key is Key.LeftCtrl or Key.RightCtrl or Key.LeftAlt or Key.RightAlt or Key.LeftShift or Key.RightShift or Key.LWin or Key.RWin) return;
        uint scan = Gesture.MapVirtualKeyW((uint)KeyInterop.VirtualKeyFromKey(key), 4);
        if (scan == 0) return;
        int code = (int)(scan & 127) | (scan > 255 ? 128 : 0);
        var mods = Keyboard.Modifiers;
        int flags = (mods.HasFlag(ModifierKeys.Control) ? 2 : 0) | (mods.HasFlag(ModifierKeys.Shift) ? 1 : 0) | (mods.HasFlag(ModifierKeys.Alt) ? 4 : 0);
        if (sequence.IsChecked == true && first == 0)
        {
            first = code; firstMods = flags;
            preview.Text = Gesture.KeyName(code, flags) + " → …";
            accept.IsEnabled = false;
            return;
        }
        ShowChoice(Gesture.Key(code, flags, first, firstMods));
        first = firstMods = 0;
    }
    private void StartCapture(Guid guid)
    {
        try
        {
            input = new DirectInput();
            stick = new Joystick(input, guid);
            stick.SetCooperativeLevel(new WindowInteropHelper(this).Handle, CooperativeLevel.NonExclusive | CooperativeLevel.Foreground);
            stick.Acquire();
            poll.Tick += Poll;
            poll.Start();
        }
        catch (Exception) { Manual(); }
    }
    private void Poll(object? sender, EventArgs e)
    {
        try
        {
            stick!.Poll();
            var now = stick.GetCurrentState();
            if (last != null)
            {
                for (int i = 0; i < Math.Min(now.Buttons.Length, 128); i++)
                    if (now.Buttons[i] && !last.Buttons[i]) ShowChoice(Gesture.Button(i));
                for (int i = 0; i < Math.Min(now.PointOfViewControllers.Length, 4); i++)
                {
                    int angle = now.PointOfViewControllers[i];
                    if (angle >= 0 && angle != last.PointOfViewControllers[i]) ShowChoice(Gesture.Hat(i, (angle + 2250) / 4500 % 8));
                }
            }
            last = now;
        }
        catch (Exception) { Manual(); }
    }
    private void Manual()
    {
        StopCapture();
        if (Result == null) preview.Text = "Select an input from the list";
    }
    private void StopCapture()
    {
        poll.Stop();
        stick?.Dispose(); input?.Dispose();
        stick = null; input = null;
    }
}
