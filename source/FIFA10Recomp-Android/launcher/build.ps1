# Builds "FIFA 10 Launcher.exe" next to fifa10.exe with the C# compiler that ships with Windows.
#   -NoArt   without launcher.ico and header.jpg (cut from the game's art): release builds
#   -Out     where to write it (default: next to fifa10.exe in game\out\build\release)
# Its version (Updater: GitHub release "v<version>") comes from VERSION at the repository root.
param([switch]$NoArt, [string]$Out = "")
$csc = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
$out = if ($Out) { $Out } else { Join-Path $PSScriptRoot "..\game\out\build\release\FIFA 10 Launcher.exe" }
$version = (Get-Content -LiteralPath (Join-Path $PSScriptRoot "..\VERSION") -TotalCount 1).Trim()
$info = Join-Path ([IO.Path]::GetTempPath()) "fifa10_launcher_buildinfo.cs"
Set-Content -LiteralPath $info -Encoding ascii -Value `
    "namespace Fifa10Launcher { static class BuildInfo { public const string Version = `"$version`"; } }"
$icon = Join-Path $PSScriptRoot "launcher.ico"
$iconArg = if ((Test-Path $icon) -and -not $NoArt) { "/win32icon:$icon" } else { "/nologo" }
# header.jpg: a strip of the game's menu art (not in the repository); without it the header is a gradient.
$header = Join-Path $PSScriptRoot "header.jpg"
$headerArg = if ((Test-Path $header) -and -not $NoArt) { "/resource:$header,header.jpg" } else { "/nologo" }
& $csc /nologo /target:winexe /optimize+ "/out:$out" $iconArg `
  /r:System.dll /r:System.Core.dll /r:Microsoft.CSharp.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll `
  /r:System.Web.Extensions.dll /r:System.IO.Compression.dll `
  $headerArg `
  (Join-Path $PSScriptRoot "Launcher.cs") (Join-Path $PSScriptRoot "Discord.cs") (Join-Path $PSScriptRoot "XboxIso.cs") `
  (Join-Path $PSScriptRoot "Updater.cs") (Join-Path $PSScriptRoot "Ps3Iso.cs") (Join-Path $PSScriptRoot "Room.cs") $info
if ($LASTEXITCODE -eq 0) { "built $out (version $version)" } else { "build failed ($LASTEXITCODE)" }
