// Game Optimizer - string tables for Lang::English and Lang::Russian.
//
// L(id) returns the row for the current language. English is the default and the fallback:
// if a Russian row is ever accidentally empty, English shows instead of a blank UI.

#include "lang.h"

#include <windows.h>

namespace cd {

namespace {

// A row per language, indexed by StringId. The sentinel StringIdCount is never used.
const wchar_t* kEn[] = {
    // ---- app identity -------------------------------------------------------
    L"Game Optimizer",                                        // AppTitle

    // ---- main.cpp -----------------------------------------------------------
    L"Game Optimizer - CPU topology unavailable, nothing is governed",  // MsgTopologyUnavailable
    L"Game Optimizer could not create its message window and cannot start.",  // MsgStartupFailureWindow
    L"--bench needs a detected CPU topology, and detection failed.",  // MsgBenchNeedsTopology
    L"Game Optimizer started but its engine could not be started. Nothing "
    L"is being governed. See GameOptimizer.log in the config folder.",  // MsgEngineStartFailure
    L"Game Optimizer could not read this machine's CPU topology, so it cannot "
    L"derive any CPU Set masks.\n\nNothing will be governed. The tray icon stays "
    L"available so you can open Settings, the log and the config folder.",  // MsgCouldNotReadTopology
    L"This machine's CPU layout has changed since Game Optimizer last ran "
    L"- a BIOS update, a CPU swap or a core-count change will do it.\n\nThe CPU Set "
    L"masks have been re-derived from the live hardware. Your profiles were kept; "
    L"check that each one still names the mask you want.",  // MsgTopologyChanged
    L"Paused. All CPU Set assignments cleared.",  // MsgPaused
    L"Resumed.",  // MsgResumed
    L"Could not update the Windows startup entry.\n"
    L"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Run "
    L"could not be written.",  // MsgStartupEntryFailed
    L"Game Optimizer - benchmark",  // MsgBenchmarkTitle

    // ---- tray.cpp -----------------------------------------------------------
    L"&Settings...",                    // TraySettings
    L"&Pause Game Optimizer",           // TrayPause
    L"&Resume Game Optimizer",          // TrayResume
    L"Start with &Windows",             // TrayStartup
    L"&Open config folder",             // TrayOpenConfigFolder
    L"E&xit",                           // TrayExit

    // ---- bgpause_text.h -----------------------------------------------------
    L"Resume %s",                       // BgPauseResumeGame
    L"Pause %s - switch to another window first",  // BgPausePauseGameSwitch
    L"Pause %s (minimize + suspend)",   // BgPausePauseGameMinSuspend
    L"Pause %s - no safe process to pause right now",  // BgPausePauseGameNoProcess
    L"",                                // BgPauseNoticePrefix (unused, composed)
    L"Can't pause %s: access denied (it may run as administrator or be protected).",  // BgPauseCannotPauseAccessDenied
    L"Did not pause %s: the crash-safety record could not be written.",  // BgPauseDidNotPauseJournalFailed
    L"Did not pause %s: its window could not be minimized.",  // BgPauseDidNotPauseMinimizeFailed
    L"Could not pause %s: opening the process failed with Win32 error %lu.",  // BgPauseCouldNotPauseOpenFailed
    L"Could not pause %s: %s.",         // BgPauseCouldNotPauseGeneric
    L"Could not resume %s (%s): retry from the tray or end the game.",  // BgPauseCouldNotResumeGeneric
    L"Pause and minimize this game while another game is in front",  // BgPauseCheckbox
    L"On hold - %s is not in front, so no new apps are tagged AUTO. Tagged ones stay put.",  // BgPauseAutoPinOnHoldNotFront
    L"On hold - %s is paused by Game Optimizer. Its CPU sets and AUTO apps are kept.",  // BgPauseAutoPinGamePaused
    L"PAUSED",                          // BgPauseGoverningPillPaused
    L"NOW",                             // BgPauseGoverningPillNow
    L"Automatic pause needs \"Pause other games\" ticked on the game in front; the tray can "
    L"pause it while it is not in front. Best for single-player games. Do not enable on online "
    L"multiplayer or anti-cheat-protected games: suspending can trigger disconnects or "
    L"anti-cheat kicks. Audio may loop briefly on some engines; save before alt-tabbing. If "
    L"Game Optimizer crashes or is ended from Task Manager while a game is paused, that game "
    L"stays frozen until Game Optimizer starts again.",  // BgPauseWarningTextId
    L"Pause other games while this one is in front",  // BgPausePauseOthersCheckbox
    L"Yes (by Game Optimizer)",         // BgPauseSuspendedYesUs
    L"unknown",                         // BgPauseSuspendedUnknown
    L"Yes (external)",                  // BgPauseSuspendedYesExternal
    L"No",                              // BgPauseSuspendedNo

    // ---- settings_pages.h ---------------------------------------------------
    L"Profiles",                        // TabProfiles
    L"CPU Core Map",                    // TabCoreMap
    L"GPU Assignment",                  // TabGpuAssignment
    L"Settings",                        // TabSettings

    // ---- settings.cpp: picker -----------------------------------------------
    L"Filter:",                         // PickerFilterLabel
    L"Search games...",                 // PickerSearchPlaceholder
    L"Select",                          // PickerButtonSelect
    L"Cancel",                          // PickerButtonCancel
    L"PID",                             // PickerColumnPid
    L"Process",                         // PickerColumnProcess
    L"CPU",                             // PickerColumnCpu
    L"Window title",                    // PickerColumnTitle
    L"%d of %d processes shown, busiest first. CPU%% is machine-wide.",  // PickerHintWithCpu
    L"%d of %d processes shown. CPU%% appears after the first refresh.",  // PickerHintNoCpu

    // ---- settings.cpp: page labels ------------------------------------------
    L"Profiles",                        // PageProfiles
    L"CPU Core Map",                    // PageCoreMap
    L"GPU Assignment",                  // PageGpuAssignment
    L"Settings",                        // PageSettings

    // ---- settings.cpp: labels / buttons -------------------------------------
    L"Game",                            // LblGame
    L"Heavy apps",                       // LblHeavyApps
    L"Game mask",                       // LblGameMask
    L"Heavy mask",                       // LblHeavyMask
    L"Auto-pin",                        // LblAutoPin
    L"Extreme game mode",               // LblExtremeMode
    L"Start with Windows",              // LblStartWithWindows
    L"Show notifications",              // LblNotifications
    L"Language",                        // LblLanguage
    L"Inspect processes",               // LblInspectProcesses
    L"Apply",                           // LblApply
    L"OK",                              // LblOK
    L"Cancel",                          // LblCancel
    L"Add",                             // LblAdd
    L"Add profile...",                  // LblAddProfile
    L"Duplicate",                       // LblDuplicate
    L"Remove",                          // LblRemove
    L"Rename",                          // LblRename
    L"Selected profile",                // LblSelectedProfile
    L"Profile enabled",                 // LblProfileEnabled
    L"Game:",                           // LblGameLabel
    L"Pick running...",                 // LblPickRunning
    L"Browse...",                       // LblBrowse
    L"Game mask:",                      // LblGameMaskLabel
    L"Heavy mask:",                      // LblHeavyMaskLabel
    L"Auto-pin busy background processes",  // LblAutoPinCaption
    L"Pin a process above",             // LblPctLabel
    L"Extreme game mode - move every other process to the background mask",  // LblExtremeModeCaption
    L"Editing mask:",                   // LblEditingMask
    L"Reset to detected",               // LblResetToDetected
    L"The CPU Core Map could not be created, so the per-core view is not available on this page. Everything else here still works. See GameOptimizer.log in the config folder.",  // CoreMapCreationFailed
    L"Add mask...",                     // LblAddMask
    L"Remove mask",                     // LblRemoveMask
    L"Open GPU Assignment",             // LblOpenGpuPanel
    L"Open interrupt/DPC readout",      // LblIrqOpen

    // ---- settings.cpp: status & info ----------------------------------------
    L"(no profile selected)",           // StatusAutoPinHidden
    L"Auto-pin is off for this profile.",  // StatusAutoPinOff
    L"Waiting - this profile is turned off, so the rule never runs.",  // StatusAutoPinProfileOff
    L"Waiting - no game executable is set for this profile, so the rule can never match anything.",  // StatusAutoPinNoGame
    L"Paused - Game Optimizer is paused, so no masks are being applied.",  // StatusAutoPinAppPaused
    L"Waiting - \"%s\" is the profile Game Optimizer matched, so this rule is not the one running.",  // StatusAutoPinAnotherProfile
    L"Waiting - this rule only runs while %s is running.",  // StatusAutoPinWaitingForGame
    L"Auto-pin is active: the game owns the foreground and busy apps are moving to the background mask.",  // StatusAutoPinActive
    L"Extreme game mode already covers every background process, so auto-pin adds nothing.",  // StatusAutoPinSuperseded
    L"Legend",                          // LblLegend

    // ---- settings_warning.h --------------------------------------------------
    L"Windows Game Mode is on. On a multi-CCD AMD part it applies a machine-wide CCD "
    L"preference to whatever it decides is the game. That is not per-game, and it competes "
    L"with the masks Game Optimizer applies. If your game ends up on the wrong CCD, check "
    L"this first.",  // WarnGameModeActionable
    L"Windows Game Mode is on. This CPU has a single cache domain, so Game Mode has no CCD "
    L"preference to apply here and is not competing with Game Optimizer.",  // WarnGameModeSingleDomain
    L"Warning - AMD 3D V-Cache is active. Game would not be fully optimized. "
    L"Please turn it off in Settings",  // AmdVCacheActiveWarning
    L"Nothing Game Optimizer tried to move was refused. It runs unelevated on purpose; a "
    L"process it is not allowed to move will be named here rather than skipped silently.",  // BlockedProcessesNone
    L"Blocked (access denied), %d processes in %d apps: %s. These are elevated or protected "
    L"processes; no mask was applied to them.",  // BlockedProcessesLine
    L"Extreme game mode also requested %s for %d ",  // ExtremeSweptLineHead
    L"; %d were not applied",           // ExtremeSweptLineTail
    L", all of them apps you already listed above",  // ExtremeSweptAllListedAbove
    L"While this game is in front, processes that stay above the threshold move to the "
    L"background mask until the game exits. The list above tags them AUTO.",  // AutoPinInfoTip
    L"Not only the busy ones and not only the ones you named - everything except the game "
    L"and the exclusion list. Background apps can also be moved to another GPU on the GPU "
    L"Assignment tab.",  // ExtremeModeInfoTip

    // ---- settings_environment.h ---------------------------------------------
    L"Windows Game Mode: On",           // EnvGameModeOn
    L"Windows Game Mode: Off",          // EnvGameModeOff
    L"Windows Game Mode: Not determinable",  // EnvGameModeNotDeterminable
    L"Not installed",                   // EnvAmdVCacheNotInstalled
    L"Installed but stopped",           // EnvAmdVCacheInstalledStopped
    L"Running",                         // EnvAmdVCacheRunning
    L"Not determinable",                // EnvAmdVCacheNotDeterminable
    L"Game Optimizer recorded this driver's original Start value as %d. Turn this setting "
    L"off before deleting the app's settings folder, or that value is lost and the driver "
    L"stays disabled.",  // EnvVCacheRestoreHint
    L"Boot", L"System", L"Automatic", L"Manual", L"Disabled", L"Not determinable",  // EnvStart*
    L" - restart required",             // EnvRestartRequired

    // ---- firstrun.cpp -------------------------------------------------------
    L"Game Optimizer - 1 of 3: What we found",  // WizardTitlePage1
    L"Game Optimizer - 2 of 3: Windows Game Mode",  // WizardTitlePage2
    L"Game Optimizer - 3 of 3: Pick your first game",  // WizardTitlePage3
    L"What we found",                    // WizardHeadPage1
    L"Windows Game Mode",               // WizardHeadPage2
    L"Pick your first game",            // WizardHeadPage3
    L"Step 1 of 3", L"Step 2 of 3", L"Step 3 of 3",  // WizardStep*
    L"Looks right",                     // WizardBtnLooksRight
    L"Let me edit",                     // WizardBtnLetMeEdit
    L"Open Game Mode settings",         // WizardBtnOpenGameMode
    L"Browse...",                       // WizardBtnBrowse
    L"Use the Overwatch example",       // WizardBtnUseExample
    L"Skip",                            // WizardBtnSkip
    L"< Back",                          // WizardBtnBack
    L"Next >",                          // WizardBtnNext
    L"Finish",                          // WizardBtnFinish
    L"Selected: the shipped \"Overwatch\" example profile will be enabled. You can "
    L"edit or delete it in Settings.",  // WizardSelectedExample
    L"Selected: %s (a profile will be created for it, using the recommended masks)",  // WizardSelectedGame
    L"Nothing selected. Skip is fine - the tray works with zero profiles and simply reads "
    L"idle until you add one.",  // WizardNothingSelected
    L"Filter:",                         // WizardFilterLabel
    L"Detection summary",               // WizardCardDetectionSummary
    L"Masks derived for this CPU",      // WizardCardMasksDerived
    L"This wizard never changes either setting, and neither one stops you continuing.",  // WizardNoteEnv
    L"Confidence: High",                // WizardConfidenceHigh
    L"Confidence: Medium",              // WizardConfidenceMedium
    L"Confidence: None",                // WizardConfidenceNone
    L"No CCD split was found on this CPU: every logical processor shares one last-level "
    L"cache. There is no second cache domain to move background work onto, so this tool "
    L"cannot give a game an isolated CCD here. Only the SMT masks (\"All no SMT\") will "
    L"change anything, and the effect of those is much smaller. Nothing below will do more "
    L"than that on this machine.",  // WizardP1NoSplit
    L"Recommended for the game: ",      // WizardP1RecommendedGame
    L"Recommended for background apps: ",  // WizardP1RecommendedHeavy

    // ---- envwarning_text.h --------------------------------------------------
    L"Windows Game Mode is on. On a multi-CCD AMD part it applies a machine-wide CCD "
    L"preference to whatever it decides is the game. That is not per-game, and it competes "
    L"with the masks Game Optimizer applies. If your game ends up on the wrong CCD, check "
    L"this first.",  // PopupGameModeActionable
    L"Windows Game Mode is on. This CPU has a single cache domain, so Game Mode has no CCD "
    L"preference to apply here and is not competing with Game Optimizer.",  // PopupGameModeSingleDomain

    // ---- coremap.cpp --------------------------------------------------------
    L"All cores",                       // CoreMapAllCores
    L"P-cores",                         // CoreMapPCores
    L"E-cores",                         // CoreMapECores
    L"Class %d cores",                  // CoreMapClassCores
    L"Cache group",                     // CoreMapCacheGroup
    L"Freq group",                      // CoreMapFreqGroup
    L"Freq %d group",                   // CoreMapFreqGroupN
    L"CCD%d",                           // CoreMapCCD
    L"Domain %lu",                      // CoreMapDomain
    L"Processor group %u",              // CoreMapPGroup
    L"Unassigned - %d logical processors - no cache domain",  // CoreMapUnassigned
    L"Legend",                          // CoreMapLegend
    L"Selected - filled and ringed",    // CoreMapLegendSelected
    L"Not selected - outlined only",    // CoreMapLegendNotSelected
    L"Parked by Windows - diagonal hatch (a mask over parked cores does nothing)",  // CoreMapLegendParked
    L"Excluded or absent - dimmed and struck through",  // CoreMapLegendExcluded
    L"No CPU topology available.",       // CoreMapNoTopology
    L"Hover a cell for details",        // CoreMapHoverCell
    L"Absent - no logical processor here",  // CoreMapAbsentCell
    L"LP %lu - core %lu - L3 %s - parked: %s",  // CoreMapReadoutFormat
    L"unknown",                         // CoreMapReadoutUnknown
    L"yes", L"no",                      // CoreMapReadoutYes, CoreMapReadoutNo

    // ---- gameprompt.cpp -----------------------------------------------------
    L"Optimize CPU for this game?",     // PromptTitle
    L"Game Optimizer can put ",         // PromptBodyPrefix
    L" on ",                            // PromptBodyMiddle
    L" and keep background apps off those cores.",  // PromptBodySuffix
    L"Apply",                           // PromptBtnApply
    L"Not now",                         // PromptBtnNotNow
    L"Never for this game",             // PromptBtnNever
    L"the game mask",                   // PromptGameMaskFallback

    // ---- gpuwindow.cpp ------------------------------------------------------
    L"Game Optimizer - GPU Assignment", // GpuTitle
    L"Auto-assign GPU for gaming",      // GpuBulkCaption
    L"No GPU information is available.", // GpuPlanNoInfo
    L"Nothing can be moved: %s.",       // GpuPlanNothingCanMove
    L"Games stay on %s.",               // GpuPlanGamesStayOn
    L"Windows' GPU preferences could not all be read, so some assignments may not be shown.",  // GpuPrefsIncomplete
    L"1 running program could not be opened to read its path, so it is not listed and "
    L"cannot be assigned.",             // GpuUnreadableOne
    L"%d running programs could not be opened to read their paths, so they are not listed "
    L"and cannot be assigned.",         // GpuUnreadableMany
    L"",                                // GpuStatusMainGpu (composed)
    L"",                                // GpuStatusIncompleteScan (composed)
    L"",                                // GpuNothingToMove (composed)
    L"Double-click a row, or press Space, to tick or untick it.",  // GpuDoubleClickHint
    L"Select a row to see the full path of its program.",  // GpuPathPlaceholder
    L"This tab could not be built completely, so nothing can be changed here.",  // GpuMsgThisTabBroken
    L"Close",                           // GpuBtnClose
    L"Apply",                           // GpuBtnApply
    L"Remove assignment",               // GpuBtnRemove
    L"Select all",                      // GpuBtnSelectAll
    L"Deselect all",                    // GpuBtnClearSelection

    // ---- irqwindow.cpp ------------------------------------------------------
    L"Again", L"Copy", L"Close",        // IrqBtn*
    L"Interrupts and DPCs per core",    // IrqIntroTitle
    L"Core", L"CPU", L"DPC",             // IrqCoreHeader
    L"Device", L"Interrupts", L"DPC",   // IrqDeviceHeader

    // ---- sponsor.cpp --------------------------------------------------------
    L"Support me on Ko-fi",             // SponsorKofiTitle
    L"@IRP_HongKong",                   // SponsorKofiHandle
    L"Star on GitHub",                  // SponsorGhLabel
    L"link not configured",             // SponsorNoLink
    L"GOAT Cam \u2014 your iPhone,",    // SponsorGoatCopy1
    L"NOW",                             // SponsorGoatNow
    L" your PC\u2019s webcam.",         // SponsorGoatCopy2
    L"GOAT Cam",                        // SponsorGoatName
    L"GOATPROJECT",                     // SponsorDaGoatName
    L"THE PEOPLE\u2019S COMPUTE COMMONS",  // SponsorDaGoatTag
    L"Goat Project - Help fight Cancer, Alzheimer’s, Parkinson’s, COVID-19, Dengue, "
    L"Hepatitis C etc.",                // SponsorDaGoatCopy1
    L"Contribute your idle compute to Earn GOAT.",  // SponsorDaGoatCopy2
    L"IPHONE APP", L"ON THE APP STORE", // SponsorGoatTag1, SponsorGoatTag2
    L"1080p \u00b7 60 fps",             // SponsorOsd
    L"", L"",                           // SponsorCopyLine1, CopyLine2 (filled at runtime)

    // sentinel
    nullptr,
};

// Russian translations. Rows kept in the same order as kEn.
const wchar_t* kRu[] = {
    // ---- app identity -------------------------------------------------------
    L"Game Optimizer",                                        // AppTitle (brand name stays Latin)

    // ---- main.cpp -----------------------------------------------------------
    L"Game Optimizer - топология CPU недоступна, ничего не управляется",  // MsgTopologyUnavailable
    L"Game Optimizer не смог создать окно сообщения и не может запуститься.",  // MsgStartupFailureWindow
    L"--bench требует обнаруженной топологии CPU, и обнаружение не удалось.",  // MsgBenchNeedsTopology
    L"Game Optimizer запустился, но его движок не удалось запустить. Ничего не управляется. "
    L"См. GameOptimizer.log в папке конфигурации.",  // MsgEngineStartFailure
    L"Game Optimizer не смог прочитать топологию CPU этого компьютера, поэтому не может "
    L"создать наборы процессоров CPU.\n\nНичего не будет управляться. Значок в области "
    L"уведомлений остаётся доступным, чтобы открыть Настройки, журнал и папку конфигурации.",  // MsgCouldNotReadTopology
    L"Разметка CPU этого компьютера изменилась с последнего запуска Game Optimizer - "
    L"обновление BIOS, замена процессора или изменение количества ядер.\n\nНаборы процессоров "
    L"CPU пересозданы из текущего оборудования. Ваши профили сохранены; проверьте, что "
    L"каждый по-прежнему называет нужную маску.",  // MsgTopologyChanged
    L"Приостановлено. Все наборы процессоров CPU очищены.",  // MsgPaused
    L"Возобновлено.",  // MsgResumed
    L"Не удалось обновить запись autostart Windows.\n"
    L"HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Run не удалось записать.",  // MsgStartupEntryFailed
    L"Game Optimizer - бенчмарк",  // MsgBenchmarkTitle

    // ---- tray.cpp -----------------------------------------------------------
    L"&Настройки...",                   // TraySettings
    L"&Приостановить Game Optimizer",   // TrayPause
    L"&Возобновить Game Optimizer",     // TrayResume
    L"Запуск с &Windows",               // TrayStartup
    L"&Открыть папку конфигурации",     // TrayOpenConfigFolder
    L"В&ыход",                          // TrayExit

    // ---- bgpause_text.h -----------------------------------------------------
    L"Возобновить %s",                  // BgPauseResumeGame
    L"Приостановить %s - сначала переключитесь на другое окно",  // BgPausePauseGameSwitch
    L"Приостановить %s (свернуть + приостановить)",  // BgPausePauseGameMinSuspend
    L"Приостановить %s - подходящего процесса сейчас нет",  // BgPausePauseGameNoProcess
    L"",                                // BgPauseNoticePrefix
    L"Не удалось приостановить %s: отказано в доступе (возможно, запущен от имени администратора или защищён).",  // BgPauseCannotPauseAccessDenied
    L"Не удалось приостановить %s: запись аварийного журнала не удалась.",  // BgPauseDidNotPauseJournalFailed
    L"Не удалось приостановить %s: окно не удалось свернуть.",  // BgPauseDidNotPauseMinimizeFailed
    L"Не удалось приостановить %s: открытие процесса не удалось, ошибка Win32 %lu.",  // BgPauseCouldNotPauseOpenFailed
    L"Не удалось приостановить %s: %s.",  // BgPauseCouldNotPauseGeneric
    L"Не удалось возобновить %s (%s): повторите из области уведомлений или завершите игру.",  // BgPauseCouldNotResumeGeneric
    L"Приостановить и свернуть эту игру, когда активна другая игра",  // BgPauseCheckbox
    L"В ожидании - %s не активна, поэтому новые приложения не помечаются как AUTO. Помеченные остаются на месте.",  // BgPauseAutoPinOnHoldNotFront
    L"В ожидании - %s приостановлен Game Optimizer. Его наборы процессоров CPU и приложения AUTO сохранены.",  // BgPauseAutoPinGamePaused
    L"ПРИОСТАНОВЛЕНО",                  // BgPauseGoverningPillPaused
    L"СЕЙЧАС",                          // BgPauseGoverningPillNow
    L"Автопостановку на паузу можно использовать, если на игре спереди установлен флажок \"Приостанавливать другие игры\"; область уведомлений может поставить её на паузу, когда она не активна. Лучше для одиночных игр. Не включайте для онлайн-многопользовательских или защищённых античитами игр: приостановка может вызвать отключение или выброс античитом. Аудио может коротко зациклиться на некоторых движках; сохранитесь перед переключением окон. Если Game Optimizer аварийно завершится или будет остановлен из диспетчера задач, пока игра на паузе, игра останется замороженной до запуска Game Optimizer.",  // BgPauseWarningTextId
    L"Приостанавливать другие игры, пока эта активна",  // BgPausePauseOthersCheckbox
    L"Да (Game Optimizer)",              // BgPauseSuspendedYesUs
    L"неизвестно",                       // BgPauseSuspendedUnknown
    L"Да (внешнее)",                     // BgPauseSuspendedYesExternal
    L"Нет",                              // BgPauseSuspendedNo

    // ---- settings_pages.h ---------------------------------------------------
    L"Профили",                          // TabProfiles
    L"Ядро CPU - карта",                 // TabCoreMap
    L"Назначение GPU",                   // TabGpuAssignment
    L"Настройки",                        // TabSettings

    // ---- settings.cpp: picker -----------------------------------------------
    L"Фильтр:",                          // PickerFilterLabel
    L"Поиск игр...",                     // PickerSearchPlaceholder
    L"Выбрать",                          // PickerButtonSelect
    L"Отмена",                           // PickerButtonCancel
    L"PID",                              // PickerColumnPid (technical, Latin)
    L"Процесс",                          // PickerColumnProcess
    L"CPU",                              // PickerColumnCpu (technical, Latin)
    L"Заголовок окна",                   // PickerColumnTitle
    L"%d из %d процессов показано, по нагрузке сначала. Процент CPU - для всей машины.",  // PickerHintWithCpu
    L"%d из %d процессов показано. Процент CPU появится после первого обновления.",  // PickerHintNoCpu

    // ---- settings.cpp: page labels ------------------------------------------
    L"Профили",                          // PageProfiles
    L"Ядро CPU - карта",                 // PageCoreMap
    L"Назначение GPU",                   // PageGpuAssignment
    L"Настройки",                        // PageSettings

    // ---- settings.cpp: labels / buttons -------------------------------------
    L"Игра",                             // LblGame
    L"Фоновые приложения",               // LblHeavyApps
    L"Маска игры",                       // LblGameMask
    L"Маска фоновых",                    // LblHeavyMask
    L"Автозакрепление",                  // LblAutoPin
    L"Экстремальный режим игры",         // LblExtremeMode
    L"Запуск с Windows",                 // LblStartWithWindows
    L"Показывать уведомления",           // LblNotifications
    L"Язык",                             // LblLanguage
    L"Исследовать процессы",             // LblInspectProcesses
    L"Применить",                        // LblApply
    L"ОК",                               // LblOK
    L"Отмена",                           // LblCancel
    L"Добавить",                         // LblAdd
    L"Добавить профиль...",              // LblAddProfile
    L"Дублировать",                      // LblDuplicate
    L"Удалить",                          // LblRemove
    L"Переименовать",                    // LblRename
    L"Выбранный профиль",                // LblSelectedProfile
    L"Профиль включён",                  // LblProfileEnabled
    L"Игра:",                            // LblGameLabel
    L"Выбрать запущенную...",            // LblPickRunning
    L"Обзор...",                         // LblBrowse
    L"Маска игры:",                      // LblGameMaskLabel
    L"Маска фоновых:",                   // LblHeavyMaskLabel
    L"Автозакрепление занятых фоновых процессов",  // LblAutoPinCaption
    L"Закрепить процесс выше",           // LblPctLabel
    L"Экстремальный режим игры - переместить все остальные процессы на фоновую маску",  // LblExtremeModeCaption
    L"Редактирование маски:",            // LblEditingMask
    L"Сбросить к обнаруженным",          // LblResetToDetected
    L"Карту ядер CPU создать не удалось, поэтому детальный вид недоступен на этой странице. Всё остальное здесь работает. См. GameOptimizer.log в папке конфигурации.",  // CoreMapCreationFailed
    L"Добавить маску...",                // LblAddMask
    L"Удалить маску",                    // LblRemoveMask
    L"Открыть Назначение GPU",           // LblOpenGpuPanel
    L"Открыть считывание прерываний/DPC",// LblIrqOpen

    // ---- settings.cpp: status & info ----------------------------------------
    L"(профиль не выбран)",              // StatusAutoPinHidden
    L"Автозакрепление выключено для этого профиля.",  // StatusAutoPinOff
    L"Ожидание - этот профиль выключен, поэтому правило никогда не запускается.",  // StatusAutoPinProfileOff
    L"Ожидание - для этого профиля не задан исполняемый файл игры, поэтому правило не может ничего найти.",  // StatusAutoPinNoGame
    L"Приостановлено - Game Optimizer на паузе, поэтому маски не применяются.",  // StatusAutoPinAppPaused
    L"Ожидание - профиль \"%s\" тот, с которым Game Optimizer сравнился, поэтому это правило не работает.",  // StatusAutoPinAnotherProfile
    L"Ожидание - это правило работает только пока %s запущена.",  // StatusAutoPinWaitingForGame
    L"Автозакрепление активно: игра на переднем плане, занятые приложения перемещаются на фоновую маску.",  // StatusAutoPinActive
    L"Экстремальный режим уже покрывает все фоновые процессы, поэтому автозакрепление ничего не добавляет.",  // StatusAutoPinSuperseded
    L"Легенда",                          // LblLegend

    // ---- settings_warning.h --------------------------------------------------
    L"Режим игр Windows включён. На многочиповом процессоре AMD он применяет глобальное предпочтение чипа кэша к той игре, которую сам решит. Это не для каждой игры, и оно конкурирует с масками Game Optimizer. Если ваша игра окажется не на том чипе, проверьте это сначала.",  // WarnGameModeActionable
    L"Режим игр Windows включён. У этого процессора один домен кэша, поэтому у Режима игр нет предпочтения чипа кэша здесь и он не конкурирует с Game Optimizer.",  // WarnGameModeSingleDomain
    L"Предупреждение - активен AMD 3D V-Cache. Игра не будет полностью оптимизирована. Пожалуйста, выключите его в Настройках",  // AmdVCacheActiveWarning
    L"Ничего, что Game Optimizer попытался переместить, не было отказано. Он работает без повышения прав умышленно; процесс, к которому нет доступа, будет назван здесь, а не пропущен молча.",  // BlockedProcessesNone
    L"Заблокировано (отказано в доступе), %d процессов в %d приложениях: %s. Это привилегированные или защищённые процессы; им не была применена маска.",  // BlockedProcessesLine
    L"Экстремальный режим также запросил %s для %d ",  // ExtremeSweptLineHead
    L"; %d не применено",                // ExtremeSweptLineTail
    L", все из них приложения, которые вы уже перечислили выше",  // ExtremeSweptAllListedAbove
    L"Пока игра на переднем плане, процессы, которые остаются выше порога, перемещаются на фоновую маску до выхода из игры. Список выше помечает их как AUTO.",  // AutoPinInfoTip
    L"Не только занятые и не только те, что вы назвали - всё, кроме игры и списка исключений. Фоновые приложения также могут быть перемещены на другую видеокарту на вкладке Назначение GPU.",  // ExtremeModeInfoTip

    // ---- settings_environment.h ---------------------------------------------
    L"Режим игр Windows: Вкл",           // EnvGameModeOn
    L"Режим игр Windows: Выкл",          // EnvGameModeOff
    L"Режим игр Windows: не определено",  // EnvGameModeNotDeterminable
    L"Не установлен",                    // EnvAmdVCacheNotInstalled
    L"Установлен, остановлен",           // EnvAmdVCacheInstalledStopped
    L"Запущен",                          // EnvAmdVCacheRunning
    L"Не определено",                    // EnvAmdVCacheNotDeterminable
    L"Game Optimizer записал исходное значение Start этого драйвера как %d. Выключите настройку перед удалением папки настроек приложения, иначе значение потеряется и драйвер останется выключенным.",  // EnvVCacheRestoreHint
    L"При загрузке", L"Система", L"Автоматически", L"Вручную", L"Отключено", L"Не определено",  // EnvStart*
    L" - требуется перезагрузка",        // EnvRestartRequired

    // ---- firstrun.cpp -------------------------------------------------------
    L"Game Optimizer - 1 из 3: Что мы нашли",  // WizardTitlePage1
    L"Game Optimizer - 2 из 3: Режим игр Windows",  // WizardTitlePage2
    L"Game Optimizer - 3 из 3: Выберите свою первую игру",  // WizardTitlePage3
    L"Что мы нашли",                     // WizardHeadPage1
    L"Режим игр Windows",                // WizardHeadPage2
    L"Выберите свою первую игру",        // WizardHeadPage3
    L"Шаг 1 из 3", L"Шаг 2 из 3", L"Шаг 3 из 3",  // WizardStep*
    L"Всё верно",                        // WizardBtnLooksRight
    L"Давайте я сам",                    // WizardBtnLetMeEdit
    L"Открыть настройки Режима игр",     // WizardBtnOpenGameMode
    L"Обзор...",                         // WizardBtnBrowse
    L"Использовать пример Overwatch",    // WizardBtnUseExample
    L"Пропустить",                       // WizardBtnSkip
    L"< Назад",                          // WizardBtnBack
    L"Далее >",                          // WizardBtnNext
    L"Завершить",                        // WizardBtnFinish
    L"Выбран: поставляемый пример профиля \"Overwatch\" будет включён. Вы можете отредактировать или удалить его в Настройках.",  // WizardSelectedExample
    L"Выбрано: %s (будет создан профиль для него, с рекомендуемыми масками)",  // WizardSelectedGame
    L"Ничего не выбрано. Пропуск в порядке вещей - трей работает с нулевыми профилями и просто читает простой до тех пор, пока вы не добавите один.",  // WizardNothingSelected
    L"Фильтр:",                          // WizardFilterLabel
    L"Сводка обнаружения",               // WizardCardDetectionSummary
    L"Маски, производные для этого CPU", // WizardCardMasksDerived
    L"Этот мастер никогда не меняет ни одну из настроек, и ни одна не останавливает вас.",  // WizardNoteEnv
    L"Уверенность: Высокая",             // WizardConfidenceHigh
    L"Уверенность: Средняя",             // WizardConfidenceMedium
    L"Уверенность: Нет",                 // WizardConfidenceNone
    L"Разделения чипа кэша не найдено на этом процессоре: каждый логический процессор делит один последний уровень кэша. Нет второго домена кэша, чтобы переместить на него фоновую работу, поэтому этот инструмент не может изолировать игру на чипе здесь. Только маски SMT (\"Все без SMT\") изменят что-либо, и эффект от них гораздо меньше. Ничто ниже не сделает больше этого на этом компьютере.",  // WizardP1NoSplit
    L"Рекомендуется для игры: ",         // WizardP1RecommendedGame
    L"Рекомендуется для фоновых приложений: ",  // WizardP1RecommendedHeavy

    // ---- envwarning_text.h --------------------------------------------------
    L"Режим игр Windows включён. На многочиповом процессоре AMD он применяет глобальное предпочтение чипа кэша к той игре, которую сам решит. Это не для каждой игры, и оно конкурирует с масками Game Optimizer. Если ваша игра окажется не на том чипе, проверьте это сначала.",  // PopupGameModeActionable
    L"Режим игр Windows включён. У этого процессора один домен кэша, поэтому у Режима игр нет предпочтения чипа кэша здесь и он не конкурирует с Game Optimizer.",  // PopupGameModeSingleDomain

    // ---- coremap.cpp --------------------------------------------------------
    L"Все ядра",                         // CoreMapAllCores
    L"P-ядра",                          // CoreMapPCores
    L"E-ядра",                          // CoreMapECores
    L"Ядра класса %d",                  // CoreMapClassCores
    L"Кэш-группа",                      // CoreMapCacheGroup
    L"Группа частоты",                  // CoreMapFreqGroup
    L"Группа частоты %d",               // CoreMapFreqGroupN
    L"CCD%d",                           // CoreMapCCD
    L"Домен %lu",                       // CoreMapDomain
    L"Группа процессоров %u",           // CoreMapPGroup
    L"Не назначенные - %d логических процессоров - нет домена кэша",  // CoreMapUnassigned
    L"Легенда",                          // CoreMapLegend
    L"Выбранные - закрашены и обведены кольцом",  // CoreMapLegendSelected
    L"Не выбранные - только контур",     // CoreMapLegendNotSelected
    L"Припарковано Windows - диагональная штриховка (маска над припаркованными ядрами ничего не делает)",  // CoreMapLegendParked
    L"Исключённые или отсутствующие - приглушённые и зачёркнутые",  // CoreMapLegendExcluded
    L"Топология CPU недоступна.",        // CoreMapNoTopology
    L"Наведите на ячейку для подробностей",  // CoreMapHoverCell
    L"Отсутствует - здесь нет логического процессора",  // CoreMapAbsentCell
    L"ЛП %lu - ядро %lu - кэш L3 %s - припарковано: %s",  // CoreMapReadoutFormat
    L"неизвестно",                       // CoreMapReadoutUnknown
    L"да", L"нет",                       // CoreMapReadoutYes, CoreMapReadoutNo

    // ---- gameprompt.cpp -----------------------------------------------------
    L"Оптимизировать CPU для этой игры?",  // PromptTitle
    L"Game Optimizer может разместить ",  // PromptBodyPrefix
    L" на ",                             // PromptBodyMiddle
    L" и держать фоновые приложения подальше от этих ядер.",  // PromptBodySuffix
    L"Применить",                        // PromptBtnApply
    L"Не сейчас",                        // PromptBtnNotNow
    L"Больше не для этой игры",          // PromptBtnNever
    L"маска игры",                       // PromptGameMaskFallback

    // ---- gpuwindow.cpp ------------------------------------------------------
    L"Game Optimizer - Назначение GPU",  // GpuTitle
    L"Авто-назначение GPU для игр",      // GpuBulkCaption
    L"Информации о GPU нет.",            // GpuPlanNoInfo
    L"Ничего не переместить: %s.",       // GpuPlanNothingCanMove
    L"Игры остаются на %s.",             // GpuPlanGamesStayOn
    L"Не удалось прочитать все настройки GPU Windows, поэтому некоторые назначения могут не отображаться.",  // GpuPrefsIncomplete
    L"1 запущенная программа не удалось открыть для чтения пути, поэтому она не указана и не может быть назначена.",  // GpuUnreadableOne
    L"%d запущенных программ не удалось открыть для чтения путей, поэтому они не указаны и не могут быть назначены.",  // GpuUnreadableMany
    L"",                                 // GpuStatusMainGpu
    L"",                                 // GpuStatusIncompleteScan
    L"",                                 // GpuNothingToMove
    L"Дважды кликните по строке или нажмите Пробел, чтобы пометить или снять пометку.",  // GpuDoubleClickHint
    L"Выберите строку, чтобы увидеть полный путь к программе.",  // GpuPathPlaceholder
    L"Эта вкладка не может быть полностью собрана, поэтому здесь ничего нельзя изменить.",  // GpuMsgThisTabBroken
    L"Закрыть",                          // GpuBtnClose
    L"Применить",                        // GpuBtnApply
    L"Снять назначение",                 // GpuBtnRemove
    L"Выбрать всё",                      // GpuBtnSelectAll
    L"Снять всё",                        // GpuBtnClearSelection

    // ---- irqwindow.cpp ------------------------------------------------------
    L"Снова", L"Копировать", L"Закрыть",  // IrqBtn*
    L"Прерывания и DPC по ядрам",        // IrqIntroTitle
    L"Ядро", L"CPU", L"DPC",             // IrqCoreHeader
    L"Устройство", L"Прерывания", L"DPC",// IrqDeviceHeader

    // ---- sponsor.cpp --------------------------------------------------------
    L"Поддержите меня на Ko-fi",        // SponsorKofiTitle
    L"@IRP_HongKong",                   // SponsorKofiHandle
    L"Поставить звезду на GitHub",      // SponsorGhLabel
    L"ссылка не настроена",             // SponsorNoLink
    L"GOAT Cam \u2014 ваш iPhone,",     // SponsorGoatCopy1
    L"СЕЙЧАС",                          // SponsorGoatNow
    L" ваша веб-камера ПК.",            // SponsorGoatCopy2
    L"GOAT Cam",                        // SponsorGoatName
    L"GOATPROJECT",                     // SponsorDaGoatName
    L"ОБЩЕСТВО ВЫЧИСЛЕНИЙ НАРОДА",      // SponsorDaGoatTag
    L"Goat Project - Помогите бороться с раком, болезнью Альцгеймера, болезнью Паркинсона, COVID-19, лихорадкой Денге, гепатитом С и т.д.",  // SponsorDaGoatCopy1
    L"Внесите свой неиспользуемый вычислительный ресурс, чтобы заработать GOAT.",  // SponsorDaGoatCopy2
    L"ИНФОРМАЦИОННОЕ ПРИЛОЖЕНИЕ ДЛЯ IPHONE", L"В МАГАЗИНЕ ПРИЛОЖЕНИЙ",  // SponsorGoatTag1, Tag2
    L"1080p \u00b7 60 fps",             // SponsorOsd
    L"", L"",                           // SponsorCopyLine1, CopyLine2

    // sentinel
    nullptr,
};

}  // namespace

Lang g_lang = Lang::English;

Lang CurrentLanguage() {
    return g_lang;
}

void SetLanguage(Lang lang) {
    g_lang = lang;
}

Lang DetectSystemLanguage() {
    wchar_t name[LOCALE_NAME_MAX_LENGTH];
    if (::GetUserDefaultLocaleName(name, ARRAYSIZE(name)) > 0) {
        if (name[0] == L'r' && name[1] == L'u') return Lang::Russian;
    }
    return Lang::English;
}

const wchar_t* LangName(Lang lang) {
    switch (lang) {
        case Lang::Russian: return L"Русский";
        default:            return L"English";
    }
}

const wchar_t* L(StringId id) {
    const size_t i = static_cast<size_t>(id);
    const wchar_t* ru = kRu[i];
    if (g_lang == Lang::Russian && ru != nullptr && ru[0] != L'\0')
        return ru;
    return kEn[i];
}

}  // namespace cd
