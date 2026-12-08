# Checks a running WolfClip: API, security rules, burst merging and the saved clip.
# Usage: powershell -ExecutionPolicy Bypass -File scripts\smoke-test.ps1 [-Port 47800] [-SkipClip]
# Works in Windows PowerShell 5.1 and PowerShell 7. Exit code = number of failed checks.
param(
  [int]$Port = 47800,
  [switch]$SkipClip
)

$ErrorActionPreference = "Stop"
$script:failed = 0

function Check([string]$name, [bool]$ok, [string]$detail = "") {
  if ($ok) { Write-Host "PASS  $name" -ForegroundColor Green }
  else { Write-Host "FAIL  $name $detail" -ForegroundColor Red; $script:failed++ }
}

# Raw HTTP over TCP so Host and Origin can be set freely.
function Http([string]$method, [string]$path, [hashtable]$headers = @{}, [string]$body = "") {
  $client = New-Object System.Net.Sockets.TcpClient("127.0.0.1", $Port)
  try {
    $stream = $client.GetStream()
    $stream.ReadTimeout = 5000
    if (-not $headers.ContainsKey("Host")) { $headers["Host"] = "127.0.0.1:$Port" }
    $bytes = [Text.Encoding]::UTF8.GetBytes($body)
    $req = "$method $path HTTP/1.1`r`n"
    foreach ($k in $headers.Keys) { $req += "${k}: $($headers[$k])`r`n" }
    $req += "Content-Length: $($bytes.Length)`r`nConnection: close`r`n`r`n"
    $head = [Text.Encoding]::ASCII.GetBytes($req)
    $stream.Write($head, 0, $head.Length)
    if ($bytes.Length) { $stream.Write($bytes, 0, $bytes.Length) }
    $reader = New-Object System.IO.StreamReader($stream)
    $raw = $reader.ReadToEnd()
  } finally { $client.Close() }
  $split = $raw.IndexOf("`r`n`r`n")
  $headText = $raw.Substring(0, $split)
  $lines = $headText -split "`r`n"
  $resp = @{ Status = [int]($lines[0] -split " ")[1]; Headers = @{}; Body = $raw.Substring($split + 4) }
  foreach ($l in $lines[1..($lines.Length - 1)]) {
    $i = $l.IndexOf(":")
    if ($i -gt 0) { $resp.Headers[$l.Substring(0, $i).Trim().ToLower()] = $l.Substring($i + 1).Trim() }
  }
  return $resp
}

Write-Host "WolfClip smoke test on 127.0.0.1:$Port"

