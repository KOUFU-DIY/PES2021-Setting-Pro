// Pieces shared by the window and the command line.
#pragma once
#include "assign.h"
#include "live.h"

struct GuiOptions {
    std::wstring settingsPath;
    bool customPath = false;    // not the game's own settings.dat: never touch a running game
    bool startJoin = false;     // start a round of "press to take a seat" right away (all controllers are emptied)
};
int RunGui(HINSTANCE inst, const GuiOptions& opt);

struct CommitResult {
    bool ok = false;            // the file holds `after` (written now, or it already did)
    bool written = false;
    LiveGame::ApplyResult live;
    std::wstring message;       // what happened beyond the plain write: live update, pads to re-plug, errors
};
// Writes `after` to the settings file and, when asked, hands the controller table to a running game.
// liveMode: how far that may go; LightOnly for changes that happen by themselves, Auto for what the user asked for.
CommitResult CommitSettings(const std::wstring& path, const SettingsData& before, const SettingsData& after, bool makeBackup,
                            bool pushLive, LiveGame::ApplyMode liveMode, LiveGame& live, Roster& roster,
                            const std::vector<PadDevice>& attached, const Config& cfg);

// Writes the outcome of a live update and the game's resulting state to the log.
void LogLive(const LiveGame::ApplyResult& r, ULONGLONG elapsedMs, const std::wstring& message, LiveGame& live, const SettingsData& s,
             const std::vector<PadDevice>& attached);

// Sentence describing a live update of the table in `s`, naming the attached pads that have to be re-plugged.
std::wstring DescribeLive(const LiveGame::ApplyResult& r, const SettingsData& s, const std::vector<PadDevice>& attached,
                          const Roster& roster, const Config& cfg);
