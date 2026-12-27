using FreeFalcon.Setup;
using Microsoft.Win32;
using System.IO.Compression;
using System.Security.Cryptography;

if (args is ["--verify-base-patch"])
{
    var remotePatch = await Release.LookupPatchAsync(default);
    if (remotePatch != Release.Supported) throw new InvalidDataException("Unexpected base patch.");
    await remotePatch.ReadPatchAsync(null, _ => {}, default);
    Console.WriteLine($"PASS  Downloaded and verified {remotePatch.Tag} / {remotePatch.Name} from GitHub.");
    return 0;
}

if (args is ["--check-update"])
{
    var update = await Release.CheckUpdateAsync(default);
    Console.WriteLine(update == null
        ? $"PASS  GitHub latest release checked (up to date for {Release.CurrentVersion})."
        : $"PASS  GitHub latest release checked (newer {update.Tag} at {update.Url}).");
    return 0;
}

if (args is ["--utilities",var toolGame])
{
    var home=Directory.CreateTempSubdirectory("Central Tools ");
    try
    {
        foreach(var path in new[]{"theater.lst",@"campaign\SAVE\save0.cam"}.Concat(CampaignTools.LabLibraries.Keys))
        {
            var dst=Path.Combine(home.FullName,path);
            Directory.CreateDirectory(Path.GetDirectoryName(dst)!);
            File.Copy(Path.Combine(toolGame,path),dst);
        }
        using var tools=new CampaignTools();
        using var client=new System.Net.Http.HttpClient(new System.Net.Http.HttpClientHandler {UseProxy=false});
        foreach(bool lab in new[]{false,true})
        {
            var url=tools.Start(home.FullName,lab).GetAwaiter().GetResult();
            var body=client.GetStringAsync(url+(lab?"api/saves":"api/state")).GetAwaiter().GetResult();
            using var toolJson=System.Text.Json.JsonDocument.Parse(body);
            if(toolJson.RootElement.GetProperty(lab?"game":"gamedir").GetString()!=home.FullName ||
                lab && !body.Contains("save0.cam")) throw new Exception("Unexpected tool configuration "+body);
            Console.WriteLine("PASS  "+(lab?"Campaign Lab":"Editor")+" uses selected game directory");
            if(!lab) continue;
            var labDir=Path.Combine(home.FullName,@"Utilities\Central-0.9\campsim");
            var timeline=Path.Combine(home.FullName,"timeline.jsonl");
            var run=new System.Diagnostics.ProcessStartInfo(Path.Combine(labDir,"campsim.exe"))
            {
                WorkingDirectory=labDir,UseShellExecute=false,CreateNoWindow=true,
                RedirectStandardOutput=true,RedirectStandardError=true
            };
            foreach(var arg in new[]{Path.GetFullPath(toolGame),"save0","1","1",timeline,"60","usecfg=1"})
                run.ArgumentList.Add(arg);
            using var sim=System.Diagnostics.Process.Start(run)!;
            var output=sim.StandardOutput.ReadToEndAsync();
            var errors=sim.StandardError.ReadToEndAsync();
            if(!sim.WaitForExit(180000)) {sim.Kill(true);sim.WaitForExit();throw new TimeoutException("Lab timed out");}
            if(sim.ExitCode!=0 || !File.Exists(timeline) || !output.Result.Contains("campaign_h=24.0"))
                throw new Exception($"Lab failed ({sim.ExitCode}). "+errors.Result);
            Console.WriteLine("PASS  Campaign Lab completed one simulated day");
        }
    }
    finally {home.Delete(true);}
    return 0;
}

