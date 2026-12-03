# Runs codegen repeatedly; every "UnresolvedCall ... target not in any function" is added
# as a function entry to the module's overrides file, until analysis passes.
param(
  [string]$Sdk = "$PSScriptRoot\..\sdk-bin\win-amd64\bin\rexglue.exe",
  [string]$Project = "$PSScriptRoot\..\game",
  [string]$Target = "fifadllzf",
  [string]$Overrides = "fifadllzf_overrides.toml",
  [int]$MaxRounds = 15
)
$ErrorActionPreference = "Continue"
Set-Location $Project
$ovr = Join-Path $Project $Overrides
if (-not (Test-Path $ovr)) { "[functions]" | Set-Content $ovr -Encoding ascii }
$known = @{}
foreach ($l in Get-Content $ovr) { if ($l -match '^(0x[0-9A-Fa-f]+)\s*=') { $known[$Matches[1].ToUpper()] = $true } }

for ($round = 1; $round -le $MaxRounds; $round++) {
  $out = & $Sdk codegen fifa10_manifest.toml --target $Target --ignore-stamp 2>&1 | Out-String
  # Import thunks are emitted by the SDK; an override on one only breaks the link.
  $outranked = [regex]::Matches($out, '\[functions\] (0x[0-9A-F]{8}) outranked by import') | ForEach-Object { $_.Groups[1].Value.ToUpper() }
  if ($outranked) {
    foreach ($file in 'fifa10_overrides.toml', $Overrides) {
      $path = Join-Path $Project $file
      $lines = Get-Content $path
      $kept = $lines | Where-Object { -not ($_ -match '^(0x[0-9A-Fa-f]+)\s*=' -and ($outranked -contains $Matches[1].ToUpper())) }
      if ($kept.Count -ne $lines.Count) { $kept | Set-Content $path -Encoding ascii; "removed $($lines.Count - $kept.Count) import-thunk overrides from $file" }
    }
    foreach ($a in $outranked) { $known.Remove($a) }
  }
  $targets = [regex]::Matches($out, '(?m)^\s+(0x[0-9A-F]{8}) from 0x[0-9A-F]{8}: .*target not in any function') | ForEach-Object { $_.Groups[1].Value.ToUpper() } | Sort-Object -Unique
  $new = @($targets | Where-Object { -not $known.ContainsKey($_) })
  if ($out -notmatch 'Analyze: found') { "round ${round}: analysis clean"; $out -split "`n" | Select-Object -Last 6; break }
  "round ${round}: $($targets.Count) unresolved, $($new.Count) new"
  if ($new.Count -eq 0) { "No new fixable errors; remaining output:"; $out -split "`n" | Select-Object -Last 40; break }
  foreach ($t in $new) { Add-Content $ovr "$t = {}" -Encoding ascii; $known[$t] = $true }
}
