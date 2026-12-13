using System.Diagnostics;
using System.IO;
using System.Security.Cryptography;

namespace FreeFalcon.Setup;

internal static class GameFiles
{
    internal static void RequireClosed()
    {
        var running = Process.GetProcessesByName("FFViper");
        foreach (var process in running) process.Dispose();
        if (running.Length != 0) throw new IOException("Close FreeFalcon before changing files.");
    }

    internal static string PathIn(string root, string relative)
    {
        string path = Path.GetFullPath(Path.Combine(root, relative));
        if (!path.StartsWith(Path.TrimEndingDirectorySeparator(root) + "\\", StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("Path outside game folder.");
        for (string? p = path; p != null && p.Length >= root.Length; p = Path.GetDirectoryName(p))
        {
            try
            {
                if (File.GetAttributes(p).HasFlag(FileAttributes.ReparsePoint))
                    throw new InvalidDataException($"Unexpected link at {p}.");
            }
            catch (Exception e) when (e is FileNotFoundException or DirectoryNotFoundException) { }
        }
        return path;
    }

    internal static string? Digest(string path)
    {
        if (!File.Exists(path)) return null;
        using var input = File.OpenRead(path);
        return Convert.ToHexString(SHA256.HashData(input));
    }

    // A null replacement means remove a file previously created by this launcher.
    internal static string Commit(string game, string area, Dictionary<string, (string? Expected, string? Replacement)> edits)
    {
        RequireClosed();
        var history = PathIn(game, $@"Central Backups\{area}\{DateTime.UtcNow:yyyyMMdd-HHmmssfff}-{Guid.NewGuid():N}");
        var applied = new Stack<(string Path, string? Backup)>();
        try
        {
            foreach (var (relative, edit) in edits)
            {
                string path = PathIn(game, relative);
                if (Digest(path) != edit.Expected) throw new IOException($"Changed outside the launcher. Reopen before editing {relative}.");
                string backup = Path.Combine(history, relative);
                Directory.CreateDirectory(Path.GetDirectoryName(backup)!);
                Directory.CreateDirectory(Path.GetDirectoryName(path)!);
                if (edit.Replacement == null)
                {
                    if (edit.Expected == null) continue;
                    File.Move(path, backup);
                }
                else
                {
                    var temp = backup + ".new";
                    File.Copy(edit.Replacement, temp);
                    if (edit.Expected == null) File.Move(temp, path);
                    else File.Replace(temp, path, backup);
                }
                applied.Push((path, edit.Expected == null ? null : backup));
            }
            return history;
        }
        catch
        {
            while (applied.TryPop(out var entry))
            {
                if (entry.Backup == null) File.Delete(entry.Path);
                else File.Move(entry.Backup, entry.Path, true);
            }
            throw;
        }
    }
}
