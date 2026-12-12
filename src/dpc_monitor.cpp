// Game Optimizer - Core 0 ISR/DPC detector.
#include "dpc_monitor.h"

#include <algorithm>
#include <cmath>

namespace cd {

namespace {

ULONGLONG NonNegativeDelta(ULONGLONG previous, ULONGLONG current) {
    return current >= previous ? current - previous : 0;
}

// The native API is not in an import library used by this project. Keeping the resolver behind
// InitOnce also prevents two sampler threads from racing while the function pointer is installed.
typedef LONG (NTAPI* NtQuerySystemInformationFn)(ULONG, PVOID, ULONG, PULONG);

struct NtQueryResolverRecord {
    NtQuerySystemInformationFn query;
};

BOOL CALLBACK ResolveNtQuery(PINIT_ONCE, PVOID parameter, PVOID*) {
    NtQueryResolverRecord* record = static_cast<NtQueryResolverRecord*>(parameter);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll != nullptr) {
        record->query = reinterpret_cast<NtQuerySystemInformationFn>(
            GetProcAddress(ntdll, "NtQuerySystemInformation"));
    }
    return TRUE;
}

NtQuerySystemInformationFn ResolvedNtQuery() {
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    static NtQueryResolverRecord record = {nullptr};
    if (!InitOnceExecuteOnce(&once, ResolveNtQuery, &record, nullptr)) {
        return nullptr;
    }
    return record.query;
}

struct NativeProcessorPerformanceInformation {
    LONGLONG IdleTime;
    LONGLONG KernelTime;
    LONGLONG UserTime;
    LONGLONG DpcTime;
    LONGLONG InterruptTime;
    ULONG InterruptCount;
    ULONG Reserved;
};

static_assert(sizeof(NativeProcessorPerformanceInformation) == 48,
              "SystemProcessorPerformanceInformation record must be 48 bytes");

ULONGLONG NonNegativeTime(LONGLONG value) {
    return value < 0 ? 0 : static_cast<ULONGLONG>(value);
}

}  // namespace

std::vector<LpLoad> ComputeLpLoads(const std::vector<LpPerfSample>& prev,
                                   const std::vector<LpPerfSample>& cur,
                                   double elapsedMs) {
    if (prev.size() != cur.size()) {
        return std::vector<LpLoad>();
    }

    std::vector<LpLoad> out(prev.size());
    for (size_t i = 0; i < prev.size(); ++i) {
        const LpPerfSample& before = prev[i];
        const LpPerfSample& after = cur[i];
        const ULONGLONG dKernel = NonNegativeDelta(before.kernel, after.kernel);
        const ULONGLONG dUser = NonNegativeDelta(before.user, after.user);
        const ULONGLONG dDpc = NonNegativeDelta(before.dpc, after.dpc);
        const ULONGLONG dInterrupt = NonNegativeDelta(before.interrupt, after.interrupt);
        const ULONGLONG total = dKernel + dUser;

        if (total != 0) {
            out[i].isrDpcPct =
                (static_cast<double>(dDpc) + static_cast<double>(dInterrupt)) * 100.0 /
                static_cast<double>(total);
        }
        if (elapsedMs > 0.0) {
            const ULONG dInterruptCount = after.interruptCount - before.interruptCount;
            out[i].irqPerSec = static_cast<double>(dInterruptCount) * 1000.0 / elapsedMs;
        }
    }
    return out;
}

