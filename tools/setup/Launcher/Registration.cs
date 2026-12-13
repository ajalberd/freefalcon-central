using Microsoft.Win32;
using Microsoft.Win32.SafeHandles;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;

namespace FreeFalcon.Setup;

internal static class Registration
{
    private const string Parent = @"SOFTWARE\MicroProse\Falcon";
    private const string Version = "4.1";
    private static readonly string[] Features = ["MPRDetect3Dx", "MPRDetectCPU", "MPRDetectMMX", "MPRDetectXMM"];

    private static Dictionary<string, string> Values(string target) => new()
    {
        ["baseDir"] = target, ["movieDir"] = target, ["FFver"] = "6.0",
        ["misctexDir"] = Path.Combine(target, @"terrdata\misctex"),
        ["objectDir"] = Path.Combine(target, @"terrdata\objects"),
        ["theaterDir"] = Path.Combine(target, @"terrdata\korea")
    };

    internal static bool IsRegistered(string target)
    {
        using var machine = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry32);
        using var key = machine.OpenSubKey(Parent + @"\" + Version);
        if (key == null) return false;
        Verify(key, target);
        return true;
    }

    internal static void Verify(RegistryKey key, string target)
    {
        foreach (var (name, value) in Values(target))
            if (!value.Equals(key.GetValue(name) as string, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException($"Falcon 4.1 has a different {name}. Existing registration preserved.");
        using var mpr = key.OpenSubKey("MPR");
        if (Features.Any(name => mpr?.GetValue(name) is not 1) ||
            string.IsNullOrWhiteSpace(key.GetValue("curTheater") as string))
            throw new InvalidDataException("Incomplete Falcon 4.1 registration. Existing values preserved.");
    }

    // Write only to a private sibling. RegRenameKey fails if another installer created 4.1 first.
    internal static void Publish(RegistryKey parent, string target)
    {
        using var existing = parent.OpenSubKey(Version);
        if (existing != null) throw new InvalidDataException("Falcon 4.1 is already registered.");
        string temporary = "FFC-" + Guid.NewGuid().ToString("N");
        using var pending = parent.CreateSubKey(temporary, writable: true);
        try
        {
            foreach (var (name, value) in Values(target)) pending.SetValue(name, value, RegistryValueKind.String);
            pending.SetValue("curTheater", "Korea");
            using (var mpr = pending.CreateSubKey("MPR"))
                foreach (var name in Features) mpr.SetValue(name, 1, RegistryValueKind.DWord);
            Verify(pending, target);
            int result = RegRenameKey(parent.Handle, temporary, Version);
            if (result != 0) throw new Win32Exception(result);
        }
        catch
        {
            parent.DeleteSubKeyTree(temporary, throwOnMissingSubKey: false);
            throw;
        }
    }

    [DllImport("advapi32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern int RegRenameKey(SafeRegistryHandle parent, string source, string destination);

    // The elevated process never runs game code, imports a script or modifies an existing key.
    internal static void Register(string input)
    {
        string target = Destination.ValidatePath(input);
        var before = Installation.ReadRegistry();
        if (before.Any(x => x.Version == Version)) throw new InvalidDataException("Falcon 4.1 is occupied.");
        Destination.CheckLocation(target, before);
        Deployment.CheckFiles(target);
        using var machine = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry32);
        using var parent = machine.CreateSubKey(Parent, writable: true);
        if (!before.SequenceEqual(Installation.ReadRegistry())) throw new InvalidDataException("Falcon registration changed.");
        Publish(parent, target);
    }

    internal static async Task CompleteAsync(string target)
    {
        if (IsRegistered(target)) return;
        var info = new ProcessStartInfo(Environment.ProcessPath!)
        {
            UseShellExecute = true, Verb = "runas", WorkingDirectory = Environment.SystemDirectory,
            WindowStyle = ProcessWindowStyle.Hidden, ArgumentList = { "--register", target }
        };
        try
        {
            using var helper = Process.Start(info) ?? throw new IOException("Windows could not start registration.");
            await helper.WaitForExitAsync();
            if (helper.ExitCode != 0 || !IsRegistered(target))
                throw new IOException("Windows could not register Falcon 4.1. Check permissions and existing registration.");
        }
        catch (Win32Exception error) when (error.NativeErrorCode == 1223)
        {
            throw new IOException("Windows approval cancelled. The files are ready. Choose Finish setup to retry.");
        }
    }
}
