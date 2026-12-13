using System.IO;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text;
using SharpCompress.Archives.SevenZip;

namespace FreeFalcon.Setup;

public record StageProgress(string Message, int? Percent = null);
public record StageResult(string Folder, bool Reused)
{
    internal IReadOnlyDictionary<string, string> Hashes { get; init; } = null!;
    public string Summary => $"{(Reused ? "Rechecked" : "Staged")} 9,496 files (2.46 GiB) at {Folder}. " +
        "The Central patch and registry setup are still pending.";
}

public static class Staging
{
    private const long TotalBytes = 2637278972;
    private const int TotalFiles = 9496;
    private const string Manifest = "manifest.sha256";
    // Derived independently from the verified FF6d source with 7-Zip, including empty files.
    private const string ManifestHash = "06E453D52C0CBDB03EF5E9CD4541B9A0D5FF6118BFC2F58F695DBB539A4B731E";

    public static string FolderFor(string target) => Destination.ValidatePath(target) + ".staging";

    public static async Task<StageResult> PrepareAsync(Report report, Action<StageProgress> progress, CancellationToken token)
    {
        if (!report.CanStage)
            throw new InvalidDataException("Run the local preflight checks before staging.");
        token.ThrowIfCancellationRequested();
        var target = Destination.ValidatePath(report.Target);
        var stage = FolderFor(target);
        return await BuildFolderAsync(target, stage, Destination.EstimatedSpace, async (work, existing) =>
        {
            if (!existing) await ExtractMedia(report.Source, work, progress, token);
            return new StageResult(stage, existing) { Hashes = VerifyTree(work, existing, progress, token) };
        }, token);
    }