std::vector<ULONG> Core0Lps(const Topology& t) {
    ULONG coreIndex = 0;
    bool foundCore0 = false;
    for (size_t i = 0; i < t.entries.size(); ++i) {
        const CpuSetEntry& entry = t.entries[i];
        if (entry.Group == 0 && entry.LogicalProcessorIndex == 0) {
            coreIndex = entry.CoreIndex;
            foundCore0 = true;
            break;
        }
    }
    if (!foundCore0) {
        return std::vector<ULONG>();
    }

    std::vector<ULONG> out;
    for (size_t i = 0; i < t.entries.size(); ++i) {
        const CpuSetEntry& entry = t.entries[i];
        if (entry.Group == 0 && entry.CoreIndex == coreIndex) {
            out.push_back(entry.LogicalProcessorIndex);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<ULONG> StripCore0Ids(const Topology& t, const std::vector<ULONG>& ids) {
    const std::vector<ULONG> core0Lps = Core0Lps(t);
    std::vector<ULONG> core0Ids;
    for (size_t i = 0; i < t.entries.size(); ++i) {
        const CpuSetEntry& entry = t.entries[i];
        if (entry.Group == 0 &&
            std::find(core0Lps.begin(), core0Lps.end(), entry.LogicalProcessorIndex) !=
                core0Lps.end()) {
            core0Ids.push_back(entry.Id);
        }
    }

    std::vector<ULONG> out;
    out.reserve(ids.size());
    for (size_t i = 0; i < ids.size(); ++i) {
        if (std::find(core0Ids.begin(), core0Ids.end(), ids[i]) == core0Ids.end()) {
            out.push_back(ids[i]);
        }
    }
    return out;
}

bool ShouldDodgeCore0(const Topology& t, const std::vector<ULONG>& ids) {
    const bool hasCore0 = StripCore0Ids(t, ids).size() != ids.size();
    if (!hasCore0) {
        return false;
    }
    return ReduceToNoSmt(t, ids).size() >= static_cast<size_t>(kCore0DodgeMinCores);
}

void Core0Load(const std::vector<LpLoad>& loads, const std::vector<ULONG>& core0Lps,
               double* isrDpcPct, double* irqPerSec) {
    double maxIsrDpcPct = 0.0;
    double maxIrqPerSec = 0.0;
    for (size_t i = 0; i < core0Lps.size(); ++i) {
        const size_t index = static_cast<size_t>(core0Lps[i]);
        if (index >= loads.size()) {
            continue;
        }
        if (loads[index].isrDpcPct > maxIsrDpcPct) {
            maxIsrDpcPct = loads[index].isrDpcPct;
        }
        if (loads[index].irqPerSec > maxIrqPerSec) {
            maxIrqPerSec = loads[index].irqPerSec;
        }
    }
    if (isrDpcPct != nullptr) {
        *isrDpcPct = maxIsrDpcPct;
    }
    if (irqPerSec != nullptr) {
        *irqPerSec = maxIrqPerSec;
    }
}

bool UpdateCore0Hot(Core0HotState& s, double isrDpcPct, double irqPerSec, double enterPct) {
    s.lastIsrDpcPct = isrDpcPct;
    s.lastIrqPerSec = irqPerSec;

    if (!s.hot) {
        const bool enterSample = isrDpcPct >= enterPct ||
                                 irqPerSec >= kCore0HotEnterIrqPerSec;
        s.streak = enterSample ? s.streak + 1 : 0;
        if (s.streak >= kCore0HotSamples) {
            s.hot = true;
            s.streak = 0;
            return true;
        }
    } else {
        const bool leaveSample = isrDpcPct < enterPct / 2.0 &&
                                 irqPerSec < kCore0HotLeaveIrqPerSec;
        s.streak = leaveSample ? s.streak + 1 : 0;
        if (s.streak >= kCore0HotSamples) {
            s.hot = false;
            s.streak = 0;
            return true;
        }
    }
    return false;
}

std::wstring Core0HintText(const Core0HotState& s, bool dodged, bool gameMaskHasCore0,
                           bool maskCanDodge) {
    if (!s.hot) {
        return std::wstring();
    }

    const long roundedPct = std::lround(s.lastIsrDpcPct);
    const long roundedIrqPerSec = std::lround(s.lastIrqPerSec);
    const std::wstring prefix = L"Core 0 spends " + std::to_wstring(roundedPct) +
                                L"% of its time on driver interrupts (ISR/DPC) and takes " +
                                std::to_wstring(roundedIrqPerSec) +
                                L" interrupts a second. ";
    if (dodged) {
        return prefix + L"Extreme game mode has moved the game off Core 0.";
    }
    if (!gameMaskHasCore0) {
        return prefix + L"The game's core mask already leaves Core 0 out.";
    }
    if (!maskCanDodge) {
        return prefix + L"The game's core mask is too small for Extreme game mode to move it off "
                       L"Core 0; build a mask without Core 0 in the Core map.";
    }
    return prefix + L"Extreme game mode moves the game off it automatically; or build a mask "
                   L"without Core 0 in the Core map.";
}

bool SampleLpPerf(std::vector<LpPerfSample>& out) {
    if (GetActiveProcessorGroupCount() != 1) {
        return false;
    }

    const ULONG processorCount = GetActiveProcessorCount(0);
    if (processorCount == 0) {
        return false;
    }

    NtQuerySystemInformationFn query = ResolvedNtQuery();
    if (query == nullptr) {
        return false;
    }

    const size_t bufferBytes =
        static_cast<size_t>(processorCount) * sizeof(NativeProcessorPerformanceInformation);
    if (bufferBytes > static_cast<size_t>(0xFFFFFFFFu)) {
        return false;
    }
    std::vector<NativeProcessorPerformanceInformation> native(processorCount);
    ULONG returnedLength = 0;
    const LONG status = query(8, native.data(), static_cast<ULONG>(bufferBytes), &returnedLength);
    if (status != 0 || returnedLength == 0 ||
        returnedLength % sizeof(NativeProcessorPerformanceInformation) != 0 ||
        returnedLength > bufferBytes) {
        return false;
    }

    const size_t recordCount =
        returnedLength / sizeof(NativeProcessorPerformanceInformation);
    std::vector<LpPerfSample> converted;
    converted.reserve(recordCount);
    for (size_t i = 0; i < recordCount; ++i) {
        const NativeProcessorPerformanceInformation& record = native[i];
        LpPerfSample sample;
        sample.idle = NonNegativeTime(record.IdleTime);
        sample.kernel = NonNegativeTime(record.KernelTime);
        sample.user = NonNegativeTime(record.UserTime);
        sample.dpc = NonNegativeTime(record.DpcTime);
        sample.interrupt = NonNegativeTime(record.InterruptTime);
        sample.interruptCount = record.InterruptCount;
        converted.push_back(sample);
    }
    out.swap(converted);
    return true;
}

}  // namespace cd
