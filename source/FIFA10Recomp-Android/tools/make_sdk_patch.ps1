# Saves the changes made in rexglue-sdk/ (on top of the official v0.10.1) as patches/rexglue-sdk.patch,
# new files included. Uses a temporary index, so the SDK checkout itself is left as it is.
#   powershell -ExecutionPolicy Bypass -File tools\make_sdk_patch.ps1
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$sdk  = Join-Path $root "rexglue-sdk"
$out  = Join-Path $root "patches\rexglue-sdk.patch"
$index = Join-Path ([IO.Path]::GetTempPath()) "rexglue-sdk-patch.index"
Remove-Item $index -ErrorAction SilentlyContinue
$env:GIT_INDEX_FILE = $index
try {
    & git -C $sdk read-tree HEAD
    & git -C $sdk add -A -- .
    # (submodules whose symlinks Windows checked out as files show as changed: not part of the patch)
    New-Item -ItemType Directory -Force (Split-Path $out -Parent) | Out-Null
    & git -C $sdk diff --cached --binary "--output=$out" HEAD -- . ':!thirdparty/libmspack' ':!thirdparty/moltenvk' ':!thirdparty/o1heap'
    if ($LASTEXITCODE -ne 0) { throw "git diff failed" }
} finally {
    Remove-Item Env:\GIT_INDEX_FILE
    Remove-Item $index -ErrorAction SilentlyContinue
}
"{0}: {1} files" -f $out, (Select-String -Path $out -Pattern '^diff --git' | Measure-Object).Count
