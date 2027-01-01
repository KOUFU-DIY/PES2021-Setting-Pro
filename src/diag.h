// A snapshot of everything that matters for diagnosing controller problems, as text for the log.
#pragma once
#include "assign.h"
#include "live.h"

// System, tool and option facts.
std::wstring DiagEnvironment(const std::wstring& settingsPath, const Config& cfg);
// The settings file's controller table with what is known about each GUID.
std::wstring DiagSettings(const SettingsData& s, const std::vector<PadDevice>& attached, const Roster& roster, const Config& cfg);
// Every attached pad with its device node chain (shows virtual devices and pads that belong together).
std::wstring DiagDevices(const std::vector<PadDevice>& attached);
// DirectInput's registry records (instance GUIDs per model) for the models that are attached or in the settings.
std::wstring DiagRegistry(const std::vector<PadDevice>& attached, const SettingsData& s, const Roster& roster, const Config& cfg);
std::wstring DiagXInput();
// Compares the pads the tool sees with the devices the game holds.
std::wstring DiagGameDevices(LiveGame& live, const std::vector<PadDevice>& attached, const SettingsData& s);
// What the six bytes of the game's code that co-op mode's settings change hold now (coop.h). Empty without a game.
std::wstring DiagCoop(LiveGame& live);

// All of the above plus the game's own structures.
std::wstring DiagFull(const std::wstring& settingsPath, bool settingsOk, const SettingsData& s, const std::vector<PadDevice>& attached,
                      const Roster& roster, const Config& cfg, LiveGame& live);
