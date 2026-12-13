using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Net;
using System.Net.Sockets;
using System.Net.Http;
using System.Text.Json;
using System.Windows;

namespace FreeFalcon.Setup;

internal record LaunchPreferences(int Renderer=0,int Scale=0,bool Fit=true,bool Smooth=false)
{
    internal const string PathName=@"config\mods\ZZ-CentralDisplay.cfg";
    private const string Prefix="// Central display ";
    internal static LaunchPreferences Read(string game)
    {
        var path=GameFiles.PathIn(game,PathName);
        if(!File.Exists(path)) return new();
        var line=File.ReadLines(path).FirstOrDefault();
        if(line==null || !line.StartsWith(Prefix)) throw new IOException("Unexpected contents of "+PathName);
        var p=JsonSerializer.Deserialize<LaunchPreferences>(line[Prefix.Length..]);
        if(p==null || p.Renderer is <0 or >2 || p.Scale is <0 or >5) throw new InvalidDataException("Invalid display options.");
        return p;
    }
    internal void Configure(ProcessStartInfo start)
    {
        if(Renderer!=0) { start.ArgumentList.Add("-renderer"); start.ArgumentList.Add(Renderer==1?"dx12":"vulkan"); }
        if(Scale!=0) { start.ArgumentList.Add("-uiscale"); start.ArgumentList.Add(new[]{"","1","1.25","1.5","1.75","2"}[Scale]); }
    }
    internal void Write(string game,string? expected)
    {
        ModLibrary.RequireExclusive(game);
        using var batch=new ModBatch();
        string file=batch.Temp();
        File.WriteAllLines(file,[Prefix+JsonSerializer.Serialize(this),
            $"set g_bSimFitWindow {(Fit?1:0)}",$"set g_bWeatherSmoothFix {(Smooth?1:0)}"]);
        batch.Set(PathName,expected,file);
        batch.Commit(game);
    }
}

internal sealed class CampaignTools : IDisposable
{
    private readonly Dictionary<bool,(Process Process,string Url)> running=[];
    // The upstream Lab copies DLLs beside campsim.exe into each isolated run.
    // Its ZIP relies on the matching campaign-overhaul release for these files.
    internal static readonly Dictionary<string,string> LabLibraries=new()
    {
        ["OpenAL32.dll"]="3963B06E319180700BE0BCC0D027336664BB3A4975876B4A5442F10746FAB5B4",
        ["openxr_loader.dll"]="0C262C9384BE6BC82634E03A324E2344CDFF41A4140FA8935891666184E8C596",
        ["nvtt30205.dll"]="7C01D13BD5AD97004958F1793EF8FABE1EAD0127F29D32944FF887D17A9498C6"
    };
    private bool disposed;
    internal async Task<string> Start(string game,bool lab)
    {
        if (running.TryGetValue(lab,out var active) && !active.Process.HasExited) return active.Url;
        var root=GameFiles.PathIn(game,@"Utilities\Central-0.9");
        var editor=Path.Combine(root,"campaign-editor");
        var simulation=Path.Combine(root,"campsim");
        void Install(string name,string dest)
        {
            using var zip=new ZipArchive(typeof(CampaignTools).Assembly.GetManifestResourceStream(name)
                ?? throw new IOException("Use the full cockpit and campaign release."));
            foreach(var entry in zip.Entries)
            {
                if (entry.Name.Length==0) continue;
                var file=GameFiles.PathIn(game,Path.GetRelativePath(game,Path.Combine(dest,entry.FullName)));
                Directory.CreateDirectory(Path.GetDirectoryName(file)!);
                entry.ExtractToFile(file,true);
            }
        }
        await Task.Run(()=>
        {
            if (!running.TryGetValue(false,out var editorRun) || editorRun.Process.HasExited) Install("EditorZip",editor);
            if (lab)
            {
                Install("LabZip",simulation);
                foreach (var (name,hash) in LabLibraries)
                {
                    var src=GameFiles.PathIn(game,name);
                    Deployment.CheckHash(src,hash);
                    var dst=GameFiles.PathIn(simulation,name);
                    File.Copy(src,dst,true);
                    Deployment.CheckHash(dst,hash);
                }
            }
        });
        ObjectDisposedException.ThrowIf(disposed,this);
        int port;
        using(var listener=new TcpListener(IPAddress.Loopback,0))
        {
            listener.Start();
            port=((IPEndPoint)listener.LocalEndpoint).Port;
        }
        string url=$"http://127.0.0.1:{port}/";
        var info=new ProcessStartInfo("python.exe")
        {
            WorkingDirectory=lab ? simulation : editor,CreateNoWindow=true,UseShellExecute=false,RedirectStandardError=true
        };
        info.ArgumentList.Add("-B");
        if(lab)
        {
            info.Environment["CAMPSIM_EXE_DIR"]=simulation;
            info.ArgumentList.Add("-c");
            info.ArgumentList.Add("import sys,runpy,run_batch; run_batch.GAME=sys.argv.pop(1); runpy.run_path('serve.py',run_name='__main__')");
            info.ArgumentList.Add(game);
        }
        else
        {
            foreach (string s in new[]{"server.py","--no-browser","--gamedir",game,"--port"}) info.ArgumentList.Add(s);
        }
        info.ArgumentList.Add(port.ToString());
        using var client=new HttpClient(new HttpClientHandler {UseProxy=false}) {Timeout=TimeSpan.FromSeconds(2)};
        var process=Process.Start(info) ?? throw new IOException("Install Python 3 to use the campaign tools.");
        var errors=process.StandardError.ReadToEndAsync();
        running[lab]=(process,url);
        for (int i=0;i<60;i++)
        {
            if(process.HasExited) throw new IOException("Python tool could not start. "+await errors);
            try
            {
                using var response=await client.GetAsync(url);
                if(response.IsSuccessStatusCode) return url;
            }
            catch(Exception e) when (e is HttpRequestException or TaskCanceledException) {}
            await Task.Delay(120);
        }
        if(!process.HasExited) process.Kill(true);
        throw new IOException("Campaign tool did not respond.");
    }
    public void Dispose()
    {
        disposed=true;
        foreach(var (p,_) in running.Values)
        {
            try { if(!p.HasExited) { p.Kill(true); p.WaitForExit(2500); } }
            catch(InvalidOperationException) {}
            p.Dispose();
        }
    }
}

