# Dev launch for the FIFA 10 recomp (modelled on fifa09-recomp's run.ps1).
#   .\run.ps1                -> 1280x720 window, game data from the G: dump
#   .\run.ps1 -Fullscreen    -> fullscreen
#   .\run.ps1 -Scale 2       -> 2x internal resolution
#   .\run.ps1 -Wait          -> block until the game exits
#   .\run.ps1 -Readback none -> CPU readback of render-to-texture results: fast (default), some, full, none
#   .\run.ps1 -NoEdramClamp  -> turn off the EDRAM no-wrap workaround (A/B testing black scenes)
#   .\run.ps1 -Online        -> report a LIVE connection and send EA server lookups to -Server (default 127.0.0.1)
#                               with gamertag -Gamertag; -NetLog also logs every socket call / packet
#                               Each gamertag gets its own stable Xbox ID (XUID), derived from the name,
#                               unless -Xuid <hex> is given. Players on the same server need different gamertags.
#   .\run.ps1 -Online -Server 203.0.113.5 -Gamertag Alice   -> play on someone else's server
#   .\run.ps1 -Online -Gamertag P1;  .\run.ps1 -Online -Gamertag P2 -Instance 2
#                            -> two copies on ONE PC (instance 2 shifts its game ports by 100)
param([int]$Scale = 1, [string]$LogLevel = "info", [string]$Readback = "fast", [switch]$NoEdramClamp, [switch]$Online, [string]$Server = "127.0.0.1", [string]$Gamertag = "Player", [string]$Xuid = "", [int]$Instance = 1, [switch]$NetLog, [switch]$Fullscreen, [switch]$Wait, [switch]$NoMods, [switch]$Relay, [string[]]$Extra = @(),
      [string]$Data = "G:\FIFA Soccer 10 (USA) (En,Fr,Es)\FIFA Soccer 10 Extracted Files\FIFA Soccer 10 (USA) (En,Fr,Es)")
$run = Join-Path $PSScriptRoot "out\build\release"
$logName = if ($Instance -gt 1) { "run$Instance.log" } else { "run.log" }
Remove-Item (Join-Path $run $logName), (Join-Path $run "probe_trace.log") -ErrorAction SilentlyContinue
# Resolution / display mode come from the in-game PC SETTINGS screen (saved to fifa10.toml) once it
# has been used; the command line would override them, so they are only passed when asked for
# explicitly (-Scale / -Fullscreen) or before PC SETTINGS has saved anything.
$toml = Join-Path $run "fifa10.toml"
$managed = (Test-Path $toml) -and ((Get-Content $toml -Raw) -match "# --- PC SETTINGS")
$screen = if ($Fullscreen) { @("--fullscreen") } elseif (-not $managed) { @("--no-fullscreen", "--window_width=1280", "--window_height=720") } else { @() }
$scaleArg = if ($PSBoundParameters.ContainsKey("Scale") -or -not $managed) { @("--resolution_scale=$Scale") } else { @() }
$args0 = @("`"--game_data_root=$Data`"", "--gpu_plugin=xenos", "--readback_resolve=$Readback", "--edram_ownership_no_wrap=$(if ($NoEdramClamp) {'false'} else {'true'})",
           "--log_level=$LogLevel", "--log_file=$logName") + $scaleArg + $screen
if ($Online) {
  if (-not $Xuid) {
    # Stable per-gamertag ID: first 11 hex digits of MD5(lower-case gamertag).
    $md5 = [System.Security.Cryptography.MD5]::Create()
    $hash = $md5.ComputeHash([System.Text.Encoding]::UTF8.GetBytes($Gamertag.ToLowerInvariant()))
    $Xuid = ([System.BitConverter]::ToString($hash) -replace '-', '').Substring(0, 11)
  }
  $args0 += @("--online_enabled=true", "--online_server_ip=$Server", "--user_gamertag=$Gamertag", "--user_xuid=$Xuid")
  # -Relay: match traffic through the server's relay (UDP 3658), as the launcher does for internet play
  if ($Relay) { $args0 += @("--online_relay=${Server}:3658") }
}
if ($Online) {
  # Same-PC testing: instance 1 reaches the other copy on ports +100, instance 2 binds on +100.
  if ($Instance -gt 1) { $args0 += @("--online_port_offset=100", "--online_peer_port_offset=0") }
  else { $args0 += @("--online_port_offset=0", "--online_peer_port_offset=100") }
}
$mods = Join-Path $PSScriptRoot "..\mods\out"
if (-not $NoMods -and (Test-Path $mods)) { $args0 += @("`"--mod_data_root=$((Resolve-Path $mods).Path)`"") }
if ($NetLog) { $args0 += @("--net_packet_log=true"); $env:FIFA10_PROBES = "1" }
Start-Process "$run\fifa10.exe" -WorkingDirectory $run -ArgumentList ($args0 + $Extra) -Wait:$Wait
