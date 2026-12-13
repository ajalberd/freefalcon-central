# FreeFalcon Central 0.9.1 for Windows x64

**[Download FreeFalcon-Central-Setup.exe](https://github.com/ajalberd/freefalcon-central/releases/download/v0.9.1/FreeFalcon-Central-Setup.exe)** and run it as a regular user. This is the only GitHub download you need for an online install. If you already downloaded the Windows ZIP, it contains the same EXE.

## New in 0.9.1

- **Automatic update check:** The launcher checks GitHub in the background at startup and displays a dismissible banner when a newer stable launcher release is available. Offline use and **Play** remain uninterrupted.
- **Desktop shortcut:** Fresh setup offers a **Create desktop shortcut** option (checked by default), and existing installs detect whether a shortcut already points to the game folder and offer **Create desktop shortcut** or **Update desktop shortcut**.

Select your original `Source.FF5` or `FF6d.7z` and an empty game directory. If you select `FreeFalcon6.0_Installer.exe`, keep `Source.FF5` beside it. Select **Run checks**, then **Install**. Setup downloads and verifies the base patch, applies Central Edition and installs the launcher. Approve registration of Falcon 4.1. Future launches use **FreeFalcon Central.exe** in the game folder.

For offline setup, place [FFViper-campaign-overhaul-patch.zip](https://github.com/ajalberd/freefalcon-central/releases/download/campaign-overhaul-1/FFViper-campaign-overhaul-patch.zip) beside the setup EXE without extracting it.

For an existing Central installation, close the game and old launcher. Start the new setup program and open **Mods**. Select **Central Edition** and **Apply profile** to install this launcher with the new profile. If your existing enhanced engine is from a different native build, first disable that cockpit with its matching launcher. Keep the Central Backups folder.

## Choose a campaign

Fresh installations start with Central Edition. Select Korea in the game and start the first campaign to play China War. The profile replaces the first campaign template. Existing theater choices and labels can remain visible.

| Profile | Included |
| --- | --- |
| Central Edition | Korea China War, Korea railways, campaign improvements and enhanced cockpit with geometry and 4K panels |
| Classic FF6 | Original campaign and cockpit on the supported Central base patch. Retains the launcher, desktop settings and installed theaters |
| Korea Escalation | Escalation campaign, campaign improvements and enhanced cockpit |
| Korea Rail War | Escalation plus railways, campaign improvements and enhanced cockpit |
| Custom | Choose the campaign and cockpit separately, add music and order imported mods. The launcher remembers the last applied custom selection |

Custom also offers original campaigns with Central improvements or with the Korea railways. Railways add 22 rail routes, train classes and 71 bridge objectives to compatible Korean templates. They do not add rail networks to other theaters.

Close the game before switching. The launcher keeps named .cam saves from campaign\SAVE and campaign\Korea2012 separately for each campaign choice under Central Backups\Profiles\saves. Switch back to recover that campaign's saves. Start a new campaign when changing campaign data. Imported mods within the same campaign choice share that save set. Keep a separate backup of important saves. Changes to managed files can block switching until the files are restored.

## Mods and utilities

Use **Mods** to import a trusted ZIP or folder with game-relative paths such as art or terrdata. You can also place unpacked folders in MODS. Enable, order, then apply. The last entry wins after confirmation of overlapping imported files. Active bundled files are protected. The importer supports data files only. It rejects executables, links, unsafe paths and unsupported layouts. Use the dedicated music picker for OGG files. The **Theaters** page manages optional theater packages.

If you supply JSGME.exe in the game folder, use **Classic FF6** before opening it from **Utilities**. Disable its packages and close JSGME before applying Central profiles. The managers keep separate records.

Campaign Editor and Campaign Lab require python.exe (Python 3) on PATH. They extract under Utilities\Central-0.9 and open in your browser on localhost. Keep the Utilities window open during use. Closing it stops the local tools and their running jobs. Work on copies when editing managed campaign data.

**Settings** controls desktop fit, menu scale, renderer and weather smoothing. **Controls** opens the device and binding editor.

## Distribution

Use the complete launcher for installation. The separate Core, Engine, Campaigns and Utilities archives are build components. Campaigns contains verified deltas and must never be extracted over the game. The manifest lists SHA-256 hashes and dependencies for local verification. This version does not fetch individual component updates.

See LICENSE.md, DirectXTex.LICENSE.txt and COCKPIT.md for licensing and cockpit information. Korea railway data © [OpenStreetMap contributors](https://www.openstreetmap.org/copyright), licensed under [ODbL 1.0](https://opendatacommons.org/licenses/odbl/1-0/).
