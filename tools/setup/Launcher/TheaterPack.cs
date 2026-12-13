using System.IO;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;
using SharpCompress.Archives.SevenZip;

namespace FreeFalcon.Setup;

internal record TheaterPack(string Name, string Hash, string? ZipDir, params string[] Definitions)
{
    internal static readonly TheaterPack[] All =
    [
        new("Aegean", "D030FB253F6C377D4998C656B8D77E7866878AEA75A8A94EBF92D62B698F0012", "ZipsAegean", @"Theaters\Aegean\Aegean.tdf"),
        new("Balkans", "865BCAB2A6C83D1CF24A5FE666327447755F4E76DABAFD7FA165EF06AFEE86C6", null, @"Theaters\Balkans\Balkans.tdf"),
        new("Israel (ITO)", "D1012B99D76AEF71366DACF4214C4C0CD1DB37D7CE217262EA184ADC8BBC2CA7", "ZipsITO",
            @"Theaters\Israel\Israeli.tdf", @"Theaters\Israel2007\Israel2007.tdf", @"Theaters\Israel_Classic\Israel_Classic.tdf"),
        new("Taiwan", "2BB67F60DA776ADF3B659EF1A8B48E134541F9D25CA50CC204D1E2E209699406", "ZipsTaiwan", @"Theaters\Taiwan\taiwan.tdf")
    ];
    private IEnumerable<string> Folders => Definitions.Select(d => Path.GetDirectoryName(d)!).Concat(ZipDir == null ? [] : new[] { ZipDir });
    private static string Normal(string name) => name.Trim().Replace('/', '\\');
    internal bool Enabled(string game) => Definitions.All(d => File.ReadLines(GameFiles.PathIn(game, "theater.lst"))
        .Any(line => Normal(line).Equals(d, StringComparison.OrdinalIgnoreCase)));
    internal bool Installed(string game) => Definitions.All(d => File.Exists(GameFiles.PathIn(game, d))) &&
        (ZipDir == null || File.Exists(GameFiles.PathIn(game, ZipDir + @"\Simdata.zip")));

