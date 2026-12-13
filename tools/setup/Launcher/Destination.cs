using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using Microsoft.Win32;
using Microsoft.Win32.SafeHandles;

namespace FreeFalcon.Setup;

public record Installation(RegistryView View, string Version, string BaseDir)
{
    public static List<Installation> ReadRegistry()
    {
        var results = new List<Installation>();
        foreach (var view in new[] { RegistryView.Registry32, RegistryView.Registry64 })
        {
            using var machine = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, view);
            foreach (var version in new[] { "4.0", "4.1" })
            {
                using var key = machine.OpenSubKey(@"SOFTWARE\MicroProse\Falcon\" + version, writable: false);
                if (key == null) continue;
                var path = key.GetValue("baseDir") as string;
                if (string.IsNullOrWhiteSpace(path) || !Path.IsPathFullyQualified(path))
                    throw new InvalidDataException($"Falcon {version} ({view}) has no usable baseDir. Cannot confirm isolation.");
                results.Add(new(view, version, Path.TrimEndingDirectorySeparator(Path.GetFullPath(path))));
            }
        }
        return results;
    }
}

public static class Destination
{
    public const long GiB = 1L << 30;
    public const long CandidateSpace = 3 * GiB;
    public const long InstallSpace = 4 * GiB;
    public const long EstimatedSpace = 6 * GiB;

    public static bool Overlaps(string a, string b)
    {
        static bool Contains(string parent, string child) =>
            (child.TrimEnd('\\') + "\\").StartsWith(parent.TrimEnd('\\') + "\\", StringComparison.OrdinalIgnoreCase);
        return Contains(a, b) || Contains(b, a);
    }

    public static string ValidatePath(string input)
    {
        if (input.Length < 4 || !char.IsAsciiLetter(input[0]) || input[1] != ':' || input[2] != '\\')
            throw new InvalidDataException(@"Choose a folder on a local drive, for example D:\Games\FreeFalcon6.");
        var path = Path.TrimEndingDirectorySeparator(input);
        foreach (var part in path[3..].Split('\\'))
        {
            if (part.Length == 0 || part.EndsWith('.') || part.EndsWith(' ') ||
                part.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0 ||
                System.Text.RegularExpressions.Regex.IsMatch(part.Split('.')[0].TrimEnd(),
                    "^(CON|PRN|AUX|NUL|COM[0-9¹²³]|LPT[0-9¹²³])$", System.Text.RegularExpressions.RegexOptions.IgnoreCase))
                throw new InvalidDataException("Choose a valid Windows folder without relative or reserved names.");
        }
        // The engine still uses narrow _MAX_PATH buffers. Leave space for nested assets.
        Encoding.RegisterProvider(CodePagesEncodingProvider.Instance);
        var ansi = Encoding.GetEncoding((int)GetACP());
        if (ansi.GetByteCount(path) > 150)
            throw new InvalidDataException("Choose a shorter path (up to 150 bytes) for the legacy game files.");
        if (ansi.GetString(ansi.GetBytes(path)) != path)
            throw new InvalidDataException("This path contains characters the game cannot represent. Choose a simpler name.");
        return Path.GetFullPath(path);
    }

    public static string Inspect(string input, IReadOnlyList<Installation> games) => Inspect(input, games, out _);

