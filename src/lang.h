// Game Optimizer - user-interface strings in two languages: English (default) and Russian.
//
// Every user-facing string in the program lives here, keyed by StringId, and the L(id)
// helper returns the string in the current language. The current language is chosen at
// startup from the UI language the user picked (stored in config.ini), falling back to the
// system UI language, then to English. It can be changed at any time from Settings and the
// whole window is rebuilt on the next paint pass so no restart is needed.
//
// WHY A HAND-ROLLED LOOKUP RATHER THAN .RC STRING TABLES
//
//   * String tables are compiled per-language DLLs or need multiple .rc files and
//     LoadStringW, which is more build plumbing than this project wants.
//   * This file is plain C++, parsed the same by every translation unit and by the
//     unit-test harness, so a test can pin any wording character for character.
//   * English and Russian sit side by side, so a reviewer can see both at once.
//
// RUSSIAN TRANSLATIONS
//
// They are done by hand, idiomatic, and keep UI terms stable across screens:
//   "CPU Set"      -> "набор процессоров CPU"   (kept as "CPU Set" in a few technical
//                                          places where the Windows API term is the
//                                          only correct one)
//   "mask"         -> "маска"
//   "profile"      -> "профиль"
//   "game"         -> "игра"
//   "background"   -> "фоновые"
//   "parked"       -> "припаркован"
//   "SMT"          -> "SMT" (vendor acronym, kept Latin)
//   "CCD"          -> "CCD" (vendor acronym, kept Latin)
//   "P-cores/E-cores" -> "P-ядра/E-ядра"
//   "tray"         -> "область уведомлений"

#pragma once

#include <initializer_list>
#include <string>

namespace cd {

// ---- The two languages ------------------------------------------------------

enum class Lang { English = 0, Russian = 1 };

// Current UI language. Starts at DetectSystemLanguage(), can be overridden from Settings
// (which writes it into config.ini) and is read by L() on every call.
Lang CurrentLanguage();
void SetLanguage(Lang lang);

// The language Windows reports for the current user's UI (GetUserDefaultLocaleName),
// or Lang::English when it cannot be read.
Lang DetectSystemLanguage();

// Human-readable name of each language, in ITS OWN language, for the Settings selector.
const wchar_t* LangName(Lang lang);

// ---- Every user-facing string, one ID per string ----------------------------
//
// NB: IDs are grouped by the file they used to live in. Adding a string means adding an
// enum value here and both language rows in lang.cpp's tables - nothing else.

enum StringId {
    // ---- app identity -------------------------------------------------------
    AppTitle,                    // "Game Optimizer"

    // ---- main.cpp: startup / message boxes ----------------------------------
    MsgTopologyUnavailable,      // tray tooltip when topology could not be read
    MsgStartupFailureWindow,     // "could not create its message window"
    MsgBenchNeedsTopology,       // "--bench needs a detected CPU topology..."
    MsgEngineStartFailure,       // "engine could not be started"
    MsgCouldNotReadTopology,     // modal: "could not read this machine's CPU topology..."
    MsgTopologyChanged,          // modal: "CPU layout has changed since ... last ran"
    MsgPaused,                   // tray notification: "Paused. All CPU Set assignments cleared."
    MsgResumed,                  // tray notification: "Resumed."
    MsgStartupEntryFailed,       // message box: could not write the Run value
    MsgBenchmarkTitle,           // message box title: "Game Optimizer - benchmark"

    // ---- tray.cpp: context menu ---------------------------------------------
    TraySettings,                // "&Settings..."
    TrayPause,                   // "&Pause Game Optimizer"
    TrayResume,                  // "&Resume Game Optimizer"
    TrayStartup,                 // "Start with &Windows"
    TrayOpenConfigFolder,        // "&Open config folder"
    TrayExit,                    // "E&xit"

    // ---- bgpause_text.h: tray pause rows ------------------------------------
    BgPauseResumeGame,           // "Resume <exe>"
    BgPausePauseGameSwitch,      // "Pause <exe> - switch to another window first"
    BgPausePauseGameMinSuspend,  // "Pause <exe> (minimize + suspend)"
    BgPausePauseGameNoProcess,   // "Pause <exe> - no safe process to pause right now"
    BgPauseNoticePrefix,         // prefix for pause/resume failure notices
    BgPauseCannotPauseAccessDenied,
    BgPauseDidNotPauseJournalFailed,
    BgPauseDidNotPauseMinimizeFailed,
    BgPauseCouldNotPauseOpenFailed,
    BgPauseCouldNotPauseGeneric,
    BgPauseCouldNotResumeGeneric,
    BgPauseCheckbox,             // "Pause and minimize this game while another game is in front"
    BgPauseAutoPinOnHoldNotFront,
    BgPauseAutoPinGamePaused,
    BgPauseGoverningPillPaused,
    BgPauseGoverningPillNow,
    BgPauseWarningTextId,
    BgPausePauseOthersCheckbox,  // "Pause other games while this one is in front"
    BgPauseSuspendedYesUs,
    BgPauseSuspendedUnknown,
    BgPauseSuspendedYesExternal,
    BgPauseSuspendedNo,

