using System.IO;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;

namespace FreeFalcon.Setup;

public record CentralResult(string Folder, bool Reused, int Files, int SystemLibraries)
{
    internal SortedDictionary<string, string> Hashes { get; init; } = new(StringComparer.Ordinal);
    public string Summary => $"{(Reused ? "Verified" : "Prepared")} {Release.Supported.Tag} at {Folder} " +
        $"({Files:N0} game files). Runtime checks passed. Registry setup is still pending.";
    public string Details => Summary + $"\n\nPatch SHA-256 verified   {Release.Supported.Sha256}\n" +
        "46 repository resources and the Win32 voice converter included.\n" +
        $"Validated 6 x64 and 3 x86 binaries and {SystemLibraries} Windows dependencies.\n" +
        "Static checks only. No game launch or audio conversion performed.";
}

public static class Central
{
    private const string Manifest = "manifest.sha256";
    private static readonly string[] PatchFiles = [
        .. RuntimeCheck.X64,
        "art/cp_pkg_scf.lst", "art/cp_uiskin.lst", "art/ckptart/3dbuttons.dat", "art/resource/uiskin_ff4.irc",
        "licenses/FreeFalcon-BSD-2-Clause.md", "licenses/OpenAL-Soft-LGPL-2.1-COPYING.txt",
        "licenses/OpenXR-SDK-LICENSE-Apache-2.0.txt", "README-PATCH.txt", "THIRD-PARTY-NOTICES.txt"
    ];

    public static string FolderFor(string target) => Destination.ValidatePath(target) + ".central";

    public static async Task<CentralResult> PrepareAsync(Report report, Action<StageProgress> progress, CancellationToken token)
    {
        if (!report.CanStage || report.Patch != Release.Supported)
            throw new InvalidDataException("The current release does not match the resources in this launcher.");
        var target = Destination.ValidatePath(report.Target);
        var candidate = FolderFor(target);
        var stage = await Staging.PrepareAsync(report, progress, token);
        return await Staging.BuildFolderAsync(target, candidate, Destination.CandidateSpace, async (root, existing) =>
        {
            string game = Path.Combine(root, "Game");
            string cache = Path.Combine(root, report.Patch.Name);
            if (existing && (!File.Exists(cache) || !File.Exists(Path.Combine(root, Manifest))))
                throw new InvalidDataException($"Folder occupied at {root}. Existing files were left alone.");

            progress(new("Checking the Central patch…"));
            var payload = await report.Patch.ReadPatchAsync(existing ? cache : Release.LocalZip(report.Source), progress, token);
            using var zip = new ZipArchive(new MemoryStream(payload, writable: false), ZipArchiveMode.Read);
            var entries = SelectPatch(zip);
            var expected = new SortedDictionary<string, string>(StringComparer.Ordinal);
            foreach (var (key, hash) in stage.Hashes)
                if (key.StartsWith("game/", StringComparison.Ordinal)) expected.Add(key[5..], hash);

            if (!existing)
            {
                await File.WriteAllBytesAsync(cache, payload, token);
                CopyBase(Path.Combine(stage.Folder, "Game"), game, expected.Count, progress, token);
            }

            progress(new("Checking Central resources and runtime files…"));
            void Overlay(string name, Stream input)
            {
                token.ThrowIfCancellationRequested();
                // Compute expected hashes from the trusted sources, independently of the destination.
                using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
                string output = Path.Combine(game, name);
                if (!existing) Directory.CreateDirectory(Path.GetDirectoryName(output)!);
                using var dest = existing ? null : new FileStream(output, FileMode.Create, FileAccess.Write, FileShare.None);
                byte[] buffer = new byte[65536];
                int n;
                while ((n = input.Read(buffer)) != 0)
                {
                    token.ThrowIfCancellationRequested();
                    hash.AppendData(buffer, 0, n);
                    dest?.Write(buffer, 0, n);
                }
                expected[name.ToLowerInvariant()] = Convert.ToHexString(hash.GetHashAndReset());
            }

            // The release wins on the four shared art files. Its registry helpers never enter Game.
            var assembly = typeof(Central).Assembly;
            var resources = assembly.GetManifestResourceNames().Where(n => n.StartsWith("Central/", StringComparison.Ordinal)).ToArray();
            if (resources.Length != 47 || !resources.Contains("Central/st80conv.exe"))
                throw new InvalidDataException("Incomplete launcher resources. Rebuild with tools/setup/build.ps1.");
            foreach (var resource in resources)
            {
                string name = resource[8..].Replace('\\', '/');
                if (entries.ContainsKey(name)) continue;
                using var data = assembly.GetManifestResourceStream(resource)!;
                Overlay(name, data);
            }
            foreach (var (name, entry) in entries)
            {
                using var data = entry.Open();
                Overlay(name, data);
            }

            VerifyGame(root, expected, existing, progress, token);
            progress(new("Checking 64-bit game and 32-bit audio dependencies…"));
            var system = RuntimeCheck.Validate(game);
            return new CentralResult(candidate, existing, expected.Count, system.Count) { Hashes = expected };
        }, token);
    }

