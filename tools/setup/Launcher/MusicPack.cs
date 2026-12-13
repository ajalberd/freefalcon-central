using System.IO;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using NVorbis;

namespace FreeFalcon.Setup;

internal static class MusicPack
{
    private const string State = @"Central Backups\music-active.json";
    private const string Streams = @"art\main\soundrc.irc";
    private record Track(string Path, string? Original, string Installed);
    private static readonly int[] Menu = [1, 2, 3, 5, 6];
    private static readonly int[] Pieces = Enumerable.Range(1, 77).Except([72, 73]).ToArray();
    internal static bool Enabled(string game) => File.Exists(GameFiles.PathIn(game, State));

    internal static void Change(string game, string? music, Action<string> progress, CancellationToken token, ModBatch? batch = null)
    {
        string state = GameFiles.PathIn(game, State);
        var edits = new Dictionary<string, (string?, string?)>();
        var temp = Directory.CreateTempSubdirectory("FFC-Music-");
        string originalRoot = GameFiles.PathIn(game, @"Central Backups\Music sources");
        try
        {
            if (music == null)
            {
                var tracks = JsonSerializer.Deserialize<Track[]>(File.ReadAllText(state))!;
                var allowed = Menu.Select(i => $@"music\ui{i}.wav").Concat(Pieces.Select(i => $@"music\Falc{i}.wav")).Append(Streams);
                foreach (var track in tracks)
                {
                    if (!allowed.Contains(track.Path)) throw new InvalidDataException("Unknown music file in backup record.");
                    string? restore = track.Original == null ? null : GameFiles.PathIn(originalRoot, track.Original + ".bak");
                    if (restore != null && GameFiles.Digest(restore) != track.Original) throw new IOException("Original music backup has changed.");
                    edits.Add(track.Path, (track.Installed, restore));
                }
                edits.Add(State, (GameFiles.Digest(state), null));
            }
            else
            {
                if (Enabled(game)) throw new IOException("Music is already enabled.");
                var tracks = new List<Track>();
                void Stage(string name, string replacement)
                {
                    var path = GameFiles.PathIn(game, name);
                    var hash = GameFiles.Digest(path);
                    if (hash != null)
                    {
                        Directory.CreateDirectory(originalRoot);
                        var backup = GameFiles.PathIn(originalRoot, hash + ".bak");
                        if (!File.Exists(backup)) File.Copy(path, backup);
                        Deployment.CheckHash(backup, hash);
                    }
                    tracks.Add(new(name, hash, GameFiles.Digest(replacement)!));
                    edits.Add(name, (hash, replacement));
                }
                void ConvertTrack(string ogg, string wav)
                {
                    token.ThrowIfCancellationRequested();
                    progress($"Converting {ogg}   ·   {tracks.Count + 1} of 80");
                    string output = Path.Combine(temp.FullName, wav);
                    Decode(Path.Combine(music, ogg), output, token);
                    Stage(@"music\" + wav, output);
                }
                foreach (int id in Menu)
                    if (File.Exists(Path.Combine(music, $"ui{id}.ogg"))) ConvertTrack($"ui{id}.ogg", $"ui{id}.wav");
                if (Directory.Exists(Path.Combine(music, "dynamic")) && Pieces.All(id => File.Exists(Path.Combine(music, $@"dynamic\{id}.ogg"))))
                {
                    string script = File.ReadAllText(GameFiles.PathIn(game, Streams), Encoding.Latin1);
                    var matched = new HashSet<int>();
                    string updated = Regex.Replace(script, @"(?im)^#?(\[STREAMSOUND\]\s+SND_PIECE_(\d+)\s+""music[\\/]Falc\2\.wav"")", m =>
                    {
                        matched.Add(int.Parse(m.Groups[2].Value));
                        return m.Groups[1].Value;
                    });
                    if (!matched.SetEquals(Pieces)) throw new InvalidDataException("Unexpected music stream list. No tracks changed.");
                    foreach (int id in Pieces) ConvertTrack($@"dynamic\{id}.ogg", $"Falc{id}.wav");
                    var list = Path.Combine(temp.FullName, "soundrc.irc");
                    File.WriteAllText(list, updated, Encoding.Latin1);
                    Stage(Streams, list);
                }
                if (tracks.Count == 0) throw new InvalidDataException("Choose a Music folder with ui1/2/3/5/6.ogg or the complete dynamic set.");
                string record = Path.Combine(temp.FullName, "tracks.json");
                File.WriteAllText(record, JsonSerializer.Serialize(tracks));
                edits.Add(State, (null, record));
            }
            token.ThrowIfCancellationRequested();
            progress(music == null ? "Restoring original music…" : "Applying music…");
            if (batch == null) GameFiles.Commit(game, "Music", edits);
            else batch.Merge(edits);
        }
        finally { temp.Delete(true); }
    }

    private static void Decode(string input, string output, CancellationToken token)
    {
        using var reader = new VorbisReader(input);
        if (reader.Channels is not (1 or 2) || reader.SampleRate is < 8000 or > 96000)
            throw new InvalidDataException($"Unsupported music format in {input}.");
        using var file = File.Create(output);
        using var writer = new BinaryWriter(file);
        writer.Write("RIFF"u8); writer.Write(0); writer.Write("WAVEfmt "u8); writer.Write(16);
        writer.Write((short)1); writer.Write((short)reader.Channels); writer.Write(reader.SampleRate);
        writer.Write(reader.SampleRate * reader.Channels * 2); writer.Write((short)(reader.Channels * 2));
        writer.Write((short)16); writer.Write("data"u8); writer.Write(0);
        var samples = new float[8192];
        int n;
        while ((n = reader.ReadSamples(samples, 0, samples.Length)) > 0)
        {
            token.ThrowIfCancellationRequested();
            for (int i = 0; i < n; i++) writer.Write((short)Math.Clamp(samples[i] * 32768, -32768, 32767));
        }
        int length = checked((int)file.Length);
        if (length <= 44) throw new InvalidDataException($"Empty track in {input}.");
        file.Position = 4; writer.Write(length - 8);
        file.Position = 40; writer.Write(length - 44);
    }
}
