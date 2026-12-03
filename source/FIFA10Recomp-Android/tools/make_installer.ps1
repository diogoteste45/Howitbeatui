# Builds "FIFA10-PC-Setup.exe": the setup program (launcher\Installer.cs, compiled with the
# C# compiler that ships with Windows) with the release zip appended, then a 16-byte footer ("F10SETUP" +
# the zip's offset). One file, no installer toolkit.
#   powershell -ExecutionPolicy Bypass -File tools\make_installer.ps1
#   ... -Rezip    build the zip first (tools\make_zip.ps1); otherwise the existing dist\FIFA 10 PC.zip is used
param([switch]$Rezip)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$zip  = "$root\dist\FIFA 10 PC.zip"
$out  = "$root\dist\FIFA10-PC-Setup.exe"
$work = "$root\dist\setup_build"
$src  = "$root\launcher"

if ($Rezip -or -not (Test-Path -LiteralPath $zip)) {
    & powershell -ExecutionPolicy Bypass -File "$PSScriptRoot\make_zip.ps1"
    if ($LASTEXITCODE -ne 0) { throw "make_zip.ps1 failed" }
}

New-Item -ItemType Directory -Force $work | Out-Null
# VERSION at the repository root; publish the result as GitHub release "v<version>" (the launcher's
# updater compares that tag with its own version and downloads the release's FIFA10-PC-Setup.exe).
$version = (Get-Content -LiteralPath "$root\VERSION" -TotalCount 1).Trim()
Set-Content -LiteralPath "$work\BuildInfo.cs" -Encoding ascii -Value `
    "namespace Fifa10Setup { static class BuildInfo { public const string Version = `"$version`"; } }"

$csc = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
$stub = "$work\setup_stub.exe"
# (no launcher.ico / header.jpg: they are cut from the game's art, which a release doesn't carry)
$iconArg = "/nologo"
$headerArg = "/nologo"
& $csc /nologo /target:winexe /optimize+ "/out:$stub" $iconArg `
  /r:System.dll /r:System.Core.dll /r:Microsoft.CSharp.dll /r:System.Drawing.dll /r:System.Windows.Forms.dll `
  /r:System.IO.Compression.dll $headerArg `
  "$src\Installer.cs" "$work\BuildInfo.cs"
if ($LASTEXITCODE -ne 0) { throw "compiling the setup program failed ($LASTEXITCODE)" }

Write-Host "Appending $([math]::Round((Get-Item -LiteralPath $zip).Length / 1MB)) MB of game files..."
$tmp = "$out.new"
Copy-Item -LiteralPath $stub $tmp -Force
$stubLength = (Get-Item -LiteralPath $stub).Length
$o = [IO.File]::Open($tmp, 'Append', 'Write')
try {
    $i = [IO.File]::OpenRead($zip)
    try { $i.CopyTo($o, 4MB) } finally { $i.Dispose() }
    $magic = [Text.Encoding]::ASCII.GetBytes('F10SETUP')
    $o.Write($magic, 0, 8)
    $offset = [BitConverter]::GetBytes([int64]$stubLength)
    $o.Write($offset, 0, 8)
} finally { $o.Dispose() }
Move-Item -LiteralPath $tmp $out -Force
Write-Host ("Done: {0} ({1:N0} MB, version {2})" -f $out, ((Get-Item -LiteralPath $out).Length / 1MB), $version) -ForegroundColor Green
