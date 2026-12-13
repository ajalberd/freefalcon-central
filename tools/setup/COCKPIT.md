# FreeFalcon Central 0.9.1 • Enhanced 3D cockpit

This Windows x64 launcher includes an optional cockpit pack for the stock FF6 F-16CJ model in the campaign-overhaul-1 release. Keep a copy of this launcher while the pack is active. The pack includes a matching game executable and a texture builder. It uses your installed FreeFalcon assets.

## Install or remove

1. Close the game and open the full Central launcher. See [release notes](RELEASE.md) for setup and upgrades.
2. Open **Mods**. Central Edition includes enhanced geometry and 4K panels. Choose a different cockpit detail level at any time and select **Apply profile**.
3. To disable the pack while keeping your campaign, select **Original** for the cockpit and apply. Disable it with the matching launcher before replacing the engine with a different build.

The cockpit pack itself never changes the registry. It checks the stock engine, object index and CJ model. It saves the original executable under Central Backups\Cockpit and keeps timestamped backups of replaced files. If launched from an external setup EXE, enabling the pack also updates the in-game launcher. Disabling keeps that launcher and restores the original game executable. Edited pack files are protected from accidental replacement.

## What's included

- The base option seats the DED and PFL on the slanted display glass, repairs damaged texture coordinates, separates painted and plastic highlights and corrects direct sunlight glints in shade. The panel receives soft daylight and retains its night lighting. Screen glare varies with the viewing angle.
- Grouped clicks sample the current state for 16 groups including brightness, heading display mode, air source and autopilot. Other groups retain the existing cycling logic.
- **Detailed rotating knobs and wheels** adds two beveled readout frames and six animated controls at model load. The original database stays untouched. Turning this option off retains the surface repairs.
- **4K panel texture** derives a 4096 × 4096 BC1 texture from your own 2048 × 2048 atlas. It uses cubic resampling, limited edge sharpening and subtle grain. Fine lettering still depends on the original art. The launcher creates 912.central.dds beside 912.dds and removes the generated file when disabled. Use DDS texture mode.
- The pack writes its settings to config\mods\CentralCockpit.cfg. Keep other cockpit and object replacement mods disabled when testing. The installer checks for a matching stock atlas when building the 4K texture.

For automation, the launcher inside the game folder accepts `--cockpit on`, `--cockpit hd` or `--cockpit off`. The first two enable detailed geometry. Exit code 0 indicates the requested state was verified. Use the Mods window for detailed error messages.

## Scope and credits

This is a desktop-tested preview. VR, every lighting condition, each physical input device and third-party cockpit replacements have not been verified. The 4K texture is generated locally. No BMS reference art or original FF6 cockpit database is included.

FreeFalcon source licensing is in LICENSE.md. The helper and this engine build use Microsoft DirectXTex under the included MIT license. The base Central installation supplies its runtime libraries and notices. The launcher includes license resources for SharpCompress, SharpDX and NVorbis. Golden Hour photograph courtesy of the [U.S. Air Force](https://www.dvidshub.net/image/9419326/us-air-force-f-16-flies-over-gulf-coast-florida).
