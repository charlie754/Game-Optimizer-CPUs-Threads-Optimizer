// Core 0 ISR/DPC detector tests (v0.7.0, task T6a). Included by tests\test_main.cpp just before
// main(); uses that file's CHECK / CHECK_EQ / CHECK_NE macros.
#include "dpc_monitor.h"

static cd::CpuSetEntry DpcEntry(ULONG lp, ULONG coreIndex, USHORT group) {
    cd::CpuSetEntry e;
    e.Id = group == 0 ? 256u + lp : 1024u + lp;
    e.LogicalProcessorIndex = lp;
    e.CoreIndex = coreIndex;
    e.Group = group;
    return e;
}

static cd::Topology MakeDpcTopology(int physicalCores, bool smt, bool includeLp0) {
    cd::Topology t;
    if (includeLp0) {
        for (int core = 0; core < physicalCores; ++core) {
            t.entries.push_back(DpcEntry((ULONG)core, (ULONG)core, 0));
            if (smt) {
                t.entries.push_back(DpcEntry((ULONG)(core + 16), (ULONG)core, 0));
            }
        }
    }
    t.groupCount = 1;
    t.totalLogicalProcessors = (int)t.entries.size();
    return t;
}

static cd::LpPerfSample DpcPerf(ULONGLONG idle, ULONGLONG kernel, ULONGLONG user,
                                ULONGLONG dpc, ULONGLONG interrupt, ULONG count) {
    cd::LpPerfSample s;
    s.idle = idle;
    s.kernel = kernel;
    s.user = user;
    s.dpc = dpc;
    s.interrupt = interrupt;
    s.interruptCount = count;
    return s;
}

