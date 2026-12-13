# Build the single-file launcher independently of the game and WiX projects.
[CmdletBinding()]
param([switch]$Test, [switch]$Cockpit)
$includeCockpit = $Cockpit.IsPresent.ToString().ToLowerInvariant()

$ErrorActionPreference = 'Stop'
$project = Join-Path $PSScriptRoot 'Launcher\Launcher.csproj'
$output = Join-Path $PSScriptRoot '..\..\dist\setup'

# The x86 converter uses the user's ST80W.dll. Only the converter is embedded.
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (!(Test-Path -LiteralPath $vswhere)) { throw 'Install Visual Studio C++ build tools for x86/x64.' }
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'Visual Studio C++ tools were not found.' }
$msbuild = Join-Path $vs 'MSBuild\Current\Bin\MSBuild.exe'
$toolset = if ((Get-Item $msbuild).VersionInfo.FileMajorPart -ge 18) { 'v145' } else { 'v143' }
$converter = Join-Path $PSScriptRoot '..\..\src\tools\st80conv\st80conv.vcxproj'
& $msbuild $converter /t:Build /p:Configuration=Release /p:Platform=Win32 "/p:PlatformToolset=$toolset" /verbosity:minimal
if ($LASTEXITCODE) { throw 'Voice converter build failed.' }

if ($Test) {
    dotnet run --project (Join-Path $PSScriptRoot 'Tests\Tests.csproj') -c Release -p:IncludeCockpit=$includeCockpit
    if ($LASTEXITCODE) { throw 'Preflight tests failed.' }
}

dotnet publish $project -c Release -r win-x64 --self-contained true -o $output `
    -p:IncludeCockpit=$includeCockpit -p:UseLocalCrest=false -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true `
    -p:EnableCompressionInSingleFile=true -p:DebugType=None -p:RuntimeFrameworkVersion=8.0.34
if ($LASTEXITCODE) { throw 'Launcher build failed.' }

Get-Item -LiteralPath (Join-Path $output 'FreeFalcon-Central-Setup.exe') | Select-Object FullName,Length