public partial class ToolsWindow : Window
{
    private readonly string game;
    private readonly CampaignTools programs=new();
    private readonly string? configHash;
    private readonly string external;
    internal ToolsWindow(MainWindow owner,string path,bool utilities)
    {
        game=path;Owner=owner;Resources=owner.Resources;
        InitializeComponent();
        Heading.Text=utilities?"Utilities":"Settings";
        SettingsPanel.Visibility=Save.Visibility=utilities?Visibility.Collapsed:Visibility.Visible;
        ToolsPanel.Visibility=utilities?Visibility.Visible:Visibility.Collapsed;
        external=GameFiles.PathIn(game,"JSGME.exe");
        if(utilities)
        {
            Lab.IsEnabled=Editor.IsEnabled=ModManager.Available;
            External.IsEnabled=File.Exists(external) && ModManager.Current(game).Matches(ModPlan.Classic);
            Hint.Text=!File.Exists(external) ? "No JSGME.exe in the game folder. Central supports data mod folders and ZIPs directly." :
                "Switch to Classic FF6 and disable all managed packages before opening JSGME. Close it and deactivate its packages before switching back.";
        }
        else
        {
            configHash=GameFiles.Digest(GameFiles.PathIn(game,LaunchPreferences.PathName));
            var options=LaunchPreferences.Read(game);
            Backend.SelectedIndex=options.Renderer; Scale.SelectedIndex=options.Scale;
            Fit.IsChecked=options.Fit;Smooth.IsChecked=options.Smooth;
        }
        Closed+=(_,_)=>programs.Dispose();
    }
    private void SaveClick(object sender,RoutedEventArgs e)
    {
        try
        {
            new LaunchPreferences(Backend.SelectedIndex,Scale.SelectedIndex,Fit.IsChecked==true,Smooth.IsChecked==true).Write(game,configHash);
            Close();
        }
        catch(Exception ex){Status.Text=ex.Message;}
    }
    private async Task OpenTool(bool lab)
    {
        try
        {
            Status.Text="Preparing local tool…";
            ToolsPanel.IsEnabled=false;
            var url=await programs.Start(game,lab);
            if(!IsLoaded) return;
            Process.Start(new ProcessStartInfo(url){UseShellExecute=true});
            Status.Text="Running at "+url;
        }
        catch(Exception ex){Status.Text=ex.GetBaseException().Message;}
        finally{ToolsPanel.IsEnabled=true;}
    }
    private async void EditorClick(object sender,RoutedEventArgs e)=>await OpenTool(false);
    private async void LabClick(object sender,RoutedEventArgs e)=>await OpenTool(true);
    private void Backups(object sender,RoutedEventArgs e)
    {
        try {Process.Start(new ProcessStartInfo(Directory.CreateDirectory(GameFiles.PathIn(game,"Central Backups")).FullName){UseShellExecute=true});}
        catch(Exception ex){Status.Text=ex.Message;}
    }
    private void JsgmeClick(object sender,RoutedEventArgs e)
    {
        try
        {
            GameFiles.RequireClosed();
            if(!ModManager.Current(game).Matches(ModPlan.Classic)) throw new IOException("Switch to Classic FF6 first.");
            Process.Start(new ProcessStartInfo(external){UseShellExecute=false,WorkingDirectory=game});
            Close();
        }
        catch(Exception ex){Status.Text=ex.Message;}
    }
}
