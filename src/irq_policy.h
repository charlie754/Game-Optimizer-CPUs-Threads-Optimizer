// Interrupt and DPC bench - the PURE half. No .cpp, no OS call, no state.
//
// Header-only on purpose. tools\build-tests.bat names its translation units explicitly and
// has one commit in its whole history, so a pure header is what the unit harness can reach
// with zero build-script edits - the same reason mask_edit.h, settings_warning.h and
// startup_warning.h are shaped this way.
//
// EVERYTHING MECHANICALLY CHECKABLE LIVES HERE: the mask decoding, the machine-scope
// refusals, the hot-processor predicate, the group-membership arithmetic, and EVERY
// user-facing sentence the bench can put on screen. The impure half - PDH, cfgmgr32, the
// registry reads - is in irq_probe.cpp, where no test can reach it and where nothing
// testable was left behind.
//
// THIS FEATURE READS. IT NEVER WRITES. There is no encoder here and no registry writer
// anywhere in it: the only mask arithmetic below turns bytes Windows already stored into a
// list of processor numbers a person can read. A decoder that cannot be called by a writer
// cannot transpose anything onto the machine.
//
// THE APPLICATION'S OWN NAME MUST NOT APPEAR IN THIS FILE - not in a string and not in a
// comment. Every sentence below says "this page". That is what lets the wording tripwire in
// tests\test_main.cpp ban the first six letters of the word "optimiser" outright: a file
// that named the product would fail its own gate on the very first run and would then be
// excused from that gate by exception forever.
#pragma once

#include <string>
#include <vector>

#include "lang.h"
#include "topology.h"      // brings <windows.h>; the same shape mask_edit.h uses