if (args is ["--profiles",var profileGame])
{
    var home = Directory.CreateTempSubdirectory("Central-Profiles-");
    try
    {
        string dir=home.FullName;
        string Local(string rel) => Path.Combine(dir,rel);
        void Write(string rel,string value)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(Local(rel))!);
            File.WriteAllText(Local(rel),value);
        }
        void Include(string rel,string? other=null)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(Local(rel))!);
            File.Copy(Path.Combine(profileGame,other??rel),Local(rel),true);
        }
        void Require(bool test,string what)
        {
            if (!test) throw new Exception(what);
            Console.WriteLine("PASS  "+what);
        }
        void ExpectReject(Action action,string what)
        {
            try { action(); }
            catch (Exception ex) when(ex is IOException or InvalidDataException) {Console.WriteLine("PASS  "+what);return;}
            throw new Exception(what);
        }
        Include(Deployment.Marker);
        Include("FFViper.exe",CockpitPack.CheckEngine(profileGame) ? @"Central Backups\Cockpit\campaign-overhaul-1.exe" : null);
        foreach(var file in new[]{"KoreaObj.Dxl","KoreaObj.Dxh",@"KoreaObj\912.dds"}) Include(@"terrdata\objects\"+file);
        using(var zip=new ZipArchive(typeof(ModManager).Assembly.GetManifestResourceStream("CentralCampaigns")!))
        using(var stream=zip.GetEntry("packages.json")!.Open())
        using(var doc=System.Text.Json.JsonDocument.Parse(stream))
        foreach(var pack in doc.RootElement.EnumerateObject())
        foreach(var file in pack.Value.EnumerateArray())
        {
            var rel=file.GetProperty("Path").GetString()!;
            string? digest=file.GetProperty("Before").GetString();
            if(digest!=null)
            {
                string backup=@"Central Backups\Profiles\originals\"+digest;
                Include(rel,File.Exists(Path.Combine(profileGame,backup)) ? backup : rel);
            }
        }
        Write(@"campaign\SAVE\Pilot.cam","old");
        Write(@"art\demo.dat","stock");
        var baseline=Directory.GetFiles(dir,"*",SearchOption.AllDirectories).ToDictionary(p=>p,GameFiles.Digest);
        void Set(ModPlan plan,string[]? approved=null)
        {
            ModManager.Apply(dir,plan,null,_=>{},default,null,approved);
            ModManager.Verify(dir);
            if (!ModManager.Current(dir).Matches(plan)) throw new Exception("Wrong profile");
        }
        var central=ModPlan.Central;
        Set(central);
        Require(!File.Exists(Local(@"campaign\SAVE\Pilot.cam")) && File.Exists(Local(@"terrdata\korea\rail.txt")) &&
            File.Exists(Local(CockpitPack.HD)),"Central, rail, China War, HD and save isolation");
        Write(@"campaign\SAVE\Pilot.cam","china");
        foreach(var name in new[]{"RailWar","Escalation","RailStart","Campaign","ChinaWar"})
        {
            Set(central with {Scenario=name});
            Require(File.Exists(Local(@"terrdata\korea\rail.txt"))==(name is "ChinaWar" or "RailWar" or "RailStart"),name+" dependencies");
        }
        Require(File.ReadAllText(Local(@"campaign\SAVE\Pilot.cam"))=="china","China War save restored");
        Set(ModPlan.Classic);
        Require(baseline.All(p=>GameFiles.Digest(p.Key)==p.Value),"Classic restores originals and previous saves");
        var input=Directory.CreateTempSubdirectory("Central-Input-");
        try
        {
            string archive=Path.Combine(input.FullName,"demo.zip");
            using(var zip=ZipFile.Open(archive,ZipArchiveMode.Create))
            using(var w=new StreamWriter(zip.CreateEntry("demo/art/demo.dat").Open())) w.Write("one");
            ModLibrary.Import(dir,archive,default);
            Write(@"MODS\two\art\demo.dat","two");
            var custom=ModPlan.Classic with {Mods=["demo","two"]};
            ExpectReject(()=>Set(custom),"Unconfirmed file overlap rejected");
            Set(custom,ModManager.Conflicts(dir,custom));
            Require(File.ReadAllText(Local(@"art\demo.dat"))=="two","Load order honored");
            Set(ModPlan.Classic);
            Require(ModManager.LastCustom(dir)?.Matches(custom)==true,"Custom order survives switching to Classic");
            Set(custom,ModManager.Conflicts(dir,custom));
            ExpectReject(()=>ModLibrary.DataPath(LaunchPreferences.PathName),"Settings file reserved");
            Write(@"art\demo.dat","external edit");
            ExpectReject(()=>Set(ModPlan.Classic),"External edits preserved");
            Write(@"art\demo.dat","two");
            Set(ModPlan.Classic);
            Require(File.ReadAllText(Local(@"art\demo.dat"))=="stock","Third-party rollback");
            foreach(string path in new[]{"../escape.dds","art/../FFViper.exe","art/file.dll","config/mods/CentralCockpit.cfg","art/file.dat:hidden"})
                ExpectReject(()=>ModLibrary.DataPath(path),"Blocked "+path);
            Write("JSGME.ini","[MODS]\nExternal=1");
            ExpectReject(()=>Set(central),"JSGME lock");
            File.Delete(Local("JSGME.ini"));
            Write(@"campaign\SAVE\save0.cam","different");
            ExpectReject(()=>Set(central),"Unknown campaign data rejected");
            Require(!File.Exists(Local(@"terrdata\korea\rail.txt")),"No partial activation");
        }
        finally {input.Delete(true);}
    }
    finally {home.Delete(true);}
    return 0;
}

if (args is ["--cockpit", var pitGame])
{
    if (!CockpitPack.Available) throw new Exception("Build tests with -p:IncludeCockpit=true");
    var test = Directory.CreateTempSubdirectory("FFC-cockpit-");
    try
    {
        string pitRoot = test.FullName;
        string Local(string name) => Path.Combine(pitRoot, name);
        foreach (var name in new[] { Deployment.Marker, "FFViper.exe", @"terrdata\objects\KoreaObj.Dxh",
            @"terrdata\objects\KoreaObj.Dxl", @"terrdata\objects\KoreaObj\912.dds" })
        {
            Directory.CreateDirectory(Path.GetDirectoryName(Local(name))!);
            var source = Path.Combine(pitGame, name);
            if (name == "FFViper.exe" && CockpitPack.CheckEngine(pitGame))
                source = Path.Combine(pitGame, @"Central Backups\Cockpit\campaign-overhaul-1.exe");
            File.Copy(source, Local(name));
        }
        void Change(CockpitOptions desired)
        {
            CockpitPack.Change(pitRoot, CockpitPack.Read(pitRoot), desired, Console.WriteLine, default);
            if (CockpitPack.Read(pitRoot) != desired) throw new Exception("Incorrect cockpit state");
        }
        Change(new(true, true, true));
        if (!File.Exists(Local(CockpitPack.HD))) throw new Exception("Missing 4K atlas");
        var cfg = Local(CockpitPack.Config);
        var good = File.ReadAllBytes(cfg);
        File.AppendAllText(cfg, "// external change");
        try { Change(new()); throw new Exception("Overwrote modified settings"); }
        catch (InvalidDataException) { }
        File.WriteAllBytes(cfg, good);
        Change(new(true, false, false));
        if (File.Exists(Local(CockpitPack.HD))) throw new Exception("HD atlas still present");
        Change(new());
        Change(new(true, true, false));
        Change(new());
        if (File.Exists(cfg) || Deployment.Hash(Local("FFViper.exe")) != Deployment.GameHash)
            throw new Exception("Stock engine not restored");
        using (var stream = File.OpenWrite(Local(@"terrdata\objects\KoreaObj.Dxl")))
        {
            stream.Position = 211332288;
            stream.WriteByte(0);
        }
        try { Change(new(true, true)); throw new Exception("Accepted wrong CJ model"); }
        catch (InvalidDataException) { }
        Console.WriteLine("PASS  cockpit enable, HD, detail, external edits, byte-exact rollback, reinstall, model mismatch");
    }
    finally { test.Delete(true); }
    return 0;
}