# 1. Status
$r = Http "GET" "/status"
Check "GET /status returns 200" ($r.Status -eq 200) "got $($r.Status)"
$status = $r.Body | ConvertFrom-Json
Write-Host ("      recording={0} hooked={1} encoder={2} resolution={3} fps={4} buffered={5}/{6}s error='{7}'" -f `
  $status.recording, $status.hooked, $status.encoder, $status.resolution, $status.fps,
  $status.buffered_seconds, $status.buffer_seconds, $status.error)
foreach ($k in "recording", "encoder", "resolution", "buffer_seconds") {
  Check "status has '$k'" ($null -ne $status.$k)
}

# 2. Bound to loopback only
$listen = Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue
Check "listening socket exists" ($null -ne $listen)
Check "bound to 127.0.0.1 only" (@($listen | Where-Object { $_.LocalAddress -ne "127.0.0.1" }).Count -eq 0) `
  ("addresses: " + (($listen | ForEach-Object LocalAddress) -join ", "))

# 3. Security rules
$r = Http "GET" "/status" @{ "Origin" = "https://evil.example" }
Check "foreign Origin rejected (403)" ($r.Status -eq 403) "got $($r.Status)"
$r = Http "GET" "/status" @{ "Host" = "evil.example" }
Check "foreign Host rejected (403)" ($r.Status -eq 403) "got $($r.Status)"
$nui = "https://cfx-nui-wolfclip_trigger"
$r = Http "OPTIONS" "/clip" @{ "Origin" = $nui; "Access-Control-Request-Method" = "POST";
  "Access-Control-Request-Private-Network" = "true" }
Check "NUI preflight allowed (204)" ($r.Status -eq 204) "got $($r.Status)"
Check "preflight echoes NUI origin" ($r.Headers["access-control-allow-origin"] -eq $nui)
Check "preflight allows private network" ($r.Headers["access-control-allow-private-network"] -eq "true")
$r = Http "GET" "/status" @{ "Origin" = $nui }
Check "NUI origin GET allowed" ($r.Status -eq 200 -and $r.Headers["access-control-allow-origin"] -eq $nui)

# 4. Burst of 3 triggers -> exactly one clip
if ($SkipClip) { Write-Host "SKIP  clip save (-SkipClip)" }
elseif (-not $status.recording) {
  Write-Host "SKIP  clip save: buffer not recording (game not hooked, or no encoder). error='$($status.error)'" -ForegroundColor Yellow
} else {
  $cfgPath = Join-Path $env:APPDATA "WolfClip\config.json"
  $cfg = Get-Content $cfgPath -Raw | ConvertFrom-Json
  $dir = if ($cfg.clip_dir) { $cfg.clip_dir } else { Join-Path ([Environment]::GetFolderPath("MyVideos")) "WolfClip" }
  # Keys missing from config.json mean the default.
  $ext = if ($cfg.container) { [string]$cfg.container } else { "mp4" }
  if ($ext -eq "mov" -and $status.codec -eq "av1") { $ext = "mp4" }
  $faststart = if ($null -eq $cfg.mp4_faststart) { $true } else { [bool]$cfg.mp4_faststart }
  $start = Get-Date
  for ($i = 0; $i -lt 3; $i++) {
    $r = Http "POST" "/clip" @{ "Content-Type" = "text/plain"; "Origin" = $nui } '{"reason":"smoke"}'
    Check "POST /clip #$($i + 1) accepted" ($r.Status -eq 200) "got $($r.Status) $($r.Body)"
    Start-Sleep -Milliseconds 300
  }
  $wait = [int]$cfg.post_roll_ms / 1000 + 15
  Write-Host "      waiting up to $wait s for the clip in $dir"
  $new = @()
  for ($t = 0; $t -lt $wait; $t++) {
    Start-Sleep 1
    $new = @(Get-ChildItem $dir -Filter "*.$ext" -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $start })
    $s = (Http "GET" "/status").Body | ConvertFrom-Json
    if ($new.Count -ge 1 -and -not $s.clip_pending -and $t -ge 3) { break }
  }
  Start-Sleep 3   # catch a wrongly-split second clip
  $new = @(Get-ChildItem $dir -Filter "*.$ext" -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $start })
  Check "burst of 3 triggers saved exactly 1 clip" ($new.Count -eq 1) "found $($new.Count)"
  if ($new.Count -ge 1) {
    $clip = $new[0]
    Write-Host "      $($clip.Name)  $([math]::Round($clip.Length / 1MB, 1)) MB"
    Check "clip name carries the reason" ($clip.Name -like "*smoke*.$ext")
    $staging = @(Get-ChildItem (Join-Path $dir ".saving") -Force -File -ErrorAction SilentlyContinue)
    Check "nothing left in the .saving folder" ($staging.Count -eq 0) "found $($staging.Count)"
    $damaged = @(Get-ChildItem (Join-Path $dir "damaged") -File -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $start })
    Check "no clip moved to damaged" ($damaged.Count -eq 0) "found $($damaged.Count)"
    if ($ext -ne "mkv") {
      # Top-level box order: with fast start the moov index comes before mdat.
      $fs = [IO.File]::OpenRead($clip.FullName); $br = New-Object IO.BinaryReader($fs)
      $order = @(); $pos = 0L
      while ($pos -lt $fs.Length -and $order.Count -lt 20) {
        $fs.Position = $pos; $b = $br.ReadBytes(16)
        $len = [long](([uint32]$b[0] -shl 24) -bor ([uint32]$b[1] -shl 16) -bor ([uint32]$b[2] -shl 8) -bor $b[3])
        $type = [Text.Encoding]::ASCII.GetString($b, 4, 4)
        if ($len -eq 1) { $len = 0L; for ($k = 8; $k -lt 16; $k++) { $len = ($len -shl 8) -bor $b[$k] } }
        if ($len -eq 0) { $len = $fs.Length - $pos }
        $order += $type; $pos += $len
      }
      $fs.Close()
      Write-Host "      boxes: $($order -join ' ')"
      $mi = [array]::IndexOf($order, "moov"); $di = [array]::IndexOf($order, "mdat")
      if ($faststart) { Check "fast start: moov before mdat" ($mi -ge 0 -and $mi -lt $di) }
      else { Check "no fast start: moov after mdat" ($mi -gt $di) }
    }
    $ffprobe = Get-Command ffprobe -ErrorAction SilentlyContinue
    if ($ffprobe) {
      $probe = & ffprobe -v error -show_entries "stream=codec_type,codec_name,width,height,avg_frame_rate,channels:format=duration" -of json $clip.FullName | ConvertFrom-Json
      $v = @($probe.streams | Where-Object codec_type -eq "video")
      $a = @($probe.streams | Where-Object codec_type -eq "audio")
      Write-Host ("      video: {0} {1}x{2} {3}; audio tracks: {4}; duration {5}s" -f $v[0].codec_name,
        $v[0].width, $v[0].height, $v[0].avg_frame_rate, $a.Count, [math]::Round([double]$probe.format.duration, 1))
      Check "clip has 1 video stream" ($v.Count -eq 1)
      # Keys missing from config.json mean the default (true).
      $desk = if ($null -eq $cfg.desktop_audio) { $true } else { [bool]$cfg.desktop_audio }
      $mic = if ($null -eq $cfg.mic_audio) { $true } else { [bool]$cfg.mic_audio }
      $mixed = if ($null -eq $cfg.mixed_audio_track) { $true } else { [bool]$cfg.mixed_audio_track }
      $wantAudio = [int]$desk + [int]$mic
      if ($desk -and $mic -and $mixed) { $wantAudio = 3 }  # mix + desktop + mic
      Check "clip has $wantAudio audio track(s)" ($a.Count -eq $wantAudio) "found $($a.Count)"
      Check "clip resolution matches status" ("$($v[0].width)x$($v[0].height)" -eq $status.resolution) `
        "clip $($v[0].width)x$($v[0].height), status $($status.resolution)"
    } else {
      Write-Host "SKIP  stream checks: ffprobe not on PATH" -ForegroundColor Yellow
    }
  }
}

# Screenshot: full canvas resolution, written whole (no .part left behind).
$cfg2 = Get-Content (Join-Path $env:APPDATA "WolfClip\config.json") -Raw | ConvertFrom-Json
$shotDir = if ($cfg2.screenshot_dir) { $cfg2.screenshot_dir } else {
  $cd = if ($cfg2.clip_dir) { $cfg2.clip_dir } else { Join-Path ([Environment]::GetFolderPath("MyVideos")) "WolfClip" }
  Join-Path $cd "Screenshots" }
$shotExt = if ($cfg2.screenshot_format) { [string]$cfg2.screenshot_format } else { "png" }
$st = (Http "GET" "/status").Body | ConvertFrom-Json
if ($cfg2.record_only_when_hooked -ne $false -and -not $st.hooked) {
  Write-Host "SKIP  screenshot: game not hooked and record_only_when_hooked is on" -ForegroundColor Yellow
} else {
  $t0 = Get-Date
  $r = Http "POST" "/screenshot" @{ "Content-Type" = "text/plain" } ""
  Check "POST /screenshot accepted" ($r.Status -eq 200) "got $($r.Status)"
  $shot = $null
  for ($t = 0; $t -lt 10 -and -not $shot; $t++) {
    Start-Sleep 1
    $shot = Get-ChildItem $shotDir -Filter "*.$shotExt" -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTime -gt $t0 } | Select-Object -First 1
  }
  Check "screenshot file written" ($null -ne $shot)
  if ($shot) {
    Add-Type -AssemblyName System.Drawing
    $img = [System.Drawing.Image]::FromFile($shot.FullName)
    $size = "$($img.Width)x$($img.Height)"; $img.Dispose()
    Write-Host "      $($shot.Name)  $size  $([math]::Round($shot.Length / 1KB)) KB"
    Check "screenshot is full canvas size" ($size -eq $st.canvas) "image $size, canvas $($st.canvas)"
    $parts = @(Get-ChildItem $shotDir -Filter "*.part" -ErrorAction SilentlyContinue)
    Check "no partial screenshot files" ($parts.Count -eq 0) "found $($parts.Count)"
  }
}

Write-Host ""
if ($script:failed) { Write-Host "$script:failed check(s) failed" -ForegroundColor Red }
else { Write-Host "All checks passed" -ForegroundColor Green }
exit $script:failed
