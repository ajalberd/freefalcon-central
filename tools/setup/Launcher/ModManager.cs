using System.IO;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text.Json;

namespace FreeFalcon.Setup;

internal record ModPlan(string Scenario, CockpitOptions Cockpit, bool Music, string[] Mods)
{
    internal static readonly ModPlan Central = new("ChinaWar", new(true,true,true), false, []);
    internal static readonly ModPlan Classic = new("Classic", new(), false, []);
    internal static readonly Dictionary<string,string> Scenarios = new()
    {
        ["ChinaWar"]="Korea China War + Rail", ["RailWar"]="Korea Rail War",
        ["RailStart"]="Korea railways • original campaign", ["Escalation"]="Korea Escalation",
        ["Campaign"]="Original campaign • Central improvements", ["Classic"]="Original campaign • stock rules"
    };
    internal string[] Packages => Scenario switch
    {
        "Classic" => [],
        "Campaign" => ["Campaign"],
        "Escalation" => ["Campaign","Escalation"],
        "RailWar" or "ChinaWar" or "RailStart" => ["Campaign","Railways",Scenario],
        _ => throw new InvalidDataException("Unknown campaign profile.")
    };
    internal string Profile => Mods.Length > 0 ? "Custom" :
        Scenario=="Classic" && !Cockpit.Enabled && !Music ? "Classic FF6" :
        Scenario=="ChinaWar" && Cockpit==Central.Cockpit ? "Central Edition" :
        Scenario=="Escalation" && Cockpit==Central.Cockpit ? "Korea Escalation" :
        Scenario=="RailWar" && Cockpit==Central.Cockpit ? "Korea Rail War" : "Custom";
    internal bool Matches(ModPlan other) => (this with { Mods=other.Mods }) == other && Mods.SequenceEqual(other.Mods);
}

internal sealed class ModBatch : IDisposable
{
    private readonly DirectoryInfo folder = Directory.CreateTempSubdirectory("Central-Profile-");
    private readonly Dictionary<string,(string? Expected,string? Replacement)> edits = new(StringComparer.OrdinalIgnoreCase);
    internal string Temp() => Path.Combine(folder.FullName,Guid.NewGuid().ToString("N"));
    internal void Set(string path,string? expected,string? replacement)
    {
        if (!edits.TryAdd(path,(expected,replacement))) throw new IOException($"Two packages change {path}.");
    }
    internal void Merge(Dictionary<string,(string? Expected,string? Replacement)> more)
    {
        foreach (var (path,edit) in more)
        {
            string? staging = null;
            if (edit.Replacement != null)
            {
                staging=Temp();
                File.Copy(edit.Replacement,staging);
            }
            Set(path,edit.Expected,staging);
        }
    }
    internal void Commit(string game) => GameFiles.Commit(game,"Profiles",edits);
    public void Dispose() => folder.Delete(true);
}

internal static class ModManager
{
    private const string Root = @"Central Backups\Profiles\";
    private const string StateFile = Root+"active.json";
    private const string CustomFile = Root+"custom.json";
    internal static ModPlan? LastCustom(string game)
    {
        var path=GameFiles.PathIn(game,CustomFile);
        if (!File.Exists(path)) return null;
        var plan=JsonSerializer.Deserialize<ModPlan>(File.ReadAllBytes(path));
        if (plan?.Mods==null || plan.Cockpit==null || !ModPlan.Scenarios.ContainsKey(plan.Scenario))
            throw new InvalidDataException("Invalid custom profile.");
        foreach (string name in plan.Mods) ModLibrary.Name(name);
        return plan;
    }
    private record Item(string Path,string? Before,string After,string Owner);
    private record State(string Scenario,string[] Mods,Item[] Files);
    private record Recipe(string Path,string? Before,string After);
    internal static readonly bool Available = typeof(ModManager).Assembly.GetManifestResourceNames().Contains("CentralCampaigns");
    private static readonly StringComparer Names = StringComparer.OrdinalIgnoreCase;
    private static readonly string[] SaveDirs = [@"campaign\SAVE",@"campaign\Korea2012"];
    private static string Original(string digest)
    {
        if (digest.Length!=64 || !digest.All(char.IsAsciiHexDigit)) throw new InvalidDataException("Invalid backup digest.");
        return Root+@"originals\"+digest;
    }

