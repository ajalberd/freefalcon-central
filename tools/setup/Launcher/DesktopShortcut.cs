using System.IO;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
using System.Text;

namespace FreeFalcon.Setup;

public enum ShortcutState { Missing, Present, DifferentTarget }
public record ShortcutInfo(ShortcutState State, string Path, string? Target);

internal static class DesktopShortcut
{
    internal const string FileName = "FreeFalcon Central.lnk";
    private const uint RawPath = 4;

    internal static string UserDesktop => Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory);
    internal static string PublicDesktop => Environment.GetFolderPath(Environment.SpecialFolder.CommonDesktopDirectory);

    internal static ShortcutInfo Inspect(string gameDir, string? userDesktop = null, string? publicDesktop = null)
    {
        var expected = ExpectedTarget(gameDir);
        var userDir = userDesktop ?? UserDesktop;
        var publicDir = publicDesktop ?? PublicDesktop;
        var defaultLink = string.IsNullOrWhiteSpace(userDir) ? "" : Path.Combine(userDir, FileName);

        if (defaultLink.Length > 0 && File.Exists(defaultLink))
        {
            var target = ReadTarget(defaultLink);
            if (SamePath(target, expected)) return new(ShortcutState.Present, defaultLink, target);
            return new(ShortcutState.DifferentTarget, defaultLink, target);
        }

        foreach (var folder in new[] { userDir, publicDir }.Where(d => !string.IsNullOrWhiteSpace(d))
            .Distinct(StringComparer.OrdinalIgnoreCase))
        {
            if (!Directory.Exists(folder)) continue;
            IEnumerable<string> links;
            try { links = Directory.EnumerateFiles(folder, "*.lnk"); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { continue; }
            foreach (var link in links)
            {
                var target = ReadTarget(link);
                if (SamePath(target, expected)) return new(ShortcutState.Present, link, target);
            }
        }

        return new(ShortcutState.Missing, defaultLink, null);
    }

    internal static string Create(string gameDir, bool overwrite = false, string? userDesktop = null)
    {
        var root = Destination.ValidatePath(gameDir);
        var launcher = Path.Combine(root, Deployment.Launcher);
        if (!File.Exists(launcher) || File.GetAttributes(launcher).HasFlag(FileAttributes.ReparsePoint))
            throw new InvalidDataException("FreeFalcon Central.exe was not found in the game folder.");

        var userDir = userDesktop ?? UserDesktop;
        if (string.IsNullOrWhiteSpace(userDir) || !Directory.Exists(userDir))
            throw new IOException("Desktop folder is not available.");

        var linkPath = Path.Combine(userDir, FileName);
        if (File.Exists(linkPath))
        {
            if (File.GetAttributes(linkPath).HasFlag(FileAttributes.ReparsePoint))
                throw new InvalidDataException("Desktop shortcut path is a symbolic link.");
            var current = ReadTarget(linkPath);
            if (SamePath(current, launcher)) return linkPath;
            if (!overwrite)
                throw new IOException("A desktop shortcut named FreeFalcon Central already points to another location.");
        }

        object? shellLink = null;
        try
        {
            shellLink = new ShellLink();
            var link = (IShellLinkW)shellLink;
            link.SetPath(launcher);
            link.SetWorkingDirectory(root);
            link.SetDescription("FreeFalcon Central");
            link.SetIconLocation(launcher, 0);
            ((IPersistFile)shellLink).Save(linkPath, true);
        }
        finally
        {
            if (shellLink != null && Marshal.IsComObject(shellLink))
                Marshal.ReleaseComObject(shellLink);
        }

        if (!SamePath(ReadTarget(linkPath), launcher))
            throw new IOException("Desktop shortcut verification failed.");
        return linkPath;
    }

    internal static string? ReadTarget(string linkPath)
    {
        if (!File.Exists(linkPath)) return null;
        try
        {
            if (File.GetAttributes(linkPath).HasFlag(FileAttributes.ReparsePoint)) return null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }

        object? shellLink = null;
        try
        {
            shellLink = new ShellLink();
            ((IPersistFile)shellLink).Load(linkPath, 0);
            var link = (IShellLinkW)shellLink;
            var buffer = new StringBuilder(1024);
            link.GetPath(buffer, buffer.Capacity, IntPtr.Zero, 0);
            var path = buffer.ToString().Trim();
            if (path.Length == 0)
            {
                link.GetPath(buffer, buffer.Capacity, IntPtr.Zero, RawPath);
                path = Environment.ExpandEnvironmentVariables(buffer.ToString().Trim());
            }
            return path.Length == 0 ? null : path;
        }
        catch (Exception e) when (e is COMException or IOException or UnauthorizedAccessException)
        {
            return null;
        }
        finally
        {
            if (shellLink != null && Marshal.IsComObject(shellLink))
                Marshal.ReleaseComObject(shellLink);
        }
    }

    private static string ExpectedTarget(string gameDir) =>
        Path.GetFullPath(Path.Combine(Destination.ValidatePath(gameDir), Deployment.Launcher));

    private static bool SamePath(string? candidate, string expected)
    {
        if (string.IsNullOrWhiteSpace(candidate)) return false;
        try
        {
            return Path.TrimEndingDirectorySeparator(Path.GetFullPath(candidate))
                .Equals(Path.TrimEndingDirectorySeparator(expected), StringComparison.OrdinalIgnoreCase);
        }
        catch (Exception e) when (e is ArgumentException or NotSupportedException or PathTooLongException)
        {
            return false;
        }
    }

    [ComImport, Guid("00021401-0000-0000-C000-000000000046")]
    private class ShellLink;

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("000214F9-0000-0000-C000-000000000046")]
    private interface IShellLinkW
    {
        void GetPath([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszFile, int cchMaxPath, IntPtr pfd, uint fFlags);
        void GetIDList(out IntPtr ppidl);
        void SetIDList(IntPtr pidl);
        void GetDescription([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszName, int cchMaxName);
        void SetDescription([MarshalAs(UnmanagedType.LPWStr)] string pszName);
        void GetWorkingDirectory([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszDir, int cchMaxPath);
        void SetWorkingDirectory([MarshalAs(UnmanagedType.LPWStr)] string pszDir);
        void GetArguments([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszArgs, int cchMaxPath);
        void SetArguments([MarshalAs(UnmanagedType.LPWStr)] string pszArgs);
        void GetHotkey(out ushort pwHotkey);
        void SetHotkey(ushort wHotkey);
        void GetShowCmd(out int piShowCmd);
        void SetShowCmd(int iShowCmd);
        void GetIconLocation([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder pszIconPath, int cchIconPath, out int piIcon);
        void SetIconLocation([MarshalAs(UnmanagedType.LPWStr)] string pszIconPath, int iIcon);
        void SetRelativePath([MarshalAs(UnmanagedType.LPWStr)] string pszPathRel, uint dwReserved);
        void Resolve(IntPtr hwnd, uint fFlags);
        void SetPath([MarshalAs(UnmanagedType.LPWStr)] string pszFile);
    }
}
