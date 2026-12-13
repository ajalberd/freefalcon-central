using System.Diagnostics;
using System.IO;
using System.Security.Cryptography;

namespace FreeFalcon.Setup;

internal static class Deployment
{
    internal const string Launcher = "FreeFalcon Central.exe";
    internal const string Marker = "FreeFalcon-Central.install";
    internal const string GameHash = "B8D5E7F010A540A33FB6A8E7948CE14665A670AA517CAF01BC68148B81696CF9";
    private const string VoiceHash = "8BDC94B2F03CFE3BCE07E4EFF34C29B277595010A8214ED0299B407843980277";
    private const string Voice = @"sounds\falcon_pcm.tlk";

    internal static async Task<string> InstallAsync(Report report, Action<StageProgress> progress, CancellationToken token)
    {
        if (!IsPublished)
            throw new InvalidOperationException("Use the published single-file launcher to install the game.");
        string target = Destination.ValidatePath(report.Target);
        var candidate = await Central.PrepareAsync(report, progress, token);
        return await Staging.BuildFolderAsync(target, target, Destination.InstallSpace, async (work, _) =>
        {
            Central.CopyBase(Path.Combine(candidate.Folder, "Game"), work, candidate.Files, progress, token,
                "Installing FreeFalcon Central…");
            Central.VerifyCopy(work, candidate.Hashes, progress, token);
            token.ThrowIfCancellationRequested();
            progress(new("Converting 31,322 radio clips…"));
            await ConvertVoiceAsync(work, token);
            progress(new("Installing the launcher and checking game files…"));
            InstallDesktopFit(work);
            var launcher = Path.Combine(work, Launcher);
            File.Copy(Environment.ProcessPath!, launcher);
            CheckHash(launcher, Hash(Environment.ProcessPath!));
            File.WriteAllText(Path.Combine(work, Marker), Release.Supported.Tag);
            if (ModManager.Available)
                ModManager.Apply(work, ModPlan.Central, null, m => progress(new(m)), token);
            CheckFiles(work);
            RuntimeCheck.Validate(work);
            return target;
        }, token);
    }

    internal static void InstallDesktopFit(string root)
    {
        var folder = Directory.CreateDirectory(Path.Combine(root, "config", "mods"));
        using var source = typeof(Deployment).Assembly.GetManifestResourceStream("DesktopFit.cfg")
            ?? throw new InvalidDataException("Missing desktop fit settings.");
        using var output = File.Open(Path.Combine(folder.FullName, "DesktopFit.cfg"), FileMode.CreateNew, FileAccess.Write);
        source.CopyTo(output);
    }

    // Only a bundled app can be copied to another directory as one executable.
    [System.Diagnostics.CodeAnalysis.UnconditionalSuppressMessage("SingleFile", "IL3000",
        Justification = "An empty Location is the intended check for a bundled launcher assembly.")]
    internal static bool IsPublished => string.IsNullOrEmpty(typeof(Deployment).Assembly.Location);

    private static async Task ConvertVoiceAsync(string work, CancellationToken token)
    {
        var info = new ProcessStartInfo(Path.Combine(work, "st80conv.exe"))
        {
            UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = work,
            ArgumentList = { @"sounds\falcon.tlk", Voice }
        };
        using var converter = Process.Start(info) ?? throw new IOException("Unable to start the voice converter.");
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(token);
        timeout.CancelAfter(TimeSpan.FromMinutes(5));
        try { await converter.WaitForExitAsync(timeout.Token); }
        catch (OperationCanceledException)
        {
            if (!converter.HasExited) converter.Kill();
            await converter.WaitForExitAsync();
            token.ThrowIfCancellationRequested();
            throw new IOException("Voice conversion timed out.");
        }
        if (converter.ExitCode != 0) throw new InvalidDataException($"Voice conversion failed ({converter.ExitCode}).");
    }

    internal static string Hash(string path)
    {
        if (File.GetAttributes(path).HasFlag(FileAttributes.ReparsePoint))
            throw new InvalidDataException($"Unexpected link at {path}.");
        using var file = File.OpenRead(path);
        return Convert.ToHexString(SHA256.HashData(file));
    }

    internal static void CheckHash(string path, string hash)
    {
        if (Hash(path) != hash) throw new InvalidDataException($"File verification failed at {path}.");
    }

    internal static void CheckFiles(string root)
    {
        if (!HasMarker(root) || !File.Exists(Path.Combine(root, Launcher)))
            throw new InvalidDataException("Missing FreeFalcon Central installation record or launcher.");
        foreach (string dir in new[] { "sounds", "terrdata", @"terrdata\objects", @"terrdata\misctex", @"terrdata\korea" })
            if (File.GetAttributes(Path.Combine(root, dir)).HasFlag(FileAttributes.ReparsePoint))
                throw new InvalidDataException($"Unexpected link at {dir}.");
        CockpitPack.CheckEngine(root);
        CheckHash(Path.Combine(root, Voice), VoiceHash);
    }

    internal static bool HasMarker(string root)
    {
        var marker = new FileInfo(Path.Combine(root, Marker));
        return marker.Exists && !marker.Attributes.HasFlag(FileAttributes.ReparsePoint) && marker.Length < 128 &&
            File.ReadAllText(marker.FullName) == Release.Supported.Tag;
    }

    internal static void CheckLocation(string target)
    {
        var games = Installation.ReadRegistry();
        Destination.CheckLocation(Destination.ValidatePath(target), games.Where(g => g.Version == "4.0").ToArray());
        if (games.Any(g => g.Version == "4.1" && (g.View != Microsoft.Win32.RegistryView.Registry32 ||
            !g.BaseDir.Equals(target, StringComparison.OrdinalIgnoreCase))))
            throw new InvalidDataException("Another Falcon 4.1 installation is registered. No changes made.");
    }

    internal static Process Start(string target, bool windowed)
    {
        CheckLocation(target);
        if (!Registration.IsRegistered(target)) throw new InvalidDataException("Finish registration first.");
        CockpitPack.CheckEngine(target);
        ModManager.Verify(target);
        var start = new ProcessStartInfo(Path.Combine(target, "FFViper.exe"))
        {
            WorkingDirectory = target, UseShellExecute = false
        };
        if (windowed) start.ArgumentList.Add("-window");
        LaunchPreferences.Read(target).Configure(start);
        return Process.Start(start) ?? throw new IOException("Game could not start.");
    }
}