    // ---- settings_pages.h: tab labels ---------------------------------------
    TabProfiles,                 // "Profiles"
    TabCoreMap,                  // "CPU Core Map"
    TabGpuAssignment,            // "GPU Assignment"
    TabSettings,                 // "Settings"

    // ---- settings.cpp: picker dialog ----------------------------------------
    PickerFilterLabel,           // "Filter:"
    PickerSearchPlaceholder,     // "Search games..."
    PickerButtonSelect,          // "Select"
    PickerButtonCancel,          // "Cancel"
    PickerColumnPid,             // "PID"
    PickerColumnProcess,         // "Process"
    PickerColumnCpu,             // "CPU"
    PickerColumnTitle,           // "Window title"
    PickerHintWithCpu,           // "%d of %d processes shown, busiest first. CPU%% is machine-wide."
    PickerHintNoCpu,             // "%d of %d processes shown. CPU%% appears after the first refresh."

    // ---- settings.cpp: page labels / headings -------------------------------
    PageProfiles,                // used by nav bar / headings (see kSettingsPageLabels)
    PageCoreMap,
    PageGpuAssignment,
    PageSettings,

    // ---- settings.cpp: misc labels & buttons --------------------------------
    LblGame,                     // "Game"
    LblHeavyApps,                // "Heavy apps"
    LblGameMask,                 // "Game mask"
    LblHeavyMask,                // "Heavy mask"
    LblAutoPin,                  // "Auto-pin"
    LblExtremeMode,              // "Extreme game mode"
    LblStartWithWindows,         // "Start with Windows"
    LblNotifications,            // "Show notifications"
    LblLanguage,                 // "Language"
    LblInspectProcesses,         // "Inspect processes"
    LblApply,                    // "Apply"
    LblOK,                       // "OK"
    LblCancel,                   // "Cancel"
    LblAdd,                      // "Add"
    LblAddProfile,               // "Add profile..."
    LblDuplicate,                // "Duplicate"
    LblRemove,                   // "Remove"
    LblRename,                   // "Rename"
    LblSelectedProfile,          // "Selected profile"
    LblProfileEnabled,           // "Profile enabled"
    LblGameLabel,                // "Game:"
    LblPickRunning,              // "Pick running..."
    LblBrowse,                   // "Browse..."
    LblGameMaskLabel,            // "Game mask:"
    LblHeavyMaskLabel,           // "Heavy mask:"
    LblAutoPinCaption,           // "Auto-pin busy background processes"
    LblPctLabel,                 // "Pin a process above"
    LblExtremeModeCaption,       // "Extreme game mode - move every other process to the background mask"
    LblEditingMask,              // "Editing mask:"
    LblResetToDetected,          // "Reset to detected"
    CoreMapCreationFailed,       // "The CPU Core Map could not be created..."
    LblAddMask,                  // "Add mask..."
    LblRemoveMask,               // "Remove mask"
    LblOpenGpuPanel,             // "Open GPU Assignment"
    LblIrqOpen,                  // "Open interrupt/DPC readout"

    // ---- settings.cpp: status & info lines ----------------------------------
    StatusAutoPinHidden,
    StatusAutoPinOff,
    StatusAutoPinProfileOff,
    StatusAutoPinNoGame,
    StatusAutoPinAppPaused,
    StatusAutoPinAnotherProfile,
    StatusAutoPinWaitingForGame,
    StatusAutoPinActive,
    StatusAutoPinSuperseded,     // "Extreme game mode already covers every background process..."
    LblLegend,                   // "Legend"

    // ---- settings_warning.h --------------------------------------------------
    WarnGameModeActionable,
    WarnGameModeSingleDomain,
    AmdVCacheActiveWarning,      // "Warning - AMD 3D V-Cache is active..."
    BlockedProcessesNone,        // "Nothing Game Optimizer tried to move was refused..."
    BlockedProcessesLine,        // "Blocked (access denied), N processes in M apps: ..."
    ExtremeSweptLineHead,        // "Extreme game mode also requested ..."
    ExtremeSweptLineTail,        // "; N were not applied"
    ExtremeSweptAllListedAbove,  // ", all of them apps you already listed above"
    AutoPinInfoTip,              // tooltip on auto-pin (i)
    ExtremeModeInfoTip,          // tooltip on extreme mode (i)