    private static State Read(string game)
    {
        string file = GameFiles.PathIn(game,StateFile);
        if (!File.Exists(file)) return new("Classic",[],[]);
        var state=JsonSerializer.Deserialize<State>(File.ReadAllBytes(file)) ?? throw new InvalidDataException("Missing package state.");
        if (!ModPlan.Scenarios.ContainsKey(state.Scenario)) throw new InvalidDataException("Unknown campaign.");
        foreach (var f in state.Files) ModLibrary.DataPath(f.Path);
        return state;
    }

    internal static ModPlan Current(string game)
    {
        var s=Read(game);
        return new(s.Scenario,CockpitPack.Available ? CockpitPack.Read(game) : new(),MusicPack.Enabled(game),s.Mods);
    }

    internal static void Verify(string game)
    {
        foreach (var item in Read(game).Files)
            Deployment.CheckHash(GameFiles.PathIn(game,item.Path),item.After);
    }

    internal static string[] Conflicts(string game,ModPlan plan)
    {
        var owners = new Dictionary<string,string>(Names);
        var messages = new List<string>();
        foreach (var (name,path,_) in External(game,plan))
        {
            if (owners.TryGetValue(path,out string? old)) messages.Add($"{name} overrides {old} • {path}");
            owners[path]=name;
        }
        return messages.ToArray();
    }

