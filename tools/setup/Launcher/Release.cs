using System.IO;
using System.Net.Http;
using System.Security.Cryptography;
using System.Text.Json;

namespace FreeFalcon.Setup;

public record Release(string Tag, string Name, long Bytes, string Sha256)
{
    private static readonly HttpClient Client = new() { Timeout = TimeSpan.FromSeconds(15) };
    private const string UserAgent = "FreeFalcon-Central-Setup/0.9.0";
    // The latest release may be a launcher. Resolve the base patch independently.
    internal static string PatchEndpoint => $"https://api.github.com/repos/ajalberd/freefalcon-central/releases/tags/{Supported.Tag}";
    // A new release must be paired with its tested resource set, even if the ZIP name still matches.
    public static readonly Release Supported = new("campaign-overhaul-1", "FFViper-campaign-overhaul-patch.zip",
        41398816, "3771938e532212a4169f5f149d34501a877cde8fd158a6b310e5750d712bd059");

    public static async Task<Release> LookupPatchAsync(CancellationToken token)
    {
        using var request = new HttpRequestMessage(HttpMethod.Get, PatchEndpoint);
        request.Headers.UserAgent.ParseAdd(UserAgent);
        using var response = await Client.SendAsync(request, token);
        response.EnsureSuccessStatusCode();
        return Parse(await response.Content.ReadAsStringAsync(token));
    }

    internal static string? LocalZip(string source)
    {
        var folder = Path.GetDirectoryName(source);
        if (folder != null && File.Exists(Path.Combine(folder, Supported.Name)))
            return Path.Combine(folder, Supported.Name);
        var adjacent = Path.Combine(AppContext.BaseDirectory, Supported.Name);
        return File.Exists(adjacent) ? adjacent : null;
    }

    internal async Task<byte[]> ReadPatchAsync(string? local, Action<StageProgress> progress, CancellationToken token)
    {
        if (this != Supported) throw new InvalidDataException("Update the launcher to match this patch.");
        if (local != null)
        {
            if (File.GetAttributes(local).HasFlag(FileAttributes.ReparsePoint))
                throw new InvalidDataException("Choose a regular patch ZIP, not a link.");
            using var file = File.OpenRead(local);
            return await ReadVerifiedAsync(file, progress, token);
        }
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(token);
        timeout.CancelAfter(TimeSpan.FromMinutes(5));
        var url = $"https://github.com/ajalberd/freefalcon-central/releases/download/{Tag}/{Name}";
        using var request = new HttpRequestMessage(HttpMethod.Get, url);
        request.Headers.UserAgent.ParseAdd(UserAgent);
        try
        {
            using var response = await Client.SendAsync(request, HttpCompletionOption.ResponseHeadersRead, timeout.Token);
            response.EnsureSuccessStatusCode();
            using var data = await response.Content.ReadAsStreamAsync(timeout.Token);
            return await ReadVerifiedAsync(data, progress, timeout.Token);
        }
        catch (OperationCanceledException) when (!token.IsCancellationRequested)
        {
            throw new IOException("Patch download timed out. Retry or place the ZIP beside the launcher.");
        }
    }

    internal async Task<byte[]> ReadVerifiedAsync(Stream input, Action<StageProgress> progress, CancellationToken token)
    {
        var bytes = new byte[checked((int)Bytes)];
        int offset = 0, last = -1;
        while (offset < bytes.Length)
        {
            int n = await input.ReadAsync(bytes.AsMemory(offset), token);
            if (n == 0) throw new InvalidDataException("Incomplete patch ZIP.");
            offset += n;
            int percent = (int)(100L * offset / Bytes);
            if (percent != last) progress(new(input is FileStream ? "Reading local patch…" : "Downloading Central patch…", percent));
            last = percent;
        }
        if (await input.ReadAsync(new byte[1], token) != 0 ||
            !Convert.ToHexString(SHA256.HashData(bytes)).Equals(Sha256, StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("Patch size or SHA-256 mismatch. Check your ZIP and retry.");
        return bytes;
    }

    public static Release Parse(string json)
    {
        using var doc = JsonDocument.Parse(json);
        var root = doc.RootElement;
        var tag = root.GetProperty("tag_name").GetString();
        if (string.IsNullOrWhiteSpace(tag) || root.GetProperty("draft").GetBoolean() ||
            root.GetProperty("prerelease").GetBoolean())
            throw new InvalidDataException("No stable release found.");

        var assets = root.GetProperty("assets").EnumerateArray().Where(a =>
        {
            var name = a.GetProperty("name").GetString();
            return name != null && name.StartsWith("FFViper-", StringComparison.OrdinalIgnoreCase) &&
                name.EndsWith("-patch.zip", StringComparison.OrdinalIgnoreCase);
        }).ToList();
        if (assets.Count != 1)
            throw new InvalidDataException($"Cannot identify a unique FFViper patch in {tag}.");

        var patch = assets[0];
        var digest = patch.TryGetProperty("digest", out var property) ? property.GetString() : null;
        long bytes = patch.GetProperty("size").GetInt64();
        if (bytes <= 0 || digest == null || !digest.StartsWith("sha256:", StringComparison.Ordinal) ||
            digest.Length != 71 || !digest[7..].All(char.IsAsciiHexDigit))
            throw new InvalidDataException($"Missing patch size or SHA-256 for {tag}.");
        return new(tag, patch.GetProperty("name").GetString()!, bytes, digest[7..].ToLowerInvariant());
    }
}
