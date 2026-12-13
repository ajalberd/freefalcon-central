# PowerShell 7. All outputs stay in the checkout. No tags, publication or installs.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$GameDir,[switch]$ReuseEngine,[string]$CampaignBase)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$GameDir = (Resolve-Path -LiteralPath $GameDir).Path
if (!$CampaignBase) { $CampaignBase = $GameDir }
$CampaignBase = (Resolve-Path -LiteralPath $CampaignBase).Path
Push-Location (Resolve-Path "$PSScriptRoot\..\..")
try {
    if (!$ReuseEngine) {
        & pwsh -NoProfile -File "$PSScriptRoot/build_cockpit.ps1" -GameDir $GameDir -NativeOnly
    }
    $release = 'campaign-overhaul-1'
    $version = '0.9.0'
    $dir = "dist/v$version"
    New-Item -ItemType Directory -Force build,$dir | Out-Null
    $utilities = [ordered]@{
        'FreeFalcon-campaign-editor.zip'='C0C5CE756991F8B5BA2168F6B424C6B13B5991DB22EF3F3B44CEF350F57653E8'
        'FreeFalcon-campsim.zip'='3B9D678DDC1A1411947415C2064A846B4E8FECC54BBA4B150F423925EFA5972A'
    }
    foreach ($file in $utilities.Keys) {
        if (!(Test-Path -LiteralPath "build/$file")) {
            Invoke-WebRequest "https://github.com/ajalberd/freefalcon-central/releases/download/$release/$file" -OutFile "build/$file"
        }
        if ((Get-FileHash -LiteralPath "build/$file").Hash -ne $utilities[$file]) { throw "Invalid $file" }
    }
    & python -B tools/setup/build_campaigns.py $CampaignBase
    & "$PSScriptRoot/build.ps1" -Cockpit -Test
    foreach ($suite in 'cockpit','profiles','utilities') {
        & dotnet run --project tools/setup/Tests -c Release --no-build -- "--$suite" $GameDir
    }
    $exe = 'FreeFalcon-Central-Setup.exe'
    Copy-Item -LiteralPath "dist/setup/$exe" -Destination $dir -Force
    $license = 'tools/models/DirectXTex.LICENSE.txt'
    $prefix = "FreeFalcon-Central-$version"
    $full = "$prefix-win-x64.zip"
    Compress-Archive -LiteralPath @("$dir/$exe",'tools/setup/RELEASE.md','tools/setup/COCKPIT.md',$license,'LICENSE.md') -DestinationPath "$dir/$full" -Force
    Compress-Archive -LiteralPath @('Falcon4___x64_Release/FFViper.exe',$license,'LICENSE.md') -DestinationPath "$dir/Central-Engine.zip" -Force
    Compress-Archive -LiteralPath @('build/cockpit_tool.exe','tools/setup/Launcher/DesktopFit.cfg','tools/setup/COCKPIT.md',$license,'LICENSE.md') -DestinationPath "$dir/Central-Core-Mods.zip" -Force
    Copy-Item -LiteralPath build/v09/Central-Campaigns.zip -Destination $dir -Force
    Compress-Archive -LiteralPath @('build/FreeFalcon-campsim.zip','build/FreeFalcon-campaign-editor.zip','LICENSE.md') -DestinationPath "$dir/Central-Utilities.zip" -Force

    # Build a source snapshot from the relevant paths without touching the working index.
    $oldIndex = $env:GIT_INDEX_FILE
    $env:GIT_INDEX_FILE = "$pwd\build\release-$([guid]::NewGuid()).index"
    try {
        # Keep the 0.9.0 source patch usable after the launcher lands on main.
        $base = git rev-parse --verify '64a3275fb704c68ccc6f1a6f8c2dae95e4e70cf6^{commit}'
        git read-tree HEAD
        git -c core.safecrlf=false add -- README.md Falcon4.vcxproj src/graphics/bsplib/cockpitmesh.h src/graphics/bsplib/objectlod.cpp src/graphics/bsplib/texbank.cpp src/graphics/dxengine/common/shaders/ffemu.hlsl src/graphics/dxengine/d3d12/d3d12texturemanager.cpp src/graphics/dxengine/dxengine.vcxproj src/graphics/include/display.h src/graphics/renderer/display.cpp src/sim/otwdrive/vcock.cpp src/tools/st80conv/st80conv.vcxproj src/ui/src/f4config.cpp src/ui/src/uitest.cpp tools/setup tools/models/DirectXTex.LICENSE.txt tools/models/cockpit_audit.py tools/models/cockpit_tool.cpp tools/uitest/cockpit.txt
        $tree = git write-tree
        git archive --format=zip --prefix=freefalcon-central/ -o "$dir/$prefix-source.zip" $tree
        git diff --binary --cached "--output=$dir/$prefix.patch" $base
        git read-tree $base
        git apply --check --cached --whitespace=nowarn "$dir/$prefix.patch"
    } finally {
        Remove-Item -LiteralPath $env:GIT_INDEX_FILE -ErrorAction SilentlyContinue
        $env:GIT_INDEX_FILE = $oldIndex
    }
    function New-ReleaseEntry([string]$Name,[string]$File,[string[]]$Requires=@()) {
        $path = "$dir/$File"
        [ordered]@{name=$Name;version=$version;file=$File;requires=$Requires;bytes=(Get-Item $path).Length;sha256=(Get-FileHash $path).Hash}
    }
    $assets = @(
        New-ReleaseEntry Launcher $exe @('FF6d',$release)
        New-ReleaseEntry Windows $full @('FF6d',$release)
        New-ReleaseEntry Engine Central-Engine.zip @($release)
        New-ReleaseEntry Core Central-Core-Mods.zip @('Engine')
        New-ReleaseEntry Campaigns Central-Campaigns.zip @('Launcher',$release)
        New-ReleaseEntry Utilities Central-Utilities.zip @('Python3',$release)
        New-ReleaseEntry Source "$prefix-source.zip"
        New-ReleaseEntry Patch "$prefix.patch" @($base)
    )
    [ordered]@{version=$version;platform='win-x64';baseCommit=$base;sourceTree=$tree;baseRelease=$release;defaultProfile='Central Edition';assets=$assets} |
        ConvertTo-Json -Depth 6 | Set-Content "$dir/release-manifest.json" -Encoding utf8NoBOM
    @($assets | ForEach-Object { "$($_.sha256)  $($_.file)" }) + "$((Get-FileHash "$dir/release-manifest.json").Hash)  release-manifest.json" |
        Set-Content "$dir/SHA256SUMS.txt" -Encoding ascii
    Get-Content "$dir/SHA256SUMS.txt"
} finally { Pop-Location }
