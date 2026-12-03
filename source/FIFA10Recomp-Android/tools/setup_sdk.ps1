# Sets up the ReXGlue SDK this project builds against: the official SDK at v0.10.1 (commit 546a082a)
# with this project's changes (patches/rexglue-sdk.patch) in rexglue-sdk/, then builds it and installs
# it into sdk-patched/ (what game/ links against).
#
# Run it from "x64 Native Tools Command Prompt for VS 2022" (the SDK builds with its clang-cl and Ninja):
#   powershell -ExecutionPolicy Bypass -File tools\setup_sdk.ps1
#   ... -NoBuild    only fetch and patch the source
param([switch]$NoBuild)
$ErrorActionPreference = 'Stop'
$root  = Split-Path $PSScriptRoot -Parent
$sdk   = Join-Path $root "rexglue-sdk"
$patch = Join-Path $root "patches\rexglue-sdk.patch"
$commit = "546a082a4356173635f6c40510a41ff53e518b5a"   # Release v0.10.1

function Git { & git @args; if ($LASTEXITCODE -ne 0) { throw "git $($args -join ' ') failed ($LASTEXITCODE)" } }

if (-not (Test-Path (Join-Path $sdk ".git"))) {
    Write-Host "== cloning the ReXGlue SDK" -ForegroundColor Cyan
    Git clone https://github.com/rexglue/rexglue-sdk $sdk
    Git -C $sdk checkout -q $commit
    Git -C $sdk submodule update --init --recursive
}

# The patch, unless it is applied already.
& git -C $sdk apply --check --reverse --whitespace=nowarn $patch 2>$null
if ($LASTEXITCODE -eq 0) {
    Write-Host "== the SDK patch is already applied" -ForegroundColor Cyan
} else {
    Write-Host "== applying patches\rexglue-sdk.patch" -ForegroundColor Cyan
    Git -C $sdk apply --whitespace=nowarn $patch
}

if ($NoBuild) { return }
Write-Host "== building the SDK (Release)" -ForegroundColor Cyan
Push-Location $sdk
try {
    & cmake --preset win-amd64
    if ($LASTEXITCODE -ne 0) { throw "cmake configure failed" }
    & cmake --build out\build\win-amd64 --config Release
    if ($LASTEXITCODE -ne 0) { throw "SDK build failed" }
    & cmake --install out\build\win-amd64 --config Release --prefix (Join-Path $root "sdk-patched")
    if ($LASTEXITCODE -ne 0) { throw "SDK install failed" }
} finally { Pop-Location }
Write-Host "== done: the SDK is installed in sdk-patched\" -ForegroundColor Green
