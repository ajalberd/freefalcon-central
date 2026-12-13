using System.IO;
using System.Security.Cryptography;

namespace FreeFalcon.Setup;

public static class Media
{
    public const string Installer = "FreeFalcon6.0_Installer.exe";
    public const string Source = "Source.FF5";
    public const string Bundle = "FF6d.7z";

    // The two members of this FF6d distribution have also been hashed separately.
    // Trust only exact known media. Never start an EXE to discover its contents.
    private static readonly Dictionary<string, (long Length, string Sha256)> Known =
        new(StringComparer.OrdinalIgnoreCase)
        {
            [Installer] = (979740, "6F0C02CD1FFE5F0B456EF6474BA335F52514BB67FB7102CD480449C99CBCA2F9"),
            [Source] = (965412812, "1EDFA777E853F9ED141F5D56FC27999944F7CD0E9BD19DF7A79358AFA630EDCB"),
            [Bundle] = (979421279, "7130A2423DADFD6600384A61FF2EE60D48ADBBBBD6322A190A08BF5F4E2BA4FE")
        };

    public static string? Discover(string folder) =>
        new[] { Source, Bundle, Installer }.Select(name => Path.Combine(folder, name)).FirstOrDefault(File.Exists);

    public static async Task<string> VerifyAsync(string input, Action<string> progress, CancellationToken token)
    {
        if (string.IsNullOrWhiteSpace(input))
            throw new InvalidDataException("Choose Source.FF5, FF6d.7z or the original installer.");
        var file = Path.GetFullPath(input);
        if (Directory.Exists(file))
            file = Discover(file) ?? throw new InvalidDataException("No FreeFalcon 6 media found in that folder.");

        if (Path.GetFileName(file).Equals(Installer, StringComparison.OrdinalIgnoreCase))
        {
            await CheckFile(file, progress, token);
            file = Path.Combine(Path.GetDirectoryName(file)!, Source);
            if (!File.Exists(file))
                throw new InvalidDataException("The installer needs Source.FF5 beside it. You can also select FF6d.7z.");
        }
        await CheckFile(file, progress, token);
        return file;
    }

    private static async Task CheckFile(string file, Action<string> progress, CancellationToken token)
    {
        await using var stream = File.OpenRead(file);
        await VerifyStreamAsync(stream, progress, token);
    }

    // Staging decodes through the same locked handle that passed verification.
    internal static async Task VerifyStreamAsync(FileStream stream, Action<string> progress, CancellationToken token)
    {
        var file = stream.Name;
        var name = Path.GetFileName(file);
        if (!Known.TryGetValue(name, out var expected))
            throw new InvalidDataException($"Select {Source}, {Bundle} or {Installer}.");
        token.ThrowIfCancellationRequested();
        stream.Position = 0;
        if (stream.Length != expected.Length)
            throw new InvalidDataException($"{name} has an unexpected size. Check the download or use original FF6d media.");

        using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        var buffer = new byte[1024 * 1024];
        int count, last = -1;
        while ((count = await stream.ReadAsync(buffer, token)) != 0)
        {
            hash.AppendData(buffer, 0, count);
            int percent = (int)(stream.Position * 100 / expected.Length);
            if (last != percent) progress($"Checking {name}   {percent}%");
            last = percent;
        }
        if (Convert.ToHexString(hash.GetHashAndReset()) != expected.Sha256)
            throw new InvalidDataException($"{name} does not match the known FF6d SHA-256. Check your copy or use another source.");
        stream.Position = 0;
    }
}
