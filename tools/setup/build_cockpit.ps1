# Windows x64 release path. Run under PowerShell 7 on a VS 2022 build machine.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$GameDir,[switch]$NativeOnly)
$ErrorActionPreference = 'Stop'
$GameDir = (Resolve-Path -LiteralPath $GameDir).Path
Push-Location (Resolve-Path "$PSScriptRoot\..\..")
try {
    $where = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    $vs = & $where -products '*' -version '[17,18)' -latest -requires Microsoft.VisualStudio.Component.VC.ATL -property installationPath
    if (!$vs) { throw 'Visual Studio 2022 with x64 C++, ATL, Windows SDK and CMake is required.' }
    $ms = "$vs\MSBuild\Current\Bin\amd64\MSBuild.exe"
    $cm = "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
    New-Item -ItemType Directory -Force build,packages | Out-Null

    function Get-CockpitDependency([string]$File,[string]$Uri,[string]$Hash,[string]$Destination,[string]$Check) {
        if (!(Test-Path -LiteralPath $File)) { Invoke-WebRequest $Uri -OutFile $File }
        if ((Get-FileHash -LiteralPath $File).Hash -ne $Hash) { throw "Digest mismatch on $File" }
        if (!(Test-Path -LiteralPath $Check)) { Expand-Archive -LiteralPath $File -DestinationPath $Destination -Force }
    }
    Get-CockpitDependency build/OpenXR.Loader.1.1.61.nupkg `
        'https://github.com/KhronosGroup/OpenXR-SDK-Source/releases/download/release-1.1.61/OpenXR.Loader.1.1.61.nupkg' `
        F9D5B5FEE7038C470C6F80CF7BEC1B802B55050C11D4F11179DAE36C10082DAE `
        packages/OpenXR.Loader.1.1.61 packages/OpenXR.Loader.1.1.61/build/native/OpenXR.Loader.props
    Get-CockpitDependency build/dxc.zip `
        'https://api.nuget.org/v3-flatcontainer/microsoft.direct3d.dxc/1.9.2602.24/microsoft.direct3d.dxc.1.9.2602.24.nupkg' `
        4E4CEF12283F7875A3602B9F5DC04F153C77CFA216559F58881305F59F8F7E2F `
        packages/Microsoft.Direct3D.DXC.1.9.2602.24 packages/Microsoft.Direct3D.DXC.1.9.2602.24/build/native/bin/x64/dxc.exe
    Get-CockpitDependency build/dxt.zip 'https://codeload.github.com/microsoft/DirectXTex/zip/refs/tags/oct2025' `
        E2204B0532C2DF2CFA80F6550726D07905BC5107C40B31291C7B84A3522192CB build build/DirectXTex-oct2025/CMakeLists.txt
    Get-CockpitDependency build/vk.zip 'https://codeload.github.com/KhronosGroup/Vulkan-Headers/zip/refs/tags/v1.4.321' `
        CACE1D5832FC00287C9B10B27577C41033B2C86434E884EEF5C8DCEA098D5118 build build/Vulkan-Headers-1.4.321/include/vulkan/vulkan.h

    $env:Path = "$(Split-Path $where);$env:Path"
    Import-Module "$vs\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
    Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64' | Out-Null
    if (!$env:VULKAN_SDK) {
        # The Windows display driver provides the loader. Only link against its API.
        $env:VULKAN_SDK = "$pwd\build\vulkan"
        New-Item -Type Directory -Force build/vulkan/lib | Out-Null
        if (!(Test-Path build/vulkan/include)) { Copy-Item build/Vulkan-Headers-1.4.321/include build/vulkan/ -Recurse }
        $exports = & dumpbin.exe /exports "$env:SystemRoot\System32\vulkan-1.dll" |
            ForEach-Object { if ($_ -match '^\s+\d+\s+\w+\s+\w+\s+(vk\w+)') { $Matches[1] } }
        if ('vkCreateInstance' -notin $exports) { throw 'Install the Vulkan SDK or Windows Vulkan driver.' }
        @('LIBRARY vulkan-1.dll','EXPORTS') + $exports | Set-Content build/vk.def -Encoding ascii
        & lib.exe /def:build/vk.def /machine:x64 /out:build/vulkan/lib/vulkan-1.lib
        if ($LASTEXITCODE) { throw 'Vulkan import library failed.' }
    }
    & $cm -S build/DirectXTex-oct2025 -B build/dxt -G 'Visual Studio 17 2022' -A x64 -DBUILD_TOOLS=OFF -DBUILD_SAMPLE=OFF -DBUILD_DX11=OFF -DBUILD_DX12=OFF -DBC_USE_OPENMP=OFF -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
    if ($LASTEXITCODE) { throw 'DirectXTex configure failed.' }
    & $cm --build build/dxt --config Release --parallel 4
    if ($LASTEXITCODE) { throw 'DirectXTex build failed.' }
    & cl.exe /nologo /EHsc /O2 /MT /std:c++17 /Ibuild/DirectXTex-oct2025/DirectXTex tools/models/cockpit_tool.cpp /Fobuild/cockpit_tool.obj /Febuild/cockpit_tool.exe /link build/dxt/lib/Release/DirectXTex.lib windowscodecs.lib ole32.lib
    if ($LASTEXITCODE) { throw 'Cockpit helper failed.' }
    & $ms Falcon4.vcxproj /m:5 /p:WindowsTargetPlatformVersion=10.0 /p:PlatformToolset=v143 /p:Configuration=Release /p:Platform=x64 "/p:SolutionDir=$pwd\" /p:UseDirectXTex=true /v:minimal *> build/game.log
    if ($LASTEXITCODE) { throw 'Game build failed. See build/game.log.' }
    & python -B tools/models/cockpit_audit.py $GameDir
    if ($LASTEXITCODE) { throw 'Cockpit audit failed.' }
    if (!$NativeOnly) {
        & "$PSScriptRoot\build_release.ps1" -GameDir $GameDir -ReuseEngine
    }
}
finally { Pop-Location }