    private static async Task ExtractMedia(string source, string work, Action<StageProgress> progress, CancellationToken token)
    {
        progress(new("Verifying the original media…"));
        using var media = File.OpenRead(source);
        await Media.VerifyStreamAsync(media, text => progress(new(text)), token);
        bool bundle = Path.GetFileName(media.Name).Equals(Media.Bundle, StringComparison.OrdinalIgnoreCase);
        if (!bundle && !Path.GetFileName(media.Name).Equals(Media.Source, StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("Only verified FF6d game archives can be staged.");

        if (bundle)
        {
            var innerPath = Path.Combine(work, Media.Source);
            Extract(media, work, true, progress, token);
            using (var inner = File.OpenRead(innerPath))
            {
                await Media.VerifyStreamAsync(inner, text => progress(new(text)), token);
                Extract(inner, work, false, progress, token);
            }
            File.Delete(innerPath);
        }
        else Extract(media, work, false, progress, token);
    }

    // Both the original stage and patched copy publish by a same-volume rename.
    // Existing folders go through the read-only verification branch of build.
    internal static async Task<T> BuildFolderAsync<T>(string target, string output, long required,
        Func<string, bool, Task<T>> build, CancellationToken token)
    {
        var before = Installation.ReadRegistry();
        void CheckTarget(long space)
        {
            if (before.Any(game => game.Version == "4.1") || !before.SequenceEqual(Installation.ReadRegistry()))
                throw new InvalidDataException("Falcon registration changed or 4.1 is occupied. Run checks again.");
            Destination.Inspect(target, before, out _, space);
            Destination.CheckLocation(output, before);
        }

        bool live = string.Equals(output, target, StringComparison.OrdinalIgnoreCase);
        bool existing = !live && Directory.Exists(output);
        CheckTarget(existing ? 0 : required);
        token.ThrowIfCancellationRequested();
        if (existing)
        {
            var verified = await build(output, true);
            CheckTarget(0);
            return verified;
        }
        string parent = Path.GetDirectoryName(target)!;
        Directory.CreateDirectory(parent);
        string work = Path.Combine(parent, ".ffc-" + Guid.NewGuid().ToString("N"));
        Destination.CheckLocation(work, before);
        // Create exclusively. Only this run's private directory is ever removed.
        if (!CreateDirectoryW(work, IntPtr.Zero))
            throw new IOException($"Could not create the staging folder in {parent}. Check parent folder permissions.");
        try
        {
            var result = await build(work, false);
            CheckTarget(0);
            token.ThrowIfCancellationRequested();
            // A selected empty folder is allowed. Never delete recursively or merge into it.
            bool restoreEmpty = live && Directory.Exists(output);
            if (restoreEmpty) Directory.Delete(output, recursive: false);
            try { Directory.Move(work, output); }
            catch
            {
                if (restoreEmpty) Directory.CreateDirectory(output);
                throw;
            }
            return result;
        }
        catch (Exception error)
        {
            try
            {
                Destination.CheckLocation(work, before);
                Directory.Delete(work, recursive: true);
            }
            catch (Exception cleanup)
            {
                throw new IOException($"{error.Message} Could not clear {work}. {cleanup.Message}", error);
            }
            throw;
        }
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern bool CreateDirectoryW(string path, IntPtr securityAttributes);

    internal static string OutputPath(string root, string key)
    {
        var relative = key.Replace('/', '\\');
        if (relative.Split('\\').Any(p => p.Length == 0 || p.EndsWith('.') || p.EndsWith(' ') ||
            p.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0))
            throw new InvalidDataException($"Invalid archive path {key}.");
        // Do not leave runnable 4.0 tools or an x86 dbghelp beside a future x64 FFViper.
        bool legacy = relative.EndsWith(".exe", StringComparison.OrdinalIgnoreCase) ||
            relative.Equals("dbghelp.dll", StringComparison.OrdinalIgnoreCase);
        return legacy ? Path.Combine(root, "Legacy", relative + ".disabled") : Path.Combine(root, "Game", relative);
    }

    private static void Extract(Stream source, string work, bool bundle, Action<StageProgress> progress, CancellationToken token)
    {
        using var archive = SevenZipArchive.OpenArchive(source);
        // Sequential reading avoids decoding the solid FF5 archive once per file.
        using var reader = archive.ExtractAllEntries();
        using var registration = token.Register(reader.Cancel);
        byte[] buffer = new byte[128 * 1024];
        long written = 0;
        int last = -1;
        while (reader.MoveToNextEntry())
        {
            token.ThrowIfCancellationRequested();
            var entry = reader.Entry;
            if (entry.Key is not string key || !string.IsNullOrEmpty(entry.LinkTarget) || entry.IsEncrypted)
                throw new InvalidDataException("Unexpected archive entry.");
            if (bundle && !key.Equals(Media.Source, StringComparison.OrdinalIgnoreCase)) continue;
            string path = bundle ? Path.Combine(work, Media.Source) : OutputPath(work, entry.IsDirectory ? key.TrimEnd('/', '\\') : key);
            if (entry.IsDirectory)
            {
                Directory.CreateDirectory(path);
                continue;
            }
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            using var file = new FileStream(path, FileMode.CreateNew, FileAccess.Write, FileShare.None);
            using var input = reader.OpenEntryStream();
            int n;
            while ((n = input.Read(buffer)) > 0)
            {
                token.ThrowIfCancellationRequested();
                file.Write(buffer, 0, n);
                written += n;
                int percent = (int)(written * 100 / (bundle ? entry.Size : TotalBytes));
                if (percent == last) continue;
                last = percent;
                progress(new(bundle ? "Unpacking Source.FF5…" : "Extracting FreeFalcon 6…", percent));
            }
            if (file.Length != entry.Size) throw new InvalidDataException($"Incomplete file {key}.");
            if (bundle) return;
        }
        token.ThrowIfCancellationRequested();
        if (bundle || written != TotalBytes) throw new InvalidDataException("Incomplete FF6d data.");
    }

    internal static IEnumerable<string> Files(string directory, CancellationToken token)
    {
        foreach (var item in new DirectoryInfo(directory).EnumerateFileSystemInfos())
        {
            token.ThrowIfCancellationRequested();
            if (item.Attributes.HasFlag(FileAttributes.ReparsePoint))
                throw new InvalidDataException($"Unexpected link in staging at {item.FullName}.");
            if (item is DirectoryInfo)
                foreach (var file in Files(item.FullName, token)) yield return file;
            else yield return item.FullName;
        }
    }

    // Re-read the actual bytes on disk and compare the entire tree with the pinned reference.
    // A prior stage is never trusted just because its marker or manifest exists.
    private static IReadOnlyDictionary<string, string> VerifyTree(string root, bool existing, Action<StageProgress> progress, CancellationToken token)
    {
        var manifest = Path.Combine(root, Manifest);
        if (existing && !File.Exists(manifest))
            throw new InvalidDataException($"The staging folder is occupied. Check {root} or choose a different destination.");
        var hashes = new SortedDictionary<string, string>(StringComparer.Ordinal);
        long total = 0;
        int last = -1;
        foreach (var file in Files(root, token))
        {
            token.ThrowIfCancellationRequested();
            if (file.Equals(manifest, StringComparison.OrdinalIgnoreCase)) continue;
            var key = Path.GetRelativePath(root, file).Replace('\\', '/').ToLowerInvariant();
            using var stream = File.OpenRead(file);
            total += stream.Length;
            if (total > TotalBytes || hashes.Count >= TotalFiles)
                throw new InvalidDataException("Unexpected data in staging.");
            hashes.Add(key, Convert.ToHexString(SHA256.HashData(stream)));
            int percent = (int)(total * 100 / TotalBytes);
            if (percent != last) progress(new("Verifying staged files…", percent));
            last = percent;
        }
        var bytes = Encoding.UTF8.GetBytes(string.Concat(hashes.Select(pair => $"{pair.Value}  {pair.Key}\n")));
        if (hashes.Count != TotalFiles || total != TotalBytes || Convert.ToHexString(SHA256.HashData(bytes)) != ManifestHash)
            throw new InvalidDataException($"Staged files failed verification ({hashes.Count} files, {total} bytes).");
        var game = Path.Combine(root, "Game");
        if (Directory.EnumerateDirectories(game, "*", SearchOption.AllDirectories).Count() != 214)
            throw new InvalidDataException("The staged directory layout differs from FreeFalcon 6.");
        foreach (string path in new[] { "theater.lst", "campaign/SAVE/save0.cam", "terrdata/theaterdefinition/korea.tdf",
            "terrdata/objects/KoreaObj.Dxl", "terrdata/korea/texture/farTiles.dds", "Zips/Simdata.zip", "sounds/falcon.tlk",
            "ST80W.dll", "ffviper.cfg" }.Concat(Enumerable.Range(0, 6).SelectMany(i =>
                new[] { $"terrdata/korea/terrain/THEATER.L{i}", $"terrdata/korea/terrain/THEATER.O{i}" })))
            if (!File.Exists(Path.Combine(game, path))) throw new InvalidDataException($"Missing game data at {path}.");
        token.ThrowIfCancellationRequested();
        if (existing)
        {
            if (new FileInfo(manifest).Length != bytes.Length || !File.ReadAllBytes(manifest).SequenceEqual(bytes))
                throw new InvalidDataException("The existing staging manifest has changed.");
        }
        else File.WriteAllBytes(manifest, bytes);
        return hashes;
    }
}