    private static IEnumerable<(string Name,string Path,string File)> External(string game,ModPlan plan)
    {
        var seen=new HashSet<string>(Names);
        foreach (var name in plan.Mods)
        {
            if (!seen.Add(name)) throw new InvalidDataException("Duplicate package.");
            var folder=GameFiles.PathIn(game,@"MODS\"+ModLibrary.Name(name));
            int count=0;
            foreach (var file in ModLibrary.Files(folder))
            {
                var relative=Path.GetRelativePath(folder,file);
                if (ModLibrary.IsNote(relative)) continue;
                yield return (name,ModLibrary.DataPath(relative),file);
                count++;
            }
            if (count==0) throw new InvalidDataException($"{name} has no game files.");
        }
    }

    // Hide only named campaign saves, never the templates or tactical engagements.
    // Switching back exchanges the two sets in the same transaction as the class tables.
    private static void ExchangeSaves(string game,string old,string next,ModBatch batch)
    {
        if (old==next) return;
        foreach (string folder in SaveDirs)
        {
            string live=GameFiles.PathIn(game,folder);
            string incoming=GameFiles.PathIn(game,Root+@"saves\"+next+"\\"+folder);
            IEnumerable<string> List(string root) => Directory.Exists(root) ?
                Directory.EnumerateFiles(root,"*.cam").Select(p=>Path.GetFileName(p)) : [];
            foreach (var name in List(live).Concat(List(incoming)).Distinct(Names))
            {
                if (new[]{"save0.cam","save1.cam","save2.cam","instant.cam"}.Contains(name,Names)) continue;
                string rel=folder+"\\"+name;
                string from=GameFiles.PathIn(game,rel);
                string to=GameFiles.PathIn(game,Root+@"saves\"+next+"\\"+rel);
                string? now=GameFiles.Digest(from), restore=GameFiles.Digest(to);
                if (now!=null)
                {
                    string target=Root+@"saves\"+old+"\\"+rel;
                    if (File.Exists(GameFiles.PathIn(game,target))) throw new IOException($"Saved copy already exists for {name}.");
                    string copy=batch.Temp();
                    File.Copy(from,copy);
                    batch.Set(target,null,copy);
                }
                batch.Set(rel,now,restore!=null ? to : null);
                if (restore!=null) batch.Set(Root+@"saves\"+next+"\\"+rel,restore,null);
            }
        }
    }

    internal static void Apply(string game,ModPlan plan,string? music,Action<string> progress,CancellationToken token,
        ModPlan? expected=null, string[]? approvedConflicts=null)
    {
        GameFiles.RequireClosed();
        if (!Available || !Deployment.HasMarker(game)) throw new InvalidOperationException("A Central installation and full launcher are required.");
        ModLibrary.RequireExclusive(game);
        string Live(string name) => GameFiles.PathIn(game,name);
        string? stamp=GameFiles.Digest(Live(StateFile));
        var old=Read(game);
        var current=Current(game);
        if (expected!=null && !current.Matches(expected)) throw new IOException("The active profile changed. Reopen Mods.");
        Verify(game);
        var previous=old.Files.ToDictionary(f=>f.Path,Names);
        var desired=new Dictionary<string,(Item Info,string File)>(Names);
        using var batch=new ModBatch();
        progress("Verifying campaign dependencies…");
        using var zip=new ZipArchive(typeof(ModManager).Assembly.GetManifestResourceStream("CentralCampaigns")!);
        using var stream=zip.GetEntry("packages.json")!.Open();
        var packs=JsonSerializer.Deserialize<Dictionary<string,Recipe[]>>(stream)!;
        string? Baseline(string path) => previous.TryGetValue(path,out var f) ? f.Before : GameFiles.Digest(Live(path));
        foreach (var pack in plan.Packages)
        foreach (var recipe in packs[pack])
        {
            token.ThrowIfCancellationRequested();
            string path=ModLibrary.DataPath(recipe.Path);
            if (Baseline(path)!=recipe.Before)
                throw new InvalidDataException($"Expected stock FF6d data at {path}. No changes applied.");
            var entry=zip.GetEntry(pack+"/"+recipe.Path)!;
            byte[] data=new byte[checked((int)entry.Length)];
            using (var input=entry.Open()) input.ReadExactly(data);
            if (recipe.Before!=null)
            {
                var file=previous.ContainsKey(path) ? Live(Original(recipe.Before)) : Live(path);
                Deployment.CheckHash(file,recipe.Before);
                byte[] source=File.ReadAllBytes(file);
                for (int i=0;i<Math.Min(data.Length,source.Length);i++) data[i]^=source[i];
            }
            string output=batch.Temp();
            File.WriteAllBytes(output,data);
            Deployment.CheckHash(output,recipe.After);
            desired.Add(path,(new(path,recipe.Before,recipe.After,pack),output));
        }

        var collisions=new List<string>();
        var bundled=new HashSet<string>(desired.Keys,Names);
        foreach (var (name,path,file) in External(game,plan))
        {
            token.ThrowIfCancellationRequested();
            if (bundled.Contains(path)) throw new IOException($"{name} conflicts with {desired[path].Info.Owner} at {path}. Disable one package.");
            if (desired.TryGetValue(path,out var earlier)) collisions.Add($"{name} overrides {earlier.Info.Owner} • {path}");
            var staged=batch.Temp();
            File.Copy(file,staged);
            desired[path]=(new(path,Baseline(path),Deployment.Hash(staged),name),staged);
        }
        if (!collisions.SequenceEqual(approvedConflicts??[])) throw new IOException("File conflicts changed. Review the load order.");
        foreach (var path in previous.Keys.Union(desired.Keys,Names))
        {
            previous.TryGetValue(path,out var prev);
            bool present=desired.TryGetValue(path,out var next);
            string? live=prev!=null ? prev.After : next.Info.Before;
            string? before=prev!=null ? prev.Before : next.Info.Before;
            string? backup=null;
            if (before!=null)
            {
                backup=Live(Original(before));
                if (!File.Exists(backup) && prev==null)
                {
                    Directory.CreateDirectory(Path.GetDirectoryName(backup)!);
                    File.Copy(Live(path),backup);
                }
                Deployment.CheckHash(backup,before);
            }
            if (live!=(present ? next.Info.After : before))
                batch.Set(path,live,present ? next.File : backup);
        }
        ExchangeSaves(game,old.Scenario,plan.Scenario,batch);
        if (plan.Music!=current.Music)
            MusicPack.Change(game,plan.Music ? music ?? throw new IOException("Select a Music source folder first.") : null,progress,token,batch);
        if (plan.Cockpit!=current.Cockpit)
            CockpitPack.Change(game,current.Cockpit,plan.Cockpit,progress,token,batch);
        if (Deployment.IsPublished && Environment.ProcessPath is { } launcher &&
            !Names.Equals(launcher,Live(Deployment.Launcher)) &&
            GameFiles.Digest(Live(Deployment.Launcher)) is { } installed && installed!=Deployment.Hash(launcher))
            batch.Set(Deployment.Launcher,installed,launcher);
        string state=batch.Temp();
        File.WriteAllBytes(state,JsonSerializer.SerializeToUtf8Bytes(new State(plan.Scenario,plan.Mods,
            desired.Values.Select(v=>v.Info).ToArray())));
        batch.Set(StateFile,stamp,state);
        if (plan.Profile=="Custom")
        {
            string custom=batch.Temp();
            File.WriteAllBytes(custom,JsonSerializer.SerializeToUtf8Bytes(plan));
            batch.Set(CustomFile,GameFiles.Digest(Live(CustomFile)),custom);
        }
        token.ThrowIfCancellationRequested();
        ModLibrary.RequireExclusive(game);
        progress("Applying profile and preserving the outgoing campaign saves…");
        batch.Commit(game);
    }
}
