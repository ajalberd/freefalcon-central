using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Text.RegularExpressions;

namespace FreeFalcon.Setup;

// Data folders use the same game-relative layout as JSGME. Launcher records and
// backups live outside MODS so another manager never mistakes them for a package.
internal static class ModLibrary
{
    private static readonly HashSet<string> Roots = new(["art","terrdata","campaign","sounds","music",
        "movies","pictures","config","zips"], StringComparer.OrdinalIgnoreCase);
    private static readonly HashSet<string> Extensions = new([".dds",".bmp",".tga",".png",".jpg",".jpeg",
        ".gif",".pcx",".wav",".ogg",".mp3",".txt",".dat",".cfg",".lst",".irc",".scf",".rsc",".idx",
        ".ct",".fed",".ocd",".ucd",".tri",".aii",".tdf",".raw",".pal",".ini",".tm",".map",".json",
        ".csv",".xml",".dxh",".dxl",".lod",".hdr",".tex",".font",".bin",".bmp",".tac",".cam"],
        StringComparer.OrdinalIgnoreCase);

    internal static string Validate(string input)
    {
        string path = input.Replace('/', '\\');
        if (path.Length > 230 || path.Split('\\').Any(s => s.Length == 0 || s is "." or ".." ||
            s.EndsWith(' ') || s.EndsWith('.') || s.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0 ||
            Regex.IsMatch(s, @"^(?:AUX|CON|PRN|NUL|COM\d|LPT\d)(?:\.|$)", RegexOptions.IgnoreCase)))
            throw new InvalidDataException($"Invalid mod path {input}");
        return path;
    }