    internal void Change(string game, string? source, bool enable, Action<string> progress, CancellationToken token)
    {
        GameFiles.RequireClosed();
        string list = GameFiles.PathIn(game, "theater.lst");
        string hash = GameFiles.Digest(list) ?? throw new FileNotFoundException("Missing theater.lst.");
        string text = File.ReadAllText(list, Encoding.Latin1);
        var moved = new Stack<(string Live, string Work)>();
        string work = Path.Combine(game, ".theater-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(work);
        try
        {
            if (enable && !Installed(game))
            {
                if (source == null) throw new IOException("Select the original theater media first.");
                foreach (var folder in Folders)
                    if (Directory.Exists(GameFiles.PathIn(game, folder))) throw new IOException($"Existing folder at {folder}. No files overwritten.");
                if (new DriveInfo(Path.GetPathRoot(game)!).AvailableFreeSpace < 6 * Destination.GiB)
                    throw new IOException("Allow 6 GiB free to extract a theater.");
                Unpack(source, work, progress, token);
                if (!Installed(work)) throw new InvalidDataException("Incomplete theater archive.");
                if (ZipDir is "ZipsITO" or "ZipsTaiwan")
                    FixTables(GameFiles.PathIn(game, @"Zips\Simdata.zip"), Path.Combine(work, ZipDir, "Simdata.zip"));
                token.ThrowIfCancellationRequested();
                GameFiles.RequireClosed();
                foreach (var folder in Folders)
                {
                    string live = GameFiles.PathIn(game, folder), from = Path.Combine(work, folder);
                    Directory.CreateDirectory(Path.GetDirectoryName(live)!);
                    Directory.Move(from, live);
                    moved.Push((live, from));
                }
            }
            string newline = text.Contains("\r\n") ? "\r\n" : "\n";
            var remaining = text.Split('\n').Where(line => !Definitions.Contains(Normal(line), StringComparer.OrdinalIgnoreCase));
            string updated = string.Join('\n', remaining).TrimEnd('\r', '\n') + newline;
            if (enable) updated += string.Join(newline, Definitions) + newline;
            string replacement = Path.Combine(work, "theater.lst");
            File.WriteAllText(replacement, updated, Encoding.Latin1);
            token.ThrowIfCancellationRequested();
            GameFiles.Commit(game, "Theaters", new() { ["theater.lst"] = (hash, replacement) });
        }
        catch
        {
            while (moved.TryPop(out var item)) Directory.Move(item.Live, item.Work);
            throw;
        }
        finally { Directory.Delete(work, true); }
    }

    private void Unpack(string location, string work, Action<string> progress, CancellationToken token)
    {
        progress($"Checking {Name} media…");
        string data = Path.Combine(location, "Source.dat");
        if (File.Exists(location))
        {
            using var zip = ZipFile.OpenRead(location);
            var entry = zip.Entries.Single(e => Normal(e.FullName).EndsWith(@"\Source.dat", StringComparison.OrdinalIgnoreCase));
            if (entry.Length > 1200000000) throw new InvalidDataException("Unexpected theater package size.");
            data = Path.Combine(work, "Source.dat");
            using var input = entry.Open();
            using var output = File.Create(data);
            input.CopyToAsync(output, token).GetAwaiter().GetResult();
        }
        using var file = File.OpenRead(data);
        if (Convert.ToHexString(SHA256.HashDataAsync(file, token).AsTask().GetAwaiter().GetResult()) != Hash)
            throw new InvalidDataException($"Unknown {Name} Source.dat. Check your media.");
        file.Position = 0;
        using var archive = SevenZipArchive.OpenArchive(file);
        using var reader = archive.ExtractAllEntries();
        using var cancel = token.Register(reader.Cancel);
        int count = 0;
        var folders = Folders.ToArray();
        while (reader.MoveToNextEntry())
        {
            token.ThrowIfCancellationRequested();
            var item = reader.Entry;
            if (item.IsDirectory) continue;
            string key = item.Key!.Replace('/', '\\');
            // Legacy F4Patch options are separate from the game data.
            if (key.StartsWith(@"F4Patch\", StringComparison.OrdinalIgnoreCase)) continue;
            if (!folders.Any(d => key.StartsWith(d + "\\", StringComparison.OrdinalIgnoreCase)) ||
                !string.IsNullOrEmpty(item.LinkTarget) || key.Split('\\').Any(p => p is "" or "." or ".." || p.Contains(':')))
                throw new InvalidDataException($"Unexpected theater path {key}.");
            string path = Path.Combine(work, key);
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            using var output = new FileStream(path, FileMode.CreateNew);
            using var input = reader.OpenEntryStream();
            input.CopyTo(output);
            if (output.Length != item.Size) throw new InvalidDataException($"Truncated theater file {key}.");
            if (++count % 250 == 1) progress($"Extracting {Name}   ·   {count:N0} files");
        }
        token.ThrowIfCancellationRequested();
    }

    private static void FixTables(string stock, string target)
    {
        const string main = @"sim\acdata\brain\mnvrdata.dat", old = @"sim\acdata\brain\mnvrdata5.dat";
        static ZipArchiveEntry? Find(ZipArchive zip, string name) => zip.Entries.SingleOrDefault(e =>
            Normal(e.FullName).Equals(name, StringComparison.OrdinalIgnoreCase));
        static byte[] Read(ZipArchiveEntry entry)
        {
            using var input = entry.Open();
            using var bytes = new MemoryStream();
            input.CopyTo(bytes);
            return bytes.ToArray();
        }
        using var source = ZipFile.OpenRead(stock);
        byte[] current = Read(Find(source, main)!);
        if (current.Length != 16543 || current[0] != '#') throw new InvalidDataException("Unexpected base Simdata.zip.");
        File.Copy(target, target + ".bak-mnvrswap");
        using (var archive = ZipFile.Open(target, ZipArchiveMode.Update))
        {
            var entry = Find(archive, main)!;
            var legacy = Read(entry);
            if (legacy.Length != 12793 || legacy[0] != 'A') throw new InvalidDataException("Unknown theater table layout.");
            var five = Find(archive, old) ?? archive.CreateEntry(entry.FullName[..^12] + "mnvrdata5.dat");
            static void Write(ZipArchiveEntry e, byte[] data)
            {
                using var output = e.Open();
                output.SetLength(0);
                output.Write(data);
            }
            Write(five, legacy);
            Write(entry, current);
        }
        using var check = ZipFile.OpenRead(target);
        if (!Read(Find(check, main)!).SequenceEqual(current) || Find(check, old)?.Length != 12793)
            throw new InvalidDataException("Theater archive validation failed.");
    }
}
