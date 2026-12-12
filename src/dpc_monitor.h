// Game Optimizer - Core 0 interrupt (ISR) and DPC load detector (v0.7.0).
//
// WHY THIS EXISTS. Windows routes most device interrupts and their deferred procedure calls to
// Physical Core 0 unless a driver spreads them. A game thread scheduled on Core 0 then loses
// whatever slice of that core the drivers take, and the loss shows up as frame-time spikes, not
// as a lower average. Founder ruling 2026-12-04 (verbatim in .workflow\LEDGER-2026-12-04-bgpause.md):
// under Extreme game mode the app must "auto-optimize the game base on its environment ...
// Whatever it helps win" - which supersedes the 2026-09-09 "do not spend cores dodging this DPC"
// ruling. This file MEASURES; the engine decides (engine.h, Extreme auto-optimisations).
//
// Everything above the "Win32" line is pure and unit-tested from synthetic samples. The one
// sampler below it reads NtQuerySystemInformation(SystemProcessorPerformanceInformation = 8),
// resolved at runtime with GetProcAddress (no ntdll.lib, nothing new in the import table).
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string>
#include <vector>
#include "topology.h"

namespace cd {

// One logical processor's CUMULATIVE counters, exactly as SystemProcessorPerformanceInformation
// returns them. Times are 100 ns units. KernelTime INCLUDES IdleTime (documented Windows
// behaviour), so busy time is (kernel - idle) + user and total time is kernel + user.
struct LpPerfSample {
    ULONGLONG idle = 0;
    ULONGLONG kernel = 0;
    ULONGLONG user = 0;
    ULONGLONG dpc = 0;
    ULONGLONG interrupt = 0;
    ULONG     interruptCount = 0;
};

// One logical processor's load over one sampling interval.
struct LpLoad {
    double isrDpcPct = 0.0;   // (dDpc + dInterrupt) * 100 / (dKernel + dUser); 0 when the total is 0
    double irqPerSec = 0.0;   // dInterruptCount * 1000 / elapsedMs; 0 when elapsedMs <= 0
};

// ISR+DPC time measures what interrupts cost; an 8 kHz mouse can raise 8000 interrupts a second
// that cost almost nothing. The rate trigger (handoff 8.2.2, irq_per_sec >= 15000 per logical
// processor) is above that mouse rate and catches a storm of cheap interrupts that still
// preempts the game thousands of times a second, causing frame-time jitter. A hot entry sample
// meets either signal; leave requires both signals to be below their thresholds.
const double kCore0HotEnterPct  = 15.0;  // enter "hot" at or above this ISR+DPC percentage
const double kCore0HotEnterIrqPerSec = 15000.0;  // enter "hot" at or above this IRQ rate
const double kCore0HotLeaveIrqPerSec = 12000.0;  // leave "hot" strictly below this IRQ rate
const int    kCore0HotSamples   = 3;     // consecutive samples needed to enter OR to leave
const int    kCore0SampleMs     = 2000;  // the engine samples this often while a game governs
const int    kCore0DodgeMinCores = 6;    // the game mask must span at least this many PHYSICAL
                                         // cores before Core 0 is taken out of it (>= 5 remain)

// Pure. Per-LP load between two samples. `prev` and `cur` must be the same size; otherwise the
// result is EMPTY (a processor came or went - the interval means nothing). A counter that went
// BACKWARDS gives a delta of 0 for that counter (never a huge unsigned wrap); interruptCount is a
// 32-bit counter and wraps, so its delta is computed as unsigned 32-bit subtraction.
std::vector<LpLoad> ComputeLpLoads(const std::vector<LpPerfSample>& prev,
                                   const std::vector<LpPerfSample>& cur,
                                   double elapsedMs);

// Pure. LogicalProcessorIndex of every LP on the same PHYSICAL core as LP 0 (same CoreIndex as
// the entry whose LogicalProcessorIndex is 0, Group 0 only), ascending. Empty when no such entry.
// On the 9950X3D this is {0, 16}; on a part without SMT it is {0}.
std::vector<ULONG> Core0Lps(const Topology& t);

// Pure. `ids` (CPU Set Ids) with every Id belonging to a Core0Lps processor removed, order kept.
std::vector<ULONG> StripCore0Ids(const Topology& t, const std::vector<ULONG>& ids);

// Pure. Is it worth taking Core 0 out of this game mask? True only when `ids` contains at least
// one Core-0 Id AND ReduceToNoSmt(t, ids).size() >= kCore0DodgeMinCores. A small mask keeps
// Core 0: losing a whole core costs a 4-core game more than the interrupts do.
bool ShouldDodgeCore0(const Topology& t, const std::vector<ULONG>& ids);

// Pure. The Core-0 figure for one interval: the HIGHEST isrDpcPct and HIGHEST irqPerSec among
// the Core0Lps indexes of `loads`. Indexes past the end of `loads` are ignored. Both 0 when
// none of the indexes is present.
void Core0Load(const std::vector<LpLoad>& loads, const std::vector<ULONG>& core0Lps,
               double* isrDpcPct, double* irqPerSec);

// Hysteresis state for "Core 0 is hot". Starts cold.
struct Core0HotState {
    bool   hot = false;
    int    streak = 0;            // consecutive samples on the far side of the current state
    double lastIsrDpcPct = 0.0;   // the most recent sample, for display
    double lastIrqPerSec = 0.0;
};

// Pure. While cold: a sample whose percentage is >= enterPct OR whose IRQ rate is >= the entry
// threshold extends the streak. While hot: a sample whose percentage is < enterPct / 2 AND whose
// IRQ rate is < the leave threshold extends the streak. Other samples reset it. The streak is 0
// after every change of state. Always records the sample in lastIsrDpcPct / lastIrqPerSec.
// Returns true when hot changes. The default keeps existing callers at today's 15% setting.
bool UpdateCore0Hot(Core0HotState& s, double isrDpcPct, double irqPerSec,
                    double enterPct = kCore0HotEnterPct);

// Pure. One sentence for the Inspect report and the log, empty when cold. Hot shape (the number
// is lastIsrDpcPct rounded to a whole percent, the second clause depends on `dodged`):
//   "Core 0 spends 18% of its time on driver interrupts (ISR/DPC) and takes 20000 interrupts a
//    second. Extreme game mode has moved the game off Core 0."                      dodged
//   "Core 0 spends 18% of its time on driver interrupts (ISR/DPC) and takes 20000 interrupts a
//    second. Extreme game mode moves the game off it automatically; or build a mask without Core
//    0 in the Core map."                                                            not dodged
std::wstring Core0HintText(const Core0HotState& s, bool dodged,
                           bool gameMaskHasCore0 = true, bool maskCanDodge = true);

// ---------------------------------------------------------------- Win32 -------------------

// Reads one SystemProcessorPerformanceInformation sample for processor group 0, one entry per
// logical processor, index = processor number = LogicalProcessorIndex on a single-group machine.
// Returns false (and leaves `out` untouched) when the API cannot be resolved, the call fails, or
// the machine has more than one processor group (the engine then never dodges - an honest "not
// measured" beats a wrong index). The x64 record is 48 bytes: IdleTime, KernelTime, UserTime,
// DpcTime, InterruptTime (LARGE_INTEGER each), InterruptCount (ULONG) + 4 bytes padding;
// static_assert it.
bool SampleLpPerf(std::vector<LpPerfSample>& out);

}  // namespace cd
