# Smoke test of a shipped Windows zip on this machine's GPU (docs/specs/SPEC-release-flow.md 4.3): extract it
# to a temporary folder, start ALBW.exe with isolated HOME / save / state folders, and require the title
# screen at a given frame. Live saves and settings are never touched (AGENTS.md section 7).
#
#   pwsh tools/smoke_release_windows.ps1 -Zip <ALBW-windows-vX.Y.Z-experimental.zip> [-Version X.Y.Z] [-Frame 900] [-TimeoutSec 180]
#
# Exit status: 0 = pass, 1 = fail, 2 = usage / setup (ALBW already running, no ROM).
param(
    [Parameter(Mandatory = $true)][string]$Zip,
    [string]$Version = '',
    [int]$Frame = 900,
    [int]$TimeoutSec = 180,
    [string]$Rom = $env:ALBW_ROM
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if (-not $Version) { $Version = (Get-Content (Join-Path $repo 'VERSION') -TotalCount 1).Trim() }
if (-not (Test-Path $Zip)) { Write-Host "smoke: no zip at $Zip"; exit 2 }
if (-not $Rom) {
    $cfg = Join-Path $env:USERPROFILE '.config/albw-port/rom_path'
    if (Test-Path $cfg) { $Rom = (Get-Content $cfg -TotalCount 1).Trim() }
}
if (-not $Rom -or -not (Test-Path -LiteralPath $Rom)) { Write-Host 'smoke: no ROM (-Rom, ALBW_ROM or ~/.config/albw-port/rom_path)'; exit 2 }
# never two GPU instances, never a player's running game
$running = Get-Process -Name 'ALBW*' -ErrorAction SilentlyContinue
if ($running) { Write-Host "smoke: ALBW is running (pid $($running.Id -join ', ')): close it first"; exit 2 }

$work = Join-Path ([IO.Path]::GetTempPath()) ("albw-smoke-win-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$app = Join-Path $work 'app'; $home_ = Join-Path $work 'home'; $shots = Join-Path $work 'shots'
New-Item -ItemType Directory -Force -Path $app, $home_, $shots, (Join-Path $work 'save'), (Join-Path $work 'states') | Out-Null
Expand-Archive -LiteralPath $Zip -DestinationPath $app
$exe = Get-ChildItem -Path $app -Recurse -Filter 'ALBW.exe' | Select-Object -First 1
if (-not $exe) { Write-Host 'smoke: no ALBW.exe in the zip'; exit 1 }

$psi = [Diagnostics.ProcessStartInfo]::new($exe.FullName)
$psi.ArgumentList.Add('--rom'); $psi.ArgumentList.Add($Rom)
$psi.WorkingDirectory = $exe.DirectoryName
$psi.UseShellExecute = $false
$envs = @{
    HOME = $home_; ALBW_SAVE_DIR = (Join-Path $work 'save'); ALBW_STATE_DIR = (Join-Path $work 'states')
    ALBW_LAYOUT_CFG = (Join-Path $home_ 'layout.cfg'); ALBW_PROGRAM_CACHE = (Join-Path $work 'prog')
    ALBW_PROGRAM_BIN = (Join-Path $work 'progbin'); ALBW_TEXTURE_PACK = (Join-Path $work 'none')
    ALBW_SHOT = "$Frame"; ALBW_SHOT_DIR = $shots; ALBW_NO_UPDATE_CHECK = '1'; ALBW_NO_POPUP = '1'; ALBW_AUDIO = '0'
}
foreach ($k in $envs.Keys) { $psi.Environment[$k] = $envs[$k] }
$sw = [Diagnostics.Stopwatch]::StartNew()
$p = [Diagnostics.Process]::Start($psi)
$bottom = Join-Path $shots "shot_${Frame}_bottom.ppm"
while (-not $p.HasExited -and $sw.Elapsed.TotalSeconds -lt $TimeoutSec) {
    if ((Test-Path $bottom) -and (Get-Item $bottom).Length -gt 0) { Start-Sleep 2; break }
    Start-Sleep 2
}
$exited = $p.HasExited; $code = if ($exited) { $p.ExitCode } else { $null }
if (-not $p.HasExited) { $p.Kill($true); $p.WaitForExit(10000) | Out-Null }
Get-Process -Name 'ALBW*' -ErrorAction SilentlyContinue | Where-Object { $_.Path -like "$work*" } | Stop-Process -Force
$secs = [int]$sw.Elapsed.TotalSeconds

# report next to the Linux one: build/release/smoke-windows/
$report = Join-Path $repo 'build/release/smoke-windows'
Remove-Item -Recurse -Force $report -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $report | Out-Null
$log = Join-Path $exe.DirectoryName 'albw.log'
if (Test-Path $log) { Copy-Item $log $report }
Copy-Item (Join-Path $shots '*.ppm') $report -ErrorAction SilentlyContinue

$why = @()
$top = Join-Path $shots "shot_${Frame}_top.ppm"
if (-not ((Test-Path $top) -and (Test-Path $bottom))) { $why += "no screenshots at frame $Frame within ${TimeoutSec}s" }
if ($exited) { $why += "ALBW.exe exited early (code $code)" }
$colours = 0
if (Test-Path $top) {
    # distinct colours in a 1-in-97 pixel sample (v0.5.0's title screen: ~958)
    $b = [IO.File]::ReadAllBytes($top); $nl = 0; $i = 0
    while ($nl -lt 3) { if ($b[$i] -eq 10) { $nl++ }; $i++ }
    $set = [Collections.Generic.HashSet[int]]::new()
    for ($j = $i; $j + 2 -lt $b.Length; $j += 3 * 97) { [void]$set.Add(($b[$j] -shl 16) -bor ($b[$j + 1] -shl 8) -bor $b[$j + 2]) }
    $colours = $set.Count
    if ($colours -lt 100) { $why += "top screen nearly blank ($colours colours)" }
}
$vf = Join-Path $exe.DirectoryName 'VERSION'
$zv = if (Test-Path $vf) { (Get-Content $vf -TotalCount 1).Trim() } else { '' }
if ($zv -ne $Version) { $why += "the zip's VERSION is '$zv', not $Version" }
$text = if (Test-Path $log) { Get-Content $log -Raw } else { '' }
if (-not $text) { $why += 'no albw.log next to ALBW.exe' }
if ($text -notmatch 'OpenGL renderer ready') { $why += 'renderer never ready' }
$bad = [regex]::Match($text, 'stub .*called|runtime_fatal|Segmentation|SIGSEGV|SIGABRT|Aborted|EXCEPTION_[A-Z_]+')
if ($bad.Success) { $why += "log: $($bad.Value)" }
$gl = [regex]::Match($text, 'GL: [^\r\n]+').Value
$verdict = if ($why.Count -eq 0) { "PASS windows v$Version (${secs}s, top screen $colours colours) $gl" }
           else { "FAIL windows v$Version (${secs}s)`n" + (($why | ForEach-Object { "  - $_" }) -join "`n") }
$verdict | Tee-Object -FilePath (Join-Path $report 'verdict.txt')
Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
if ($why.Count -eq 0) { exit 0 } else { exit 1 }