    // ---- settings_environment.h ---------------------------------------------
    EnvGameModeOn,               // "Windows Game Mode: On"
    EnvGameModeOff,              // "Windows Game Mode: Off"
    EnvGameModeNotDeterminable,  // "Windows Game Mode: Not determinable"
    EnvAmdVCacheNotInstalled,    // "Not installed"
    EnvAmdVCacheInstalledStopped,// "Installed but stopped"
    EnvAmdVCacheRunning,         // "Running"
    EnvAmdVCacheNotDeterminable, // "Not determinable"
    EnvVCacheRestoreHint,        // "Game Optimizer recorded this driver's original Start value..."
    EnvStartBoot, EnvStartSystem, EnvStartAutomatic, EnvStartManual, EnvStartDisabled,
    EnvStartNotDeterminable,
    EnvRestartRequired,          // " - restart required"

    // ---- firstrun.cpp / firstrun_text.h -------------------------------------
    WizardTitlePage1,            // "Game Optimizer - 1 of 3: What we found"
    WizardTitlePage2,            // "Game Optimizer - 2 of 3: Windows Game Mode"
    WizardTitlePage3,            // "Game Optimizer - 3 of 3: Pick your first game"
    WizardHeadPage1,             // "What we found"
    WizardHeadPage2,             // "Windows Game Mode"
    WizardHeadPage3,             // "Pick your first game"
    WizardStep1, WizardStep2, WizardStep3, // "Step 1 of 3" ...
    WizardBtnLooksRight,         // "Looks right"
    WizardBtnLetMeEdit,          // "Let me edit"
    WizardBtnOpenGameMode,       // "Open Game Mode settings"
    WizardBtnBrowse,             // "Browse..."
    WizardBtnUseExample,         // "Use the Overwatch example"
    WizardBtnSkip,               // "Skip"
    WizardBtnBack,               // "< Back"
    WizardBtnNext,               // "Next >"
    WizardBtnFinish,             // "Finish"
    WizardSelectedExample,       // "Selected: the shipped \"Overwatch\" example profile..."
    WizardSelectedGame,          // "Selected: <game> (a profile will be created for it...)"
    WizardNothingSelected,       // "Nothing selected. Skip is fine..."
    WizardFilterLabel,           // "Filter:"
    WizardCardDetectionSummary,  // "Detection summary"
    WizardCardMasksDerived,      // "Masks derived for this CPU"
    WizardNoteEnv,               // "This wizard never changes either setting..."
    WizardConfidenceHigh,        // "Confidence: High"
    WizardConfidenceMedium,      // "Confidence: Medium"
    WizardConfidenceNone,        // "Confidence: None"
    WizardP1NoSplit,             // page 1 single-domain paragraph
    WizardP1RecommendedGame,     // "Recommended for the game: "
    WizardP1RecommendedHeavy,    // "Recommended for background apps: "
    WizardP1DetectedFormat,      // "Detected %s: %d cache domain(s) across %d logical processors."
    WizardP1ConfidenceHighLong,  // "Detection confidence: High. ..."
    WizardP1ConfidenceMediumLong,// "Detection confidence: MEDIUM. ..."
    WizardP1ConfidenceNoneLong,  // "Detection confidence: NONE."
    WizardP1LogicalProcessors,   // " logical processors: "
    WizardP1MapFail,             // map control failed text
    WizardFactVCacheService,     // "AMD 3D V-Cache Performance Optimizer service"
    WizardDefaultProfileName,    // "Game" fallback profile name
    Page2CpuPrefix,              // "CPU: "
    Page2CpuNotReported,         // "(not reported by the registry)"
    Page2GameModeNotDeterminable,
    Page2GameModeWarn,
    Page2GameModeOff,
    Page2GameModeOnNoConflict,
    Page2VCacheLead,
    Page2VCacheActive,
    Page2VCacheNotDeterminable,
    Page2VCacheNotInstalled,
    Page2VCacheInstalledNotActive,

    // ---- envwarning_text.h --------------------------------------------------
    PopupGameModeActionable,
    PopupGameModeSingleDomain,

