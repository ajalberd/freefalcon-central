using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Controls;
using Microsoft.Win32;

namespace FreeFalcon.Setup;

public partial class ModsWindow : Window
{
    private readonly string game;
    private readonly string[] keys=ModPlan.Scenarios.Keys.ToArray();
    private ModPlan baseline;
    private bool syncing;
    private string? source;
    private CancellationTokenSource? job;

    internal ModsWindow(MainWindow owner,string root,string? media=null,bool offerMusic=false)
    {
        Owner=owner;
        Resources=owner.Resources;
        game=root;
        baseline=ModManager.Current(game);
        syncing=true;
        InitializeComponent();
        Height=Math.Min(Height,SystemParameters.WorkArea.Height);
        Width=Math.Min(Width,SystemParameters.WorkArea.Width);
        foreach (var name in ModPlan.Scenarios.Values) Campaign.Items.Add(name);
        var parent=media??AddonsWindow.LastFolder;
        if (!string.IsNullOrEmpty(parent)) source=Path.Combine(parent,"Music");
        MusicPath.Text=source??"Optional OGG tracks";
        LoadPlan(offerMusic ? baseline with { Music=true } : baseline);
        Closing+=(_,e)=>{ if(job!=null){ e.Cancel=true; job.Cancel(); } };
    }

    private ModPlan Selection => new(keys[Campaign.SelectedIndex],
        new(Detail.SelectedIndex>0, Detail.SelectedIndex is 2 or 4, Detail.SelectedIndex is 3 or 4),
        Music.IsChecked==true, Order.Items.Cast<string>().ToArray());

    private void LoadPlan(ModPlan plan)
    {
        syncing=true;
        Active.Text=$"Active   /   {baseline.Profile}    ·    {ModPlan.Scenarios[baseline.Scenario]}";
        Profile.SelectedIndex=plan.Profile switch {"Central Edition"=>0,"Classic FF6"=>1,"Korea Escalation"=>2,"Korea Rail War"=>3,_=>4};
        Campaign.SelectedIndex=Array.IndexOf(keys,plan.Scenario);
        Detail.SelectedIndex=plan.Cockpit.Enabled ? 1+(plan.Cockpit.Geometry?1:0)+(plan.Cockpit.HD?2:0) : 0;
        Music.IsChecked=plan.Music;
        Library.Items.Clear();
        Order.Items.Clear();
        foreach (var name in plan.Mods) Order.Items.Add(name);
        foreach (var name in ModLibrary.Discover(game).Except(plan.Mods,StringComparer.OrdinalIgnoreCase)) Library.Items.Add(name);
        syncing=false;
        RefreshPlan();
    }

    private void RefreshPlan()
    {
        var p=Selection;
        Summary.Text=p.Scenario switch {
            "Classic"=>"Original campaign files and rules. Keeps the Central launcher and desktop compatibility.",
            "Campaign"=>"Central campaign interface, simulation and logistics fixes with the original campaign templates.",
            "Escalation"=>"Longer Korea campaign with China and Russia. Includes Central campaign improvements.",
            "RailStart"=>"Original Korea opening with the railway network and Central campaign improvements.",
            "RailWar"=>"Escalation with 22 railway routes, trains and 71 bridge objectives.",
            _=>"China War with Korea railways, the Central campaign UI and simulation fixes. Select Korea and start the first campaign."
        };
        Apply.IsEnabled=!p.Matches(baseline) && job==null;
        Status.Text=p.Scenario!=baseline.Scenario ? "Campaign saves will switch with this profile. Your previous saves remain available when you switch back." :
            Apply.IsEnabled ? "Changes take effect when you apply this profile." : "Current settings are active.";
    }

    private void PresetChanged(object sender,SelectionChangedEventArgs e)
    {
        if (syncing) return;
        if (Profile.SelectedIndex==4)
        {
            try
            {
                if (ModManager.LastCustom(game) is ModPlan custom) LoadPlan(custom);
                else RefreshPlan();
            }
            catch(Exception ex) { Status.Text=ex.Message; }
            return;
        }
        var plan=Profile.SelectedIndex switch {
            1=>ModPlan.Classic, 2=>ModPlan.Central with {Scenario="Escalation"},
            3=>ModPlan.Central with {Scenario="RailWar"}, _=>ModPlan.Central };
        if (Profile.SelectedIndex!=1) plan=plan with {Music=Music.IsChecked==true};
        LoadPlan(plan);
    }

    private void OptionChanged(object sender,RoutedEventArgs e)
    {
        if(syncing) return;
        syncing=true;
        Profile.SelectedIndex=4;
        syncing=false;
        RefreshPlan();
    }

