// Game Optimizer - pure environment-status wording shared by Settings and unit tests.
#pragma once

#include <string>

#include "lang.h"
#include "util.h"

namespace cd {

inline std::wstring FormatGameModeEnvironmentStatus(GameModeState state) {
    switch (state) {
        case GameModeState::On:            return L(EnvGameModeOn);
        case GameModeState::Off:           return L(EnvGameModeOff);
        default:                           return L(EnvGameModeNotDeterminable);
    }
}

inline const wchar_t* AmdVCacheComponentStateText(AmdVCacheServiceState state) {
    switch (state) {
        case AmdVCacheServiceState::NotInstalled:     return L(EnvAmdVCacheNotInstalled);
        case AmdVCacheServiceState::InstalledButStopped: return L(EnvAmdVCacheInstalledStopped);
        case AmdVCacheServiceState::Running:          return L(EnvAmdVCacheRunning);
        default:                                      return L(EnvAmdVCacheNotDeterminable);
    }
}

inline std::wstring FormatAmdVCacheEnvironmentStatus(AmdVCacheServiceState state) {
    return std::wstring(L"AMD 3D V-Cache Performance Optimizer: ") +
           AmdVCacheComponentStateText(state);
}

// ONLY THE SERVICE IS REPORTED, AND THE OMISSION OF THE DRIVER IS DELIBERATE - do not
// "restore" it. amd3dvcache.sys is PnP-loaded onto the ACPI device node, so it runs whether
// or not amd3dvcacheSvc does; measured live, Running with the service Disabled AND Stopped.
// It relays one value to firmware and carries no policy of its own, so it is inert without
// the per-session agent the service launches. Its state therefore tells the user nothing they
// can act on, and printing it beside the service invited exactly the wrong conclusion - that
// a still-Running driver meant stopping the service had failed. Stopping the SERVICE is the
// whole lever, and it takes effect immediately.
//
// ONE LINE, NO LINE BREAK AND NO INDENT (review W2-S, 2026-12-06): the product name and the
// word "service" read as one phrase, and "service" appears exactly once.
inline std::wstring FormatAmdVCacheComponentsEnvironmentStatus(
    AmdVCacheServiceState serviceState) {
    return std::wstring(L"AMD 3D V-Cache Performance Optimizer service (amd3dvcacheSvc): ") +
           AmdVCacheComponentStateText(serviceState);
}

// Returned text is empty when there is nothing recorded (originalStart < 0), so the caller
// can skip the row entirely rather than showing a placeholder.
inline std::wstring FormatVCacheRestoreHint(int originalStart) {
    if (originalStart < 0) return {};
    return F(EnvVCacheRestoreHint, std::to_wstring(originalStart));
}

inline const wchar_t* ServiceStartTypeText(int startValue) {
    switch (startValue) {
        case 0: return L(EnvStartBoot);
        case 1: return L(EnvStartSystem);
        case 2: return L(EnvStartAutomatic);
        case 3: return L(EnvStartManual);
        case 4: return L(EnvStartDisabled);
        default: return L(EnvStartNotDeterminable);
    }
}

inline bool AmdVCacheRestartRequired(AmdVCacheServiceState state, int configuredStart) {
    if (configuredStart < 0) return false;
    return (configuredStart == 4 && state == AmdVCacheServiceState::Running) ||
           (configuredStart != 4 && state == AmdVCacheServiceState::InstalledButStopped);
}

inline std::wstring FormatAmdVCacheComponentEnvironmentLine(
    const wchar_t* component, const wchar_t* serviceName,
    AmdVCacheServiceState state, int configuredStart) {
    std::wstring line = std::wstring(component) + L" (" + serviceName + L"): " +
                        AmdVCacheComponentStateText(state) + L", start type " +
                        ServiceStartTypeText(configuredStart);
    if (AmdVCacheRestartRequired(state, configuredStart)) line += L(EnvRestartRequired);
    return line;
}

// The Settings environment card's service line, exactly as shown: the product name, then the
// component line above for the service. ONE line, and "service" appears once - the component
// line supplies it, so the prefix must not repeat it. settings.cpp is not in the unit-test
// build, which is why the composition lives here where a test can see it.
inline std::wstring FormatAmdVCacheServiceEnvironmentLine(AmdVCacheServiceState state,
                                                          int configuredStart) {
    return std::wstring(L"AMD 3D V-Cache Performance Optimizer ") +
           FormatAmdVCacheComponentEnvironmentLine(L"service", L"amd3dvcacheSvc", state,
                                                   configuredStart);
}

inline std::wstring AmdVCacheRunningEffectText() {
    return L"It normally parks the non-cache CCD while a game is running. While that CCD "
           L"is parked, a background mask pointing at it is effectively inert.";
}

}  // namespace cd
