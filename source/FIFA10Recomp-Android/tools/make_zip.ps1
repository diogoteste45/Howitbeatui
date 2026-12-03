# Builds "FIFA 10 PC.zip", the release: the current build, the server, the mod builder with its Python,
# and the README. No EA files: the launcher builds the PlayStation-style mod from each player's own game
# files (and PS3 copy) on first start (launcher/Launcher.cs, ModNeedsBuild).
# Run from anywhere:  powershell -ExecutionPolicy Bypass -File tools\make_zip.ps1
# Optional: -Out "E:\some folder\FIFA 10 PC.zip"   (default: dist\FIFA 10 PC.zip).
param([string]$Out = "")
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$rel  = "$root\game\out\build\release"
$zip  = if ($Out) { $Out } else { "$root\dist\FIFA 10 PC.zip" }

# (only a game started from the build folder holds the files packed here; an installed copy may run)
if (Get-Process fifa10 -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith("$rel\", [StringComparison]::OrdinalIgnoreCase) }) {
    Write-Host "Close the game first (its files are in use)." -ForegroundColor Red; exit 1 }
# the embeddable Python + Pillow that run the mod builder (downloaded once into dist\python_runtime)
& powershell -ExecutionPolicy Bypass -File "$PSScriptRoot\get_python.ps1"
if ($LASTEXITCODE -ne 0) { throw "get_python.ps1 failed" }

# The launcher and fifa10.exe without the icons and header art cut from the game's disc (yours keep them).
$bins = "$root\dist\setup_build\release_bins"
New-Item -ItemType Directory -Force $bins | Out-Null
& powershell -ExecutionPolicy Bypass -File "$root\launcher\build.ps1" -NoArt -Out "$bins\FIFA 10 Launcher.exe"
if ($LASTEXITCODE -ne 0 -or -not (Test-Path "$bins\FIFA 10 Launcher.exe")) { throw "launcher build failed" }
Copy-Item -LiteralPath "$rel\fifa10.exe" "$bins\fifa10.exe" -Force
& powershell -ExecutionPolicy Bypass -File "$PSScriptRoot\strip_icons.ps1" "$bins\fifa10.exe"
if ($LASTEXITCODE -ne 0) { throw "strip_icons.ps1 failed" }

$files = 'amd_fidelityfx_loader_dx12.dll', 'amd_fidelityfx_upscaler_dx12.dll', 'd3dcompiler_47.dll',
         'fifa10_fifadllzf.dll', 'nvngx_dlss.dll', 'rexgpu-regpu.dll', 'rexgpu-xenos.dll', 'rexruntime.dll', 'TracyClient.dll',
         'regpu_pipelines.txt'
$server = 'blaze_server.py', 'gamemanager.py', 'heat.py', 'relay.py'

# The Visual C++ runtime DLLs the game and its DLLs import, beside fifa10.exe (Microsoft's "app-local"
# deployment, from Visual Studio's redistributable folder): setup then has nothing to download or run.
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = if (Test-Path $vswhere) { & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath } else { $null }
if (-not $vs) { $vs = "${env:ProgramFiles}\Microsoft Visual Studio\2022\Community" }
$crt = Get-ChildItem "$vs\VC\Redist\MSVC\*\x64\Microsoft.VC14*.CRT" -Directory -ErrorAction SilentlyContinue |
       Sort-Object { [version]($_.Parent.Parent.Name -replace '[^\d.]', '') } -ErrorAction SilentlyContinue | Select-Object -Last 1
if (-not $crt) { throw "Visual C++ redistributable DLLs not found under $vs\VC\Redist\MSVC" }
$vcDlls = 'msvcp140.dll', 'msvcp140_atomic_wait.dll', 'vcruntime140.dll', 'vcruntime140_1.dll'

# (source file, name inside the zip)
$entries = New-Object System.Collections.Generic.List[object]
foreach ($f in $files)  { $entries.Add(@("$rel\$f", "FIFA 10 PC/$f")) }
foreach ($f in $vcDlls) { $entries.Add(@("$($crt.FullName)\$f", "FIFA 10 PC/$f")) }
foreach ($f in 'FIFA 10 Launcher.exe', 'fifa10.exe') { $entries.Add(@("$bins\$f", "FIFA 10 PC/$f")) }
foreach ($f in $server) { $entries.Add(@("$root\server\$f", "FIFA 10 PC/server/$f")) }
foreach ($f in Get-ChildItem "$rel\licenses" -File) { $entries.Add(@($f.FullName, "FIFA 10 PC/licenses/$($f.Name)")) }
# the mod builder (run by the launcher as python\python.exe modtools\mods\build_mod.py)
foreach ($f in 'build_mod.py', 'make_buttons.py') { $entries.Add(@("$root\mods\$f", "FIFA 10 PC/modtools/mods/$f")) }
foreach ($f in 'big4.py', 'refpack.py', 't3db_loc.py', 'xpr_tex.py') { $entries.Add(@("$root\tools\$f", "FIFA 10 PC/modtools/tools/$f")) }
$py = "$root\dist\python_runtime"
foreach ($f in Get-ChildItem $py -Recurse -File) {
    if ($f.FullName -match '\\__pycache__\\') { continue }
    $entries.Add(@($f.FullName, ("FIFA 10 PC/python/" + $f.FullName.Substring($py.Length + 1).Replace('\', '/'))))
}
$entries.Add(@("$root\dist\README.txt", "FIFA 10 PC/README.txt"))
foreach ($e in $entries) {
    if (-not (Test-Path -LiteralPath $e[0])) { throw "Missing: $($e[0])" }
    if ($e[1].EndsWith('/')) { throw "Bad entry name for $($e[0])" }
}

$total = ($entries | % { (Get-Item -LiteralPath $_[0]).Length } | Measure-Object -Sum).Sum
$drive = Split-Path -Qualifier ([IO.Path]::GetFullPath($zip))
$free = (Get-PSDrive $drive.TrimEnd(':')).Free
Write-Host ("{0} files, {1:N0} MB -> {2} ({3:N1} GB free there)" -f $entries.Count, ($total / 1MB), $zip, ($free / 1GB))
if ($free -lt $total + 200MB) { Write-Host "Not enough free space for the zip there. Use -Out on another drive." -ForegroundColor Red; exit 1 }

Write-Host "Zipping (a few minutes)..."
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
New-Item -ItemType Directory -Force (Split-Path $zip -Parent) | Out-Null
$tmp = "$zip.new"
Remove-Item -LiteralPath $tmp -ErrorAction SilentlyContinue
$z = [IO.Compression.ZipFile]::Open($tmp, 'Create')
try {
    foreach ($e in $entries) {
        # videos and textures don't compress: store them; the rest Optimal
        $level = if ($e[0] -match '\.(vp6|big)$') { 'NoCompression' } else { 'Optimal' }
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($z, $e[0], $e[1], $level)
    }
} finally { $z.Dispose() }
Move-Item -LiteralPath $tmp $zip -Force

$count = ([IO.Compression.ZipFile]::OpenRead($zip)).Entries.Count
Write-Host ("Done: {0} ({1:N0} MB, {2} files)" -f $zip, ((Get-Item -LiteralPath $zip).Length / 1MB), $count) -ForegroundColor Green