    private void Transfer(ListBox sourceList,ListBox destination)
    {
        if (sourceList.SelectedItem is not string name) return;
        sourceList.Items.Remove(name);
        destination.Items.Add(name);
        destination.SelectedItem=name;
        OptionChanged(this,new());
    }
    private void Enable(object sender,RoutedEventArgs e)=>Transfer(Library,Order);
    private void Disable(object sender,RoutedEventArgs e)=>Transfer(Order,Library);
    private void Move(int delta)
    {
        int pos=Order.SelectedIndex;
        if(pos<0 || pos+delta<0 || pos+delta>=Order.Items.Count) return;
        var name=Order.SelectedItem;
        Order.Items.RemoveAt(pos);
        Order.Items.Insert(pos+delta,name);
        Order.SelectedIndex=pos+delta;
        OptionChanged(this,new());
    }
    private void Up(object sender,RoutedEventArgs e)=>Move(-1);
    private void Down(object sender,RoutedEventArgs e)=>Move(1);
    private void ChooseMusic(object sender,RoutedEventArgs e)
    {
        var dialog=new OpenFolderDialog {Title="Select the Music folder containing OGG files"};
        if(dialog.ShowDialog(this)!=true) return;
        source=MusicPath.Text=dialog.FolderName;
        Music.IsChecked=true;
    }
    private void OpenFolder(object sender,RoutedEventArgs e)
    {
        try
        {
            string mods=Directory.CreateDirectory(GameFiles.PathIn(game,"MODS")).FullName;
            Process.Start(new ProcessStartInfo(mods){UseShellExecute=true});
        }
        catch(Exception ex){Status.Text=ex.Message;}
    }
    private async Task Run(Func<CancellationToken,Task<string>> action)
    {
        if(job!=null) return;
        using var cancel=new CancellationTokenSource();
        job=cancel;
        Body.IsEnabled=Apply.IsEnabled=false;
        Cancel.Content="Cancel";
        try { Status.Text=await action(cancel.Token); }
        catch(Exception ex){Status.Text=cancel.IsCancellationRequested?"Cancelled.":ex.GetBaseException().Message;}
        finally
        {
            job=null;
            Body.IsEnabled=true;
            Cancel.Content="Close";
            Apply.IsEnabled=!Selection.Matches(baseline);
        }
    }
    private Task Import(string[] paths)=>Run(async token=>
    {
        foreach(var path in paths)
        {
            Status.Text="Importing "+Path.GetFileName(path);
            string name=await Task.Run(()=>ModLibrary.Import(game,path,token));
            Library.Items.Add(name);
            Library.SelectedItem=name;
        }
        return "Imported. Select Enable to add the package to the load order.";
    });
    private async void Imported(object sender,DragEventArgs e)
    {
        e.Handled=true;
        if(e.Data.GetData(DataFormats.FileDrop) is string[] paths) await Import(paths);
    }
    private async void ImportZip(object sender,RoutedEventArgs e)
    {
        var dialog=new OpenFileDialog {Filter="ZIP packages|*.zip",Multiselect=true};
        if(dialog.ShowDialog(this)==true) await Import(dialog.FileNames);
    }
    private async void ImportFolder(object sender,RoutedEventArgs e)
    {
        var dialog=new OpenFolderDialog {Title="Select a mod folder containing game-relative data"};
        if(dialog.ShowDialog(this)==true) await Import([dialog.FolderName]);
    }
    private async void ApplyClick(object sender,RoutedEventArgs e)
    {
        await Run(async token=>
        {
            var plan=Selection;
            var conflicts=await Task.Run(()=>ModManager.Conflicts(game,plan));
            if (conflicts.Length>0 && MessageBox.Show(this,string.Join("\n",conflicts.Take(10))+
                $"\n\nApply this load order with {conflicts.Length} overlapping files?",
                "Review overrides",MessageBoxButton.YesNo,MessageBoxImage.Warning,MessageBoxResult.No)!=MessageBoxResult.Yes)
                return "Choose a different load order or disable a package.";
            IProgress<string> report=new Progress<string>(s=>{if(job!=null) Status.Text=s;});
            await Task.Run(()=>
            {
                Deployment.CheckLocation(game);
                ModManager.Apply(game,plan,source,report.Report,token,baseline,conflicts);
                ModManager.Verify(game);
            });
            baseline=ModManager.Current(game);
            LoadPlan(baseline);
            return "Profile applied. Your game is ready.";
        });
    }
    private void CloseClick(object sender,RoutedEventArgs e)
    {
        if(job!=null) job.Cancel();
        else Close();
    }
}
