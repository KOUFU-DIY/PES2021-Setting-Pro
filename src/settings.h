// settings.dat codec. Layout is documented in doc/settings-protocol.md.
#pragma once
#include "common.h"

#pragma pack(push, 1)
struct HidRule {
    uint8_t type;
    uint8_t index;
};
struct HidBlock {
    GUID guid;          // DirectInput instance GUID, all zero = not set
    HidRule rule[24];
};
struct SettingsData {
    uint32_t magic;         // 'WECF'
    uint32_t version;       // 107
    uint32_t flags;
    uint32_t width;
    uint32_t height;
    uint32_t legacy14;      // always 2
    uint32_t soundBuffer;
    uint32_t udpPort[2];
    HidBlock hid[9];        // [0] keyboard, [1..8] controllers 1..8
};
#pragma pack(pop)
static_assert(sizeof(HidBlock) == 64, "HidBlock must be 64 bytes");
static_assert(sizeof(SettingsData) == 612, "SettingsData must be 612 bytes");

enum : uint32_t {
    kSettingsMagic = 0x46434557,
    kSettingsVersion = 107,
    F_FULLSCREEN = 0x001,
    F_WAITVSYNC = 0x002,
    F_60FPS_GAME = 0x004,
    F_60FPS_REPLAY = 0x008,
    F_XINPUT = 0x010,
    F_P2P_AUTO = 0x020,
    F_UDP_AUTO = 0x040,
    F_VOICE = 0x080,
    F_HDR = 0x100,
    F_VSYNC_OFF = 0x200,
    F_VSYNC_ON1 = 0x400,
    F_VSYNC_ON2 = 0x800,
};

enum class LoadResult { Ok, Missing, Invalid, IoError };

std::wstring DefaultSettingsPath();
void InitDefaultSettings(SettingsData& s);
bool SettingsValid(const SettingsData& s);
LoadResult LoadSettings(const std::wstring& path, SettingsData& s);
// Writes through a temporary file. When makeBackup is set and the file exists, it is first copied to "<path>.bak"
// (and, the very first time, to "<path>.orig.bak").
bool SaveSettings(const std::wstring& path, const SettingsData& s, bool makeBackup, std::wstring& err);
// Last write time of the file as a 64-bit FILETIME, 0 when it cannot be read.
uint64_t FileWriteTime(const std::wstring& path);