    // ---- coremap.cpp --------------------------------------------------------
    CoreMapAllCores,             // "All cores"
    CoreMapPCores,               // "P-cores"
    CoreMapECores,               // "E-cores"
    CoreMapClassCores,           // "Class %d cores"
    CoreMapCacheGroup,           // "Cache group"
    CoreMapFreqGroup,            // "Freq group"
    CoreMapFreqGroupN,           // "Freq %d group"
    CoreMapCCD,                  // "CCD%d"
    CoreMapDomain,               // "Domain %lu"
    CoreMapPGroup,               // "Processor group %u"
    CoreMapUnassigned,           // "Unassigned - %d logical processors - no cache domain"
    CoreMapLegend,               // "Legend"
    CoreMapLegendSelected,
    CoreMapLegendNotSelected,
    CoreMapLegendParked,
    CoreMapLegendExcluded,
    CoreMapNoTopology,           // "No CPU topology available."
    CoreMapHoverCell,            // "Hover a cell for details"
    CoreMapAbsentCell,           // "Absent - no logical processor here"
    CoreMapReadoutFormat,        // "LP %lu - core %lu - L3 %s - parked: %s"
    CoreMapReadoutUnknown,       // "unknown"
    CoreMapReadoutYes, CoreMapReadoutNo, // "yes" / "no"

    // ---- topology.cpp: summary line -----------------------------------------
    TopoCoreTypes,          // " core types: "
    TopoLogicalProcessorsAre, // " logical processors are "
    TopoAre,                // " are "
    TopoCoreGroups,         // " core groups: "
    TopoLogicalProcessors,  // " logical processors"

    // ---- gameprompt.cpp -----------------------------------------------------
    PromptTitle,                 // "Optimize CPU for this game?"
    PromptBodyPrefix,            // "Game Optimizer can put "
    PromptBodyMiddle,            // " on "
    PromptBodySuffix,            // " and keep background apps off those cores."
    PromptBtnApply,              // "Apply"
    PromptBtnNotNow,             // "Not now"
    PromptBtnNever,              // "Never for this game"
    PromptGameMaskFallback,      // "the game mask"

    // ---- gpuwindow.cpp ------------------------------------------------------
    GpuTitle,                    // "Game Optimizer - GPU Assignment"
    GpuBulkCaption,              // "Auto-assign GPU for gaming"
    GpuPlanNoInfo,               // "No GPU information is available."
    GpuPlanNothingCanMove,       // "Nothing can be moved: ..."
    GpuPlanGamesStayOn,          // "Games stay on ... ."
    GpuPrefsIncomplete,          // "Windows' GPU preferences could not all be read..."
    GpuUnreadableOne,            // "1 running program could not be opened..."
    GpuUnreadableMany,           // "%d running programs could not be opened..."
    GpuStatusMainGpu,            // main-GPU targeted status line
    GpuStatusIncompleteScan,     // incomplete-scan status line
    GpuNothingToMove,            // "nothing to move" line
    GpuDoubleClickHint,          // "Double-click a row, or press Space, to tick or untick it."
    GpuPathPlaceholder,          // "Select a row to see the full path of its program."
    GpuMsgThisTabBroken,         // "This tab could not be built completely..."
    GpuBtnClose,                 // "Close"
    GpuBtnApply,                 // "Apply"
    GpuBtnRemove,                // "Remove assignment"
    GpuBtnSelectAll,             // "Select all"
    GpuBtnClearSelection,        // "Deselect all"

    // ---- irqwindow.cpp ------------------------------------------------------
    IrqBtnAgain, IrqBtnCopy, IrqBtnClose,
    IrqIntroTitle,               // intro text lines

    // ---- sponsor.cpp (GDI fallback strip) -----------------------------------
    SponsorKofiTitle,            // "Support me on Ko-fi"
    SponsorKofiHandle,           // "@IRP_HongKong"
    SponsorGhLabel,              // "Star on GitHub"
    SponsorNoLink,               // "link not configured"
    SponsorGoatCopy1, SponsorGoatNow, SponsorGoatCopy2,
    SponsorGoatName, SponsorDaGoatName, SponsorDaGoatTag,
    SponsorDaGoatCopy1, SponsorDaGoatCopy2,
    SponsorGoatTag1, SponsorGoatTag2,
    SponsorOsd,
    SponsorCopyLine1, SponsorCopyLine2,

    // ---- settings.cpp: supplementary labels, status, prompts ----------------
    SettingsConfHigh,
    SettingsConfMedium,
    SettingsConfNone,
    SettingsTopologyFormat,
    StatusAutoPinGameFallback,
    StatusAutoPinMaskFallback,
    StatusAutoPinActiveCountFmt,
    StatusAutoPinActiveMovingFmt,
    StatusAppSingular, StatusAppPlural,
    SettingsHeavyAppsUse,
    StatusKeptPrefix, StatusNowPrefix,
    StatLogicalProcessors, StatOnThisMachine, StatCacheDomains,
    SectionEnvironment, SectionProcesses,
    PillAccessDenied, PillSomeDenied, PillAutoFailed, PillSomeFailed,
    PillDenied, PillFailed, PillSwept,
    MsgVCacheChangeIncomplete,
    MsgSetIdsMismatch,
    MsgConfigRepairedFmt,
    MsgConfigSaveFailedFmt,
    DlgNewProfileName,
    DlgNewProfileDefault,
    DlgRenameProfileName,
    DlgCopySuffix,
    DlgMaskNotDerived,
    DlgMaskCopyFirst,
    DlgNewMaskName,
    DlgMaskNameEmpty,
    DlgMaskNameExists,
    DlgMaskNameBelongsEntryFmt,
    DlgMaskNameReserved,
    DlgMaskRemoveAskFmt,
    DlgMaskUsedByFmt,
    DlgMaskUsedByOne,
    DlgMaskUsedByMany,
    DlgMaskUsedByTail,
    DlgProfileRemoveAskFmt,

