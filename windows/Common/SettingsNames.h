#pragma once

#include <cstdint>

// The settings tree under HKEY_CURRENT_USER. It lives in Common so the
// settings app reads the same names as the host. Values shared with macOS
// keep its UserDefaults key names; Windows-only ones follow the same
// convention.

namespace MacishType::Windows::SettingsNames {

inline constexpr wchar_t c_RootPath[] = L"Software\\MacishType";

// REG_DWORD 0 or 1.
inline constexpr wchar_t c_EngineAlertSounds[] = L"engineAlertSounds";
inline constexpr bool c_EngineAlertSoundsDefault = true;

// REG_DWORD 0 or 1. Off, an engine that loaded keeps running as its files
// change, until a reload request (Requests below) reloads it; the host goes
// on watching, to report the engine as stale.
inline constexpr wchar_t c_AutoReloadOnEngineModified[] =
    L"autoReloadOnEngineModified";
inline constexpr bool c_AutoReloadOnEngineModifiedDefault = true;

// REG_DWORD 0 or 1: whether the host posts a notification as one of the
// user's engines turns up, goes, changes on disk or fails to load.
inline constexpr wchar_t c_NotifyOnEngineModified[] =
    L"notifyOnEngineModified";
inline constexpr bool c_NotifyOnEngineModifiedDefault = true;

// REG_SZ, the keys that select in the associated-mode window: followEngine
// (the default, left to the engine's associatedModeIndexLabels), numbers,
// or shiftNumbers.
inline constexpr wchar_t c_AssociatedModeSelectionKeys[] =
    L"associatedModeSelectionKeys";

// REG_MULTI_SZ of engine ids, the order the engines rotate in. Engines it
// leaves out follow in discovery order. The host takes out an engine whose
// folder has surely gone; one it cannot read keeps its place.
inline constexpr wchar_t c_EngineOrder[] = L"engineOrder";

// REG_SZ, written by the host alone: the id of the engine last typed in or
// picked, kept so a context the host has not seen starts there across a
// restart. Matched as engineOrder matches; an id naming no engine in the
// rotation counts for nothing.
inline constexpr wchar_t c_LastUsedEngine[] = L"lastUsedEngine";

// One subkey per engine, named by the engine's full id, so an id may not
// outrun a key name. The host deletes the subkey of an engine whose folder
// has surely gone.
inline constexpr wchar_t c_EnginesPath[] = L"Engines";

// REG_DWORD 0 or 1 under an engine's key. Absent means on for the native and
// built-in engines and off for the user's own (EngineEnabledByDefault).
inline constexpr wchar_t c_Enabled[] = L"enabled";

// REG_DWORD 0 or 1 under an engine's key. Absent means the engine's own
// default: the manifest's enableAssociatedMode system field, or on for the
// native engine. A JS engine that does not declare the field has no
// associated mode.
inline constexpr wchar_t c_EnableAssociatedMode[] = L"enableAssociatedMode";

// REG_DWORD under an engine's key: the candidate text's size, in the range
// of the contract's fontSize. Absent means the host's default. A size the
// engine declares in its manifest or writes at run time wins over it.
inline constexpr wchar_t c_CandidateWindowFontSize[] =
    L"candidateWindowFontSize";
inline constexpr int c_CandidateWindowFontSizeDefault = 14;
inline constexpr int c_CandidateWindowFontSizeMin = 8;
inline constexpr int c_CandidateWindowFontSizeMax = 36;

// REG_SZ under a JS engine's key: a JSON object of the manifest settings the
// user changed, by key. A picker holds the chosen option's value, a
// multiSelect an array of them.
inline constexpr wchar_t c_ManifestSettings[] = L"manifestSettings";

// REG_SZ under a JS engine's key, written by the host: a JSON object of
// the manifest menu values, by key. Unlike the settings it holds the whole
// set, defaults included.
inline constexpr wchar_t c_ManifestMenu[] = L"manifestMenu";

// REG_DWORD 1 under an engine's key, written by the host while the user has
// the engine's Simplified Chinese output on; absent while it is off.
inline constexpr wchar_t c_OutputToSimplified[] = L"outputToSimplified";

// The text service's own settings. The TIP runs inside sandboxed
// (AppContainer) processes, which the root key grants nothing, so they live
// in a key of their own that also grants those processes read access;
// EnsureTextServiceKey makes it so. The TIP reads them on every use.
inline constexpr wchar_t c_TextServicePath[] = L"TextService";

// REG_SZ under the text service key: the mode a thread starts in when the
// text service first activates on it, which is what a newly opened
// application gets. alphanumeric (the default), or lastUsedEngine: the
// engine last typed in or picked (lastUsedEngine above).
inline constexpr wchar_t c_DefaultInputMode[] = L"defaultInputMode";

// REG_DWORD 0 or 1 under the text service key: whether every application
// shares one input mode, so switching between alphanumeric and the engine,
// or to another engine, carries over to the others. Off, each thread keeps
// its own. With it on, defaultInputMode counts only until the first
// application of the sign-in session sets the shared mode.
inline constexpr wchar_t c_ShareInputMode[] = L"shareInputMode";
inline constexpr bool c_ShareInputModeDefault = false;

// REG_SZ under the text service key: the key that, pressed and released on
// its own, switches between the engine and alphanumeric mode. shift (either
// Shift key, the default), leftShift, rightShift, capsLock, or none.
inline constexpr wchar_t c_AlphanumericModeKey[] = L"alphanumericModeKey";

// REG_DWORD under the text service key, in milliseconds: a press of the
// alphanumeric mode key held longer switches nothing (a Caps Lock held
// longer is Caps Lock). 0 means no limit. No settings page offers it.
inline constexpr wchar_t c_AlphanumericModeKeyHoldLimit[] =
    L"alphanumericModeKeyHoldLimit";
inline constexpr uint32_t c_AlphanumericModeKeyHoldLimitDefault = 500;
inline constexpr uint32_t c_AlphanumericModeKeyHoldLimitMax = 10000;

// REG_DWORD 0 or 1 under the text service key: whether Shift + Space turns
// full-width characters on and off, in alphanumeric mode and for an engine
// that declares fullwidthInput. Off, it is a key like any other: it reaches
// the engine or the application, or types U+3000 in full-width
// alphanumeric mode.
inline constexpr wchar_t c_ShiftSpaceTogglesFullwidth[] =
    L"shiftSpaceTogglesFullwidth";
inline constexpr bool c_ShiftSpaceTogglesFullwidthDefault = true;

// REG_DWORD 0 or 1 under the text service key: whether the user turned on
// switching to the next engine by pressing Ctrl+Shift on their own.
inline constexpr wchar_t c_CtrlShiftCyclesEngines[] = L"ctrlShiftCyclesEngines";
inline constexpr bool c_CtrlShiftCyclesEnginesDefault = false;

// REG_MULTI_SZ under the text service key, written by the host alone: the
// ids of the engines whose full-width mode is on, shared by every
// application. It counts only for an engine that declares fullwidthInput,
// and an id stays while its engine loses the capability. The host takes
// out an engine whose folder has surely gone.
inline constexpr wchar_t c_FullwidthEngines[] = L"fullwidthEngines";

// REG_DWORD under the text service key, written by the host alone: 1 while
// alphanumeric mode types full-width characters, in every application;
// absent otherwise.
inline constexpr wchar_t c_AlphanumericFullwidth[] = L"alphanumericFullwidth";

// REG_SZ under the text service key, written by the host alone: the engine
// a context the host has not seen starts on (lastUsedEngine, else the
// rotation's head when that one is turned off), as a JSON object of the
// fields an activate reply names it with (engine, label, name,
// fullwidthInput, here from the engine's last load or instance attempt,
// republished as that changes). The TIPs badge it ahead of an activate
// reply: a thread starting on an engine, and every thread sharing the input
// mode as it changes, which the host broadcasts. Under this key rather than
// the root because sandboxes can read only this one.
inline constexpr wchar_t c_LastUsedEngineState[] = L"lastUsedEngineState";

// Volatile, so it is gone at logoff rather than kept on disk. The settings
// app creates it with REG_OPTION_VOLATILE under the root key, opened or
// created first without the flag: RegCreateKeyEx makes every key it
// creates volatile, Runtime on the way included.
//
// One REG_QWORD per engine, named by its id: a counter the settings app
// bumps to have that engine's folder read again. The host acts when it
// differs from the value it last served, which it keeps after the value is
// deleted, so a counter only counts up. It counts from 1 and stays below
// 2^53, as the engineStates reply carries it as a JSON number.
inline constexpr wchar_t c_RequestsPath[] = L"Runtime\\Requests";
// The bound the counters stay below.
inline constexpr uint64_t c_RequestLimit = uint64_t{1} << 53;

// What the installer or the settings app changed in the user's own Windows
// settings, for a removal to put back (InstallerRecord.h); make.ps1's
// install and uninstall keep theirs here too. Writing it wakes the settings
// watches, which find no setting changed.
inline constexpr wchar_t c_InstallerPath[] = L"Installer";

} // namespace MacishType::Windows::SettingsNames
