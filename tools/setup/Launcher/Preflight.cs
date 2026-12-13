using System.IO;
using System.Text;

namespace FreeFalcon.Setup;

public enum Stage { Media, Registry, Destination, Release }
public enum Status { Waiting, Checking, Passed, Blocked, Review }
public record Check(Stage Stage, Status Status, string Detail, string? Brief = null)
{
    public string DisplayDetail => Brief ?? Detail;
}
public record Report(string Source, string Target, Check[] Checks, Release? Patch, List<Extra> Extras, string? ExtrasWarning)
{
    public bool Ready => Patch == Release.Supported && Checks.Length == Enum.GetValues<Stage>().Length &&
        Checks.All(c => c.Status == Status.Passed);

    public bool CanStage => new[] { Stage.Media, Stage.Registry, Stage.Destination }
        .All(stage => Checks.Any(c => c.Stage == stage && c.Status == Status.Passed));
    public bool CanPatch => CanStage && Patch == Release.Supported;

    public string Describe(IEnumerable<Extra> selected)
    {
        var text = new StringBuilder()
            .AppendLine("FreeFalcon Central | Read-only preflight")
            .AppendLine($"Media    {Source}")
            .AppendLine($"Target   {Target}");
        foreach (var check in Checks)
            text.AppendLine($"{check.Stage} [{check.Status}]  {check.Detail}");
        if (Patch != null)
            text.AppendLine($"Expected patch SHA-256  {Patch.Sha256}");
        if (ExtrasWarning != null) text.AppendLine(ExtrasWarning);
        foreach (var extra in Extras)
            text.AppendLine($"[{(selected.Contains(extra) ? "x" : " ")}] {extra.Name}   {extra.Location}")
                .AppendLine($"    {extra.Note}");
        return text.AppendLine("Review selected add-ons after installation. Preflight made no registry changes.").ToString();
    }
}

public static class Preflight
{
    public static async Task<Report> RunAsync(string source, string target, IProgress<Check>? progress,
        CancellationToken token)
    {
        var checks = new Check[Enum.GetValues<Stage>().Length];
        void Update(Stage stage, Status state, string message, string? brief = null)
        {
            var item = new Check(stage, state, message, brief);
            checks[(int)stage] = item;
            progress?.Report(item);
        }

        async Task<Release?> CheckRelease()
        {
            Update(Stage.Release, Status.Checking, "Checking the required game patch on GitHub…");
            try
            {
                var patch = await Release.LookupPatchAsync(token);
                if (patch != Release.Supported)
                {
                    Update(Stage.Release, Status.Review, $"The patch does not match {Release.Supported.Tag}. Only base staging is available.");
                    return patch;
                }
                Update(Stage.Release, Status.Passed, $"{patch.Tag}   ·   {patch.Name}   ·   {patch.Bytes / 1048576.0:0.0} MiB", patch.Tag);
                return patch;
            }
            catch (Exception e) when (!token.IsCancellationRequested)
            {
                Update(Stage.Release, Status.Review, $"Release lookup failed. Retry when online. {e.Message}");
                return null;
            }
        }

        // The caller runs this on a worker thread. Keep local checks independent of GitHub.
        var releaseTask = CheckRelease();
        List<Installation>? games = null;
        try
        {
            games = Installation.ReadRegistry();
            string summary = string.Join("   ·   ", games.Select(g => $"{g.Version} ({(g.View == Microsoft.Win32.RegistryView.Registry32 ? "32" : "64")}-bit)   {g.BaseDir}"));
            bool existing = games.Any(g => g.Version == "4.1");
            if (!existing) summary += (games.Count == 0 ? "" : "   ·   ") + "4.1 available";
            Update(Stage.Registry, existing ? Status.Blocked : Status.Passed,
                existing ? $"{summary}   ·   Existing 4.1 registration. Fresh setup paused." : summary,
                existing ? null : games.Count == 0 ? "4.1 key available" : "Falcon 4.0 found   ·   4.1 available");
        }
        catch (Exception e) { Update(Stage.Registry, Status.Blocked, e.Message); }

        try
        {
            if (games == null) throw new InvalidDataException("Check the Falcon registry paths first.");
            var stage = Staging.FolderFor(target);
            var candidate = Central.FolderFor(target);
            long required = !Directory.Exists(stage) ? Destination.EstimatedSpace
                : Directory.Exists(candidate) ? 0 : Destination.CandidateSpace;
            var details = Destination.Inspect(target, games, out var freeBytes, required + Destination.InstallSpace);
            Destination.CheckLocation(stage, games);
            Destination.CheckLocation(candidate, games);
            Update(Stage.Destination, Status.Passed, details, $"{freeBytes / (double)Destination.GiB:0.0} GiB free   ·   Writable");
        }
        catch (Exception e) { Update(Stage.Destination, Status.Blocked, e.Message); }

        List<Extra> extras = [];
        string? extrasWarning = null;
        string verified = source;
        try
        {
            Update(Stage.Media, Status.Checking, "Reading original files…");
            verified = await Media.VerifyAsync(source, message => Update(Stage.Media, Status.Checking, message), token);
            Update(Stage.Media, Status.Passed, $"{Path.GetFileName(verified)} matches the original FF6d SHA-256.", "SHA-256 verified");
            try { extras = Extra.Discover(Path.GetDirectoryName(verified)!); }
            catch (Exception e) { extrasWarning = $"Optional media scan incomplete. {e.Message}"; }
        }
        catch (Exception e) when (!token.IsCancellationRequested) { Update(Stage.Media, Status.Blocked, e.Message); }

        var release = await releaseTask;
        token.ThrowIfCancellationRequested();
        if (release == null && checks[(int)Stage.Media].Status == Status.Passed &&
            checks[(int)Stage.Destination].Status == Status.Passed &&
            (Release.LocalZip(verified) != null || File.Exists(Path.Combine(Central.FolderFor(target), Release.Supported.Name))))
        {
            release = Release.Supported;
            Update(Stage.Release, Status.Review, $"Offline copy of {release.Tag}. SHA-256 will be checked before use.");
        }
        return new(verified, target, checks, release, extras, extrasWarning);
    }
}