    // ---- settings.cpp: remaining labels, dialogs, inspect report ------------
    PickerTitle,                 // "Pick a running process"
    SettingsWindowTitle,         // "Game Optimizer - Settings"
    GpuPanelCreateFailed,
    ChkVCacheStop,               // "Stop AMD's 3D V-Cache optimizer"
    ChkVCacheWarn,               // "Show the AMD 3D V-Cache warning at startup"
    ChkCudaGpu,                  // "Also set which GPU CUDA uses"
    BtnVCacheRestore,
    LblPollInterval,             // "Poll interval (ms):"
    BtnInspectEllipsis,          // "Inspect processes..."
    LblInThisMask,               // "In this mask"
    LblSignaturePrefix,          // "Signature  "
    MoreAutoPinnedFmt,           // "+%d more auto-pinned"
    MoreSweptFmt,                // "+%d more swept by extreme mode"
    MaskParkedMajorityFmt,       // "%d of %d processors in \"%s\" are currently parked - Windows may ignore this assignment."
    MsgMaskNeedsOneProcessor,
    MsgVCacheRestoreFailed,
    MsgVCacheRestoreDone,
    TitleRestartRequired,        // "Restart required"
    MsgRunValueFailed,
    LblCpuPercent,               // "% CPU"
    DlgExeFilter,                // file dialog filter
    DlgSelectExeTitle,           // "Select a game executable"
    InspectTitle,                // "What Game Optimizer assigned"
    InspectIntro,
    InspectEngineNotRunning,
    InspectNothingGoverned,
    InspectSectionPausedByUs,
    InspectSuspendCountFmt,      // "%d of %d"
    InspectSuspendUnknown,       // "unknown"
    InspectPausedFromTray,       // "paused from the tray"
    InspectPausedWhileFmt,       // "paused while %s was in front"
    InspectGameLineFmt,          // "%s (pid %lu) - profile %s; %s; threads suspended: %s; priority: %s\r\n"
    InspectSectionPauseNotice,
    InspectSectionCore0,
    InspectDpcLineFmt,           // "DPC+IRQ %d%% (%d IRQ/s)\r\n"
    InspectGameMovedOffCore0,
    InspectSectionExtreme,
    InspectGamePriorityRaised,
    InspectBackgroundLoweredFmt,
    InspectUnnamed,              // "(unnamed)"
    InspectProcHeaderFmt,        // "%s (pid %lu)\r\n"
    InspectSuspendedLineFmt,
    InspectPriorityLineFmt,
    InspectMaskNone,
    InspectMaskMissingFmt,
    InspectMaskLineFmt,
    InspectExtremeMovedFmt,
    InspectNotApplied,
    InspectReadbackOpenFailed,
    InspectReadbackMatchFmt,
    InspectReadbackNone,
    InspectReadbackOtherFmt,
    InspectParkedAllFmt,
    InspectParkedSomeFmt,
    InspectParkedNoneFmt,
    InspectAffinityUnreadable,
    InspectAffinityRestrictedFmt,
    InspectAffinityDefeatNote,
    InspectAffinityNone,
    InspectMatchCaveat,

    // ---- envwarning.cpp ------------------------------------------------------
    EnvWarnTitle,                // "Game Optimizer - Environment"
    EnvWarnDontShowAgain,        // "Don't show this again"
    EnvWarnPillAttention,        // "Needs attention"
    EnvWarnPillInfo,             // "For information"
    EnvWarnHeadVCache,           // "AMD 3D V-Cache"
    EnvWarnVCacheChangeFailed,   // "The AMD 3D V-Cache optimizer change did not complete. See the log for details."

    // ---- settings_environment.h: remaining prefixes --------------------------
    EnvVCachePrefix,             // "AMD 3D V-Cache Performance Optimizer: "
    EnvVCacheServicePrefix,      // "AMD 3D V-Cache Performance Optimizer service (amd3dvcacheSvc): "
    EnvStartTypeWord,            // ", start type "
    EnvVCacheRunningEffect,