    internal static Dictionary<string, ZipArchiveEntry> SelectPatch(ZipArchive zip)
    {
        var files = new Dictionary<string, ZipArchiveEntry>(StringComparer.OrdinalIgnoreCase);
        foreach (var entry in zip.Entries)
        {
            var name = entry.FullName.Replace('\\', '/');
            if (name is "registry/FreeFalcon6-registry.reg" or "registry/install-registry.bat") continue;
            if (!PatchFiles.Contains(name, StringComparer.OrdinalIgnoreCase) || !files.TryAdd(name, entry))
                throw new InvalidDataException($"Unexpected or duplicate patch entry {name}.");
        }
        foreach (string required in PatchFiles)
            if (!files.ContainsKey(required)) throw new InvalidDataException($"Missing patch entry {required}.");
        return files;
    }

    internal static void CopyBase(string source, string game, int total, Action<StageProgress> progress, CancellationToken token,
        string message = "Copying the verified base game…")
    {
        int count = 0, last = -1;
        void CopyFolder(DirectoryInfo from, string to)
        {
            if (from.Attributes.HasFlag(FileAttributes.ReparsePoint)) throw new InvalidDataException($"Unexpected link at {from}.");
            Directory.CreateDirectory(to);
            foreach (var item in from.EnumerateFileSystemInfos())
            {
                token.ThrowIfCancellationRequested();
                if (item.Attributes.HasFlag(FileAttributes.ReparsePoint))
                    throw new InvalidDataException($"Unexpected link at {item}.");
                var output = Path.Combine(to, item.Name);
                if (item is DirectoryInfo child) CopyFolder(child, output);
                else
                {
                    File.Copy(item.FullName, output, overwrite: false);
                    int percent = ++count * 100 / total;
                    if (percent != last) progress(new(message, percent));
                    last = percent;
                }
            }
        }
        CopyFolder(new DirectoryInfo(source), game);
    }

    private static void VerifyGame(string root, SortedDictionary<string, string> expected, bool existing,
        Action<StageProgress> progress, CancellationToken token)
    {
        var manifest = Path.Combine(root, Manifest);
        VerifyCopy(Path.Combine(root, "Game"), expected, progress, token);
        foreach (var item in new DirectoryInfo(root).EnumerateFileSystemInfos())
            if (item.Attributes.HasFlag(FileAttributes.ReparsePoint) ||
                !(item is DirectoryInfo ? item.Name.Equals("Game", StringComparison.OrdinalIgnoreCase)
                    : item.Name == Manifest || item.Name == Release.Supported.Name))
                throw new InvalidDataException($"Unexpected entry at {item.FullName}.");
        var bytes = Encoding.UTF8.GetBytes(string.Concat(expected.Select(pair => $"{pair.Value}  game/{pair.Key}\n")));
        if (!existing) File.WriteAllBytes(manifest, bytes);
        else if (new FileInfo(manifest).Length != bytes.Length || !File.ReadAllBytes(manifest).SequenceEqual(bytes))
            throw new InvalidDataException("The Central manifest has changed.");
    }

    internal static void VerifyCopy(string game, SortedDictionary<string, string> expected, Action<StageProgress> progress, CancellationToken token)
    {
        if (File.GetAttributes(game).HasFlag(FileAttributes.ReparsePoint)) throw new InvalidDataException("Unexpected game link.");
        var seen = new HashSet<string>(StringComparer.Ordinal);
        int last = -1;
        foreach (var file in Staging.Files(game, token))
        {
            string key = Path.GetRelativePath(game, file).Replace('\\', '/').ToLowerInvariant();
            if (!expected.TryGetValue(key, out var digest) || !seen.Add(key))
                throw new InvalidDataException($"Unexpected file in the Central folder at {file}.");
            using var input = File.OpenRead(file);
            if (Convert.ToHexString(SHA256.HashData(input)) != digest)
                throw new InvalidDataException($"Central file does not match its source at {key}.");
            int percent = seen.Count * 100 / expected.Count;
            if (percent != last) progress(new("Verifying the patched game…", percent));
            last = percent;
        }
        if (seen.Count != expected.Count) throw new InvalidDataException("The Central game folder is incomplete.");
    }
}