    public static string Inspect(string input, IReadOnlyList<Installation> games, out long free, long required = EstimatedSpace)
    {
        string path = ValidatePath(input);
        var drive = new DriveInfo(Path.GetPathRoot(path)!);
        if (!drive.IsReady || drive.DriveType != DriveType.Fixed)
            throw new InvalidDataException("Choose an available local fixed drive for the game.");

        var ancestor = CheckLocation(path, games);

        for (var dir = new DirectoryInfo(ancestor); dir != null; dir = dir.Parent)
            if (File.Exists(Path.Combine(dir.FullName, "Falcon4.exe")) ||
                File.Exists(Path.Combine(dir.FullName, "FFViper.exe")))
                throw new InvalidDataException($"A game was found at {dir.FullName}. Choose a separate folder.");

        bool exists = string.Equals(ancestor, path, StringComparison.OrdinalIgnoreCase);
        if (exists && Directory.EnumerateFileSystemEntries(path).Any())
            throw new InvalidDataException("Choose an empty or new folder. Existing files will be left alone.");

        // Request the right to add a directory (and files for an existing target).
        // OPEN_EXISTING on a directory never creates a probe file or changes permissions.
        using var access = OpenDirectory(ancestor, exists ? 0x06u : 0x04u);
        if (access.IsInvalid)
            throw new InvalidDataException($"Cannot confirm write access to {ancestor}. Choose a writable location.");

        free = drive.AvailableFreeSpace;
        if (free < required)
            throw new InvalidDataException($"Only {free / (double)GiB:0.0} GiB available. Allow at least {required / GiB} GiB for setup.");
        return $"{free / (double)GiB:0.0} GiB free on {drive.Name}   ·   {required / GiB} GiB estimated   ·   Write access checked";
    }

    internal static string CheckLocation(string path, IReadOnlyList<Installation> games)
    {
        var (ancestor, resolved) = Resolve(path, rejectLinks: true);
        foreach (var game in games)
        {
            var (_, protectedPath) = Resolve(game.BaseDir, rejectLinks: false);
            if (Overlaps(path, game.BaseDir) || Overlaps(resolved, protectedPath))
                throw new InvalidDataException($"Choose a folder outside Falcon {game.Version} at {game.BaseDir}.");
        }
        return ancestor;
    }

    // Resolve the existing portion by handle so short names, SUBST drives and aliases
    // cannot hide a protected installation. Missing suffixes are inspected lexically.
    private static (string Existing, string Final) Resolve(string path, bool rejectLinks)
    {
        var missing = new Stack<string>();
        string? existing = null;
        for (var dir = new DirectoryInfo(path); dir != null; dir = dir.Parent)
        {
            FileAttributes attributes;
            try { attributes = File.GetAttributes(dir.FullName); }
            catch (Exception e) when (e is DirectoryNotFoundException or FileNotFoundException)
            {
                if (existing != null) throw;
                missing.Push(dir.Name);
                continue;
            }
            if (!attributes.HasFlag(FileAttributes.Directory))
                throw new InvalidDataException($"A file occupies {dir.FullName}. Choose a different location.");
            if (rejectLinks && attributes.HasFlag(FileAttributes.ReparsePoint))
                throw new InvalidDataException($"Choose a direct path without a junction or link at {dir.FullName}.");
            existing ??= dir.FullName;
        }
        if (existing == null) throw new InvalidDataException($"Cannot verify the drive for {path}.");
        using var handle = OpenDirectory(existing, 0);
        if (handle.IsInvalid) throw new Win32Exception(Marshal.GetLastWin32Error());
        var buffer = new StringBuilder(32768);
        uint size = GetFinalPathNameByHandleW(handle, buffer, (uint)buffer.Capacity, 0);
        if (size == 0 || size >= buffer.Capacity)
            throw new InvalidDataException($"Cannot resolve {existing}. Check access to this folder.");
        return (existing, missing.Aggregate(buffer.ToString(), Path.Combine));
    }

    private static SafeFileHandle OpenDirectory(string path, uint access) =>
        CreateFileW(path, access, FileShare.ReadWrite | FileShare.Delete, IntPtr.Zero,
            FileMode.Open, 0x02000000 /* FILE_FLAG_BACKUP_SEMANTICS */, IntPtr.Zero);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true, ExactSpelling = true)]
    private static extern SafeFileHandle CreateFileW(string path, uint access, FileShare share, IntPtr security,
        FileMode mode, uint flags, IntPtr template);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern uint GetFinalPathNameByHandleW(SafeFileHandle handle, StringBuilder path, uint size, uint flags);

    [DllImport("kernel32.dll")]
    private static extern uint GetACP();
}