    // ---- coremap.cpp: panel header detail and family tags --------------------
    CoreMapLogicalProcessorsSuffix,  // " - %d logical processors"
    CoreMapTagNoDomain,          // "no domain"
    CoreMapTagCache,             // "cache"
    CoreMapTagFreq,              // "freq"
    CoreMapTagPerf,              // "perf"
    CoreMapTagEff,               // "eff"
    CoreMapTagClass,             // "class"
    CoreMapTagCcd,               // "ccd"
    CoreMapTagAll,               // "all"
    CoreMapTagDomain,            // "domain"

    // ---- settings_warning.h: remaining wording --------------------------------
    WarnParkedPrefixFmt,         // "Warning: all N processors in \"mask\" are currently parked. "
    WarnParkedAgentCause,
    WarnParkedAgentAfterEffect,
    WarnParkedServiceCause,
    WarnParkedPresentCause,
    WarnParkedGenericTail,
    NameUnreadable,              // "(name unreadable)"
    ListMoreFmt,                 // " and N more"
    BackgroundMaskFallback,      // "the background mask"
    ExtremeProcessOne,           // " process"
    ExtremeProcessMany,          // " processes"
    ExtremeInAppsOne,            // " in N app: "
    ExtremeInAppsMany,           // " in N apps: "
    ExtremeMoreAppsOne,          // " and N more app"
    ExtremeMoreAppsMany,         // " and N more apps"

    // ---- main.cpp: remaining notifications ------------------------------------
    NotifyGameManagedFmt,        // "%s is now managed on %s."
    MsgStartupDetailPrefix,      // "\n\nDetail: "
    MsgStartupUnknownException,  // "unknown exception during startup"

    // ---- irq_policy.h ----------------------------------------------------------
    IrqRefusalNone,
    IrqRefusalMultiGroup,
    IrqRefusalTooManyProcessors,
    IrqRefusalProcessorNumbering,
    IrqRefusalCountersUnavailable,
    IrqRefusalUnknown,
    IrqNoProcessors,
    IrqProcessorOne,
    IrqProcessorMany,
    IrqCpuListWithCountFmt,      // "CPUs %s (%s %s)"
    IrqAgreementUnreadable,
    IrqAgreementNeitherPresent,
    IrqAgreementPolicyOnlyFmt,
    IrqAgreementTargetOnlyFmt,
    IrqAgreementAgreeFmt,
    IrqAgreementDisagreeFmt,
    IrqAgreementUnknown,
    IrqPolicyNotSet,
    IrqPolicySetFmt,
    IrqPolicyUnreadable,
    IrqPolicyUnknown,
    IrqGameGroupLive,
    IrqGameGroupDefault,
    IrqGameGroupUnknown,
    IrqGameGroupFallback,
    IrqBenchIntro,
    IrqCardHeading,
    IrqCardLine,
    IrqCardButton,
    IrqDeviceHeading,
    IrqNoDevices,
    IrqWindowsChooses,
    IrqUnreadableColumn,
    IrqNotRecorded,
    IrqNotSet,
    IrqNotStartedFmt,
    IrqCollectingCell,
    IrqHotCoreLeadFmt,
    IrqHotCoreTailFmt,
    IrqNoHotCoreFmt,
    IrqHotCoreOutsideLeadFmt,
    IrqHotCoreOutsideTail,
    IrqNoGroupMeasuredLead,
    IrqNoGroupMeasuredTail,
    IrqNotMeasuredFmt,
    IrqReproLead,
    IrqReproMiddle,
    IrqReproTail,
    IrqMeasuringFmt,
    IrqMeasuredAgainst,

    // ---- irqwindow.cpp ---------------------------------------------------------
    IrqGroupUnknown,
    IrqDeviceProblemPrefix,
    IrqDeviceProblemSuffix,
    IrqReportTitle,
    IrqInGroupReport,
    IrqReportCpuPrefix,
    IrqReportIsrPrefix,
    IrqReportDpcPrefix,
    IrqReportDpcRangePrefix,
    IrqReportSamplesSuffix,
    IrqReportLimitPrefix,
    IrqReportPolicyPrefix,
    IrqReportDevicePolicyPrefix,
    IrqReportDevicePolicySuffix,
    IrqReportTemporalPrefix,
    IrqReportTargetGroupPrefix,
    IrqReportTargetGroupSuffix,
    IrqHeadingCore,
    IrqColProcessor, IrqColInterrupt, IrqColDpc, IrqColDpcRange, IrqColGroup,
    IrqHeadingDevices,
    IrqColDevice, IrqColMessageLimit, IrqColPolicy, IrqColWindowsTarget,
    IrqCellCpuPrefix,
    IrqCellNotMeasured,
    IrqCellInGroup,
    IrqCellIsrPrefix,
    IrqCellDpcPrefix,
    IrqCopyCaption,
    IrqCopied,
    IrqClipboardRefused,
    IrqExtremeGroupSuffix,
    IrqWindowTitle,

