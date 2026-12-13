using System.Diagnostics;
using System.IO;
using System.Security.Cryptography;
using System.Text;

namespace FreeFalcon.Setup;

internal record CockpitOptions(bool Enabled = false, bool Geometry = false, bool HD = false);

internal static class CockpitPack
{
    internal const string Name = "Enhanced 3D cockpit";
    internal const string Config = @"config\mods\CentralCockpit.cfg";
    internal const string HD = @"terrdata\objects\KoreaObj\912.central.dds";
    private const string Atlas = @"terrdata\objects\KoreaObj\912.dds";
    private const string Original = @"Central Backups\Cockpit\campaign-overhaul-1.exe";
    private const string Engine = "FFViper.exe";
    private const string EngineResource = "Cockpit.Engine";
    private const string ToolResource = "Cockpit.Tool";
    internal static readonly bool Available =
        typeof(CockpitPack).Assembly.GetManifestResourceNames().Contains(EngineResource);

    private static Stream Payload(string name) =>
        typeof(CockpitPack).Assembly.GetManifestResourceStream(name) ??
        throw new InvalidDataException("This build does not contain the cockpit pack.");

    private static readonly Lazy<string> EngineHash = new(() =>
    {
        using var input = Payload(EngineResource);
        return Convert.ToHexString(SHA256.HashData(input));
    });

    private static string Settings(CockpitOptions o, string? hdHash) =>
        $"// Central cockpit v1 {hdHash ?? "stock"}\r\nset g_bEnhancedCockpit 1\r\n" +
        $"set g_bCockpitGeometry {(o.Geometry ? 1 : 0)}\r\nset g_bCockpitAtlasHD {(o.HD ? 1 : 0)}\r\n";

    internal static bool CheckEngine(string game)
    {
        string digest = Deployment.Hash(GameFiles.PathIn(game, Engine));
        if (digest == Deployment.GameHash) return false;
        if (Available && digest == EngineHash.Value) return true;
        throw new InvalidDataException("Unrecognized FFViper.exe. Restore the matching Central game or launcher build.");
    }

    internal static CockpitOptions Read(string game)
    {
        bool active = CheckEngine(game);
        var config = GameFiles.PathIn(game, Config);
        var atlas = GameFiles.PathIn(game, HD);
        if (!active && !File.Exists(config) && !File.Exists(atlas)) return new();
        if (active && File.Exists(config) && new FileInfo(config).Length < 512)
        {
            Deployment.CheckHash(GameFiles.PathIn(game, Original), Deployment.GameHash);
            string? digest = GameFiles.Digest(atlas);
            foreach (bool detail in new[] { true, false })
            {
                var options = new CockpitOptions(true, detail, digest != null);
                if (File.ReadAllBytes(config).AsSpan().SequenceEqual(Encoding.ASCII.GetBytes(Settings(options, digest))))
                    return options;
            }
        }
        throw new InvalidDataException("Cockpit files were changed externally. Restore them before changing the cockpit pack.");
    }

    private static void CheckModel(string game)
    {
        Deployment.CheckHash(GameFiles.PathIn(game, @"terrdata\objects\KoreaObj.Dxh"),
            "DEB4FB15EDC16A87ECD5DF68A153A172A0D535953494F0C92DB8D6D2A41FC5E0");
        using var file = File.OpenRead(GameFiles.PathIn(game, @"terrdata\objects\KoreaObj.Dxl"));
        file.Position = 211332288;
        var model = new byte[2953752];
        file.ReadExactly(model);
        if (Convert.ToHexString(SHA256.HashData(model)) != "DE24D8349DF2A2303DBD7FEC828C39AB0C2898FB9A17696F119856CF1F2C233E")
            throw new InvalidDataException("This pack requires the original FF6 CJ cockpit model.");
    }

    private static void Extract(string resource, string destination)
    {
        using var source = Payload(resource);
        using var target = File.Open(destination, FileMode.CreateNew, FileAccess.Write);
        source.CopyTo(target);
    }

