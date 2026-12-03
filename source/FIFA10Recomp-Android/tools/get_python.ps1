# The private Python the release ships for building the mod on the player's PC (launcher: first start):
# the official embeddable Python for Windows plus Pillow, downloaded once into dist\python_runtime.
# Both allow redistribution (PSF licence, HPND/MIT-CMU); their licences are in the folder.
#   powershell -ExecutionPolicy Bypass -File tools\get_python.ps1     (make_zip.ps1 runs it)
$ErrorActionPreference = 'Stop'
$root   = Split-Path $PSScriptRoot -Parent
$dest   = Join-Path $root "dist\python_runtime"
$py     = "3.12.10"
$pyZip  = "python-$py-embed-amd64.zip"
$pyUrl  = "https://www.python.org/ftp/python/$py/$pyZip"
$pillow = "11.1.0"

if ((Test-Path (Join-Path $dest "python.exe")) -and (Test-Path (Join-Path $dest "PIL"))) { "python runtime: $dest (cached)"; return }
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$tmp = Join-Path ([IO.Path]::GetTempPath()) "fifa10_python_runtime"
Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
New-Item -ItemType Directory $tmp | Out-Null
$web = New-Object Net.WebClient

Write-Host "downloading $pyUrl"
$web.DownloadFile($pyUrl, (Join-Path $tmp $pyZip))
# Pillow's Windows wheel for this Python, with PyPI's published SHA-256
$meta = Invoke-RestMethod "https://pypi.org/pypi/pillow/$pillow/json"
$wheel = $meta.urls | Where-Object { $_.filename -eq "pillow-$pillow-cp312-cp312-win_amd64.whl" } | Select-Object -First 1
if (-not $wheel) { throw "no Pillow $pillow wheel for cp312 win_amd64" }
Write-Host "downloading $($wheel.url)"
$whl = Join-Path $tmp $wheel.filename
$web.DownloadFile($wheel.url, $whl)
$hash = (Get-FileHash -Algorithm SHA256 $whl).Hash.ToLowerInvariant()
if ($hash -ne $wheel.digests.sha256) { throw "Pillow wheel checksum mismatch" }

Remove-Item -Recurse -Force $dest -ErrorAction SilentlyContinue
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::ExtractToDirectory((Join-Path $tmp $pyZip), $dest)
# the wheel: PIL\ (the package) and its dist-info (licence) beside python.exe ("." is on the path)
[IO.Compression.ZipFile]::ExtractToDirectory($whl, $dest)
Remove-Item -Recurse -Force $tmp
& (Join-Path $dest "python.exe") -I -c "import PIL, sys; print('python', sys.version.split()[0], 'Pillow', PIL.__version__)"
if ($LASTEXITCODE -ne 0) { throw "the bundled Python doesn't run" }
"python runtime: $dest"