    // ---- gpuwindow.cpp + gpu_rows.h ------------------------------------------
    GpuNameWindowsPowerSaving,
    GpuNameWindowsHighPerformance,
    GpuNameUnreadable,
    GpuRowNoteLost,
    GpuRowNoteWasOnPrefix,
    GpuMainGpuPrefix,
    GpuMainGpuSuffix,
    GpuAnotherGpu,
    GpuTagProfileGame,
    GpuTagSystem,
    GpuAssignLabel,
    GpuBtnAssign,
    GpuBtnBack,
    GpuRefuseAutoUnsafe,
    GpuMsgTargetLost,
    GpuListedMoreFmt,
    GpuCudaLeftInPlacePrefix,
    GpuCudaNotFinished,
    GpuCudaTakenOutRecordFailed,
    GpuCudaPutBackRecordFailed,
    GpuCudaLeftBecauseNotPutBack,
    GpuCudaNotChangedRecordStillNames,
    GpuChangedUnrecorded,
    GpuRefuseRestoreNotStarted,
    GpuMsgRestoreNotStartedFmt,
    GpuHeadingNotWritten,
    GpuHeadingNotRemoved,
    GpuHeadingNothingToRemove,
    GpuHeadingAlreadySet,
    GpuHeadingWrittenUnconfirmed,
    GpuHeadingChangedUnconfirmed,
    GpuHeadingNotTried,
    GpuChangedListedOne,
    GpuChangedListedMany,
    GpuMsgAssignedFmt,
    GpuMsgRemovedOne,
    GpuMsgRemovedMany,
    GpuRestartApps,
    GpuRestartCuda,
    GpuRemoveReturnDefault,
    GpuErrAdaptersUnreadable,
    GpuNothingToMovePossiblePins,
    GpuNothingToMovePinned,
    GpuIsolateDriftedOne,
    GpuIsolateDriftedManyFmt,
    GpuIsolateMovableOne,
    GpuIsolateMovableManyFmt,
    GpuRunRemoving,
    GpuRunAssigning,
    GpuRunOf,
    GpuRunCudaNotice,
    GpuLostCanChooseOne,
    GpuLostCanChooseManyFmt,
    GpuLostNoGpuOne,
    GpuLostNoGpuManyFmt,
    GpuRowNotAssigned,
    GpuRowUnknownGpu,
    GpuRowRunningOnSuffix,

    // ---- gpu_edit.h ----------------------------------------------------------
    GpuEditErrorSuffixFmt,
    GpuEditRefusedChanged,
    GpuEditRefusedCheckUnreadable,
    GpuEditRefusedNotCommitted6704,
    GpuEditRefusedNotCommittedFmt,
    GpuEditRefusedUnavailableFmt,
    GpuEditRefusedNoLongerAllowed,
    GpuEditRefusedDefaultFmt,
    GpuEditStopRestore,
    GpuEditNoAssignmentToRemove,
    GpuEditAlreadyExactly,
    GpuEditChangedUnreadableBack,
    GpuEditChangedDifferentBack,
    GpuEditStopCudaNotPutBack,
    GpuEditRefusedPrepareUnreadable,
    GpuEditRefusedPrepareChanged,
    GpuEditRefusedPrepareNotEditable,
    GpuEditNoticeOne,
    GpuEditNoticeManyFmt,
    GpuEditNoticeRestoreLists,
    GpuEditNoticeMissingFromFile,
    GpuEditNoticeUncheckedRestore,
    GpuEditNoticePreviousValueEvery,
    GpuEditNoticeNoRestore,
    GpuEditNoticeMoreFmt,
    GpuEditNoticePendingExplained,
    GpuEditRestoreSavedFmt,
    GpuEditRestoreMissingFmt,
    GpuEditRestoreNoFileFmt,
    GpuEditRestoreKeptAtFmt,
    GpuEditRestoreCannotOpenPrev,
    GpuEditRestoreCannotOpenDelete,
    GpuEditAssignConfirmOneFmt,
    GpuEditAssignConfirmManyFmt,
    GpuEditAssignExplain,
    GpuEditAssignMainGpuFmt,
    GpuEditAssignIntegratedFmt,
    GpuEditAssignReplacingOneFmt,
    GpuEditAssignReplacingManyFmt,
    GpuEditRemoveConfirmOneFmt,
    GpuEditRemoveConfirmManyFmt,
    GpuEditRemoveExplain,

