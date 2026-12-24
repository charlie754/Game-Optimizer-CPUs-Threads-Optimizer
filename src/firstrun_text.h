#pragma once

#include <string>

#include "lang.h"
#include "topology.h"
#include "util.h"

namespace cd {

inline std::wstring Page2GameModeText(const EnvironmentInfo& env, const Topology& t,
                                      bool& warnOut) {
    const bool multiDomain = t.domains.size() > 1;
    warnOut = env.gameModeState == GameModeState::On && multiDomain && env.isAmd;

    std::wstring s = L(Page2CpuPrefix);
    s += env.cpuBrand.empty() ? std::wstring(L(Page2CpuNotReported)) : env.cpuBrand;
    s += L"\r\n\r\n";

    if (env.gameModeState == GameModeState::NotDeterminable) {
        s += L(Page2GameModeNotDeterminable);
    } else if (warnOut) {
        s += L(Page2GameModeWarn);
    } else if (env.gameModeState == GameModeState::Off) {
        s += L(Page2GameModeOff);
    } else {
        s += L(Page2GameModeOnNoConflict);
    }
    return s;
}

inline std::wstring Page2VCacheText(const EnvironmentInfo& env,
                                    bool followsGameModeSection) {
    std::wstring s;
    if (followsGameModeSection)
        s = L(Page2VCacheLead);
    // THE AGENT IS TESTED FIRST, BEFORE THE SERVICE-STATE BRANCHES, AND THE ORDER IS THE POINT.
    //
    // Seeing amd3dvcacheUser.exe in our own session is a DIRECT OBSERVATION of the thing that
    // actually steers. Every branch below it is metadata ABOUT that thing, read from the service
    // control manager - and the SCM can fail to open, which yields NotDeterminable. Answering
    // "not determinable" while the agent is visibly running would be reporting ignorance we do
    // not have.
    //
    // The service only launches the agent, and the agent is not job-bound to it, so a stopped or
    // unreadable service says nothing about whether the optimizer is working.
    if (env.amdVCacheAgentRunning) {
        s += L(Page2VCacheActive);
    } else if (env.amdVCacheServiceState == AmdVCacheServiceState::NotDeterminable) {
        // The agent was not seen AND the service could not be read, so we genuinely do not know.
        // Not seeing a process is weaker evidence than seeing one: it can also mean the snapshot
        // failed, so it is not promoted into a claim that nothing is running.
        s += L(Page2VCacheNotDeterminable);
    } else if (env.amdVCacheServiceState == AmdVCacheServiceState::NotInstalled) {
        s += L(Page2VCacheNotInstalled);
    } else {
        s += L(Page2VCacheInstalledNotActive);
    }
    return s;
}

}  // namespace cd