    internal static string Name(string value)
    {
        if (Validate(value).Contains('\\') || value.StartsWith('!') || value.StartsWith('.') ||
            value.StartsWith("Central.", StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("Choose a single, non-reserved mod folder name.");
        return value;
    }

    internal static string DataPath(string relative)
    {
        var path = Validate(relative);
        string[] parts = path.Split('\\');
        if (parts.Length < 2 || !Roots.Contains(parts[0]) || !Extensions.Contains(Path.GetExtension(path)) ||
            parts[0].Equals("config", StringComparison.OrdinalIgnoreCase) &&
                !(parts.Length == 3 && parts[1].Equals("mods", StringComparison.OrdinalIgnoreCase) &&
                path.EndsWith(".cfg",StringComparison.OrdinalIgnoreCase)) ||
            path.Equals(LaunchPreferences.PathName,StringComparison.OrdinalIgnoreCase) ||
            path.Equals(CockpitPack.Config,StringComparison.OrdinalIgnoreCase) ||
            path.Equals(CockpitPack.HD,StringComparison.OrdinalIgnoreCase) ||
            path.Equals(@"config\mods\DesktopFit.cfg",StringComparison.OrdinalIgnoreCase) ||
            path.StartsWith("music\\",StringComparison.OrdinalIgnoreCase) ||
            path.Equals(@"art\main\soundrc.irc",StringComparison.OrdinalIgnoreCase) ||
            path.EndsWith(".cam",StringComparison.OrdinalIgnoreCase) &&
                !Regex.IsMatch(path,@"^campaign\\[^\\]+\\save[012]\.cam$",RegexOptions.IgnoreCase))
            throw new InvalidDataException($"Unsupported or reserved path {path}. Music uses the dedicated importer.");
        return path;
    }

    internal static IEnumerable<string> Files(string root)
    {
        foreach (var path in Directory.EnumerateFileSystemEntries(root))
        {
            var attributes = File.GetAttributes(path);
            if (attributes.HasFlag(FileAttributes.ReparsePoint)) throw new InvalidDataException($"Unexpected link at {path}.");
            if (attributes.HasFlag(FileAttributes.Directory))
            {
                foreach (var child in Files(path)) yield return child;
            }
            else yield return path;
        }
    }

    internal static string[] Discover(string game)
    {
        var root = GameFiles.PathIn(game, "MODS");
        return !Directory.Exists(root) ? [] : Directory.EnumerateDirectories(root)
            .Where(p => !File.GetAttributes(p).HasFlag(FileAttributes.ReparsePoint))
            .Select(p => Path.GetFileName(p)).Where(n => !n.StartsWith('!') && !n.StartsWith('.'))
            .Order(StringComparer.OrdinalIgnoreCase).ToArray();
    }

    internal static void RequireExclusive(string game)
    {
        var logs = GameFiles.PathIn(game, @"MODS\!INSTLOGS");
        var ini = GameFiles.PathIn(game, "JSGME.ini");
        bool foreign = Directory.Exists(logs) && Directory.EnumerateFiles(logs).Any();
        if (File.Exists(ini))
        {
            bool section = false;
            foreach (var line in File.ReadLines(ini).Select(x => x.Trim()))
            {
                if (line.StartsWith('[')) section = line.Equals("[MODS]", StringComparison.OrdinalIgnoreCase);
                else if (section && !line.StartsWith(';') && line.Contains('=')) foreign = true;
            }
        }
        var processes = Process.GetProcessesByName("JSGME");
        foreach (var p in processes) p.Dispose();
        if (foreign || processes.Length != 0)
            throw new IOException("Disable JSGME packages and close JSGME before using Central profiles.");
    }

    internal static string Import(string game, string source, CancellationToken token)
    {
        RequireExclusive(game);
        GameFiles.RequireClosed();
        var folder = Directory.Exists(source);
        if (File.GetAttributes(source).HasFlag(FileAttributes.ReparsePoint)) throw new IOException("Select a regular file or folder.");
        var name = Name(folder ? new DirectoryInfo(source).Name : Path.GetFileNameWithoutExtension(source));
        var dest = GameFiles.PathIn(game, @"MODS\" + name);
        if (Directory.Exists(dest) || File.Exists(dest)) throw new IOException($"{name} already exists.");
        if (folder && (Path.GetFullPath(game)+"\\").StartsWith(Path.TrimEndingDirectorySeparator(Path.GetFullPath(source))+"\\",StringComparison.OrdinalIgnoreCase))
            throw new IOException("Choose just the mod folder.");
        var staging = GameFiles.PathIn(game, @"MODS\.import-" + Guid.NewGuid().ToString("N"));
        using var zip = folder ? null : ZipFile.OpenRead(source);
        var inputs = new Dictionary<string,Func<Stream>>(StringComparer.OrdinalIgnoreCase);
        if (zip != null)
        {
            foreach (var e in zip.Entries)
            {
                if (((e.ExternalAttributes >> 16) & 0xf000) == 0xa000 || (e.ExternalAttributes & 1024) != 0)
                    throw new IOException("Links in mod archives are unsupported.");
                if (e.FullName.EndsWith('/') || e.FullName.EndsWith('\\')) continue;
                inputs.Add(Validate(e.FullName), e.Open);
            }
        }
        else foreach (var f in Files(source)) inputs.Add(Validate(Path.GetRelativePath(source,f)), () => File.OpenRead(f));
        if (inputs.Count is 0 or > 20000) throw new InvalidDataException("Empty or oversized mod.");
        string first = inputs.Keys.First().Split('\\')[0];
        bool unwrap = !Roots.Contains(first) && inputs.Keys.All(p => p.StartsWith(first+"\\",StringComparison.OrdinalIgnoreCase));
        long remaining = 2L << 30;
        var buffer = new byte[81920];
        int data = 0;
        Directory.CreateDirectory(staging);
        try
        {
            foreach (var (path, open) in inputs)
            {
                var relative = unwrap ? path[(first.Length+1)..] : path;
                if (IsNote(relative)) continue;
                string target = GameFiles.PathIn(staging, DataPath(relative));
                Directory.CreateDirectory(Path.GetDirectoryName(target)!);
                using var input = open();
                using var output = File.Open(target,FileMode.CreateNew,FileAccess.Write);
                int n;
                while ((n=input.Read(buffer)) > 0)
                {
                    token.ThrowIfCancellationRequested();
                    if ((remaining-=n)<0) throw new IOException("Expanded package exceeds 2 GiB.");
                    output.Write(buffer,0,n);
                }
                data++;
            }
            if (data == 0) throw new IOException("This archive has no supported game data.");
            Directory.Move(staging,dest);
            return name;
        }
        finally { if (Directory.Exists(staging)) Directory.Delete(staging,true); }
    }

    internal static bool IsNote(string name) => !name.Contains('\\') &&
        Regex.IsMatch(name,@"\.(txt|md|jsgme)$", RegexOptions.IgnoreCase);
}