    // ---- gpu_cuda.h ----------------------------------------------------------
    CudaNoNvidiaDriver,
    CudaNoNvidiaGpuForKey,
    CudaAmbiguousIdenticalCards,
    CudaNoIdForGpu,
    CudaSeveralIdsForGpu,
    CudaSeveralToExclude,
    CudaSessionRefused,
    CudaNameAlreadyInUse,
    CudaProfileNameTaken,
    CudaProfileNotCreated,
    CudaNoWayToUndo,
    CudaNoWayToListSettings,
    CudaSettingNotWritten,
    CudaSettingNotRemoved,
    CudaSettingsUnknown,
    CudaSettingNotOurs,
    CudaNotSaved,
    CudaCouldNotRead,
    CudaCouldNotLookUp,
    CudaMembershipUnknown,
    CudaRecordUnreadable,
    CudaRecordUnusable,
    CudaRecordedProfileChanged,
    CudaChangedSinceWritten,
    CudaProfileNotRemoved,
    CudaNotRecorded,
    CudaNotConfirmed,
    CudaNotUndone,
    CudaManagesBaseFmt,
    CudaManagesNoRecord,
    CudaManagesOneOther,
    CudaManagesManyOtherFmt,
    CudaManagesSuffix,
    CudaNameInUseBaseFmt,
    CudaMembershipLineFmt,
    CudaOrphanLineFmt,
    CudaRecordPlaceFmt,
    CudaConfirmLineFmt,
    CudaRestoreBlockedFmt,
    CudaRestoreConfirmFmt,
    CudaRestoreSettingOff,
    CudaApplyWholeFmt,
    CudaApplyChangedFmt,
    CudaApplyAlreadyOneFmt,
    CudaApplyAlreadyManyFmt,
    CudaUnresolvedHeadFmt,
    CudaUnresolvedRecordFmt,
    CudaApplyRefusedFmt,
    CudaApplyRecordFmt,
    CudaRemoveWholeFmt,
    CudaRemoveChangedFmt,
    CudaRemoveAlreadyOneFmt,
    CudaRemoveAlreadyManyFmt,
    CudaRemoveKeptEntryOneFmt,
    CudaRemoveKeptEntryManyFmt,
    CudaRemoveNothingOfOursOneFmt,
    CudaRemoveNothingOfOursManyFmt,
    CudaRemoveNoRecordFmt,
    CudaRemoveOrphanFmt,
    CudaRemoveRefusedFmt,
    CudaRemoveUnrecordedFmt,

    StringIdCount,               // sentinel - always last
};

// L(id) returns the string for StringId `id` in the current language.
const wchar_t* L(StringId id);

// Format helpers that substitute run-time values into a translated template.
inline std::wstring F(StringId id, std::wstring a) {
    std::wstring s = L(id);
    // replace the single "%s" placeholder with `a`
    size_t at = s.find(L"%s");
    if (at != std::wstring::npos) s.replace(at, 2, a);
    return s;
}
inline std::wstring F(StringId id, std::wstring a, std::wstring b) {
    std::wstring s = L(id);
    size_t at = s.find(L"%s");
    if (at != std::wstring::npos) { s.replace(at, 2, a); at = s.find(L"%s", at + a.size()); }
    if (at != std::wstring::npos) s.replace(at, 2, b);
    return s;
}
inline std::wstring F(StringId id, std::wstring a, std::wstring b, std::wstring c) {
    std::wstring s = L(id);
    size_t at = s.find(L"%s");
    if (at != std::wstring::npos) { s.replace(at, 2, a); at = s.find(L"%s", at + a.size()); }
    if (at != std::wstring::npos) { s.replace(at, 2, b); at = s.find(L"%s", at + b.size()); }
    if (at != std::wstring::npos) s.replace(at, 2, c);
    return s;
}
inline std::wstring F(StringId id, std::wstring a, std::wstring b, std::wstring c, std::wstring d) {
    std::wstring s = L(id);
    size_t at = s.find(L"%s");
    if (at != std::wstring::npos) { s.replace(at, 2, a); at = s.find(L"%s", at + a.size()); }
    if (at != std::wstring::npos) { s.replace(at, 2, b); at = s.find(L"%s", at + b.size()); }
    if (at != std::wstring::npos) { s.replace(at, 2, c); at = s.find(L"%s", at + c.size()); }
    if (at != std::wstring::npos) s.replace(at, 2, d);
    return s;
}
inline std::wstring Fmt(StringId id, std::initializer_list<std::wstring> args) {
    std::wstring s = L(id);
    size_t pos = 0;
    for (const std::wstring& a : args) {
        size_t at = s.find(L"%s", pos);
        if (at == std::wstring::npos) break;
        s.replace(at, 2, a);
        pos = at + a.size();
    }
    return s;
}

}  // namespace cd
