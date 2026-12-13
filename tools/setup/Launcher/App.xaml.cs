using System.Windows;

namespace FreeFalcon.Setup;

public partial class App : Application
{
    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);
        if (e.Args is ["--register", var target])
        {
            try { Registration.Register(target); Shutdown(0); }
            catch (Exception) { Shutdown(1); }
            return;
        }
        // Local deployment and repeatable package tests. Only operate on the
        // verified Central installation containing this launcher.
        if (e.Args is ["--profile", "central" or "classic" or "escalation" or "rail"])
        {
            try
            {
                var game = System.IO.Path.TrimEndingDirectorySeparator(AppContext.BaseDirectory);
                Deployment.CheckLocation(game);
                Deployment.CheckFiles(game);
                RuntimeCheck.Validate(game);
                var desired = e.Args[1] switch {
                    "central"=>ModPlan.Central, "escalation"=>ModPlan.Central with {Scenario="Escalation"},
                    "rail"=>ModPlan.Central with {Scenario="RailWar"}, _=>ModPlan.Classic };
                ModManager.Apply(game,desired,null,_=>{},default);
                ModManager.Verify(game);
                Shutdown(ModManager.Current(game).Matches(desired) ? 0 : 1);
            }
            catch (Exception ex) { System.Diagnostics.Trace.WriteLine(ex); Shutdown(1); }
            return;
        }
        if (e.Args is ["--cockpit", "off" or "on" or "hd"])
        {
            try
            {
                var game = System.IO.Path.TrimEndingDirectorySeparator(AppContext.BaseDirectory);
                Deployment.CheckLocation(game);
                Deployment.CheckFiles(game);
                RuntimeCheck.Validate(game);
                var desired = e.Args[1] == "off" ? new CockpitOptions() : new(true, true, e.Args[1] == "hd");
                ModLibrary.RequireExclusive(game);
                CockpitPack.Change(game, CockpitPack.Read(game), desired, _ => { }, default);
                Shutdown(CockpitPack.Read(game) == desired ? 0 : 1);
            }
            catch (Exception ex) { System.Diagnostics.Trace.WriteLine(ex); Shutdown(1); }
            return;
        }
        new MainWindow().Show();
    }
}