if (args is ["--extras", var sourceGame, var mediaFolder, var selection])
{
    var test = Directory.CreateTempSubdirectory("FFC-addon-");
    try
    {
        var path = test.FullName;
        void Include(string name)
        {
            var dest = Path.Combine(path, name);
            Directory.CreateDirectory(Path.GetDirectoryName(dest)!);
            File.Copy(Path.Combine(sourceGame, name), dest);
        }
        var packages = Extra.Discover(mediaFolder);
        Include("theater.lst");
        Include(@"Zips\Simdata.zip");
        foreach (var pack in TheaterPack.All.Where(p => selection == "all" || p.Name == selection))
        {
            var source = packages.Single(e => e.Name == pack.Name).Location;
            pack.Change(path, source, true, _ => { }, default);
            if (!pack.Enabled(path) || !pack.Installed(path)) throw new Exception("Missing theater");
            pack.Change(path, null, false, _ => { }, default);
            if (pack.Enabled(path)) throw new Exception("Theater still active");
            pack.Change(path, null, true, _ => { }, default);
            if (!pack.Enabled(path)) throw new Exception("Failed to re-enable");
            Console.WriteLine($"PASS  {pack.Name} installed, disabled and re-enabled");
        }
        if (selection is "all" or "music")
        {
            string[] originals = [@"art\main\soundrc.irc", .. new[] { 1, 2, 3, 5, 6 }.Select(n => $@"music\ui{n}.wav")];
            foreach (var name in originals) Include(name);
            MusicPack.Change(path, Path.Combine(mediaFolder, "Music"), _ => { }, default);
            if (!MusicPack.Enabled(path) || Directory.GetFiles(Path.Combine(path, "music"), "*.wav").Length != 80)
                throw new Exception("Incomplete music installation");
            MusicPack.Change(path, null, _ => { }, default);
            if (MusicPack.Enabled(path) || Directory.GetFiles(Path.Combine(path, "music")).Length != 5 ||
                originals.Any(name => GameFiles.Digest(Path.Combine(path, name)) != GameFiles.Digest(Path.Combine(sourceGame, name))))
                throw new Exception("Music restoration failed");
            Console.WriteLine("PASS  80 tracks installed and originals restored byte for byte");
        }
    }
    finally { test.Delete(true); }
    return 0;
}

if (args is ["--voice", var voiceGame])
{
    // Real conversion with the shipped converter, then the same check that CheckFiles enforces.
    var work = Directory.CreateTempSubdirectory("Central Voice ");
    try
    {
        Directory.CreateDirectory(Path.Combine(work.FullName, "sounds"));
        foreach (var name in new[] { "st80conv.exe", "ST80W.dll", @"sounds\falcon.tlk" })
            File.Copy(Path.Combine(voiceGame, name), Path.Combine(work.FullName, name));
        var convert = typeof(Deployment).GetMethod("ConvertVoiceAsync",
            System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Static)!;
        await (Task)convert.Invoke(null, [work.FullName, CancellationToken.None])!;
        var bank = Path.Combine(work.FullName, @"sounds\falcon_pcm.tlk");
        Console.WriteLine($"      whole-file SHA-256 {Deployment.Hash(bank)} (varies with the launch environment)");
        VoiceBank.Verify(bank);
        Console.WriteLine("PASS  Converted radio bank passes the voice bank check");
        return 0;
    }
    finally { work.Delete(true); }
}

if (args is ["--bank", ..var banks] && banks.Length > 0)
{
    // Real banks produced by st80conv in different launch environments, plus mutations of a temporary copy.
    foreach (var bank in banks)
    {
        VoiceBank.Verify(bank);
        Console.WriteLine($"PASS  Accept {Path.GetFileName(bank)} ({Deployment.Hash(bank)[..8]})");
    }
    var copy = Path.Combine(Path.GetTempPath(), "Central Bank " + Guid.NewGuid().ToString("N") + ".tlk");
    File.Copy(banks[0], copy);
    try
    {
        var spec = VoiceBank.Pinned;
        byte Poke(long at, int? value)
        {
            using var edit = new FileStream(copy, FileMode.Open, FileAccess.ReadWrite);
            edit.Position = at;
            byte old = (byte)edit.ReadByte();
            edit.Position = at;
            edit.WriteByte(value is { } v ? (byte)v : (byte)(old ^ 0x5A));
            return old;
        }
        bool Accepted()
        {
            try { VoiceBank.Verify(copy); return true; }
            catch (InvalidDataException) { return false; }
        }
        void Flip(long at, string name, bool expected)
        {
            byte old = Poke(at, null);
            bool accepted = Accepted();
            Poke(at, old);
            if (accepted != expected) throw new Exception($"FAIL  {name}");
            Console.WriteLine($"PASS  {name}");
        }
        Flip(spec.VariableStart, "Accept a change at the start of the first clip payload", true);
        Flip(spec.VariableStart + spec.VariableLength - 1, "Accept a change at the end of the first clip payload", true);
        Flip(spec.VariableStart - 1, "Reject a change just before the first clip payload", false);
        Flip(spec.VariableStart + spec.VariableLength, "Reject a change just after the first clip payload", false);
        Flip(1_000_000, "Reject a change in a later clip", false);
        Flip(spec.Size - 1, "Reject a change in the last byte", false);
        Flip(12 + 4 * 5, "Reject an altered index", false);
        Flip(0, "Reject an altered header", false);
        if (!Accepted()) throw new Exception("FAIL  Restored copy");
        Console.WriteLine("PASS  Restored copy is accepted again");
        using (var cut = new FileStream(copy, FileMode.Open, FileAccess.Write)) cut.SetLength(spec.Size - 1);
        if (Accepted()) throw new Exception("FAIL  Reject a truncated bank");
        Console.WriteLine("PASS  Reject a truncated bank");
    }
    finally { File.Delete(copy); }
    return 0;
}