    internal static void Change(string game, CockpitOptions expected, CockpitOptions next,
        Action<string> progress, CancellationToken token, ModBatch? batch = null)
    {
        GameFiles.RequireClosed();
        if (!Available || !Deployment.HasMarker(game) || Read(game) != expected)
            throw new InvalidDataException("Reopen the Central add-ons window before changing cockpit settings.");
        if (next == expected) return;
        if (next.Enabled) CheckModel(game);
        var edits = new Dictionary<string, (string? Expected, string? Replacement)>();
        var work = Directory.CreateTempSubdirectory("CentralCockpit-");
        string Temp(string name) => Path.Combine(work.FullName, name);
        string Live(string name) => GameFiles.PathIn(game, name);
        try
        {
            string? hdHash = GameFiles.Digest(Live(HD));
            if (next.HD && next.Enabled && !expected.HD)
            {
                progress("Building the 4K cockpit texture from your original DDS…");
                Deployment.CheckHash(Live(Atlas), "CB82C66338E9B5550F04F2F39D1FD55388E5D22CDBAA018E27BFE20C60BA10C8");
                var helper = Temp("CockpitTool.exe");
                Extract(ToolResource, helper);
                var output = Temp("atlas.dds");
                using var process = Process.Start(new ProcessStartInfo(helper)
                {
                    UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = work.FullName,
                    ArgumentList = { "atlas", Live(Atlas), output }
                }) ?? throw new IOException("Could not start the cockpit texture builder.");
                using var timeout = CancellationTokenSource.CreateLinkedTokenSource(token);
                timeout.CancelAfter(TimeSpan.FromMinutes(3));
                try { process.WaitForExitAsync(timeout.Token).GetAwaiter().GetResult(); }
                catch (OperationCanceledException) { if (!process.HasExited) process.Kill(); process.WaitForExit(); throw; }
                if (process.ExitCode != 0 || new FileInfo(output).Length != 8388736)
                    throw new InvalidDataException("The 4K texture could not be built. Disable HD and retry.");
                hdHash = Deployment.Hash(output);
                edits.Add(HD, (null, output));
            }
            else if (expected.HD && (!next.Enabled || !next.HD))
            {
                edits.Add(HD, (hdHash, null));
                hdHash = null;
            }

            string? settings = null;
            if (next.Enabled)
            {
                settings = Temp("settings.cfg");
                File.WriteAllText(settings, Settings(next, hdHash), Encoding.ASCII);
            }
            edits.Add(Config, (GameFiles.Digest(Live(Config)), settings));
            if (next.Enabled != expected.Enabled)
            {
                if (next.Enabled)
                {
                    if (!File.Exists(Live(Original))) edits.Add(Original, (null, Live(Engine)));
                    else Deployment.CheckHash(Live(Original), Deployment.GameHash);
                    // When an existing installation is opened from a newly downloaded
                    // setup EXE, update its launcher in the same rollback transaction.
                    if (batch==null && Deployment.IsPublished && Environment.ProcessPath is { } launcher &&
                        !string.Equals(launcher, Live(Deployment.Launcher), StringComparison.OrdinalIgnoreCase) &&
                        GameFiles.Digest(Live(Deployment.Launcher)) != Deployment.Hash(launcher))
                        edits.Add(Deployment.Launcher, (Deployment.Hash(Live(Deployment.Launcher)), launcher));
                    Extract(EngineResource, Temp(Engine));
                    Deployment.CheckHash(Temp(Engine), EngineHash.Value);
                    edits.Add(Engine, (Deployment.GameHash, Temp(Engine)));
                }
                else edits.Add(Engine, (EngineHash.Value, Live(Original)));
            }
            token.ThrowIfCancellationRequested();
            if (Read(game) != expected) throw new IOException("Cockpit settings changed while preparing the mod.");
            progress(next.Enabled ? "Installing the enhanced cockpit…" : "Restoring the original cockpit…");
            if (batch == null) GameFiles.Commit(game, "Cockpit", edits);
            else batch.Merge(edits);
        }
        finally { work.Delete(true); }
    }
}