static void RunDpcMonitorTests() {
    const int checksBefore = g_total;
    Case("DM1 ComputeLpLoads deltas and mismatch");
    {
        const std::vector<cd::LpPerfSample> prev = {
            DpcPerf(10, 100, 50, 5, 3, 10),
            DpcPerf(20, 200, 100, 10, 4, 400),
        };
        const std::vector<cd::LpPerfSample> cur = {
            DpcPerf(20, 150, 100, 20, 13, 30),
            DpcPerf(30, 250, 130, 18, 12, 450),
        };
        const std::vector<cd::LpLoad> loads = cd::ComputeLpLoads(prev, cur, 200.0);
        CHECK_EQ(loads.size(), (size_t)2);
        CHECK_EQ(loads[0].isrDpcPct, 25.0);
        CHECK_EQ(loads[0].irqPerSec, 100.0);
        CHECK_EQ(loads[1].isrDpcPct, 20.0);
        CHECK_EQ(loads[1].irqPerSec, 250.0);

        const std::vector<cd::LpPerfSample> mismatch = {cur[0]};
        CHECK(cd::ComputeLpLoads(prev, mismatch, 200.0).empty());
    }

    Case("DM2 ComputeLpLoads zero elapsed and zero total");
    {
        const std::vector<cd::LpPerfSample> prev = {DpcPerf(1, 10, 5, 2, 3, 10)};
        const std::vector<cd::LpPerfSample> cur = {DpcPerf(1, 10, 5, 2, 3, 20)};
        CHECK_EQ(cd::ComputeLpLoads(prev, cur, 0.0)[0].isrDpcPct, 0.0);
        CHECK_EQ(cd::ComputeLpLoads(prev, cur, 0.0)[0].irqPerSec, 0.0);
        CHECK_EQ(cd::ComputeLpLoads(prev, cur, -5.0)[0].irqPerSec, 0.0);
    }

    Case("DM3 ComputeLpLoads backwards counters clamp and count wraps");
    {
        const std::vector<cd::LpPerfSample> backwards = {
            DpcPerf(20, 99, 49, 9, 8, 10),
        };
        const std::vector<cd::LpPerfSample> lower = {
            DpcPerf(10, 90, 40, 8, 7, 10),
        };
        const std::vector<cd::LpLoad> zero = cd::ComputeLpLoads(backwards, lower, 100.0);
        CHECK_EQ(zero[0].isrDpcPct, 0.0);
        CHECK_EQ(zero[0].irqPerSec, 0.0);

        const std::vector<cd::LpPerfSample> wrapPrev = {
            DpcPerf(0, 100, 0, 0, 0, 0xFFFFFFF0u),
        };
        const std::vector<cd::LpPerfSample> wrapCur = {
            DpcPerf(0, 200, 0, 0, 0, 0x10u),
        };
        CHECK_EQ(cd::ComputeLpLoads(wrapPrev, wrapCur, 1000.0)[0].irqPerSec, 32.0);
    }

    Case("DM4 Core0Lps follows CoreIndex and group");
    {
        const cd::Topology smt = MakeDpcTopology(2, true, true);
        CHECK_EQ(cd::Core0Lps(smt), std::vector<ULONG>({0u, 16u}));

        const cd::Topology noSmt = MakeDpcTopology(2, false, true);
        CHECK_EQ(cd::Core0Lps(noSmt), std::vector<ULONG>({0u}));

        const cd::Topology noLp0 = MakeDpcTopology(2, true, false);
        CHECK(cd::Core0Lps(noLp0).empty());

        cd::Topology group1 = MakeDpcTopology(1, false, true);
        group1.entries.push_back(DpcEntry(16, 0, 1));
        CHECK_EQ(cd::Core0Lps(group1), std::vector<ULONG>({0u}));
    }

    Case("DM5 StripCore0Ids preserves order");
    {
        const cd::Topology t = MakeDpcTopology(2, true, true);
        const std::vector<ULONG> ids = {258u, 256u, 272u, 257u, 256u};
        CHECK_EQ(cd::StripCore0Ids(t, ids), std::vector<ULONG>({258u, 257u}));
        const std::vector<ULONG> unchanged = {257u, 258u};
        CHECK_EQ(cd::StripCore0Ids(t, unchanged), unchanged);
    }

    Case("DM6 ShouldDodgeCore0 uses physical core count");
    {
        const cd::Topology eight = MakeDpcTopology(8, true, true);
        const std::vector<ULONG> eightIds = {256u, 257u, 258u, 259u, 260u, 261u, 262u, 263u,
                                             272u, 273u, 274u, 275u, 276u, 277u, 278u, 279u};
        CHECK(cd::ShouldDodgeCore0(eight, eightIds));

        const cd::Topology six = MakeDpcTopology(6, true, true);
        const std::vector<ULONG> sixIds = {256u, 257u, 258u, 259u, 260u, 261u,
                                           272u, 273u, 274u, 275u, 276u, 277u};
        CHECK(cd::ShouldDodgeCore0(six, sixIds));

        const cd::Topology five = MakeDpcTopology(5, true, true);
        const std::vector<ULONG> fiveIds = {256u, 257u, 258u, 259u, 260u,
                                            272u, 273u, 274u, 275u, 276u};
        CHECK(!cd::ShouldDodgeCore0(five, fiveIds));
        CHECK(!cd::ShouldDodgeCore0(eight, std::vector<ULONG>({257u, 258u, 259u, 260u,
                                                                261u, 262u, 263u, 273u,
                                                                274u, 275u, 276u, 277u,
                                                                278u, 279u})));
        CHECK(!cd::ShouldDodgeCore0(eight, std::vector<ULONG>()));
    }

    Case("DM7 Core0Load uses maximum present indexes");
    {
        const std::vector<cd::LpLoad> loads = {{3.0, 10.0}, {18.0, 20.0}, {9.0, 30.0}};
        double pct = -1.0;
        double irq = -1.0;
        cd::Core0Load(loads, std::vector<ULONG>({0u, 2u, 99u}), &pct, &irq);
        CHECK_EQ(pct, 9.0);
        CHECK_EQ(irq, 30.0);
        cd::Core0Load(loads, std::vector<ULONG>({99u}), &pct, &irq);
        CHECK_EQ(pct, 0.0);
        CHECK_EQ(irq, 0.0);
        cd::Core0Load(loads, std::vector<ULONG>({0u}), nullptr, nullptr);
    }

    Case("DM8 UpdateCore0Hot hysteresis thresholds and resets");
    {
        cd::Core0HotState s;
        CHECK(!cd::UpdateCore0Hot(s, 15.0, 1.0));
        CHECK(!cd::UpdateCore0Hot(s, 16.0, 2.0));
        CHECK(!cd::UpdateCore0Hot(s, 10.0, 3.0));
        CHECK_EQ(s.streak, 0);
        CHECK_EQ(s.lastIsrDpcPct, 10.0);
        CHECK_EQ(s.lastIrqPerSec, 3.0);

        CHECK(!cd::UpdateCore0Hot(s, 15.0, 4.0));
        CHECK(!cd::UpdateCore0Hot(s, 15.0, 5.0));
        CHECK(cd::UpdateCore0Hot(s, 15.0, 6.0));
        CHECK(s.hot);
        CHECK_EQ(s.streak, 0);
        CHECK(!cd::UpdateCore0Hot(s, 7.5, 7.0));
        CHECK(!cd::UpdateCore0Hot(s, 7.5, 8.0));
        CHECK(!cd::UpdateCore0Hot(s, 7.5, 9.0));
        CHECK(s.hot);
        CHECK(!cd::UpdateCore0Hot(s, 7.4, 10.0));
        CHECK(!cd::UpdateCore0Hot(s, 7.4, 11.0));
        CHECK(cd::UpdateCore0Hot(s, 7.4, 12.0));
        CHECK(!s.hot);
        CHECK_EQ(s.streak, 0);

        cd::Core0HotState reset;
        CHECK(!cd::UpdateCore0Hot(reset, 15.0, 1.0));
        CHECK(!cd::UpdateCore0Hot(reset, 10.0, 2.0));
        CHECK_EQ(reset.streak, 0);
        reset.hot = true;
        reset.streak = 1;
        CHECK(!cd::UpdateCore0Hot(reset, 7.4, 3.0));
        CHECK(!cd::UpdateCore0Hot(reset, 10.0, 4.0));
        CHECK_EQ(reset.streak, 0);

        Case("DM8 IRQ-only entry and hysteresis");
        cd::Core0HotState irqOnly;
        CHECK(!cd::UpdateCore0Hot(irqOnly, 1.0, 15000.0));
        CHECK(!cd::UpdateCore0Hot(irqOnly, 1.0, 15000.0));
        CHECK(cd::UpdateCore0Hot(irqOnly, 1.0, 15000.0));
        CHECK(irqOnly.hot);
        CHECK(!cd::UpdateCore0Hot(irqOnly, 0.0, 12000.0));
        CHECK(!cd::UpdateCore0Hot(irqOnly, 0.0, 12000.0));
        CHECK(!cd::UpdateCore0Hot(irqOnly, 0.0, 12000.0));
        CHECK(irqOnly.hot);
        CHECK(!cd::UpdateCore0Hot(irqOnly, 0.0, 11999.0));
        CHECK(!cd::UpdateCore0Hot(irqOnly, 0.0, 11999.0));
        CHECK(cd::UpdateCore0Hot(irqOnly, 0.0, 11999.0));
        CHECK(!irqOnly.hot);
    }

    Case("DM9 Core0HintText exact hot wording and rounding");
    {
        cd::Core0HotState s;
        s.hot = true;
        s.lastIsrDpcPct = 18.4;
        CHECK_EQ(cd::Core0HintText(s, true),
                 std::wstring(L"Core 0 spends 18% of its time on driver interrupts (ISR/DPC) and "
                              L"takes 0 interrupts a second. "
                              L"Extreme game mode has moved the game off Core 0."));
        CHECK_EQ(cd::Core0HintText(s, false),
                 std::wstring(L"Core 0 spends 18% of its time on driver interrupts (ISR/DPC) and "
                              L"takes 0 interrupts a second. "
                              L"Extreme game mode moves the game off it automatically; or build a "
                              L"mask without Core 0 in the Core map."));
        CHECK_EQ(cd::Core0HintText(s, false, false),
                 std::wstring(L"Core 0 spends 18% of its time on driver interrupts (ISR/DPC) and "
                              L"takes 0 interrupts a second. The game's core mask already leaves "
                              L"Core 0 out."));
        s.lastIsrDpcPct = 18.5;
        CHECK(cd::Core0HintText(s, true).find(L"19%") != std::wstring::npos);
        s.hot = false;
        CHECK(cd::Core0HintText(s, true).empty());
    }

    Case("DM10 hint names the IRQ rate when the rate made Core 0 hot");
    {
        cd::Core0HotState s;
        s.hot = true;
        s.lastIsrDpcPct = 2.0;
        s.lastIrqPerSec = 20000.0;
        const std::wstring hint = cd::Core0HintText(s, true);
        CHECK(hint.find(L"2%") != std::wstring::npos);
        CHECK(hint.find(L"20000 interrupts a second") != std::wstring::npos);
    }

    Case("DM11 hint when the game mask already leaves Core 0 out");
    {
        cd::Core0HotState s;
        s.hot = true;
        s.lastIsrDpcPct = 18.0;
        s.lastIrqPerSec = 20000.0;
        const std::wstring hint = cd::Core0HintText(s, false, false);
        const std::wstring ending = L"The game's core mask already leaves Core 0 out.";
        CHECK(hint.size() >= ending.size());
        CHECK_EQ(hint.substr(hint.size() - ending.size()), ending);
    }

    Case("DM12 custom enter threshold");
    {
        cd::Core0HotState s;
        CHECK(!cd::UpdateCore0Hot(s, 25.0, 0.0, 30.0));
        CHECK(!cd::UpdateCore0Hot(s, 25.0, 0.0, 30.0));
        CHECK(!cd::UpdateCore0Hot(s, 25.0, 0.0, 30.0));
        CHECK(!s.hot);
        CHECK(!cd::UpdateCore0Hot(s, 30.0, 0.0, 30.0));
        CHECK(!cd::UpdateCore0Hot(s, 30.0, 0.0, 30.0));
        CHECK(cd::UpdateCore0Hot(s, 30.0, 0.0, 30.0));
        CHECK(s.hot);
        CHECK(!cd::UpdateCore0Hot(s, 14.9, 11999.0, 30.0));
        CHECK(!cd::UpdateCore0Hot(s, 14.9, 11999.0, 30.0));
        CHECK(cd::UpdateCore0Hot(s, 14.9, 11999.0, 30.0));
        CHECK(!s.hot);
    }

    Case("DM13 SampleLpPerf live group-0 sample");
    {
        std::vector<cd::LpPerfSample> first;
        CHECK(cd::SampleLpPerf(first));
        CHECK_EQ(static_cast<unsigned long long>(first.size()),
                 static_cast<unsigned long long>(GetActiveProcessorCount(0)));
        Sleep(200);
        std::vector<cd::LpPerfSample> second;
        CHECK(cd::SampleLpPerf(second));
        const std::vector<cd::LpLoad> loads = cd::ComputeLpLoads(first, second, 200.0);
        CHECK_EQ(loads.size(), first.size());
        for (size_t i = 0; i < loads.size(); ++i) {
            CHECK(loads[i].isrDpcPct >= 0.0);
            CHECK(loads[i].isrDpcPct <= 100.0);
        }
    }
    Case("DM14 Core0HintText explains a mask too small to dodge (item 10)");
    {
        cd::Core0HotState s;
        s.hot = true;
        s.lastIsrDpcPct = 18.0;
        const std::wstring hint = cd::Core0HintText(s, false, true, false);
        CHECK(hint.find(L"The game's core mask is too small for Extreme game mode to move it off "
                       L"Core 0; build a mask without Core 0 in the Core map.") !=
              std::wstring::npos);
        CHECK(!cd::Core0HintText(s, false, true).empty());
    }
    std::printf("DM CHECKS %d\n", g_total - checksBefore);
}