namespace cd {

// ---- Tunables. Every one of these is printed on screen, so the user can see what the
// ---- words on this page were measured against rather than taking them on trust.
//
// [A] kIrqHotPercent is a JUDGEMENT CALL, not a measured threshold. It is chosen against the
// reference machine's own capture, where the loaded processor read 36.87% DPC + 13.97% ISR
// and fourteen of the sixteen processors beside it read 0.00%. Nothing has been shown to
// happen at 5%; it is simply far above the floor and far below the one real reading.
constexpr double kIrqHotPercent   = 5.0;
// A processor at or under this reads as "quiet" in the sentence that counts them.
constexpr double kIrqQuietPercent = 1.0;
// Below this many VALID samples a processor is reported as not measured. It is never
// reported as 0.00%: a failed counter read and a genuinely idle processor are different
// states and folding them together is the one lie this page is built to avoid.
constexpr int    kIrqMinSamples   = 3;
// Collections per capture. The first primes the rate counters and contributes no sample by
// contract, so the usable count is one less than this.
constexpr int    kIrqCollects     = 8;

// ---- Mask arithmetic -------------------------------------------------------
// [M] KAFFINITY addresses ONE processor group. sizeof is asserted, never assumed.
static_assert(sizeof(KAFFINITY) == sizeof(ULONG_PTR), "KAFFINITY is not pointer-sized");
constexpr size_t kIrqMaskBytes = sizeof(ULONG_PTR);
constexpr ULONG  kIrqMaxLogicalProcessors = 64;

// Why this page can refuse a machine outright even though it only reads: the values it
// decodes address one processor group and cannot name a processor above 63, so on a machine
// outside that shape a decoded processor list would be WRONG rather than merely incomplete.
enum class IrqRefusal {
    None = 0,
    MultipleProcessorGroups,
    TooManyProcessors,
    UnexpectedProcessorNumbering,
    CountersUnavailable
};

inline bool IrqRefusalIsHard(IrqRefusal r) { return r != IrqRefusal::None; }

// Non-empty and PAIRWISE DISTINCT for every value, including None - a value added later
// without a sentence fails the suite rather than rendering as a blank banner.
inline const wchar_t* IrqRefusalReason(IrqRefusal r) {
    switch (r) {
        case IrqRefusal::None:
            return L(IrqRefusalNone);
        case IrqRefusal::MultipleProcessorGroups:
            return L(IrqRefusalMultiGroup);
        case IrqRefusal::TooManyProcessors:
            return L(IrqRefusalTooManyProcessors);
        case IrqRefusal::UnexpectedProcessorNumbering:
            return L(IrqRefusalProcessorNumbering);
        case IrqRefusal::CountersUnavailable:
            return L(IrqRefusalCountersUnavailable);
    }
    return L(IrqRefusalUnknown);
}

// Machine scope. THREE INDEPENDENT TESTS ON PURPOSE.
//
// [M] src\topology.cpp silently rewrites a failed GetActiveProcessorGroupCount() from 0 to 1,
// so groupCount alone cannot carry a refusal gate - a machine whose group query failed looks
// single-group. The per-entry Group check and the processor count are read from a different
// API and cannot fail in the same direction.
//
// An EMPTY topology returns UnexpectedProcessorNumbering: there is then no processor 0, which
// is exactly the case the numbering gate exists to refuse rather than guess at.
inline IrqRefusal IrqEvaluateMachine(const Topology& t) {
    if (t.groupCount > 1) return IrqRefusal::MultipleProcessorGroups;
    for (size_t i = 0; i < t.entries.size(); ++i)
        if (t.entries[i].Group != 0) return IrqRefusal::MultipleProcessorGroups;
    if (t.totalLogicalProcessors > (int)kIrqMaxLogicalProcessors)
        return IrqRefusal::TooManyProcessors;
    if (t.entries.size() > (size_t)kIrqMaxLogicalProcessors)
        return IrqRefusal::TooManyProcessors;
    if (t.entries.empty()) return IrqRefusal::UnexpectedProcessorNumbering;
    ULONG minLp = t.entries[0].LogicalProcessorIndex;
    for (size_t i = 1; i < t.entries.size(); ++i)
        if (t.entries[i].LogicalProcessorIndex < minLp)
            minLp = t.entries[i].LogicalProcessorIndex;
    if (minLp != 0) return IrqRefusal::UnexpectedProcessorNumbering;
    return IrqRefusal::None;
}

inline int IrqPopCount(ULONG_PTR mask) {
    int n = 0;
    while (mask) { mask &= (mask - 1); ++n; }
    return n;
}

// THE ONLY DECODER IN THIS PRODUCT, and it is little-endian BY CONSTRUCTION rather than by
// the machine: a VALUE shift, so the answer is the same whatever the host stores. No memcpy,
// no reinterpret_cast<const ULONG_PTR*>, no union - each of those would make the result
// depend on the host's own byte order, and the reference bytes 00 00 ff ff 00 00 00 00 mean
// CPUs 16-31 on every host that ever writes them.
//
// Deliberately MORE PERMISSIVE than any writer would be: 4 bytes are accepted and
// zero-extended, because another tool may have written a 4-byte value and the user is
// entitled to see the state they are actually in. Any other length returns false.
inline bool IrqRegBytesToMask(const BYTE* data, size_t bytes, ULONG_PTR& outMask) {
    if (!data) return false;
    if (bytes != 4 && bytes != kIrqMaskBytes) return false;
    ULONG_PTR m = 0;
    for (size_t i = 0; i < bytes; ++i)
        m |= (ULONG_PTR)data[i] << (8 * i);
    outMask = m;
    return true;
}

// The same decode taken from the buffer a registry read filled, and THE ONLY FORM A CALLER
// SHOULD USE. An empty buffer is refused HERE rather than at the call site, because the raw
// form above needs &bytes[0] and taking that address on an empty vector is undefined
// behaviour before this function is ever entered. [M] Council review 2026-09-08 found exactly
// that call in src\irq_probe.cpp.
inline bool IrqRegBytesToMask(const std::vector<BYTE>& bytes, ULONG_PTR& outMask) {
    if (bytes.empty()) return false;
    return IrqRegBytesToMask(&bytes[0], bytes.size(), outMask);
}

// A REGISTRY VALUE IS READ TWICE - once for its size, once for its bytes - AND IT CAN CHANGE
// BETWEEN THE TWO. This is the decision that says the second read is usable, and it lives in
// the pure half so a test can reach it: the caller is in irq_probe.cpp, which no test links.
// `allocated` is the buffer sized from the FIRST query; `returned` is what the SECOND
// reported.
//
// ZERO IS THE ONE THAT MATTERS: a value that shrank to nothing between the two queries left
// the caller holding an EMPTY vector that it then indexed. A size larger than the buffer is
// refused because it cannot have been written into it. A value that merely shrank to a
// smaller non-zero size IS usable - those bytes really were read - and the caller shrinks its
// buffer to match rather than decoding the stale tail.
inline bool IrqRegSecondReadIsUsable(LSTATUS rc, size_t allocated, DWORD returned) {
    if (rc != ERROR_SUCCESS) return false;
    if (returned == 0) return false;
    if ((size_t)returned > allocated) return false;
    return true;
}

// Windows writes "Affinity Policy - Temporal\TargetSet" as a REG_DWORD, not as bytes, so it
// needs no byte-order reasoning at all - the DWORD is already a value. It is a separate
// function rather than a cast so that the two shapes cannot be confused at a call site.
inline ULONG_PTR IrqTargetSetToMask(DWORD targetSet) { return (ULONG_PTR)targetSet; }

// "16-31", "0, 4, 8", "0, 3-5, 9". Empty mask -> empty string.
inline std::wstring FormatCpuList(ULONG_PTR mask) {
    std::wstring out;
    ULONG bit = 0;
    while (bit < kIrqMaxLogicalProcessors) {
        if (!(mask & ((ULONG_PTR)1 << bit))) { ++bit; continue; }
        const ULONG runStart = bit;
        while (bit + 1 < kIrqMaxLogicalProcessors &&
               (mask & ((ULONG_PTR)1 << (bit + 1))))
            ++bit;
        if (!out.empty()) out += L", ";
        out += std::to_wstring(runStart);
        if (bit > runStart) { out += L"-"; out += std::to_wstring(bit); }
        ++bit;
    }
    return out;
}

// "CPUs 16-31 (16 processors)". The count is spelled out because a mask is a shape a person
// cannot count at a glance, and the whole point of this page is that the number is checkable.
inline std::wstring FormatCpuListWithCount(ULONG_PTR mask) {
    const int n = IrqPopCount(mask);
    if (n == 0) return L(IrqNoProcessors);
    return Fmt(IrqCpuListWithCountFmt,
               { FormatCpuList(mask), std::to_wstring(n),
                 std::wstring(n == 1 ? L(IrqProcessorOne) : L(IrqProcessorMany)) });
}

// "16 processors", "1 processor". The count alone, in the same words and the same singular
// rule as FormatCpuListWithCount, for a column too narrow to hold the list itself.
inline std::wstring IrqProcessorCountText(ULONG_PTR mask) {
    const int n = IrqPopCount(mask);
    if (n == 0) return L(IrqNoProcessors);
    return std::to_wstring(n) + L" " +
           (n == 1 ? L(IrqProcessorOne) : L(IrqProcessorMany));
}

// The "Windows target" column of the device list. The full list when it fits the column,
// otherwise the COUNT of the set - never an ellipsis, because a list cut after "21-" reads as
// a list and is not the list. The detail line under the list still prints the whole set.
// Both widths are in pixels; measuring them is the caller's job, so the decision stays here
// where a test can reach it.
inline std::wstring IrqTargetColumnText(ULONG_PTR mask, int listTextWidth, int columnWidth) {
    if (listTextWidth <= columnWidth) return FormatCpuList(mask);
    return IrqProcessorCountText(mask);
}

// The game group's own processors, as a mask, so the overlap with a device's target set can
// be shown in the same vocabulary. Refuses rather than truncates: an unknown or out-of-range
// processor would silently drop a bit and the shown list would then be a different set from
// the one the mask names.
inline bool BuildIrqMask(const Topology& t, const std::vector<ULONG>& lps, ULONG_PTR& outMask) {
    if (lps.empty()) return false;
    ULONG_PTR m = 0;
    for (size_t i = 0; i < lps.size(); ++i) {
        const ULONG lp = lps[i];
        if (lp >= kIrqMaxLogicalProcessors) return false;
        if (!FindByLp(t, lp)) return false;
        m |= ((ULONG_PTR)1 << lp);
    }
    outMask = m;
    return true;
}

// ---- Measurement -----------------------------------------------------------
// One logical processor's share of a capture. `samples` counts VALID readings only: an item
// whose CStatus was not valid contributes NOTHING and is not a 0.0%.
struct CoreDpcStat {
    ULONG  lp = 0;
    int    samples = 0;
    double meanDpcPct = 0.0, minDpcPct = 0.0, maxDpcPct = 0.0;
    double meanIsrPct = 0.0, minIsrPct = 0.0, maxIsrPct = 0.0;
    bool   inGameGroup = false;
};

// Interrupt service plus deferred procedure calls. Both preempt every thread on the
// processor, so the pair is what a thread-placement product cannot reach, and the pair is
// what "hot" is measured against.
inline double IrqCombinedPct(const CoreDpcStat& c) { return c.meanIsrPct + c.meanDpcPct; }

inline bool IrqCoreIsMeasured(const CoreDpcStat& c) { return c.samples >= kIrqMinSamples; }

inline bool IrqCoreIsHot(const CoreDpcStat& c) {
    return IrqCoreIsMeasured(c) && IrqCombinedPct(c) >= kIrqHotPercent;
}

// GROUP MEMBERSHIP IS DECIDED BY THE GROUP'S OWN PROCESSOR LIST AND NEVER BY WHETHER A
// SAMPLE EXISTS. A processor the counters never named is still in the group it is in; asking
// the RESULTS instead would let "N of M processors in that group" describe a different set
// from the mask this page had just printed. [M] Council review 2026-09-08, finding H8.
inline bool IrqLpIsInGameGroup(ULONG lp, const std::vector<ULONG>& groupLps) {
    for (size_t i = 0; i < groupLps.size(); ++i)
        if (groupLps[i] == lp) return true;
    return false;
}

// Marks membership from the game group's own processor list. Takes the LIST and not a mask,
// so it stays correct for a caller that has processors this page would refuse to encode.
inline void IrqMarkGameGroup(std::vector<CoreDpcStat>& cores,
                             const std::vector<ULONG>& groupLps) {
    for (size_t i = 0; i < cores.size(); ++i)
        cores[i].inGameGroup = IrqLpIsInGameGroup(cores[i].lp, groupLps);
}

// Index of the measured in-group processor carrying the most interrupt and DPC time, or -1
// when nothing in the group was measured at all. Ties go to the lower index so two runs on
// one machine name the same processor.
inline int IrqHottestInGroupIndex(const std::vector<CoreDpcStat>& cores) {
    int best = -1;
    for (size_t i = 0; i < cores.size(); ++i) {
        if (!cores[i].inGameGroup || !IrqCoreIsMeasured(cores[i])) continue;
        if (best < 0 || IrqCombinedPct(cores[i]) > IrqCombinedPct(cores[(size_t)best]))
            best = (int)i;
    }
    return best;
}

// The same question over every processor, in scope or not. A hot processor OUTSIDE the game's
// group is not the warning this page exists for, but reporting nothing at all would leave the
// user believing the machine was quiet.
inline int IrqHottestOverallIndex(const std::vector<CoreDpcStat>& cores) {
    int best = -1;
    for (size_t i = 0; i < cores.size(); ++i) {
        if (!IrqCoreIsMeasured(cores[i])) continue;
        if (best < 0 || IrqCombinedPct(cores[i]) > IrqCombinedPct(cores[(size_t)best]))
            best = (int)i;
    }
    return best;
}

// THE M IN "N of M processors in that group". Counted from the group's own list against
// every processor this page has a ROW for, so every processor in the count is one the user
// can look at - measured or not measured. It is deliberately NOT counted from the sampled
// results: a processor PDH never returned would then leave the group entirely, and the count
// beside the warning would name a smaller set than the mask above it.
inline int IrqCoresInGroup(const std::vector<ULONG>& allLps,
                           const std::vector<ULONG>& groupLps) {
    int n = 0;
    for (size_t i = 0; i < allLps.size(); ++i)
        if (IrqLpIsInGameGroup(allLps[i], groupLps)) ++n;
    return n;
}

// Measured in-group processors sitting at or under kIrqQuietPercent. Counted separately from
// the group size because an unmeasured processor is neither quiet nor loud.
inline int IrqQuietCoresInGroup(const std::vector<CoreDpcStat>& cores) {
    int n = 0;
    for (size_t i = 0; i < cores.size(); ++i)
        if (cores[i].inGameGroup && IrqCoreIsMeasured(cores[i]) &&
            IrqCombinedPct(cores[i]) <= kIrqQuietPercent)
            ++n;
    return n;
}

// THE WARNING THIS PAGE EXISTS FOR: a processor carrying interrupt and DPC time that is also
// inside the group this machine's own profile put the game on.
inline bool IrqHotCoreIsInGameGroup(const std::vector<CoreDpcStat>& cores) {
    const int idx = IrqHottestInGroupIndex(cores);
    return idx >= 0 && IrqCoreIsHot(cores[(size_t)idx]);
}

// ---- What the registry says, and what Windows says ------------------------
// Two keys, and they can disagree. `Affinity Policy` is what somebody asked for;
// `Affinity Policy - Temporal` is what Windows itself recorded. [M] On the reference machine
// one graphics adapter had a policy naming CPUs 16-31 while the temporal target set named a
// striped half of the machine that included the loaded processor - so showing only the policy
// would have reported the INPUT and called it the OUTCOME.
struct IrqPolicyReadout {
    bool      readFailed    = false;
    bool      policyPresent = false;   ULONG_PTR policyMask = 0;
    // THE VALUE IS THERE AND COULD NOT BE DECODED - a third state, because two were not
    // enough. With present/absent alone, an AssignmentSetOverride of a length this page
    // cannot read folded into "not set", which is the one fold the comment on IrqPolicyState
    // forbids. [M] Council review 2026-09-08, C2 / H3.
    bool      policyUnreadable = false;
    bool      targetPresent = false;   ULONG_PTR targetMask = 0;
};

enum class IrqAgreement { Unreadable, NeitherPresent, PolicyOnly, TargetOnly, Agree, Disagree };

inline IrqAgreement IrqClassifyAgreement(const IrqPolicyReadout& r) {
    // UNREADABLE FIRST, AND A POLICY THAT WOULD NOT DECODE COUNTS AS UNREADABLE. It must not
    // fall through to NeitherPresent or to TargetOnly: both of those sentences say, in as
    // many words, that this device carries no interrupt affinity policy.
    if (r.readFailed || r.policyUnreadable) return IrqAgreement::Unreadable;
    if (!r.policyPresent && !r.targetPresent) return IrqAgreement::NeitherPresent;
    if (r.policyPresent && !r.targetPresent) return IrqAgreement::PolicyOnly;
    if (!r.policyPresent && r.targetPresent) return IrqAgreement::TargetOnly;
    return r.policyMask == r.targetMask ? IrqAgreement::Agree : IrqAgreement::Disagree;
}

inline std::wstring IrqAgreementText(IrqAgreement a, const IrqPolicyReadout& r) {
    switch (a) {
        case IrqAgreement::Unreadable:
            return L(IrqAgreementUnreadable);
        case IrqAgreement::NeitherPresent:
            return L(IrqAgreementNeitherPresent);
        case IrqAgreement::PolicyOnly:
            return F(IrqAgreementPolicyOnlyFmt, FormatCpuListWithCount(r.policyMask));
        case IrqAgreement::TargetOnly:
            return F(IrqAgreementTargetOnlyFmt, FormatCpuListWithCount(r.targetMask));
        case IrqAgreement::Agree:
            return F(IrqAgreementAgreeFmt, FormatCpuListWithCount(r.policyMask));
        case IrqAgreement::Disagree:
            return Fmt(IrqAgreementDisagreeFmt,
                       { FormatCpuListWithCount(r.policyMask),
                         FormatCpuListWithCount(r.targetMask) });
    }
    return L(IrqAgreementUnknown);
}

// The static policy column, on its own. Unreadable is NEVER folded into "not set": an
// unreadable value must not read as absent any more than it may read as present.
enum class IrqPolicyState { NotConfigured, Configured, Unreadable };

// ONE decision, so the device row, the detail sentence and the agreement classifier cannot
// drift apart. The temporal TargetSet path already routed a failed decode to Unreadable
// through readFailed; this is the static path saying the same thing the same way.
inline IrqPolicyState IrqPolicyStateOf(const IrqPolicyReadout& r) {
    if (r.readFailed || r.policyUnreadable) return IrqPolicyState::Unreadable;
    if (r.policyPresent) return IrqPolicyState::Configured;
    return IrqPolicyState::NotConfigured;
}

inline std::wstring IrqPolicyStateText(IrqPolicyState s,
                                       const std::wstring& cpuListWithCount) {
    switch (s) {
        case IrqPolicyState::NotConfigured:
            return L(IrqPolicyNotSet);
        case IrqPolicyState::Configured:
            return F(IrqPolicySetFmt, cpuListWithCount);
        case IrqPolicyState::Unreadable:
            return L(IrqPolicyUnreadable);
    }
    return L(IrqPolicyUnknown);
}

// ---- Naming the group honestly ---------------------------------------------
// [M] On the reference machine the derived names are "Cache" and "Freq", NOT "CCD0" -
// src\topology.cpp emits those for an asymmetric-cache part. NO STRING HERE MAY HARDCODE A
// GROUP NAME; the name is always passed in.
enum class GameGroupSource { LiveProfile, MachineDefault, Unknown };

inline const wchar_t* GameGroupPhrase(GameGroupSource s) {
    switch (s) {
        case GameGroupSource::LiveProfile:    return L(IrqGameGroupLive);
        case GameGroupSource::MachineDefault:
            return L(IrqGameGroupDefault);
        case GameGroupSource::Unknown:        return L(IrqGameGroupUnknown);
    }
    return L(IrqGameGroupFallback);
}

// ---- Number formatting shared by every sentence ---------------------------
// Two decimals everywhere, so a figure quoted on screen matches a figure pasted from the
// clipboard and both match what Get-Counter prints.
inline std::wstring IrqFormatPct(double v) {
    wchar_t buf[32];
    swprintf(buf, 32, L"%.2f", v);
    return std::wstring(buf);
}

// ---- Every remaining user-facing literal -----------------------------------
inline const wchar_t* IrqBenchIntroText() {
    return L(IrqBenchIntro);
}

// The card on the Settings General page. These three live HERE rather than in settings.cpp
// for one reason: the wording gate in tests\test_main.cpp pins the strings in THIS file, and
// a sentence written next to the button that opens the page would sit outside it.
inline const wchar_t* IrqCardHeadingText() { return L(IrqCardHeading); }

// THIS SENTENCE IS NARROW ON PURPOSE, AND THE WIDE ONE IT REPLACED WAS MEASURED WRONG. It
// used to say "no processor assignment can move one" and "there is a kind of stutter nothing
// on this window can reach", and Council review struck both on 2026-09-08:
//
//   [M] The first is contradicted by this project's own measurement. On the machine this was
//   developed on the interrupt and DPC load MOVED, from CPU 1 to CPU 3, when Windows' own
//   Affinity Policy - Temporal\TargetSet changed. A processor assignment demonstrably did
//   move one, so no sentence here may say that none can.
//   [M] The second asserts a symptom. NO FRAME RATE HAS EVER BEEN MEASURED BY THIS PRODUCT,
//   not here and not anywhere else in it, so stutter is not this page's to claim - and the
//   bench intro one click away says a high DPC percentage has never been shown to change
//   anything a player would notice.
//
// What survives is the narrow claim, and it is the one the intro already makes: a CPU Set is
// a THREAD-scheduling preference, a DPC is not a thread, so the assignment this window makes
// cannot reach one. Pinned character for character by Test_Y11 - the wording deny-list in
// Test_X10 cannot catch a sentence that is merely too strong, because it says no banned word.
inline const wchar_t* IrqCardLineText() {
    return L(IrqCardLine);
}

inline const wchar_t* IrqCardButtonCaption() { return L(IrqCardButton); }

inline const wchar_t* IrqDeviceHeadingText() {
    return L(IrqDeviceHeading);
}

inline const wchar_t* IrqNoDevicesText() {
    return L(IrqNoDevices);
}

inline const wchar_t* IrqWindowsChoosesText() { return L(IrqWindowsChooses); }
inline const wchar_t* IrqUnreadableColumnText() { return L(IrqUnreadableColumn); }
inline const wchar_t* IrqNotRecordedText() { return L(IrqNotRecorded); }
inline const wchar_t* IrqNotSetText() { return L(IrqNotSet); }

// THE SENTENCE WHILE A CAPTURE HAS NOT YET PRODUCED A FIGURE FOR THE GAME'S GROUP. It is shown
// from the moment a capture starts - on open and after "Measure again" - until a processor in
// the group has kIrqMinSamples valid samples, so it may not say "after this page opens".
// Before visual gate round 6c (2026-12-07) only an EMPTY result got it; a capture one or two
// samples in fell through to IrqNoGroupMeasuredSentence, the end-of-capture verdict, beside a
// button still reading "Measuring 2 of 7...".
inline std::wstring IrqNotStartedText() {
    return F(IrqNotStartedFmt, std::to_wstring(kIrqMinSamples));
}

// The cell a processor row shows while the capture is still running and that processor has
// fewer than kIrqMinSamples valid samples. "not measured" is the end-of-capture state; this
// one says the figure is on its way.
inline const wchar_t* IrqCollectingCellText() { return L(IrqCollectingCell); }

// Whether the capture is still too young to say anything about the game's group: a capture is
// running and no processor in the group has reached kIrqMinSamples. While it holds, the
// verdict is IrqNotStartedText, the heading dot is neutral and Copy is held back.
inline bool IrqStillCollecting(bool capturing, const std::vector<CoreDpcStat>& cores) {
    if (cores.empty()) return true;
    return capturing && IrqHottestInGroupIndex(cores) < 0;
}

// THE HOT-PROCESSOR WARNING. Names the processor, its two figures, the spread the figure came
// from, how many samples it rests on, the group it is in, and how many of that group's
// processors were quiet - so every part of the claim is checkable on screen.
inline std::wstring IrqHotCoreSentence(const CoreDpcStat& hottest, int quietCoresInGroup,
                                       int coresInGroup, GameGroupSource src,
                                       const std::wstring& groupMaskName) {
    std::wstring s = Fmt(IrqHotCoreLeadFmt,
                         { std::to_wstring(hottest.lp), IrqFormatPct(hottest.meanDpcPct),
                           IrqFormatPct(hottest.meanIsrPct), IrqFormatPct(hottest.minDpcPct),
                           IrqFormatPct(hottest.maxDpcPct),
                           std::to_wstring(hottest.samples) });
    if (!groupMaskName.empty()) s += L"\"" + groupMaskName + L"\", ";
    s += GameGroupPhrase(src);
    s += Fmt(IrqHotCoreTailFmt,
             { std::to_wstring(quietCoresInGroup), std::to_wstring(coresInGroup),
               IrqFormatPct(kIrqQuietPercent) });
    return s;
}

inline std::wstring IrqNoHotCoreSentence(const CoreDpcStat& highest) {
    return Fmt(IrqNoHotCoreFmt,
               { IrqFormatPct(kIrqHotPercent), std::to_wstring(highest.lp),
                 IrqFormatPct(IrqCombinedPct(highest)) });
}

// The hot processor is real but sits OUTSIDE the group the game was put on. Reported rather
// than hidden, and deliberately NOT reported as the warning above.
inline std::wstring IrqHotCoreOutsideGroupSentence(const CoreDpcStat& hottest,
                                                   GameGroupSource src,
                                                   const std::wstring& groupMaskName) {
    std::wstring s = Fmt(IrqHotCoreOutsideLeadFmt,
                         { std::to_wstring(hottest.lp), IrqFormatPct(hottest.meanDpcPct),
                           IrqFormatPct(hottest.meanIsrPct) });
    if (!groupMaskName.empty()) s += L"\"" + groupMaskName + L"\", ";
    s += GameGroupPhrase(src);
    s += L(IrqHotCoreOutsideTail);
    return s;
}

inline std::wstring IrqNoGroupMeasuredSentence(GameGroupSource src,
                                               const std::wstring& groupMaskName) {
    std::wstring s = L(IrqNoGroupMeasuredLead);
    if (!groupMaskName.empty()) s += L"\"" + groupMaskName + L"\", ";
    s += GameGroupPhrase(src);
    s += L(IrqNoGroupMeasuredTail);
    return s;
}

inline std::wstring IrqNotMeasuredSentence(ULONG lp) {
    return Fmt(IrqNotMeasuredFmt,
               { std::to_wstring(lp), std::to_wstring(kIrqMinSamples) });
}

// Generated from the capture parameters this page actually used, so a user who runs it gets
// the same shape of number rather than a command that was true when it was typed.
inline std::wstring IrqReproductionCommand() {
    std::wstring s = L(IrqReproLead);
    s += std::to_wstring(kIrqCollects);
    s += L(IrqReproMiddle);
    s += std::to_wstring(kIrqCollects - 1);
    s += L(IrqReproTail);
    return s;
}

// The caption of the button that starts a new capture. While a capture runs the button is
// disabled, and a greyed "Measure again" with nothing beside it does not say why - so the
// caption counts the usable samples against the same total the reproduction command quotes.
// The total comes from kIrqCollects, never a typed 7.
inline std::wstring IrqMeasureButtonText(bool capturing, int samplesSoFar) {
    if (!capturing) return L(IrqBtnAgain);
    const int total = kIrqCollects - 1;
    if (samplesSoFar < 0) samplesSoFar = 0;
    if (samplesSoFar > total) samplesSoFar = total;
    return Fmt(IrqMeasuringFmt, { std::to_wstring(samplesSoFar), std::to_wstring(total) });
}

// THE IRQ WINDOW'S ELASTIC HEIGHTS. `available` is the client height left after every measured,
// unclippable part (cards' fixed text, gaps, footer). Height is given up in this order:
//   1. the two lists shrink to their minimums (above that, two thirds go to the processors);
//   2. the intro shrinks, down to minIntro - it scrolls, so none of its text is lost;
//   3. the two lists shrink TOGETHER, in proportion to their minimums, down to 0.
//   4. with the lists at 0, the intro gives up the rest, below minIntro, down to 0.
// Step 3 was "the PCI list takes what is left" until Council round 1 (2026-12-06): on a
// 1366x768 screen at 125% the PCI list went to 0 while the processor list kept its minimum.
// Step 4 is Council round 2: the intro used to keep minIntro even when that alone was more
// than `available`, which pushed the cards below it past the footer. Nothing returned is
// negative, and the three always sum to at most max(available, 0) - so the only height that
// can still be clipped is the fixed part itself, which the window's minimum size covers.
// The sums are taken in long long so no input can overflow them.
struct IrqHeights {
    int intro;
    int coreList;
    int devList;
};

inline IrqHeights IrqSplitHeights(int available, int introH, int minIntro, int minCore,
                                  int minDev) {
    if (available < 0) available = 0;
    if (introH < 0) introH = 0;
    if (minIntro > introH) minIntro = introH;
    if (minIntro < 0) minIntro = 0;
    if (minCore < 0) minCore = 0;
    if (minDev < 0) minDev = 0;
    const long long minLists = static_cast<long long>(minCore) + minDev;
    IrqHeights h = { introH, minCore, minDev };
    const long long spare = static_cast<long long>(available) - introH;
    if (spare >= minLists) {
        const long long twoThirds = spare * 2 / 3;
        long long core = twoThirds > minCore ? twoThirds : minCore;
        long long dev = spare - core;
        if (dev < minDev) {
            dev = minDev;
            core = spare - minDev;
        }
        // spare <= available, an int, so both fit.
        h.coreList = static_cast<int>(core);
        h.devList = static_cast<int>(dev);
        return h;
    }
    const long long shortBy = minLists - spare;
    h.intro = static_cast<long long>(introH) - shortBy > minIntro
                  ? static_cast<int>(introH - shortBy)
                  : minIntro;
    if (h.intro > available) h.intro = available;   // step 4
    const int lists = available - h.intro;           // >= 0: h.intro <= available
    if (lists >= minLists) {
        h.coreList = minCore;
        h.devList = lists - minCore;
    } else {
        h.coreList = minLists > 0 ? static_cast<int>(static_cast<long long>(lists) * minCore /
                                                       minLists)
                                  : 0;
        h.devList = lists - h.coreList;
    }
    return h;
}

inline std::wstring IrqGameGroupSentence(GameGroupSource src, const std::wstring& groupMaskName,
                                         ULONG_PTR groupMask) {
    std::wstring s = L(IrqMeasuredAgainst);
    if (!groupMaskName.empty()) s += L"\"" + groupMaskName + L"\", ";
    s += GameGroupPhrase(src);
    s += L": " + FormatCpuListWithCount(groupMask) + L".";
    return s;
}

}  // namespace cd
