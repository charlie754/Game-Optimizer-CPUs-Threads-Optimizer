# Measurement probe (v0.7.0 Gate B, S3 risk): what does Windows report as the foreground window
# when the user switches to a MINIMIZED window whose process is SUSPENDED?
#
# It starts its own copy of build\bgpause_dummy.exe (a titled test window), minimizes it,
# suspends it with NtSuspendProcess, then for -Seconds samples GetForegroundWindow every 20 ms and
# records every EVENT_SYSTEM_FOREGROUND / MINIMIZESTART / MINIMIZEEND WinEvent. At -SynthAtMs it
# tries a programmatic switch (SwitchToThisWindow + SetForegroundWindow); a human or computer-use
# click on the taskbar button can be made at any time. At the end it resumes and kills ONLY its own
# copy. Output: transitions with millisecond timestamps, to -Log.
#
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File tools\probe\fg-suspend-probe.ps1 -Log build\fgprobe.txt
param(
    [string]$Log = "build\fgprobe.txt",
    [int]$Seconds = 45,
    [int]$SynthAtMs = 1500
)
$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
using System.Diagnostics;

public static class FgProbe {
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder sb, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder sb, int n);
    [DllImport("user32.dll")] static extern IntPtr HungWindowFromGhostWindow(IntPtr h);
    [DllImport("user32.dll")] static extern bool IsHungAppWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindowAsync(IntPtr h, int cmd);
    [DllImport("user32.dll")] static extern void SwitchToThisWindow(IntPtr h, bool alt);
    [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr h);
    [DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr h);
    [DllImport("kernel32.dll", SetLastError = true)] public static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
    [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);

    public delegate void WinEventProc(IntPtr hook, uint ev, IntPtr hwnd, int idObj, int idChild, uint thread, uint time);
    [DllImport("user32.dll")] static extern IntPtr SetWinEventHook(uint min, uint max, IntPtr mod, WinEventProc proc, uint pid, uint tid, uint flags);
    [DllImport("user32.dll")] static extern bool UnhookWinEvent(IntPtr h);
    [StructLayout(LayoutKind.Sequential)]
    struct MSG { public IntPtr hwnd; public uint message; public IntPtr wParam; public IntPtr lParam; public uint time; public int x; public int y; }
    [DllImport("user32.dll")] static extern bool PeekMessageW(out MSG m, IntPtr h, uint min, uint max, uint remove);
    [DllImport("user32.dll")] static extern bool TranslateMessage(ref MSG m);
    [DllImport("user32.dll")] static extern IntPtr DispatchMessageW(ref MSG m);

    static List<string> lines = new List<string>();
    static Stopwatch sw;
    static WinEventProc keep;

    static string Describe(IntPtr h) {
        if (h == IntPtr.Zero) return "hwnd=NULL";
        uint pid; GetWindowThreadProcessId(h, out pid);
        StringBuilder cls = new StringBuilder(64); GetClassNameW(h, cls, 64);
        StringBuilder title = new StringBuilder(80); GetWindowTextW(h, title, 80);
        string s = "hwnd=0x" + h.ToInt64().ToString("X") + " pid=" + pid + " class=" + cls + " title='" + title + "'";
        if (cls.ToString() == "Ghost") {
            IntPtr hung = HungWindowFromGhostWindow(h);
            uint hp = 0; if (hung != IntPtr.Zero) GetWindowThreadProcessId(hung, out hp);
            s += " ghostOf=0x" + hung.ToInt64().ToString("X") + " ghostPid=" + hp;
        }
        return s;
    }

    static void Add(string s) { lines.Add(sw.ElapsedMilliseconds.ToString().PadLeft(6) + " ms  " + DateTime.Now.ToString("HH:mm:ss.fff") + "  " + s); }

    public static string[] Run(uint targetPid, IntPtr target, int seconds, int synthAtMs) {
        sw = Stopwatch.StartNew();
        keep = (hk, ev, hwnd, idObj, idChild, thread, time) => {
            if (idObj != 0) return;
            string name = ev == 3 ? "EVENT_SYSTEM_FOREGROUND" : ev == 0x16 ? "MINIMIZESTART" : ev == 0x17 ? "MINIMIZEEND" : ("event 0x" + ev.ToString("X"));
            Add("WINEVENT " + name + " " + Describe(hwnd));
        };
        IntPtr hook = SetWinEventHook(3, 0x17, IntPtr.Zero, keep, 0, 0, 0);
        Add("target pid=" + targetPid + " " + Describe(target) + " iconic=" + IsIconic(target) + " hookOk=" + (hook != IntPtr.Zero));
        IntPtr lastFg = new IntPtr(-1);
        bool lastHung = false, synthDone = false;
        while (sw.ElapsedMilliseconds < seconds * 1000L) {
            MSG m;
            while (PeekMessageW(out m, IntPtr.Zero, 0, 0, 1)) { TranslateMessage(ref m); DispatchMessageW(ref m); }
            IntPtr fg = GetForegroundWindow();
            if (fg != lastFg) { Add("FOREGROUND " + Describe(fg)); lastFg = fg; }
            bool hung = IsHungAppWindow(target);
            if (hung != lastHung) { Add("target IsHungAppWindow=" + hung + " iconic=" + IsIconic(target)); lastHung = hung; }
            if (!synthDone && sw.ElapsedMilliseconds >= synthAtMs) {
                synthDone = true;
                Add("SYNTH SwitchToThisWindow+SetForegroundWindow on target");
                SwitchToThisWindow(target, true);
                bool ok = SetForegroundWindow(target);
                Add("SYNTH SetForegroundWindow returned " + ok);
            }
            System.Threading.Thread.Sleep(20);
        }
        if (hook != IntPtr.Zero) UnhookWinEvent(hook);
        Add("end; target iconic=" + IsIconic(target));
        return lines.ToArray();
    }
}
"@