if (args is ["--installed", var pathToGame])
{
    var gameDir = Destination.ValidatePath(pathToGame);
    Deployment.CheckLocation(gameDir);
    Deployment.CheckFiles(gameDir);
    ModManager.Verify(gameDir);
    Console.WriteLine($"PASS  {ModManager.Current(gameDir).Profile} managed files verified");
    var libraries = RuntimeCheck.Validate(gameDir);
    if (!Registration.IsRegistered(gameDir)) throw new InvalidDataException("Missing 4.1 registration.");
    Console.WriteLine($"PASS  {gameDir} matches Falcon 4.1. Game, PCM bank and {libraries.Count} Windows libraries checked.");
    return 0;
}

if (args is ["--live" or "--stage" or "--cancel-stage" or "--central", var media, var destination])
{
    var before = Installation.ReadRegistry();
    bool exists = Directory.Exists(destination);
    var report = await Preflight.RunAsync(media, destination, null, CancellationToken.None);
    Console.WriteLine(report.Describe([]));
    if (args[0] == "--central")
    {
        var lastMessage = "";
        var candidate = await Central.PrepareAsync(report, p =>
        {
            if (lastMessage != p.Message) Console.WriteLine(p.Message);
            lastMessage = p.Message;
        }, CancellationToken.None);
        Console.WriteLine(candidate.Details);
    }
    else if (args[0] != "--live" && report.CanStage)
    {
        var stop = args[0] == "--cancel-stage";
        var stage = Staging.FolderFor(destination);
        if (stop && Directory.Exists(stage)) throw new Exception("Choose a fresh test location.");
        using var cancel = new CancellationTokenSource();
        var last = "";
        try
        {
            var result = await Staging.PrepareAsync(report, p =>
            {
                if (last != p.Message && (p.Percent is 0 or 1 || p.Message.EndsWith("…")))
                    Console.WriteLine(p.Message);
                last = p.Message;
                if (stop && p.Percent >= 1) cancel.Cancel();
            }, cancel.Token);
            if (stop) throw new Exception("Cancellation missed.");
            Console.WriteLine(result.Summary);
        }
        catch (OperationCanceledException) when (stop && cancel.IsCancellationRequested)
        {
            if (Directory.Exists(stage)) throw new Exception("Partial stage published.");
            Console.WriteLine("Cancelled before publication.");
        }
    }
    if (!before.SequenceEqual(Installation.ReadRegistry()) || exists != Directory.Exists(destination))
        throw new Exception("Unexpected change to installed paths or destination.");
    return (args[0] == "--live" ? report.Ready : report.CanStage) ? 0 : 1;
}

int passed = 0;
void Expect(bool value, string name)
{
    if (!value) throw new Exception(name);
    Console.WriteLine($"PASS  {name}");
    passed++;
}

void Reject(Action action, string name)
{
    try { action(); }
    catch (InvalidDataException) { Expect(true, name); return; }
    throw new Exception($"Expected rejection for {name}");
}

