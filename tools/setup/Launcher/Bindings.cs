using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Xml.Linq;
using SharpDX.DirectInput;

namespace FreeFalcon.Setup;

internal record InputDevice(string Id, string Name, Guid? Instance = null, int Buttons = 128, int Hats = 4)
{
    public bool Keyboard => Id == "keyboard";
    public string Title => Keyboard ? Name : $"{Name}  ·  {Id[..6]}" + (Instance.HasValue ? "" : " (offline)");
    public override string ToString() => Title;

    internal static List<InputDevice> Attached()
    {
        var devices = new List<InputDevice>();
        using var input = new DirectInput();
        foreach (var item in input.GetDevices(DeviceClass.GameControl, DeviceEnumerationFlags.AttachedOnly))
        {
            var guid = item.InstanceGuid;
            int buttons = 128, hats = 4;
            try
            {
                using var stick = new Joystick(input, guid);
                buttons = Math.Clamp(stick.Capabilities.ButtonCount, 0, 128);
                hats = Math.Clamp(stick.Capabilities.PovCount, 0, 4);
            }
            catch (SharpDX.SharpDXException) { /* Manual assignment is still possible. */ }
            devices.Add(new(Convert.ToHexString(guid.ToByteArray()), item.InstanceName, guid, buttons, hats));
        }
        return devices;
    }
}

internal record ControlRow(string Function, string Label, string Group, string[] Cells, bool Conflict)
{
    public bool Bound => Cells.Any(s => s.Length != 0);
    internal static string Classify(string id, string category)
    {
        bool Has(string pattern) => Regex.IsMatch(id, pattern, RegexOptions.IgnoreCase | RegexOptions.CultureInvariant);
        if (Has(@"^Sim(CMS|DMS|TMS|Trigger|Pickle|Cursor|Pinky|Transmit|MissileStep|NWS|APOverride|Select[SM]RM|DeselectOverride|ToggleMissile|SOIFOV|Designate|DropTrack|RangeKnob|Trim(Nose|Roll|Yaw)|Dogfight|ACM)|^AF(Throttle|CoarseThrottle|Brakes|Idle|AB)|SpeedBrake")) return "HOTAS";
        if (Has(@"CBEOSB_\d+L$")) return "Left MFD";
        if (Has(@"CBEOSB_\d+R$")) return "Right MFD";
        if (Has(@"^SimICP|DED|DCS")) return "Center • ICP / DED";
        if (Has(@"^Sim(INS|AirSource|IncAirSource|DecAirSource|InteriorLight|InstrumentLight|SpotLight|OBOGS|SMS(Power|On|Off)|MFD(Power|On|Off)|UFC|GPS|DL(Power|On|Off)|MAP(Power|On|Off)|LeftHpt|RightHpt|TISL|FCR(Power|On|Off)|HUD(Power|On|Off)|FCC(Power|On|Off)|Avionics|RNGR)")) return "Right panel";
        if (Has(@"Gear|MainPower|EPU|JFS|Starter|Fuel(Door|Pump)|MasterFuel|MPO|AltFlaps|LEF|FLCS|FLTBIT|Extl|ExtLights|LandingLight|ProbeHeat|ABReset|TrimAP|AuxCom|UHF|CAT(I|Switch)|EWS|RwrPower|SilenceHorn|Jettison|DigitalBUP|Volume|ECM|Canopy")) return "Left panel";
        if (Has(@"^Sim(HUD|Scales|PitchLadder|Hsi|StepHSI|FuelSwitch|IncFuelSwitch|DecFuelSwitch|ExtFuelTrans|FuelTrans|Drift|MasterArm|SymWheel|RetUp|RetDn|Autopilot|ToggleAutopilot|RWR)")) return "Center panel";
        if (category == "Communications" || Has(@"^(ATC|FAC|Radio)|RadioMenu|Chat|TACAN")) return "Communications";
        if (Has(@"^(OTW|FOV)|View|Cockpit|TIR|Camera")) return "Views";
        if (Has(@"Radar|HSD|Waypoint|NavMode|SimFCC|SimStepSMS|SimToggleGhostMFD")) return "Avionics";
        if (Has(@"^AF|Engine|WheelBrake|Rudder|Eject|Throttle|^SimTrim")) return "Flight controls";
        return string.IsNullOrWhiteSpace(category) ? "Other" : category;
    }
}