$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$dummy = Join-Path $root "build\bgpause_dummy.exe"
if (-not (Test-Path $dummy)) { throw "missing $dummy - run tools\build-bgpause-gateb.bat first" }
$dir = Join-Path $env:TEMP ("fgprobe-" + $PID)
New-Item -ItemType Directory -Force $dir | Out-Null
$exe = Join-Path $dir "fgprobe_game.exe"
Copy-Item $dummy $exe

$proc = Start-Process -FilePath $exe -ArgumentList "--game","2","50" -PassThru
$out = @()
$handle = [IntPtr]::Zero
try {
    $hwnd = [IntPtr]::Zero
    for ($i = 0; $i -lt 100 -and $hwnd -eq [IntPtr]::Zero; $i++) { Start-Sleep -Milliseconds 50; $proc.Refresh(); $hwnd = $proc.MainWindowHandle }
    if ($hwnd -eq [IntPtr]::Zero) { throw "test window never appeared" }
    [FgProbe]::ShowWindowAsync($hwnd, 6) | Out-Null      # SW_MINIMIZE
    Start-Sleep -Milliseconds 600
    $handle = [FgProbe]::OpenProcess(0x0800, $false, [uint32]$proc.Id)   # PROCESS_SUSPEND_RESUME
    if ($handle -eq [IntPtr]::Zero) { throw "OpenProcess failed" }
    $st = [FgProbe]::NtSuspendProcess($handle)
    $out += "probe: pid=$($proc.Id) hwnd=0x$('{0:X}' -f $hwnd.ToInt64()) suspended nt=$st at $(Get-Date -Format 'HH:mm:ss.fff'); click its taskbar button now"
    Write-Output ($out[-1])
    $out += [FgProbe]::Run([uint32]$proc.Id, $hwnd, $Seconds, $SynthAtMs)
}
finally {
    if ($handle -ne [IntPtr]::Zero) { [FgProbe]::NtResumeProcess($handle) | Out-Null; [FgProbe]::CloseHandle($handle) | Out-Null }
    if (-not $proc.HasExited) { $proc.Kill(); $proc.WaitForExit(3000) | Out-Null }
    Remove-Item -Recurse -Force $dir -ErrorAction SilentlyContinue
    $out | Set-Content -Encoding ascii -Path $Log
}
Write-Output "PROBE_DONE log=$Log"
