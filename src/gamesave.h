// The game's save files - SYSTEM00000000 and the others that share its container: taking them apart, and putting
// them together again so that the game accepts them. The container and its cipher are described in
// doc/system-save-protocol.md, section 1.
#pragma once
#include "common.h"

struct GameSave {
    std::vector<uint8_t> meta;          // the header, 0xD0 bytes
    std::vector<uint8_t> section[4];    // a title, a picture, the data itself, the Windows user the save belongs to
};
// Takes a save file apart. False, with the reason, when it is not a save the game would take: every part of it
// carries a SHA-512.
bool DecodeSave(const std::vector<uint8_t>& file, GameSave& save, std::wstring& err);
// Puts it together again. freshSalt: with new random bytes in the header, as the game does on every save. Without,
// a save that was not changed comes out byte for byte as it was read - which is how this code is checked.
// Empty when it could not be done (Windows did not work out the hashes).
std::vector<uint8_t> EncodeSave(const GameSave& save, bool freshSalt);

// The system data inside a SYSTEM00000000 that was taken apart: the block a running game holds in memory, of
// which the first kSystemSize bytes go into the save. Null when the save is not a system save of the layout this
// program knows.
const size_t kSystemSize = 0x35960;
uint8_t* SystemBlock(GameSave& save);

// The system saves that belong to a settings file: the game keeps them next to it, one folder for every account
// it ran under (Documents\KONAMI\eFootball PES 2021 SEASON UPDATE\<id>\save\SYSTEM00000000). The one that was
// written last comes first.
std::vector<std::wstring> FindSystemSaves(const std::wstring& settingsFile);

bool ReadWholeFile(const std::wstring& path, std::vector<uint8_t>& data);
// Writes a save through a temporary file, and reads it back to see that it got there. With backup the file it
// replaces is kept as ".bak" - and, the first time, as ".orig.bak", which is never overwritten.
bool WriteSaveFile(const std::wstring& path, const std::vector<uint8_t>& data, bool backup, std::wstring& err);
