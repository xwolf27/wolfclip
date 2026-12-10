# Fetches everything WolfClip builds and runs against:
#   third_party/obs/runtime   trimmed OBS release runtime (bin/64bit, core/<plugin>, data/libobs)
#   third_party/obs/src       OBS source at the same tag (headers)
#   third_party/obs/lib       obs.lib import library generated from obs.dll
#   third_party/httplib.h     cpp-httplib single header
#
# Usage (any PowerShell, VS 2022 with the C++ workload installed):
#   powershell -ExecutionPolicy Bypass -File scripts\fetch-obs.ps1            # latest stable OBS
#   powershell -ExecutionPolicy Bypass -File scripts\fetch-obs.ps1 -Version 33.0.3
param(
  [string]$Version = "latest",
  [string]$HttplibVersion = "v0.70.0",
  [switch]$Force
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"   # Invoke-WebRequest is 10x faster without the progress bar

$root = Split-Path $PSScriptRoot -Parent
$tp = Join-Path $root "third_party"
$obsDir = Join-Path $tp "obs"
$runtime = Join-Path $obsDir "runtime"
$src = Join-Path $obsDir "src"
$libDir = Join-Path $obsDir "lib"
New-Item -ItemType Directory -Force $obsDir, $libDir | Out-Null

# ---------------------------------------------------------------- 1. Resolve version
$headers = @{ "User-Agent" = "wolfclip-fetch"; "Accept" = "application/vnd.github+json" }
# CI runners share an IP address, so anonymous API calls get rate limited there.
if ($env:GITHUB_TOKEN) { $headers["Authorization"] = "Bearer $env:GITHUB_TOKEN" }
if ($Version -eq "latest") {
  $rel = Invoke-RestMethod "https://api.github.com/repos/obsproject/obs-studio/releases/latest" -Headers $headers
} else {
  $rel = Invoke-RestMethod "https://api.github.com/repos/obsproject/obs-studio/releases/tags/$Version" -Headers $headers
}
$Version = $rel.tag_name
Write-Host "OBS version: $Version"

$assetName = "OBS-Studio-$Version-Windows-x64.zip"
$asset = $rel.assets | Where-Object { $_.name -eq $assetName }
if (-not $asset) { throw "Release $Version has no asset named $assetName" }

$stamp = Join-Path $obsDir "VERSION"
$have = if (Test-Path $stamp) { (Get-Content $stamp -Raw).Trim() } else { "" }
# Wipe only when a different version was fetched before. An empty stamp means a
# first run or one that stopped early: keep the parts that already finished.
if ($Force -or ($have -and $have -ne $Version)) {
  if (Test-Path $runtime) { Remove-Item -Recurse -Force $runtime }
  if (Test-Path $src) { Remove-Item -Recurse -Force $src }
  Get-ChildItem $libDir -ErrorAction SilentlyContinue | Remove-Item -Force
}

# A runtime fetched before NVIDIA support has no obs-nvenc: fetch it again.
if ((Test-Path $runtime) -and -not (Test-Path (Join-Path $runtime "core\obs-nvenc"))) {
  Remove-Item -Recurse -Force $runtime
}

# ---------------------------------------------------------------- 2. Runtime binaries
if (-not (Test-Path (Join-Path $runtime "bin\64bit\obs.dll"))) {
  $zip = Join-Path $env:TEMP $assetName
  Write-Host "Downloading $($asset.browser_download_url)"
  Invoke-WebRequest $asset.browser_download_url -OutFile $zip -Headers @{ "User-Agent" = "wolfclip-fetch" }

  if ($asset.digest -and $asset.digest.StartsWith("sha256:")) {
    $want = $asset.digest.Substring(7).ToLower()
    $got = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLower()
    if ($want -ne $got) { throw "SHA-256 mismatch for $assetName (expected $want, got $got)" }
    Write-Host "SHA-256 verified"
  } else {
    Write-Warning "GitHub returned no digest for $assetName; skipping hash check"
  }

  $tmp = Join-Path $env:TEMP "obs-$Version-x64"
  if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
  Expand-Archive $zip -DestinationPath $tmp -Force

  # OBS 33 layout: bin/64bit (core + exes), core/<plugin>/<plugin>.dll + data, data/libobs.
  if (-not (Test-Path (Join-Path $tmp "core"))) {
    throw "Unexpected archive layout (no core/ folder). OBS changed its packaging; update this script."
  }

  # Keep only what WolfClip loads. The dependency closure was computed from the
  # PE import tables of obs.dll, the AMD-era plugins, obs-ffmpeg-mux.exe and
  # obs-amf-test.exe; patterns cover version suffixes (avcodec-62 etc).
  $binKeep = @(
    "obs.dll", "libobs-d3d11.dll", "libobs-winrt.dll", "w32-pthreads.dll", "zlib.dll",
    "av*.dll", "sw*.dll", "libx264-*.dll", "librist.dll", "srt.dll", "libcurl.dll",
    "obs-ffmpeg-mux.exe", "obs-amf-test.exe", "obs-nvenc-test.exe"
  )
  $plugins = @("win-capture", "win-wasapi", "obs-ffmpeg", "obs-nvenc")

  $binOut = Join-Path $runtime "bin\64bit"
  New-Item -ItemType Directory -Force $binOut | Out-Null
  foreach ($pat in $binKeep) {
    $hits = Get-ChildItem (Join-Path $tmp "bin\64bit") -Filter $pat
    if (-not $hits) { throw "Runtime file '$pat' not found in $assetName" }
    $hits | Copy-Item -Destination $binOut
  }
  foreach ($p in $plugins) {
    $from = Join-Path $tmp "core\$p"
    if (-not (Test-Path $from)) { throw "Plugin $p missing from $assetName" }
    Copy-Item $from -Destination (Join-Path $runtime "core\$p") -Recurse
  }
  New-Item -ItemType Directory -Force (Join-Path $runtime "data") | Out-Null
  Copy-Item (Join-Path $tmp "data\libobs") -Destination (Join-Path $runtime "data\libobs") -Recurse
  # Debug symbols are not needed at runtime and are most of the size.
  Get-ChildItem $runtime -Recurse -Filter *.pdb | Remove-Item -Force

  Remove-Item -Recurse -Force $tmp
  Remove-Item -Force $zip
  $mb = [math]::Round(((Get-ChildItem $runtime -Recurse | Measure-Object Length -Sum).Sum / 1MB), 1)
  Write-Host "Runtime ready: $runtime ($mb MB)"
}

# ---------------------------------------------------------------- 3. Headers from the matching tag
if (-not (Test-Path (Join-Path $src "libobs\obs.h"))) {
  Write-Host "Cloning obs-studio at $Version (shallow, no submodules)"
  git -c advice.detachedHead=false clone --depth 1 --branch $Version https://github.com/obsproject/obs-studio.git $src
  if ($LASTEXITCODE -ne 0) { throw "git clone failed" }
}

# ---------------------------------------------------------------- 4. obs.lib import library
$obsLib = Join-Path $libDir "obs.lib"
if (-not (Test-Path $obsLib)) {
  $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
  if (-not (Test-Path $vswhere)) { throw "vswhere.exe not found. Install Visual Studio 2022 with the C++ workload." }
  $libExe = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
    -find "VC\Tools\MSVC\**\bin\Hostx64\x64\lib.exe" | Select-Object -First 1
  if (-not $libExe) { throw "lib.exe not found. Install the 'MSVC v143 x64/x86 build tools' component." }
  $dumpbin = Join-Path (Split-Path $libExe) "dumpbin.exe"

  $dll = Join-Path $runtime "bin\64bit\obs.dll"
  $def = Join-Path $libDir "obs.def"
  $names = & $dumpbin /nologo /exports $dll | ForEach-Object {
    # "    ordinal hint RVA      name"  e.g. "     12    B 0001A2C0 obs_startup"
    if ($_ -match '^\s+\d+\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]{8}\s+(\S+)') { $Matches[1] }
  }
  if (-not $names -or $names.Count -lt 500) { throw "dumpbin found only $($names.Count) exports in obs.dll" }
  @("LIBRARY obs.dll", "EXPORTS") + $names | Set-Content -Encoding ascii $def
  & $libExe /nologo /def:$def /out:$obsLib /machine:x64
  if ($LASTEXITCODE -ne 0) { throw "lib.exe failed" }
  Write-Host "Import library: $obsLib ($($names.Count) exports)"
}

# ---------------------------------------------------------------- 5. cpp-httplib
$httplib = Join-Path $tp "httplib.h"
if ($Force -or -not (Test-Path $httplib) -or -not (Select-String -Path $httplib -SimpleMatch "CPPHTTPLIB_VERSION `"$($HttplibVersion.TrimStart('v'))`"" -Quiet)) {
  Invoke-WebRequest "https://raw.githubusercontent.com/yhirose/cpp-httplib/$HttplibVersion/httplib.h" -OutFile $httplib
  Write-Host "cpp-httplib $HttplibVersion -> $httplib"
}

Set-Content $stamp $Version
Write-Host ""
Write-Host "Done. Next:"
Write-Host "  cmake -B build -G `"Visual Studio 17 2022`" -A x64"
Write-Host "  cmake --build build --config Release"
Write-Host "  build\dist\Release\bin\64bit\wolfclip.exe"
