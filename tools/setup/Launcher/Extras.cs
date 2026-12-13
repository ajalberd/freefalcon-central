using System.IO;
using System.IO.Compression;

namespace FreeFalcon.Setup;

// Inventory only. A matching package layout does not certify compatibility.
public record Extra(string Name, string Location, string Note)
{
    private record Theater(string Name, string Directory, string Stub, string ArchivePrefix, long Bytes);
    private static readonly Theater[] Catalog =
    [
        new("Aegean", "Aegean13", "Aegean 13.exe", "FF6_Aegean", 782258610),
        new("Balkans", "BalkansFF6-3", "Balkans 2.exe", "FF6_Balkans3", 832185618),
        new("Israel (ITO)", "ITO V4c", "ITO2 V4c.exe", "FF6_ITOv4c", 1177469088),
        new("Taiwan", "TaiwanFF6-3", "Taiwan 6.exe", "FF6_Taiwan3", 865633402)
    ];

    public static List<Extra> Discover(string folder)
    {
        var found = new List<Extra>();
        foreach (var theater in Catalog)
        {
            var dir = Path.Combine(folder, theater.Directory);
            var data = new FileInfo(Path.Combine(dir, "Source.dat"));
            string? location = null;
            if (data.Exists && data.Length == theater.Bytes && File.Exists(Path.Combine(dir, theater.Stub)))
                location = dir;
            else
            {
                foreach (string zip in Directory.EnumerateFiles(folder, theater.ArchivePrefix + "*.zip"))
                {
                    try
                    {
                        using var archive = ZipFile.OpenRead(zip);
                        bool Matches(string name, long? size = null) =>
                            archive.Entries.Any(e => e.FullName.Replace('\\', '/').Equals(
                                $"{theater.Directory}/{name}", StringComparison.OrdinalIgnoreCase) &&
                                (size == null ? e.Length > 0 : e.Length == size));
                        if (!Matches(theater.Stub) || !Matches("Source.dat", theater.Bytes)) continue;
                        location = zip;
                        break;
                    }
                    catch (InvalidDataException) { /* Ignore unrelated or incomplete archives. */ }
                }
            }
            if (location != null)
                found.Add(new(theater.Name, location, "Check the 4.1 registry path and theater.lst before use." +
                    (theater.Name is "Israel (ITO)" or "Taiwan" ? " Check Simdata.zip for the documented table fix." : "")));
        }

        string music = Path.Combine(folder, "Music");
        if (Directory.Exists(music))
        {
            int menu = Directory.EnumerateFiles(music, "ui*.ogg").Count();
            string dynamicDir = Path.Combine(music, "dynamic");
            int dynamicTracks = Directory.Exists(dynamicDir) ? Directory.EnumerateFiles(dynamicDir, "*.ogg").Count() : 0;
            if (menu + dynamicTracks > 0)
                found.Add(new("Music replacement", music,
                    $"{menu} menu and {dynamicTracks} dynamic tracks. Requires all 75 pieces for dynamic music."));
        }
        return found;
    }
}