string game = @"C:\Games\Falcon 4.0";
foreach (var path in new[] { game, @"C:\Games", @"c:\games\falcon 4.0\child", game + @"\" })
    Expect(Destination.Overlaps(path, game), $"Protect {path}");
Expect(!Destination.Overlaps(game, game + " Mod"), "Sibling with shared prefix");
Expect(!Destination.Overlaps(game, @"D:\Games\Falcon 4.0"), "Different drive");
foreach (var path in new[] { @"C:\", "rel", @"C:\Games\..\Stock", @"\\server\games", @"C:\nul.txt",
    @"C:\bad.\path", @"C:\bad:stream", @"C:\bad ", @"C:\" + new string('x', 155) })
    Reject(() => Destination.ValidatePath(path), $"Invalid path {path}");
Expect(Destination.ValidatePath(@"D:\Flight Sims\FreeFalcon 6\") == @"D:\Flight Sims\FreeFalcon 6", "Spaces and trailing slash");

string asset = """{"name":"FFViper-example-patch.zip","size":120,"digest":"sha256:abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789"}""";
string json = """{"tag_name":"example","draft":false,"prerelease":false,"assets":[{"name":"FreeFalcon-campsim.zip"},""" + asset + "]}";
Expect(Release.PatchEndpoint.EndsWith("/releases/tags/" + Release.Supported.Tag, StringComparison.Ordinal),
    "Resolve the base patch by tag even when a newer launcher is published");
Expect(Release.Parse(json).Tag == "example", "Unique stable patch");
Reject(() => Release.Parse(json.Replace("false", "true")), "Draft or preview");
Reject(() => Release.Parse(json.Replace(asset, asset + "," + asset)), "Ambiguous patch assets");
Reject(() => Release.Parse(json.Replace("sha256:", "md5:")), "No usable digest");
Reject(() => Release.Parse(json.Replace("-patch.zip", "-tool.zip")), "No patch");

string updateUrl = "https://github.com/ajalberd/freefalcon-central/releases/tag/v0.10.0";
string updateJson = $$"""{"tag_name":"v0.10.0","draft":false,"prerelease":false,"html_url":"{{updateUrl}}","assets":[{"name":"FreeFalcon-Central-Setup.exe"}]}""";
Expect(Release.LatestEndpoint.EndsWith("/releases/latest", StringComparison.Ordinal), "Check GitHub latest release for launcher updates");
var parsedUpdate = Release.ParseUpdate(updateJson, new Version(0, 9, 0));
Expect(parsedUpdate != null && parsedUpdate.Tag == "v0.10.0" && parsedUpdate.Version == new Version(0, 10, 0) && parsedUpdate.Url == updateUrl,
    "Detect newer stable launcher release");
Expect(Release.ParseUpdate(updateJson.Replace("FreeFalcon-Central-Setup.exe", "FreeFalcon-Central-0.10.0-win-x64.zip"), new Version(0, 9, 0)) != null,
    "Accept release with Windows launcher ZIP");
Expect(Release.ParseUpdate(updateJson, new Version(0, 10, 0)) == null, "Ignore current version");
Expect(Release.ParseUpdate(updateJson, new Version(1, 0, 0)) == null, "Ignore older release");
Expect(Release.ParseUpdate(updateJson.Replace("\"draft\":false", "\"draft\":true"), new Version(0, 9, 0)) == null, "Ignore draft launcher release");
Expect(Release.ParseUpdate(updateJson.Replace("\"prerelease\":false", "\"prerelease\":true"), new Version(0, 9, 0)) == null, "Ignore prerelease launcher release");
Expect(Release.ParseUpdate(updateJson.Replace("v0.10.0", "campaign-overhaul-1"), new Version(0, 9, 0)) == null, "Ignore non-version release tag");
Expect(Release.ParseUpdate(updateJson.Replace("v0.10.0", "v0.10.0-rc1"), new Version(0, 9, 0)) == null, "Ignore prerelease version suffix");
Expect(Release.ParseUpdate(updateJson.Replace("FreeFalcon-Central-Setup.exe", "notes.txt"), new Version(0, 9, 0)) == null, "Ignore release without launcher asset");
Reject(() => Release.ParseUpdate(updateJson.Replace(updateUrl, "https://example.com/v0.10.0"), new Version(0, 9, 0)), "Reject external update URL");
Reject(() => Release.ParseUpdate(updateJson.Replace(updateUrl, "http://github.com/ajalberd/freefalcon-central/releases/tag/v0.10.0"), new Version(0, 9, 0)), "Reject non-HTTPS update URL");

byte[] sample = [1, 2, 3];
var fixture = new Release("test", "test.zip", sample.Length, Convert.ToHexString(SHA256.HashData(sample)));
byte[] ReadPatch(byte[] data) => fixture.ReadVerifiedAsync(new MemoryStream(data), _ => { }, default).GetAwaiter().GetResult();
Expect(ReadPatch(sample).SequenceEqual(sample), "Accept exact patch bytes");
Reject(() => ReadPatch([1, 2]), "Truncated patch");
Reject(() => ReadPatch([1, 2, 3, 4]), "Overlong patch");
Reject(() => ReadPatch([1, 2, 4]), "Changed patch with matching length");
Reject(() => fixture.ReadPatchAsync(null, _ => { }, default).GetAwaiter().GetResult(), "Reject unsupported release before download");
using (var zip = new ZipArchive(new MemoryStream(), ZipArchiveMode.Update))
{
    zip.CreateEntry("FFViper.exe");
    Reject(() => Central.SelectPatch(zip), "Missing patch files");
    var duplicate = zip.CreateEntry("ffviper.EXE");
    Reject(() => Central.SelectPatch(zip), "Case-insensitive duplicate patch entry");
    duplicate.Delete();
    zip.CreateEntry("../outside.exe");
    Reject(() => Central.SelectPatch(zip), "Unexpected patch path");
}

var root = Directory.CreateTempSubdirectory("FF-preflight-");
try
{
    var folder = root.FullName;
    var keys = Directory.CreateDirectory(Path.Combine(folder, "config", "input")).FullName;
    var keyFile = Path.Combine(keys, "keyboard.xml");
    const string initial = """<keyboard version="1"><bind function="SimTMSUp" k2="0x1E" m2="2" k1="0" m1="0" cpbtn="40" mouse="0" editable="1"/></keyboard>""";
    File.WriteAllText(keyFile, initial);
    File.WriteAllText(Path.Combine(folder, "config", "controls.xml"),
        """<controls><functions><function name="SimTMSUp" label="TMS Up"/><function name="SimAirSourceOff"/><function name="AFGearToggle"/></functions></controls>""");
    string stick = new('A', 32), throttle = new('B', 32);
    var maps = new Bindings(folder, [new InputDevice(stick, "Stick"), new InputDevice(throttle, "Throttle")]);
    var controls = maps.Rows();
    Expect(controls.Select(r => r.Group).Order().SequenceEqual(new[] { "HOTAS", "Left panel", "Right panel" }), "Distinct panel and HOTAS groups");
    maps.Edit(stick, "SimTMSUp", null, Gesture.Button(0), false);
    maps.Edit(throttle, "AFGearToggle", null, Gesture.Button(0), false);
    maps.Edit(throttle, "SimAirSourceOff", null, Gesture.Hat(0, 2), false);
    Expect(!maps.Rows().Any(r => r.Conflict), "Button indices are local to each device");
    Reject(() => maps.Edit(stick, "AFGearToggle", null, Gesture.Button(0), false), "Reject a duplicate on one device");
    maps.Edit(stick, "AFGearToggle", null, Gesture.Button(0), true);
    maps.Undo();
    Expect(maps.Matches(stick, Gesture.Button(0)).SetEquals(["SimTMSUp"]), "Undo reassignment and find exact input");
    maps.Edit(stick, "AFGearToggle", null, Gesture.Button(0), true);
    maps.Edit("keyboard", "SimTMSUp", maps.For("keyboard", "SimTMSUp").Single(), Gesture.Key(0x1e, 4, 0x20, 2), false);
    maps.Save();
    Expect(File.ReadAllText(Path.Combine(maps.Backup!, "config", "input", "keyboard.xml")) == initial, "Original keyboard backed up");
    var reopened = new Bindings(folder, []);
    Expect(reopened.Devices.Count == 3 && reopened.For(stick, "AFGearToggle").Count == 1 &&
        reopened.For(throttle, "SimAirSourceOff").Single().Name == "pov", "Reopen offline devices, button and hat");
    var chord = reopened.For("keyboard", "SimTMSUp").Single();
    Expect(Gesture.Id(chord) == "K32:2:30:4" && Gesture.Number(chord, "cpbtn") == 40, "Two-step shortcut retains cockpit metadata");
    reopened.Edit("keyboard", "SimTMSUp", chord, null, false);
    File.AppendAllText(keyFile, " ");
    try { reopened.Save(); throw new Exception("External changes overwritten"); }
    catch (IOException) { Expect(true, "Protect newer game input files"); }
    Deployment.InstallDesktopFit(folder);
    var desktop = File.ReadAllLines(Path.Combine(folder, "config", "mods", "DesktopFit.cfg"));
    Expect(new[] { "set g_nUiWidth -1", "set g_nUiHeight -1", "set g_fUiScale 0", "set g_bSimFitWindow 1" }
        .All(desktop.Contains), "Install desktop sizing without a fixed resolution");
    var userDesktop = Directory.CreateDirectory(Path.Combine(folder, "User Desktop")).FullName;
    var publicDesktop = Directory.CreateDirectory(Path.Combine(folder, "Public Desktop")).FullName;
    var shortcutGame = Directory.CreateDirectory(Path.Combine(folder, "FreeFalcon 6")).FullName;
    var otherGame = Directory.CreateDirectory(Path.Combine(folder, "Other FF6")).FullName;
    Reject(() => DesktopShortcut.Create(shortcutGame, false, userDesktop), "Require launcher executable before creating shortcut");
    File.WriteAllText(Path.Combine(shortcutGame, Deployment.Launcher), "exe");
    File.WriteAllText(Path.Combine(otherGame, Deployment.Launcher), "exe");
    Expect(DesktopShortcut.Inspect(shortcutGame, userDesktop, publicDesktop).State == ShortcutState.Missing, "Detect missing desktop shortcut");
    var createdLink = DesktopShortcut.Create(shortcutGame, false, userDesktop);
    Expect(File.Exists(createdLink) && DesktopShortcut.Inspect(shortcutGame, userDesktop, publicDesktop).State == ShortcutState.Present,
        "Create and verify desktop shortcut");
    Expect(DesktopShortcut.Create(shortcutGame, false, userDesktop) == createdLink, "Creating an existing matching shortcut is idempotent");
    var renamedLink = Path.Combine(userDesktop, "My FF6.lnk");
    File.Move(createdLink, renamedLink);
    Expect(DesktopShortcut.Inspect(shortcutGame, userDesktop, publicDesktop) is { State: ShortcutState.Present, Path: var found } &&
        found.Equals(renamedLink, StringComparison.OrdinalIgnoreCase), "Detect renamed shortcut on user desktop");
    var sharedLink = Path.Combine(publicDesktop, "Shared FF6.lnk");
    File.Move(renamedLink, sharedLink);
    Expect(DesktopShortcut.Inspect(shortcutGame, userDesktop, publicDesktop).State == ShortcutState.Present, "Detect shortcut on public desktop");
    File.Delete(sharedLink);
    DesktopShortcut.Create(otherGame, false, userDesktop);
    Expect(DesktopShortcut.Inspect(shortcutGame, userDesktop, publicDesktop).State == ShortcutState.DifferentTarget, "Detect shortcut pointing to another folder");
    try { DesktopShortcut.Create(shortcutGame, false, userDesktop); throw new Exception("Overwrote shortcut pointing elsewhere"); }
    catch (IOException) { Expect(true, "Refuse to overwrite different desktop shortcut without approval"); }
    DesktopShortcut.Create(shortcutGame, true, userDesktop);
    Expect(DesktopShortcut.Inspect(shortcutGame, userDesktop, publicDesktop).State == ShortcutState.Present, "Update desktop shortcut when requested");
    string sandbox = @"Software\FreeFalcon-Setup-Tests-" + Guid.NewGuid().ToString("N");
    try
    {
        using var parent = Registry.CurrentUser.CreateSubKey(sandbox);
        using var originalKey = parent.CreateSubKey("4.0");
        originalKey.SetValue("baseDir", game);
        var installPath = Path.Combine(folder, "Game With Spaces");
        Registration.Publish(parent, installPath);
        using var installed = parent.OpenSubKey("4.1")!;
        Registration.Verify(installed, installPath);
        Expect(installed.GetValue("curTheater") as string == "Korea" &&
            installed.GetValue("FFver") as string == "6.0", "Publish release registry layout");
        Reject(() => Registration.Publish(parent, folder), "Never overwrite an existing 4.1 key");
        Reject(() => Registration.Verify(installed, folder), "Reject mismatched installation paths");
        Expect(originalKey.GetValue("baseDir") as string == game && parent.SubKeyCount == 2,
            "Keep 4.0 unchanged and remove temporary key");
    }
    finally { Registry.CurrentUser.DeleteSubKeyTree(sandbox, false); }
    var copy = Directory.CreateDirectory(Path.Combine(folder, "Verify")).FullName;
    var artifact = Path.Combine(copy, "file.txt");
    File.WriteAllBytes(artifact, sample);
    var expected = new SortedDictionary<string, string> { ["file.txt"] = fixture.Sha256 };
    Central.VerifyCopy(copy, expected, _ => { }, default);
    File.WriteAllBytes(artifact, [3, 2, 1]);
    Reject(() => Central.VerifyCopy(copy, expected, _ => { }, default), "Detect changed game files before publication");
    Reject(() => Deployment.CheckHash(artifact, fixture.Sha256), "Reject corrupted installed file");
    File.Delete(artifact);
    Reject(() => Central.VerifyCopy(copy, expected, _ => { }, default), "Detect missing game files");
    File.WriteAllBytes(artifact, sample);
    var unexpected = Path.Combine(copy, "sounds", "falcon_pcm.tlk");
    Directory.CreateDirectory(Path.GetDirectoryName(unexpected)!);
    File.WriteAllBytes(unexpected, sample);
    Reject(() => Central.VerifyCopy(copy, expected, _ => { }, default), "Reject unexpected file in the Central folder");
    File.Delete(unexpected);
    Central.VerifyCopy(copy, expected, _ => { }, default);
    Expect(true, "Accept the folder again once the unexpected file is removed");
    // Voice bank check on a small synthetic bank with the same layout as falcon_pcm.tlk.
    byte[] MakeBank(byte firstFill)
    {
        int[] sizes = [40, 16, 24, 8];
        using var bank = new MemoryStream();
        var offsets = new int[sizes.Length];
        int position = 12 + 4 * sizes.Length;
        for (int i = 0; i < sizes.Length; i++) { offsets[i] = position; position += 8 + sizes[i]; }
        foreach (int value in new[] { sizes.Length, 0, 0 }.Concat(offsets)) bank.Write(BitConverter.GetBytes(value));
        for (int i = 0; i < sizes.Length; i++)
        {
            bank.Write(BitConverter.GetBytes(sizes[i]));
            bank.Write(BitConverter.GetBytes(sizes[i]));
            bank.Write(Enumerable.Repeat((byte)(i == 0 ? firstFill : 0x10 + i), sizes[i]).ToArray());
        }
        return bank.ToArray();
    }
    var bankBytes = MakeBank(1);
    int zone = 12 + 16 + 8;
    var bankSpec = new VoiceSpec(4, bankBytes.Length, zone, 40,
        Convert.ToHexString(SHA256.HashData(bankBytes[..zone].Concat(bankBytes[(zone + 40)..]).ToArray())));
    var bankFile = Path.Combine(copy, "bank.tlk");
    void Write(byte[] data) => File.WriteAllBytes(bankFile, data);
    byte[] Mutate(Action<byte[]> change) { var data = (byte[])bankBytes.Clone(); change(data); return data; }
    foreach (byte fill in new byte[] { 1, 0x7F, 0x80, 0xFF })
    {
        Write(MakeBank(fill));
        VoiceBank.Verify(bankFile, bankSpec);
        Expect(true, $"Accept a bank whose first clip differs ({fill:X2})");
    }
    Write(Mutate(d => { for (int i = 0; i < 40; i += 3) d[zone + i] ^= 0xFF; }));
    VoiceBank.Verify(bankFile, bankSpec);
    Expect(true, "Accept any change inside the first clip payload");
    void RejectBank(byte[] data, string name) { Write(data); Reject(() => VoiceBank.Verify(bankFile, bankSpec), name); }
    RejectBank(bankBytes[..^1], "Reject a truncated bank");
    RejectBank(bankBytes[..(bankBytes.Length / 2)], "Reject a bank cut in half");
    RejectBank([.. bankBytes, 0], "Reject trailing data");
    RejectBank(Mutate(d => d[12 + 4 * 2] ^= 1), "Reject an altered index");
    RejectBank(Mutate(d => d[12 + 4 * 2] = 0), "Reject an emptied index entry");
    RejectBank(Mutate(d => d[0] = 3), "Reject an altered clip count");
    RejectBank(Mutate(d => d[4] = 1), "Reject an altered header");
    RejectBank(Mutate(d => d[zone - 8] ^= 1), "Reject an altered first clip length");
    RejectBank(Mutate(d => d[zone - 1] ^= 1), "Reject a change just before the first clip payload");
    RejectBank(Mutate(d => d[zone + 40] ^= 1), "Reject a change just after the first clip payload");
    RejectBank(Mutate(d => d[^1] ^= 1), "Reject a change in a later clip");
    RejectBank(Mutate(d => d[zone + 40 + 4] ^= 1), "Reject a mismatched block length");
    var original = Path.Combine(folder, "Falcon 4.0");
    Directory.CreateDirectory(original);
    Installation[] games = [new(RegistryView.Registry32, "4.0", original)];
    Reject(() => Destination.Inspect(Path.Combine(original, "FF"), games), "Nested protected destination");
    Reject(() => Destination.Inspect(folder, []), "Non-empty folder");
    string target = Path.Combine(folder, "Flight Sims", "FreeFalcon 6");
    Destination.Inspect(target, games);
    Expect(!Directory.Exists(target), "Permission probe leaves no directory");
    var file = Path.Combine(folder, Media.Source);
    File.WriteAllText(file, "truncated");
    Expect(Media.Discover(folder) == file, "Source discovery");
    Reject(() => Media.VerifyAsync(folder, _ => { }, default).GetAwaiter().GetResult(), "Truncated media");
    var stub = Path.Combine(folder, Media.Installer);
    using (var fake = File.Create(stub)) fake.SetLength(979740);
    Reject(() => Media.VerifyAsync(stub, _ => { }, default).GetAwaiter().GetResult(), "Incorrect SHA-256 with matching length");
    try { await Media.VerifyAsync(file, _ => { }, new CancellationToken(true)); throw new Exception("Cancellation ignored"); }
    catch (OperationCanceledException) { Expect(true, "Cancel media scan"); }
    Directory.CreateDirectory(Path.Combine(folder, "Music", "dynamic"));
    File.WriteAllText(Path.Combine(folder, "Music", "dynamic", "1.ogg"), "fixture");
    File.WriteAllText(Path.Combine(folder, "FF6_Taiwan3_bad.zip"), "fixture");
    var addons = Extra.Discover(folder);
    Expect(addons.Count == 1 && addons[0].Name == "Music replacement", "Music layout and invalid theater ZIP");
    var report = new Report(file, target, [new(Stage.Media, Status.Blocked, "test")], null, addons, null);
    Expect(!report.Ready && report.Describe([]).Contains("[ ] Music") && report.Describe(addons).Contains("[x] Music"),
        "Optional selections change the report only");
    Expect(!report.CanStage, "Local failures block staging");
    var local = report with { Checks = Enum.GetValues<Stage>().Select(stage =>
        new Check(stage, stage == Stage.Release ? Status.Review : Status.Passed, "fixture")).ToArray() };
    Expect(local.CanStage && !local.Ready, "An offline patch lookup does not prevent local extraction");
    Expect((local with { Patch = Release.Supported }).CanPatch, "Known offline patch allowed");
    Expect(!(local with { Patch = fixture }).CanPatch && !local.CanPatch, "Unknown or absent release permits only base staging");
    Expect(!(report with { Patch = Release.Supported }).CanPatch, "Local failures block patching");
    var offlineZip = Path.Combine(folder, Release.Supported.Name);
    File.WriteAllText(offlineZip, "truncated");
    Expect(Release.LocalZip(file) == offlineZip, "Find the local ZIP beside the media");
    Reject(() => Release.Supported.ReadPatchAsync(offlineZip, _ => { }, default).GetAwaiter().GetResult(), "Validate offline ZIP before use");
    File.WriteAllText(Path.Combine(folder, "dbghelp.dll"), "legacy");
    Reject(() => RuntimeCheck.Validate(folder), "Reject a shadowed Windows debug library");
    foreach (var name in new[] { @"..\escape.txt", @"config\..\hidden", @"C:\outside", "/root", @"\\unc\test", "file:stream", "bad. " })
        Reject(() => Staging.OutputPath(folder, name), $"Invalid archive path {name}");
    Expect(Staging.OutputPath(folder, "Utilities/TheaterAdd.exe") == Path.Combine(folder, @"Legacy\Utilities\TheaterAdd.exe.disabled"),
        "Legacy executables held separately");
    Expect(Staging.OutputPath(folder, "DBGHELP.DLL") == Path.Combine(folder, @"Legacy\DBGHELP.DLL.disabled"),
        "32-bit debug library held separately");
    Expect(Staging.OutputPath(folder, "ST80W.dll") == Path.Combine(folder, @"Game\ST80W.dll"), "Retain voice codec");
    var staged = Staging.FolderFor(target);
    Expect(staged == target + ".staging" && !Destination.Overlaps(staged, target), "Sibling staging path");
    Reject(() => Destination.CheckLocation(staged, [new(RegistryView.Registry32, "4.0", staged)]),
        "Protect a game registered at the staging path");
    try { await Staging.PrepareAsync(local, _ => { }, new CancellationToken(true)); throw new Exception("Cancellation ignored"); }
    catch (OperationCanceledException) { Expect(!Directory.Exists(staged), "Pre-cancelled staging writes nothing"); }
    Reject(() => Staging.PrepareAsync(local, _ => { }, default).GetAwaiter().GetResult(), "Recheck media after preflight");
    Expect(!Directory.Exists(staged) && !Directory.Exists(target), "No partial output for invalid media");
    Directory.CreateDirectory(staged);
    var keep = Path.Combine(staged, "existing.txt");
    File.WriteAllText(keep, "preserve");
    Reject(() => Staging.PrepareAsync(local, _ => { }, default).GetAwaiter().GetResult(), "Refuse an occupied staging folder");
    File.WriteAllText(Path.Combine(staged, "manifest.sha256"), "fake");
    Reject(() => Staging.PrepareAsync(local, _ => { }, default).GetAwaiter().GetResult(), "Do not trust an existing manifest");
    Expect(File.ReadAllText(keep) == "preserve", "Never replace existing content");
    var candidate = Central.FolderFor(target);
    Expect(candidate == target + ".central" && !Destination.Overlaps(staged, candidate), "Separate Central copy");
    if (Installation.ReadRegistry().All(i => i.Version != "4.1"))
    {
        using var cancel = new CancellationTokenSource();
        try
        {
            await Staging.BuildFolderAsync(target, candidate, 0, (work, existing) =>
            {
                File.WriteAllText(Path.Combine(work, "partial"), "test");
                cancel.Cancel();
                return Task.FromResult(false);
            }, cancel.Token);
            throw new Exception("Cancelled patch published");
        }
        catch (OperationCanceledException)
        {
            Expect(!Directory.Exists(candidate) && !Directory.EnumerateDirectories(Path.GetDirectoryName(target)!, ".ffc-*").Any(),
                "Cancellation cleans the private workspace before publication");
        }
        Directory.CreateDirectory(candidate);
        var marker = Path.Combine(candidate, "preserve.txt");
        File.WriteAllText(marker, "existing");
        bool reused = await Staging.BuildFolderAsync(target, candidate, 0,
            (work, existing) => Task.FromResult(existing && work == candidate), default);
        Expect(reused && File.ReadAllText(marker) == "existing", "Existing candidate uses verification branch");
        Directory.CreateDirectory(target);
        await Staging.BuildFolderAsync(target, target, 0, (work, _) =>
        {
            File.WriteAllBytes(Path.Combine(work, "complete"), sample);
            return Task.FromResult(true);
        }, default);
        Expect(File.ReadAllBytes(Path.Combine(target, "complete")).SequenceEqual(sample), "Publish into empty game folder");
        Reject(() => Staging.BuildFolderAsync(target, target, 0, (_, _) => Task.FromResult(true), default)
            .GetAwaiter().GetResult(), "Preserve occupied live game folder");
    }
    else Console.WriteLine("SKIP  Four fresh publication checks require an unused Falcon 4.1 key.");
}
finally { root.Delete(recursive: true); }

Console.WriteLine($"{passed} checks passed.");
return 0;
