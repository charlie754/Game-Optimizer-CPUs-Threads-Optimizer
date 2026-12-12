<#
Measures the front game's real frame rate while another game is closed, paused or running, so two
conditions can be compared on numbers instead of on an on-screen counter.

  measure-pause-ab.ps1 -Label closed -Note "practice range, cap 600"     take one sample
  measure-pause-ab.ps1 -Label paused -Note "practice range, cap 600"     take the other
  measure-pause-ab.ps1 -Compare                                          print them side by side

READ-ONLY. It changes no setting, process or game. Frame times come from Windows' own DXGI Present
events through an ETW session, which needs membership in "Performance Log Users", not elevation.
(NVIDIA's bundled PresentMon 2.0.12903 exits 1 with no text on this machine, also for --help.)

A sample counts as VALID only when the front game held the foreground in every reading and the
other game was in ONE state throughout: closed, fully suspended, or running.
#>
param(
    [string]$Label,
    [string]$Note = '',
    [string]$Front = 'Overwatch',
    [string]$Other = 'PBZ',
    [int]$Seconds = 15,
    [int]$DelaySeconds = 0,
    [string]$OutDir = (Join-Path $PSScriptRoot '..\build\pause-ab'),
    [switch]$Compare
)
$ErrorActionPreference = 'Stop'
$null = New-Item -ItemType Directory -Force $OutDir
$OutDir = (Resolve-Path $OutDir).Path

if ($Compare) {
    $rows = @(Get-ChildItem $OutDir -Filter 'sample-*.json' | Sort-Object LastWriteTime |
        ForEach-Object { Get-Content $_.FullName -Raw | ConvertFrom-Json })
    if ($rows.Count -eq 0) { "No samples in $OutDir"; exit 1 }
    $rows | Select-Object time, label, valid, fps, frameMsP50, frameMsP99, front3dPct,
        @{n='gpuMsPerFrame';e={ if ($_.fps) { [Math]::Round($_.front3dPct * 10 / $_.fps, 2) } }},
        otherState, otherDedicatedMiB, gpu0UsedMiB, note | Format-Table -AutoSize | Out-String -Width 220
    exit 0
}
if (-not $Label) { throw 'Give the sample a -Label (for example closed or paused), or use -Compare.' }

Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class PauseAb {
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    public static uint Foreground() { uint pid; GetWindowThreadProcessId(GetForegroundWindow(), out pid); return pid; }
}
'@

# The process that holds the game's memory: launchers and stubs share the image name.
function Find-Game([string]$name) {
    Get-Process -Name $name -ErrorAction SilentlyContinue | Sort-Object WorkingSet64 -Descending | Select-Object -First 1
}
function Get-OtherState {
    $p = Find-Game $Other
    if (-not $p) { return 'closed' }
    $threads = @($p.Threads)
    $suspended = @($threads | Where-Object { try { $_.ThreadState -eq 'Wait' -and $_.WaitReason -eq 'Suspended' } catch { $false } }).Count
    if ($threads.Count -gt 0 -and $suspended -eq $threads.Count) { return 'paused' }
    if ($suspended -eq 0) { return 'running' }
    return "partly suspended $suspended/$($threads.Count)"
}

$game = Find-Game $Front
if (-not $game) { throw "$Front is not running." }
$otherGame = Find-Game $Other
$otherId = if ($otherGame) { $otherGame.Id } else { 0 }
if ($DelaySeconds -gt 0) { "Sampling starts in $DelaySeconds s: bring $Front to the front."; Start-Sleep -Seconds $DelaySeconds }

# LUID -> adapter name, as Windows records it.
$adapters = @{}
foreach ($key in Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\DirectX\*' -ErrorAction SilentlyContinue) {
    if ($key.AdapterLuid) { $adapters['0x{0:x8}' -f [uint32]($key.AdapterLuid -band 0xFFFFFFFFL)] = $key.Description }
}

$etl = Join-Path $OutDir "frames-$PID.etl"
$session = "GOPauseAb$PID"
$started = Get-Date
$states = @(Get-OtherState)
$fronts = @()
$engine = @()
$memory = @()
$null = logman start $session -ets -p Microsoft-Windows-DXGI 0x8000000000000002 -bs 256 -nb 64 256 -o $etl
if ($LASTEXITCODE -ne 0) { throw "ETW session failed (logman exit $LASTEXITCODE)." }
try {
    $stop = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $stop) {
        $fronts += [PauseAb]::Foreground()
        $c = (Get-Counter -Counter '\GPU Engine(*)\Utilization Percentage', '\GPU Process Memory(*)\Dedicated Usage',
            '\GPU Process Memory(*)\Shared Usage' -SampleInterval 2 -MaxSamples 1 -ErrorAction SilentlyContinue).CounterSamples
        $engine += ($c | Where-Object { $_.Path -like '*gpu engine*' -and $_.InstanceName -like "pid_$($game.Id)_*engtype_3d" } |
            Measure-Object CookedValue -Sum).Sum
        $memory = @($c | Where-Object { $_.Path -like '*gpu process memory*' -and $_.CookedValue -gt 0 -and
            $_.InstanceName -match "^pid_($($game.Id)|$otherId)_" })
        $states += Get-OtherState
    }
} finally {
    $null = logman stop $session -ets
}
$ended = Get-Date
$fronts += [PauseAb]::Foreground()

