# Fetches an OBS release (runtime DLLs, plugins, data) and matching source headers.
# Usage: powershell -ExecutionPolicy Bypass -File scripts\fetch-obs.ps1 -Version 31.0.0
param([string]$Version = "31.0.0")

$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
$tp   = Join-Path $root "third_party\obs"
$out  = Join-Path $root "build\Release"
New-Item -ItemType Directory -Force $tp, $out | Out-Null

# 1. Runtime binaries
$zip = Join-Path $env:TEMP "obs-$Version.zip"
$url = "https://github.com/obsproject/obs-studio/releases/download/$Version/OBS-Studio-$Version-Windows-x64.zip"
Write-Host "Downloading $url"
Invoke-WebRequest $url -OutFile $zip
Expand-Archive $zip -DestinationPath $out -Force

# Trim plugins you do not need (keeps the install small and startup fast).
$keep = @("win-capture","win-wasapi","obs-ffmpeg","obs-outputs","image-source")
Get-ChildItem (Join-Path $out "obs-plugins\64bit") -Filter *.dll |
  Where-Object { $keep -notcontains $_.BaseName } | Remove-Item

# 2. Headers from the matching tag
if (-not (Test-Path (Join-Path $tp "src"))) {
  git clone --depth 1 --branch $Version https://github.com/obsproject/obs-studio.git (Join-Path $tp "src")
}

# 3. Import library from obs.dll (needs VS Developer PowerShell for dumpbin/lib)
$lib = Join-Path $tp "lib"
New-Item -ItemType Directory -Force $lib | Out-Null
$dll = Join-Path $out "bin\64bit\obs.dll"
$def = Join-Path $lib "obs.def"
"EXPORTS" | Set-Content $def
dumpbin /exports $dll | ForEach-Object {
  if ($_ -match '^\s+\d+\s+[0-9A-F]+\s+[0-9A-F]+\s+(\S+)') { $Matches[1] }
} | Add-Content $def
lib /def:$def /out:(Join-Path $lib "obs.lib") /machine:x64

Write-Host "Done. Add third_party\httplib.h, then run cmake."
