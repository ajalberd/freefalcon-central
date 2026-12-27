# FreeFalcon Central launcher

The Windows x64 launcher installs a patched FreeFalcon 6 from your FF6d media.
It reads the archives directly and never runs the original installer. Start
setup as a regular user. Only the Falcon 4.1 registration needs Windows approval.

**[Download FreeFalcon-Central-Setup.exe](https://github.com/ajalberd/freefalcon-central/releases/download/v0.9.1/FreeFalcon-Central-Setup.exe)**
and follow [the installation steps](#prepare-a-fresh-installation). For an online
install, you can skip all release ZIPs and the build instructions below.

## Central Edition 0.9.1

See [release notes and profile guide](RELEASE.md) for new installs, upgrades, campaign saves, mod conflicts and the bundled campaign tools. Fresh installs use Korea China War with railways, campaign fixes and the enhanced cockpit. Choose Classic FF6 in Mods to restore the original campaign and cockpit.

See [Enhanced 3D cockpit](COCKPIT.md) for controls, installation and removal.
Build the full Windows release using PowerShell 7 and a full Git clone. The source patch uses the pre-launcher commit `64a3275f` as its base.

```powershell
.\tools\setup\build_release.ps1 -GameDir 'C:\Games\FreeFalcon6'
```

This needs Visual Studio 2022 x64 C++ with ATL, the Windows SDK, CMake, a Vulkan driver or SDK, .NET 8, Python 3 with NumPy and a stock Central install for testing. The script checks pinned dependency downloads, compiles the native engine and texture helper, audits the mesh, tests the launcher and verifies a reversible install on a temporary copy. It writes the single-file launcher, ZIPs, Git snapshot and patch, release manifest and checksums in dist\v0.9.1. Use -CampaignBase to point at a clean staged Central Game folder and -ReuseEngine to package the existing native build. A new native build requires disabling the previous cockpit before changing versions. The plain build.ps1 command builds a launcher without the engine pack. To test the desktop render after enabling the pack, run tools/uitest/run.ps1 with -Script cockpit.txt and -Install pointing to the game folder. Check the captures in uitest/out and the [CJ] entries in FFDebug.log.

## Prepare a fresh installation

1. Use `Source.FF5` or `FF6d.7z`. Selecting `FreeFalcon6.0_Installer.exe` also requires
   `Source.FF5` in the same folder. Open `FreeFalcon-Central-Setup.exe` beside your
   original media for automatic discovery, drop a file or folder onto the window,
   or use **Browse**. A path passed as the first argument also starts a scan.
2. Enter the full path of a new or empty game directory, then select **Run checks**.
   The default is `C:\Games\FreeFalcon6`. A scan hashes about 1 GB, so network
   storage can take a while. You can cancel or rerun the scan.
3. Review the results, choose any optional add-ons and select **View report**.
   Use **Copy report** to copy local paths, release metadata and add-on choices.
   Review paths before sharing. Selections reset if you change the inputs
   or run another check. Confirm optional packages after installation.
4. Select **Install**. Setup creates or verifies the original stage and
   patched copy, checks the installed files and converts the radio voices.
   No extraction takes place on startup or during **Run checks**.
5. Approve the Windows prompt for the Falcon 4.1 key. If you cancel, the
   complete game files remain available. Open **FreeFalcon Central.exe**
   in your game folder and select **Finish setup** to retry registration.
6. Select **Play**. Select **Run in a window** for a windowed session.
   Future launches use the installed launcher without the media or GitHub.

The launcher checks the [campaign-overhaul-1 release](https://github.com/ajalberd/freefalcon-central/releases/tag/campaign-overhaul-1) on GitHub. For offline use,
place `FFViper-campaign-overhaul-patch.zip` beside the launcher or the original
media. A completed copy has its own cached ZIP. If GitHub is unavailable and
there is no local copy, **Stage base** or **Verify stage** remains available.
Publishing a newer launcher does not change which base patch this build uses.

## Where the files go

Allow 10 GiB for fresh setup, 7 GiB with the base already staged or 4 GiB
with both copies available. Setup retains both verified copies for recovery.
The installed game runs independently of them.

### Desktop sizing

Setup adds `config\mods\DesktopFit.cfg` to the installed game. At startup the
menu fits the primary desktop work area and scales its controls automatically.
Flat-screen 3D uses the window client size or the borderless monitor size
for the session. The saved graphics resolution stays available. To restore
the original 3D sizing, turn off desktop fit in Settings. To remove the base override, rename the file to `DesktopFit.cfg.disabled` and restart.

### Installed game in `C:\Games\FreeFalcon6`

The launcher verifies a separate copy of all 9,531 files before running
`st80conv.exe` with the original codec. It checks the resulting
`sounds\falcon_pcm.tlk` as described in [Radio voice bank check](#radio-voice-bank-check).
It copies its single executable as `FreeFalcon Central.exe`, checks that copy
and writes the release marker. It publishes the complete folder by rename.
Setup never merges into an occupied game directory.

### Radio voice bank check

`st80conv.exe` is not deterministic. The same inputs give banks that differ only in
the payload of the first clip. The likely cause, not proven, is that the first
decoder call reads uninitialized process state. In 12 launch environments the
difference stayed within the first 1,919 of that clip's 2,880 bytes. The size,
header, index and all other clips were identical.
A SHA-256 over the whole file therefore rejected valid banks.
The launcher now checks the bank in one place (`VoiceBank.Verify`), used by
installation, **Verify installation**, registration and each time the launcher opens the game folder:

- exact size of 479,036,676 bytes, the 12-byte header and the 31,322-entry index;
- a contiguous chain of 31,322 clip blocks, each with equal length fields, ending at the end of the file;
- the first clip at its expected offset with its expected length of 2,880 bytes;
- a strict SHA-256 over every byte except the first clip's 2,880-byte payload.

Limit: the samples of the first clip, about 1,440 PCM samples, are not authenticated.
A change there is accepted, and so is damage to that one payload.
The converter, the game and every other file check are unchanged.
The expected digest was derived from three banks made in different environments.
It has not been compared with a bank from a second machine.

Registration uses the 32-bit view of `HKLM\SOFTWARE\MicroProse\Falcon`.
The elevated helper checks the game path and hashes, writes the seven game
values and four MPR flags to a temporary sibling key, verifies the values,
then renames the key to `4.1`. An existing key blocks publication. The
helper removes its temporary key on failure. It never copies values from
`4.0` or runs a registry script. The game runs from its own directory.

**Verify installation** rechecks registration, the game executable, voice
bank and runtime dependencies while leaving saves and pilot settings alone.
The full file comparison happens during installation.

### Original files in `C:\Games\FreeFalcon6.staging`

- `Game\` holds 2.46 GiB of base data, including Korea terrain,
  theater definitions, campaigns and the original voice bank.
- `Legacy\` holds the nine original executables and the 32-bit `dbghelp.dll`
  with `.disabled` appended. This keeps old registry-dependent tools and the
  32-bit debug library separate from the 64-bit game. The original
  voice codecs stay under `Game\` for conversion.
- `manifest.sha256` lists all 9,496 original files. Each line uses an uppercase
  SHA-256 digest, two spaces, the lowercase staged path with forward slashes,
  and LF. Paths are sorted in ordinal order. The launcher hashes the files
  again from disk and checks the manifest against an independently calculated
  reference embedded in the application.

Extraction uses [SharpCompress](https://github.com/adamhathcock/sharpcompress)
with its [MIT license](Launcher/SharpCompress.LICENSE.txt) embedded. The launcher
revalidates the selected archive on the same handle used to read it. For
`FF6d.7z`, it also verifies the nested `Source.FF5` before extracting it.
The launcher publishes each copy by renaming a unique sibling folder after
validation. Cancel or close the window to stop and clean up the current attempt.
A power failure or forced termination can leave a partial `.ffc-<id>` folder.
The launcher never adopts that folder or deletes older attempts automatically.

### Patched files in `C:\Games\FreeFalcon6.central`

The launcher copies the verified base `Game\` folder, applies the 46 resources
from `src/installer/res`, includes the x86 `st80conv.exe` helper and overlays
the [campaign-overhaul-1 release](https://github.com/ajalberd/freefalcon-central/releases/tag/campaign-overhaul-1).
The release supplies the four shared art files, the x64 game, five DLLs and
the accompanying documentation and licenses. Its registry scripts remain
inside the ZIP. The original `Legacy\` folder stays in the base stage.

The launcher verifies all 9,531 game files against hashes derived from the
verified stage, embedded resources and patch. It saves a separate
`manifest.sha256` and the original ZIP alongside `Game\`. Rechecking derives
the expected hashes again. It also reads the PE headers and direct imports
of six x64 binaries and three x86 audio components to check dependency
availability and architecture. This static check cannot confirm playback,
graphics driver support or a successful game launch.

## Golden Hour theme

The launcher embeds the [F-16 sunset photograph by Staff Sgt. Thomas Barley,
U.S. Air Force](https://www.dvidshub.net/image/9419326/us-air-force-f-16-flies-over-gulf-coast-florida).
The artwork needs no network connection. Long paths are shortened on screen.
Click a field to edit the full path or hover to read it.

A clean checkout draws gold wings in XAML. A private build can embed a local
copy of the original FF6 emblem from `Launcher/Assets/LocalCrest.png`. That file
is ignored by Git. For a distributable build, omit it or pass
`-p:UseLocalCrest=false` to `dotnet publish`.

## What passes

- **Media** checks the byte length and SHA-256 of the known FF6d distribution.
  A folder search prefers `Source.FF5`, then `FF6d.7z`, then the installer.
  Selecting `FreeFalcon6.0_Installer.exe` verifies both it and the adjacent
  `Source.FF5`. Other distributions and repacks need separate verification.
  The standalone app requires neither 7-Zip nor a separately installed runtime.
- **Registry** records Falcon 4.0 and 4.1 `baseDir` values from both views of
  `HKLM\SOFTWARE\MicroProse\Falcon` in the report. An existing 4.1 registration
  blocks fresh setup. A recognized installation opens in play mode.
- **Destination** checks local fixed drives, directory access, free space and
  registered game paths including ancestors, descendants and resolved aliases.
  Links, junctions, occupied targets and paths outside the legacy Windows
  character set or over 150 encoded bytes are rejected. Space estimates exclude
  optional add-ons. The launcher checks access with an existing directory
  handle and rechecks the paths before publishing each copy.
- **Release** checks the pinned release tag through the public GitHub API. It looks for one
  stable `FFViper-*-patch.zip` asset. Its tag, filename, size and SHA-256 must
  match the release supported by this build. Setup verifies the exact length
  and SHA-256 of downloaded, local and cached ZIPs before reading any entries.
  Local paths and file contents stay on the machine.

## Optional content

The scan looks beside verified media for known Aegean, Balkans, Israel (ITO)
and Taiwan folder or ZIP layouts, plus `Music\ui*.ogg` and `Music\dynamic\*.ogg`.
It uses package names, expected entries and data sizes to identify candidates.
Use **Theaters** with the game closed. Music has a separate picker in **Mods**. Browse to the parent folder
containing the original packages. The launcher remembers this location in
`%LOCALAPPDATA%\FreeFalcon Central\media.txt`. Review the checkboxes and
select **Apply changes**. Each package completes independently. Cancellation
keeps previously completed changes.

- Theater setup verifies the SHA-256 of each supported `Source.dat`, including
  inside an outer ZIP. It installs the game data and updates `theater.lst`
  without running old installers, utilities or F4Patch plugins. Israel and
  Taiwan include the [documented compatibility fix](../../doc/theaters/THEATER-INSTALLS.md)
  with an original ZIP backup. Select the active theater in the game.
  Switch back to Korea before disabling one. Disabling removes its list
  entries and keeps the data, including saves, available for reactivation.
- Music setup converts OGG to 16-bit PCM WAV. It accepts individual menu
  tracks 1, 2, 3, 5 and 6. A complete set of 75 dynamic pieces enables
  their existing stream definitions in `art\main\soundrc.irc`. Partial
  dynamic sets are skipped. Unchecking restores the original music and
  definitions. Keep `Central Backups` in place. Avoid applying another
  music mod to the same files while this one is enabled.

## Controls

Open **Controls** for a resizable table of commands with a keyboard column
and one column per connected or previously mapped DirectInput controller.
Choose a group such as HOTAS, left panel or right panel. Filter by device
and assignment state, or search for a label, function name or input.
Select a device and use **Find input** to see exactly what a press controls.
Groups are inferred from the game catalog and function names.

Double-click a device cell or choose a command, device and **Assign**.
Select **New binding** to add another input. Capture a shortcut, button or
hat direction, or select a controller input manually. Two-step shortcuts
need a recognized prefix such as the one assigned to Key Combination.
POV hats share slots across devices in this game build. Confirm reassignment
when an input is already used. **Clear** removes the selected assignment.
**Undo** steps back through unsaved changes.

**Save changes** writes only changed XML files under `config\input`. These
bindings apply across pilots. Previous files are saved under
`Central Backups\Bindings\<timestamp-id>\config\input`. **Backups** opens
the history. To restore an earlier file, close the game and editor and copy
the corresponding XML back to `config\input`. Refresh devices after plugging
in a controller. Axis setup and calibration remain in the game's Setup menu.
The launcher uses [SharpDX](Launcher/SharpDX.LICENSE.txt) for DirectInput
and [NVorbis](Launcher/NVorbis.LICENSE.txt) for music decoding.

## Build and test

Use PowerShell on Windows x64 with the .NET 8 or 9 SDK, Visual Studio C++
build tools (v143 or v145 with x86 support) and the Windows SDK. NuGet access
is required for initial restore. The script builds the Win32 voice converter
with a static C runtime before embedding it. Building the game or WiX is optional.

```powershell
.\tools\setup\build.ps1 -Test
```

The self-contained application is written to `dist\setup\FreeFalcon-Central-Setup.exe`.
The build pins the .NET 8 runtime pack. Review that pin before distribution.
The single-file runtime unpacks native dependencies into its normal per-user cache.

The console tests use temporary files and a disposable HKCU key. Four fresh
publication checks are skipped if the machine already has Falcon 4.1.
To run a real preflight
with the same checks as the GUI, including GitHub, supply two local paths.

```powershell
dotnet run --project tools/setup/Tests -c Release -- --live "D:\Media\FF6d.7z" "C:\Games\FreeFalcon6"
```

The live test checks registration paths and destination existence before and
after the scan. A blocked check or unavailable release returns exit code 1.
Use `--stage` in place of `--live` to write or recheck the sibling stage.
Use `--central` to prepare or verify both copies after building the converter.
Use `--cancel-stage` with a fresh destination to test cancellation during extraction.

To check an installed copy without setup media, launch or registry writes, run

```powershell
dotnet run --project tools/setup/Tests -c Release -- --installed "C:\Games\FreeFalcon6"
```

To run a real voice conversion in a temporary folder and check the result, use
`--voice "C:\Games\FreeFalcon6"`. To check one or more existing banks, use
`--bank "C:\Games\FreeFalcon6\sounds\falcon_pcm.tlk"`. It also alters a temporary
copy of the first bank to confirm that changes outside the first clip are rejected.
Each mode needs about 500 MB of temporary disk space and leaves the originals unchanged.

To test optional content in a disposable directory, use
`--extras "C:\Games\FreeFalcon6" "D:\Media" all`. This test needs original
media for all four packages, the full music set and enough temporary disk
space for the extracted theaters. Close the game before running it.
