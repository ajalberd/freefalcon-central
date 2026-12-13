# FreeFalcon — FFViper

FreeFalcon is an open-source flight simulator in the Falcon 4.0 family. Fly solo or
with friends, follow a dynamic campaign, or explore the theater in the Campaign Editor.

![Korea in the Campaign Editor with railway lines across both Koreas and into China and Russia](media/campaign-editor-rail.jpg)

*The Campaign Editor shows Korea's opening campaign with the railway layer enabled.*

## Quick Start

**[Download FreeFalcon-Central-Setup.exe](https://github.com/ajalberd/freefalcon-central/releases/download/v0.9.1/FreeFalcon-Central-Setup.exe)** · Windows x64 · [v0.9.1 release notes and checksums](https://github.com/ajalberd/freefalcon-central/releases/tag/v0.9.1)

**For an online install, the EXE is the only GitHub download you need.** Skip all
the ZIPs. Have your original FreeFalcon 6 media ready and allow **10 GiB** of free
space on a local drive. If you already use **FreeFalcon Central.exe**, follow the
[Central upgrade guide](tools/setup/RELEASE.md) before replacing any files.

### Install Central from original FF6d media

1. Run **FreeFalcon-Central-Setup.exe** and select `Source.FF5` or `FF6d.7z`. You can also
   select `FreeFalcon6.0_Installer.exe` if `Source.FF5` is beside it. Central reads
   the original media without running the old installer.
2. Choose a new or empty folder such as `C:\Games\FreeFalcon6`. Select **Run checks**,
   then **Install**. Setup downloads and verifies the base patch, applies the Central
   Edition profile and installs the launcher in your game folder.
3. Approve the Windows prompt to register **Falcon 4.1**. Your Falcon 4.0 registry
   entry stays intact. If you cancel, open **FreeFalcon Central.exe** in the game
   folder and select **Finish setup**.
4. Select **Play**, choose **Korea** and start the **first campaign** for China War.
   Use the desktop shortcut or **FreeFalcon Central.exe** in the game folder for subsequent launches.
   The launcher checks GitHub in the background for newer releases without blocking offline play.

**Offline install only** · Download the
[base patch ZIP](https://github.com/ajalberd/freefalcon-central/releases/download/campaign-overhaul-1/FFViper-campaign-overhaul-patch.zip)
in advance and place it beside the setup EXE without extracting it.

### Patch an existing FreeFalcon 6 installation without Central

Use this option for a working standalone FF6 installation. For Central profiles
and the enhanced cockpit, use the fresh installation instructions above.

1. Close the game and back up your FreeFalcon folder, including your saves.
2. Open the [Windows patch release](https://github.com/ajalberd/freefalcon-central/releases/tag/campaign-overhaul-1)
   and download **FFViper-campaign-overhaul-patch.zip** under **Assets**.
3. Extract **FFViper-campaign-overhaul-patch.zip** to a temporary folder. Follow **INSTALL** in `README-PATCH.txt`
   to copy `FFViper.exe` and the `art` folder into your game directory. Copy only
   the listed DLLs that are missing from your installation.
4. Start `FFViper.exe` from the game directory.

### Make Central Edition your own

The default profile includes **Korea China War**, railways, campaign fixes and the
[enhanced 3D cockpit](tools/setup/COCKPIT.md) with animated controls and 4K panels.

| I want to… | Open in the launcher |
| --- | --- |
| Map my keyboard, stick and throttle | **Controls** |
| Switch to Classic FF6, Korea Escalation or Korea Rail War | **Mods** → choose a profile → **Apply profile** |
| Change cockpit detail, use replacement music or import a data mod | **Mods** |
| Install or manage optional theaters | **Theaters** |
| Adjust desktop fit, menu scale or renderer | **Settings** |
| Open the Campaign Editor or Campaign Lab | **Utilities** (requires Python 3) |

Close the game before switching profiles. Central keeps named Korea and Korea 2012
campaign saves separate for each campaign choice. Switch back to see your earlier
saves and keep the `Central Backups` folder in place.

[Setup guide](tools/setup/README.md) · [Profiles and upgrades](tools/setup/RELEASE.md) · [Changelog](CHANGELOG.md)

## Highlights

### A modern renderer — Direct3D 12 and Vulkan, 64-bit
The fixed-function Direct3D 7 engine is gone. FFViper renders through **native Direct3D 12 and
Vulkan** behind one backend-neutral interface, from **one set of HLSL shaders** compiled to DXIL and
SPIR-V and baked into the executable, as a **64-bit** binary.
- **GPU terrain** with mesh shaders: a clipmap streamed and culled on the GPU, one dispatch for the
  ground, seamless LOD connectors.
- **Reversed-Z depth**, bindless textures, MSAA and anisotropic filtering on both backends.
- **HDR scene with Gran Turismo 7 tone mapping**, a sun that follows the time of day, MFD glare,
  cockpit shadows fitted to the pilot's eye.
- **Sensor video**: TGP, Maverick and LANTIRN render a real 3D scene into the MFDs; **NVG** greens
  the whole world with tube gain, grain and vignette.

See [RENDER-LIGHTING.md](doc/rendering/RENDER-LIGHTING.md), [OBJECT-RENDERING.md](doc/rendering/OBJECT-RENDERING.md),
[WEATHER-FRONTS.md](doc/rendering/WEATHER-FRONTS.md).

### VR through OpenXR
The goal the render work was for. Full **6DoF stereo** on D3D12 and Vulkan, **single-pass** (view
instancing / multiview), **quad views and foveated rendering** where the headset offers them.
- A cockpit made for the headset: a collimated HUD at infinity, render-to-texture displays, a
  **3D kneeboard** on the thigh with the route map and briefing pages.
- Menus, comms and AWACS panels on XR layers with a pointer; touch controllers with hand tracking;
  screenshots taken from the eye.

### Cockpit, systems and controls
- **A clickable 3D cockpit** that is data-driven, with a working **ramp start** (an animated JFS with
  its own start and loop audio), **nosewheel steering**, differential brakes and indicator lamps that
  read their own systems. Engine, canopy and switch sounds per aircraft. See
  [COCKPIT-OVERHAUL.md](doc/cockpit-ui/COCKPIT-OVERHAUL.md).
- **A new controls system**: a DCS-style function x device table, XML bindings keyed to device
  GUIDs so they survive replugging, and **per-pilot profiles** — controls and a readable logbook.
- Menus that fill any window size at any DPI ([UI-OVERHAUL.md](doc/cockpit-ui/UI-OVERHAUL.md)).

### A campaign that fights a war

![The campaign screen at ultrawide resolution: the squadron's frag order, a strike package routed
from Osan to Kojo Highway Strip, both armies along the front, and the news feed](media/campaign-ui-ultrawide.webp)

![The same campaign map zoomed in near the DMZ: terrain-coloured ground, roads, rivers and lakes,
and unit icons on both sides of the front](media/campaign-ui-ultrawide-zoom.webp)

*The campaign screen at ultrawide: menus fill any window, and the map is coloured from the terrain
itself. Zoomed in on the DMZ, it shows the ground, the roads and both armies' units.*

The dynamic campaign looked alive but its ground war was stuck. Measured with a headless simulator
(below), the root causes were bugs, not balance — and they are fixed:
- **Ground units could not move south or west.** `SimToGrid` rounded where it should floor. One-line
  fix; the front moves now.
- **Supply stopped on day one.** Squadrons' out-of-table stores made the team's summed need negative,
  which skipped all battalion resupply from hour 12; and ground and air now draw separate shares.
- **Routes gave up.** Paths cap at 96 steps and a longer one's partial route was thrown away; units now
  follow it.
- **Fronts froze short of Pyongyang.** Capture orders only targeted secondary objectives within three
  links of the front; with `GtmCaptureFront`, Blue reaches Pyongyang in 8 of 8 runs instead of 2.
- **Reserves drove backwards**, DPRK never counter-attacked, alert flights never scrambled — each
  traced and switchable.

Central Edition enables the campaign fixes by default. With the standalone patch, check
the [release notes](https://github.com/ajalberd/freefalcon-central/releases/tag/campaign-overhaul-1)
for the settings in `FFViper.cfg`. Campaign features include package planning from a
right-click, logistics overlays (power, supply, production, damage, depots/army bases, active battles & pushes), a FLOT line, supply interdiction
and damage-aware routing, naval fleet tactics and coastal logistics convoys, upgraded ATO target/TOT/preview/join, clickable news feed, campaign hotkeys, and campaign music that follows the war.
See [SUPPLY-DESIGN.md](doc/campaign/SUPPLY-DESIGN.md) and [GROUND-MOVEMENT-COMPLETE-FOR-BMS.md](doc/campaign/GROUND-MOVEMENT-COMPLETE-FOR-BMS.md).

### Campaign Lab and campsim
`campsim` runs the **real campaign AI headless** — days of war in seconds, many seeds in parallel —
with knobs for every switch and a timeline of every unit, objective and supply flow. The **Campaign
Lab** (`tools/campsim/serve.py`) starts runs, overlays their charts and replays them on a map. Every
campaign change above was measured in it before it shipped.

In Central Edition, open **Utilities → Campaign Lab** and keep the Utilities
window open while it runs. For the standalone tools, download **FreeFalcon-campsim.zip**
from the [campaign tools release](https://github.com/ajalberd/freefalcon-central/releases/tag/campaign-overhaul-1).
See the [campsim guide](tools/campsim/README.md) for setup, batch runs and replay options.

<details>
<summary>Build and run campsim from source on Windows</summary>

- **Build from source:** Build the `campsim` target in `FreeFalcon.sln` (Release x64):
  ```powershell
  MSBuild.exe FreeFalcon.sln /t:campsim /p:Configuration=Release /p:Platform=x64 /m
  ```
  The binary builds to `src\Falcon4___x64_Release\Tools\campsim\campsim.exe`. All helper scripts, the web UI, and the replay viewer live in [`tools/campsim/`](tools/campsim/).

**How to run & use it** (requires Python 3.8+ and a FreeFalcon 6 install, default `C:\FreeFalcon6`):
1. **Campaign Lab (browser GUI & map replay):**
   ```powershell
   cd tools\campsim
   python serve.py
   ```
   Open `http://localhost:8770/` to launch runs, overlay force/supply/objective charts across seeds, replay any war on an interactive map (`viewer.html`), or export animated WebP/GIF/WebM replays.
2. **Parallel multi-seed batch runs (CLI):**
   ```powershell
   cd tools\campsim
   python run_batch.py --days 10 --seeds 1 2 3 4 --jobs 4
   python run_batch.py --days 10 --seeds 1 2 3 4 --tag no-factories --set usecfg=1 --set blow=factory:6:hold
   ```
3. **Other theaters (Israel, Taiwan, Korea 2012, etc.):**
   ```powershell
   python run_batch.py --theater list
   python run_batch.py --theater israel_classic --save save1 --days 10 --set usecfg=1
   ```
4. **Direct `campsim.exe` invocation:**
   ```powershell
   campsim.exe C:\FreeFalcon6 save0 10 1 runs\myrun.jsonl 60 usecfg=1
   ```
   Arguments: `<game_dir> <save> <days> <seed> [timeline.jsonl] [frame_minutes] [knob=value ...]`.

</details>

### Korea Escalation
A JSGME campaign mod in which **China and Russia actually join the war**: staged forward, cloned to
full strength, a Russian Pacific Fleet off Wonsan, DPRK bombers, Blue air cut to Falcon 4.0 numbers,
and a war that ends only with Pyongyang *and* Wonsan. See
[tools/campsim/KOREA-ESCALATION.md](tools/campsim/KOREA-ESCALATION.md).

### Railways — Korea Rail War
Central Edition includes **22 routes** from [OpenStreetMap contributors](https://www.openstreetmap.org/copyright).
They appear on the campaign map and in 3D. The network connects both Koreas with
China and Russia. Choose **Korea Rail War** in **Mods** to play Escalation with railways.

- **Supply trains** are real units: they run a timetable from a supply hub to the railhead, deliver
  from the national pools, and can be spotted, bombed and killed.
- **Troop trains**: any battalion with a long march takes the train when that beats the road
  (a median 164 km trip: 8 h by rail against 24 h on foot). Riders stay on the map and in the sky's
  sights; ground contact makes them get off.
- **Rail mobilisation**: when China and Russia join, their armies ride from Manchuria to railheads
  behind the front — over the Yalu bridge at Sinuiju, or Ji'an–Manpo.
- **71 rail-bridge objectives** on the long river crossings: drop one and the line is cut, trains
  stop short and troops get off and march. Repair reopens it.

See [RAIL.md](doc/campaign/RAIL.md).

### The campaign editor

Open **Utilities → Campaign Editor** in Central Edition, or download
**FreeFalcon-campaign-editor.zip** from the
[campaign tools release](https://github.com/ajalberd/freefalcon-central/releases/tag/campaign-overhaul-1).
For the standalone editor, extract the ZIP, run `Campaign Editor.bat` with Python 3
installed and select your game folder. Work on copies of your campaigns.

`tools/campaign-editor` is an **external, browser-based editor** for theaters and campaigns (a
dependency-free Python server): units, objectives, squadrons, victory conditions, weather, the class
tables, cloning a theater into an era variant — every file format transcribed from the engine and
checked byte-for-byte against the shipped data. It also builds the OSM railways,
flattens uneven airstrips in the terrain and moves objectives. See [CAMPAIGN-EDITOR.md](doc/campaign/CAMPAIGN-EDITOR.md).

### Also
- **Native Linux build** — CMake + clang, an SDL3 and OpenAL platform layer, Vulkan and OpenXR; no Wine.
- **Stability**: the long-standing campaign heap corruption, 3D enter/exit leaks and hangs, a
  render-vs-sim use-after-free, a hang watchdog that writes a dump.
- **A WiX patch installer** for an existing FreeFalcon 6 install.

## Build Instructions

For the Windows launcher and its bundled components, follow the
[Central Edition build guide](tools/setup/README.md#central-edition-090).
The instructions below cover the game solution.

The game solution targets Visual Studio 2026 with C++, the Windows SDK and
DirectX. Restore the Khronos OpenXR headers and loader through NuGet.

To load the Installer project, you'll need the latest version of the WiX
Toolset, which can be found [here](http://wixtoolset.org/). Without this, you
will get an error when loading the solution, but you will still be able to
build the FreeFalcon source code- you just won't be able to package it into
an installer.

To set up the source code to run in Debug mode, you'll need an install of
FreeFalcon on your computer. To tell Visual Studio where this installation is,
right click on the FFViper project and select Properties from the dropdown.
Under Configuration Options in the window that pops up, select Debugging and
edit the Working Directory to the root of your FreeFalcon install.

To compile the code, do a build on the solution or the FFViper project. To run
the code, run the Debug target of the FFViper project. You should set FFViper
as the startup project in the solution's settings so that this is done
automatically. Once you've built the code once, you usually won't have to do
full rebuilds; just run the Debug target again on FFViper and it should build
any changes. If you pull down changes from GitHub, you may have to rebuild the
projects that were changed.

Also, if you are planning on sending patches, be sure that you set Visual
Studio to use spaces instead of tabs! This setting is located at
Tools -> Options... -> Text Editor -> C/C++ -> Tabs, select "Insert spaces".

### Game resources and the WiX installer

For a development install, copy the contents of [`src/installer/res`](src/installer/res)
into the game folder. To build the separate WiX patch installer, see the prerequisites
in [`build_patch.cmd`](src/installer/build_patch.cmd) and run it from `src/installer`.

## Contributing

[Report a bug](https://github.com/ajalberd/freefalcon-central/issues) with the version,
active profile and steps to reproduce it. Code contributions are welcome by pull request.

## License

The source code uses the [BSD 2-Clause license](LICENSE.md). The game data must
come from your own FreeFalcon installation or media.