internal static class Gesture
{
    internal static readonly string[] Directions = ["↑", "↗", "→", "↘", "↓", "↙", "←", "↖"];
    internal static int Number(XElement b, string field)
    {
        string value = (string?)b.Attribute(field) ?? "0";
        return value.StartsWith("0x", StringComparison.OrdinalIgnoreCase) ? Convert.ToInt32(value, 16) : int.Parse(value);
    }
    internal static string Id(XElement b) => b.Name.LocalName switch
    {
        "bind" => $"K{Number(b, "k1")}:{Number(b, "m1")}:{Number(b, "k2")}:{Number(b, "m2")}",
        "button" => $"B{Number(b, "id") % 128}",
        _ => $"H{Number(b, "hat")}:{Number(b, "dir")}"
    };
    internal static string Describe(XElement b)
    {
        if (b.Name == "button") return $"Button {Number(b, "id") % 128 + 1}";
        if (b.Name == "pov") return $"Hat {Number(b, "hat") + 1}  {Directions[Number(b, "dir") & 7]}";
        int k1 = Number(b, "k1"), k2 = Number(b, "k2");
        return k2 < 0 ? "" : (k1 > 0 ? KeyName(k1, Number(b, "m1")) + " → " : "") + KeyName(k2, Number(b, "m2"));
    }
    internal static string KeyName(int scan, int mod)
    {
        var text = new StringBuilder(80);
        int code = (scan & 127) << 16 | ((scan & 128) << 17);
        if (GetKeyNameTextW(code, text, text.Capacity) == 0) text.Append($"Scan {scan:X2}");
        return ((mod & 2) != 0 ? "Ctrl+" : "") + ((mod & 4) != 0 ? "Alt+" : "") + ((mod & 1) != 0 ? "Shift+" : "") + text;
    }
    [DllImport("user32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern int GetKeyNameTextW(int code, StringBuilder text, int length);
    [DllImport("user32.dll", ExactSpelling = true)]
    internal static extern uint MapVirtualKeyW(uint code, uint mode);
    internal static XElement Key(int code, int mods, int first = 0, int firstMods = 0) => new("bind",
        new XAttribute("k2", $"0x{code:X}"), new XAttribute("m2", mods), new XAttribute("k1", $"0x{first:X}"),
        new XAttribute("m1", firstMods), new XAttribute("mouse", 0), new XAttribute("editable", 1));
    internal static XElement Button(int index) => new("button", new XAttribute("id", index));
    internal static XElement Hat(int hat, int dir) => new("pov", new XAttribute("hat", hat), new XAttribute("dir", dir));
}

internal sealed class Bindings
{
    private readonly string game;
    private readonly Dictionary<string, XElement> docs = new();
    private readonly Dictionary<string, string?> hashes = new();
    private readonly HashSet<string> changed = new();
    private readonly Stack<(Dictionary<string, XElement> Documents, string[] Changed)> undo = new();
    private readonly Dictionary<string, (string Label, string Group)> actions = new(StringComparer.Ordinal);
    internal readonly List<InputDevice> Devices = [new("keyboard", "Keyboard")];
    internal int Pending => changed.Count;
    internal string? Backup { get; private set; }
    private static string Relative(string id) => $@"config\input\{id}.xml";

    internal Bindings(string root, IEnumerable<InputDevice> attached)
    {
        game = root;
        var directory = GameFiles.PathIn(root, @"config\input");
        Devices.AddRange(attached);
        var axes = GameFiles.PathIn(root, @"config\input\axismapping.xml");
        if (File.Exists(axes))
            foreach (var entry in XElement.Load(axes).Descendants("guid"))
            {
                var id = ((string?)entry.Attribute("value") ?? "").ToUpperInvariant();
                if (Gesture.Number(entry, "index") >= 2 && Regex.IsMatch(id, "^[0-9A-F]{32}$") && !Devices.Any(d => d.Id == id))
                    Devices.Add(new(id, (string?)entry.Attribute("name") ?? "Controller"));
            }
        if (Directory.Exists(directory))
            foreach (var name in Directory.EnumerateFiles(directory, "*.xml").Order())
            {
                var id = Path.GetFileNameWithoutExtension(name).ToUpperInvariant();
                if (Regex.IsMatch(id, "^[0-9A-F]{32}$") && !Devices.Any(d => d.Id == id))
                    Devices.Add(new(id, "Controller"));
            }
        foreach (var function in XElement.Load(GameFiles.PathIn(root, @"config\controls.xml")).Descendants("function"))
        {
            string id = (string)function.Attribute("name")!;
            string label = (string?)function.Attribute("label") ?? id;
            if (label == id) label = Regex.Replace(Regex.Replace(id, @"^(Sim|AF)(?=[A-Z])", ""), @"(?<=[a-z])(?=[A-Z])", " ");
            label = Regex.Replace(label, "^(Ckpit|Ctrls|View|Sim)-", "");
            actions[id] = (label, ControlRow.Classify(id, (string?)function.Attribute("category") ?? ""));
        }
        foreach (var device in Devices)
        {
            string path = GameFiles.PathIn(root, Relative(device.Id));
            hashes[device.Id] = GameFiles.Digest(path);
            if (!File.Exists(path) && device.Keyboard) path = GameFiles.PathIn(root, @"config\keyboard.xml");
            var xml = File.Exists(path) ? XElement.Load(path) :
                new XElement("device", new XAttribute("guid", device.Id), new XAttribute("version", 1));
            if (xml.Name != (device.Keyboard ? "keyboard" : "device")) throw new InvalidDataException($"Unexpected XML in {path}.");
            docs.Add(device.Id, xml);
            foreach (var b in xml.Elements())
                if ((string?)b.Attribute("function") is string id) actions.TryAdd(id, (id, "Other"));
        }
    }

    private IEnumerable<XElement> Active(string device) => docs[device].Elements()
        .Where(x => x.Name == "button" || x.Name == "pov" || (x.Name == "bind" && Gesture.Number(x, "k2") >= 0));
    internal List<XElement> For(string device, string action) => Active(device).Where(b => (string?)b.Attribute("function") == action).ToList();
    internal List<ControlRow> Rows()
    {
        var byAction = Devices.Select(d => Active(d.Id).ToLookup(x => (string?)x.Attribute("function"))).ToList();
        var duplicates = Devices.SelectMany(d => Active(d.Id).Select(b => (Id: (b.Name == "pov" ? "POV" : d.Id) + Gesture.Id(b), Bind: b)))
            .GroupBy(x => x.Id).Where(g => g.Select(v => (string?)v.Bind.Attribute("function")).Distinct().Count() > 1)
            .SelectMany(g => g.Select(v => v.Bind)).ToHashSet();
        return actions.Select(a => new ControlRow(a.Key, a.Value.Label, a.Value.Group,
            byAction.Select(group => string.Join("  /  ", group[a.Key].Select(Gesture.Describe).Distinct())).ToArray(),
            byAction.Any(group => group[a.Key].Any(duplicates.Contains))))
            .OrderBy(r => r.Group == "HOTAS" ? "" : r.Group).ThenBy(r => r.Label).ToList();
    }

    internal XElement? Conflict(string id, XElement binding, XElement? previous)
    {
        var list = binding.Name == "pov" ? docs.Keys.SelectMany(Active) : Active(id);
        return list.FirstOrDefault(x => x != previous && Gesture.Id(x) == Gesture.Id(binding));
    }

    internal HashSet<string> Matches(string id, XElement binding) => Active(id)
        .Where(b => Gesture.Id(b) == Gesture.Id(binding)).Select(b => (string)b.Attribute("function")!).ToHashSet();

    internal void Undo()
    {
        if (!undo.TryPop(out var previous)) return;
        foreach (var (id, doc) in previous.Documents) docs[id] = doc;
        changed.Clear();
        changed.UnionWith(previous.Changed);
    }

    internal void Edit(string device, string action, XElement? old, XElement? replacement, bool reassign)
    {
        if (old != null && old.Parent != docs[device]) throw new InvalidDataException("Refresh this assignment.");
        var matches = old == null ? [] : For(device, action).Where(b => b != old && Gesture.Id(b) == Gesture.Id(old)).ToList();
        void Snapshot() => undo.Push((docs.Where(d => d.Key == device || replacement?.Name == "pov" && d.Key != "keyboard")
            .ToDictionary(d => d.Key, d => new XElement(d.Value)), changed.ToArray()));
        if (replacement != null)
        {
            var conflict = Conflict(device, replacement, old);
            if (conflict != null && !reassign) throw new InvalidDataException("Input already assigned.");
            if (old == null && conflict == null && docs[device].Elements().Count() >= (device == "keyboard" ? 1200 : 512))
                throw new InvalidDataException("The game's binding limit has been reached.");
            Snapshot();
            if (conflict != null)
            {
                while (conflict != null)
                {
                    changed.Add(docs.Single(d => d.Value == conflict.Parent).Key);
                    conflict.Remove();
                    conflict = Conflict(device, replacement, old);
                }
            }
            replacement.SetAttributeValue("function", action);
            replacement.SetAttributeValue("cpbtn", (string?)old?.Attribute("cpbtn") ??
                (string?)For("keyboard", action).FirstOrDefault()?.Attribute("cpbtn") ?? "-1");
            if (device == "keyboard" && old != null)
                foreach (string key in new[] { "mouse", "editable" })
                    if (old.Attribute(key) is XAttribute value) replacement.SetAttributeValue(key, value.Value);
            if (old != null) old.ReplaceWith(replacement);
            else docs[device].Add(replacement);
        }
        else { Snapshot(); old?.Remove(); }
        foreach (var duplicate in matches.Where(b => b.Parent != null)) duplicate.Remove();
        changed.Add(device);
    }

    internal void Save()
    {
        var temp = Directory.CreateTempSubdirectory("FFC-Keys-");
        try
        {
            var edits = new Dictionary<string, (string?, string?)>();
            foreach (var id in changed)
            {
                var file = Path.Combine(temp.FullName, id + ".xml");
                docs[id].Save(file);
                edits.Add(Relative(id), (hashes[id], file));
            }
            Backup = GameFiles.Commit(game, "Bindings", edits);
            foreach (var id in changed) hashes[id] = GameFiles.Digest(GameFiles.PathIn(game, Relative(id)));
            changed.Clear();
            undo.Clear();
        }
        finally { temp.Delete(true); }
    }
}