$presents = @(Get-WinEvent -Path $etl -Oldest -ErrorAction SilentlyContinue | Where-Object { $_.Id -eq 42 })
Remove-Item $etl
$mine = @($presents | Where-Object { $_.ProcessId -eq $game.Id } |
    Group-Object { $_.Properties[0].Value } | Sort-Object Count -Descending | Select-Object -First 1 -ExpandProperty Group)
$gaps = @(for ($i = 1; $i -lt $mine.Count; ++$i) { ($mine[$i].TimeCreated - $mine[$i - 1].TimeCreated).TotalMilliseconds })
$sorted = @($gaps | Sort-Object)
function Get-Percentile([double]$q) { if ($sorted.Count) { [Math]::Round($sorted[[Math]::Min($sorted.Count - 1, [int]($sorted.Count * $q))], 2) } }
$span = if ($mine.Count -gt 1) { ($mine[-1].TimeCreated - $mine[0].TimeCreated).TotalSeconds } else { 0 }

function Get-Memory([int]$id, [string]$kind) {
    @($memory | Where-Object { $_.Path -like "*$kind usage" -and $_.InstanceName -like "pid_${id}_*" } | ForEach-Object {
        $luid = if ($_.InstanceName -match '_luid_0x[0-9a-f]+_(0x[0-9a-f]+)_') { $Matches[1] }
        $name = if ($luid -and $adapters[$luid]) { $adapters[$luid] } else { $luid }
        "$name=$([Math]::Round($_.CookedValue / 1MB))"
    })
}
function Get-Total([int]$id) {
    [Math]::Round((($memory | Where-Object { $_.Path -like '*dedicated usage' -and $_.InstanceName -like "pid_${id}_*" } |
        Measure-Object CookedValue -Sum).Sum) / 1MB)
}

$data = Join-Path $env:LOCALAPPDATA 'GameOptimizer'
$log = @(Get-Content (Join-Path $data 'GameOptimizer.log') -Tail 400 -ErrorAction SilentlyContinue | Where-Object {
    $_ -match '^\[([0-9-]+ [0-9:.]+)\].*(pause action|null-foreground)' -and
    [datetime]$Matches[1] -ge $started -and [datetime]$Matches[1] -le $ended })
$journal = @(Get-Content (Join-Path $data 'suspended.journal') -ErrorAction SilentlyContinue |
    Where-Object { $otherId -ne 0 -and $_ -match "\b$otherId\b" })
$smi = @(nvidia-smi --query-gpu=memory.used --format=csv,noheader,nounits 2>$null)

$oneState = @($states | Select-Object -Unique)
$frontHeld = @($fronts | Where-Object { $_ -ne $game.Id }).Count -eq 0
$row = [ordered]@{
    time = $started.ToString('yyyy-MM-dd HH:mm:ss')
    label = $Label
    note = $Note
    valid = $frontHeld -and $oneState.Count -eq 1 -and $oneState[0] -notlike 'partly*' -and $gaps.Count -gt 0
    frontHeld = $frontHeld
    otherState = $oneState -join ' -> '
    otherHeldByOptimizer = $journal.Count -gt 0
    fps = $(if ($span -gt 0) { [Math]::Round($gaps.Count / $span, 1) })
    frameMsP50 = Get-Percentile 0.5
    frameMsP99 = Get-Percentile 0.99
    frames = $gaps.Count
    front3dPct = [Math]::Round(($engine | Measure-Object -Average).Average, 1)
    frontPid = $game.Id
    frontPriority = "$($game.PriorityClass)"
    frontDedicated = Get-Memory $game.Id 'dedicated'
    otherPid = $otherId
    otherDedicatedMiB = $(if ($otherId) { Get-Total $otherId } else { 0 })
    otherDedicated = @(if ($otherId) { Get-Memory $otherId 'dedicated' })
    otherShared = @(if ($otherId) { Get-Memory $otherId 'shared' })
    gpu0UsedMiB = $(if ($smi.Count) { [int]$smi[0] })
    gpu1UsedMiB = $(if ($smi.Count -gt 1) { [int]$smi[1] })
    otherPresenters = @($presents | Where-Object { $_.ProcessId -ne $game.Id } | Group-Object ProcessId |
        Sort-Object Count -Descending | Select-Object -First 6 | ForEach-Object {
            $name = (Get-Process -Id $_.Name -ErrorAction SilentlyContinue).ProcessName
            "$name($($_.Name))=$([Math]::Round($_.Count / [Math]::Max(1, ($ended - $started).TotalSeconds)))/s" })
    pauseLog = $log
}
$file = Join-Path $OutDir "sample-$($started.ToString('yyyyMMdd-HHmmss'))-$($Label -replace '[^\w-]', '_').json"
$row | ConvertTo-Json -Depth 4 | Set-Content -Encoding UTF8 $file
[pscustomobject]$row | Format-List | Out-String -Width 200
"VALID=$($row.valid)  $file"
