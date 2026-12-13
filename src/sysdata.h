// The game's system data - the options of its own "system settings", the players' personal data - wherever it
// is right now: in the memory of a running game, or else in the system save on disk. What is where in it is
// described in doc/system-save-protocol.md, sections 2 to 5.
#pragma once
#include "common.h"

class LiveGame;

namespace sysdata {

// Where the options are (offsets into the system data).
const size_t kFlags = 0x13004;          // uint32: bit 0 = the pads vibrate, bit 1 = replays are skipped
const size_t kRadar = 0x1300C;          // 0 = at the bottom, 1 = the same but half transparent, 2 = off
const size_t kRadarColour = 0x1300E;    // home, then away: 0 = as the kits, 1..9 = a colour of its own
// What can be hidden on the match screen, a byte each: 0 = shown, 1 = hidden. kGauge is the power gauge.
const size_t kNameBox = 0x13010, kGauge = 0x13011, kCursor = 0x13012, kStamina = 0x13013, kClock = 0x13014, kGuide = 0x13016;
const size_t kVolume = 0x1301A;         // seven of them, 0..15
const size_t kSpeed = 0x13021;          // 0..4 for -2..+2
const size_t kCommentary = 0x13028;     // uint32: the language of the commentary, a number of the game's table of languages

const int kVolumes = 7, kVolumeMax = 15, kRadarColours = 10, kSpeeds = 5;

// The part LooksRight() is about.
const size_t kOptions = kFlags, kOptionsSize = 0x28;
// True when the bytes that stand at kOptions can be the game's options: each within what it can be. Memory that
// is taken for the system data is not written to before this said yes.
bool LooksRight(const uint8_t* options);

// The cameras: seven sets of 14 bytes, one for each kind of match the game tells apart (kCameraPlaces). What is
// in a set, which cameras there are and what the game's menu does with them was read from the game's own code
// (doc/system-save-protocol.md, section 4.6).
const size_t kCamera = 0x13040, kCameraSize = 14;
const int kCameraSets = 7, kCameraTypes = 14, kCameraSliders = 3, kCameraMax = 10;
// In a set:
const size_t kCamType = 0;      // which camera, 0..13
                                // +1: something the game writes back from a match; left alone
const size_t kCamOwn = 2;       // three times zoom, height and angle (0..10 each): the values of the three cameras that have values of their own
const size_t kCamMade = 11;     // three bytes, for the same three: 1 = that camera has been made, and the game's list offers it
// A camera either has no values that could be changed, or fixed ones, or values of its own. The game makes a
// camera of the last kind from one of the second kind: changing a value of "stadium" turns it into "stadium
// (custom)", which starts with the other values of "stadium".
struct CameraKind {
    const wchar_t* name;        // as the game calls it
    int sliders;                // how many of zoom, height and angle it has: 0, 2 or 3
    int own;                    // which of the three places for own values it uses; -1 = none
    int made;                   // the camera it turns into when a value is changed (itself when the values are its own); -1 = none
    uint8_t fixed[3];           // zoom, height, angle of a camera with fixed values
};
extern const CameraKind kCameraKinds[kCameraTypes];
extern const int kCameraOrder[kCameraTypes];            // the cameras in the order of the game's list
extern const wchar_t* const kCameraPlaces[kCameraSets]; // what the seven sets are for, as the game names them
// What a slider (0 zoom, 1 height, 2 angle) of the camera of a set shows; -1 when that camera has no such slider.
int CameraValue(const uint8_t* set, int slider);
// Changes that value the way the game's menu does it - which may turn the camera into another one. False when
// the camera has no such slider.
bool CameraSetValue(uint8_t* set, int slider, int value);
// True when the game's list offers a camera for a set. place: which of the seven sets it is.
bool CameraOffered(const uint8_t* set, int place, int type);
// True when the bytes can be the seven camera sets.
bool CameraLooksRight(const uint8_t* sets);

// What a running match keeps of the cameras (doc/system-save-protocol.md, section 5.6). The game makes it from
// the sets when a match begins, when a camera is changed in its own menu and when the pause menu is left - not
// when the sets are changed from outside. That is why a change made here is put there as well
// (LiveGame::WriteMatchCamera): without that it only shows after a visit to the pause menu.
// It is three cameras of five bytes each - the one of the set in use, the one of set 6 (watching) and the one
// of set 4 (become a legend) - as {the camera by the engine's number, the set's second byte, zoom, height, angle}.
const size_t kMatchCamera = 15, kMatchCameraOne = 5;
// sets: the seven sets, which have to look right. inUse: the set the game uses, 0..6.
void MatchCameraOf(const uint8_t* sets, int inUse, uint8_t out[kMatchCamera]);
// Beside that the match keeps, for the camera in use: the kind of camera the engine runs for it, and zoom,
// height and angle as the engine works with them. camera: the five bytes of it.
uint8_t MatchCameraKind(const uint8_t* camera);
void MatchCameraFractions(const uint8_t* camera, float out[3]);
// What became of a change of the camera sets in a match that is running.
enum CameraShown {
    CameraNoMatch,      // no match is running (or that cannot be told): there is nothing to show it in
    CameraSame,         // a match is running, and the change makes no difference to what it keeps
    CameraShownNow,     // the match was given the change: it shows
    CameraNotShown,     // the match was left alone - what it keeps is not what was expected, or could not be written
};

// The 32 sets of personal data: what a player has set for the way the game is played - by which the game knows
// its players. They stand one after the other from kPersonal on; the first four bytes of the system data are the
// number of the set the game takes when nobody chose one.
const size_t kPersonal = 0x4, kPersonalSize = 0x980;
const int kPersonals = 32;
// In a set. What the values mean was read from the game's own menu (doc/system-save-protocol.md, section 3.7).
const size_t kPdNameSize = 46;          // the name is the first thing in a set: UTF-8 with a 0 at its end, 45 bytes at most
const size_t kPdMove = 0x2E;            // what moves the footballer: 0 = the left stick, 1 = the directional pad
const size_t kPdCommands = 0x2F;        // which button does what: 0 = standard, 1 = alternative, 2 = the set's own table (the 20 bytes that follow)
const size_t kPdCursor = 0x44;          // three bytes, each for other kinds of match: 0 = assisted, 1 = semi-assisted, 2 = unassisted, 3 = fixed
const size_t kPdNextPlayer = 0x47;      // the mark on the footballer the cursor goes to next: 0 = shown, 1 = hidden
const size_t kPdCursorName = 0x48;      // 0 = the name of the online account (not in the menu for personal data), 1 = nothing, 2 = the controller's number, 3 = the footballer's name, 4 = the name of the set
const size_t kPdPass = 0x49;            // pass support: 0 = off, 1..3
const size_t kPdThrough = 0x4A;         // through balls: 0 = basic, 1 = advanced
const size_t kPdShot = 0x4B;            // shots: 0 = basic, 1 = advanced, 2 = manual
const size_t kPdDirection = 0x4C, kPdTarget = 0x4D, kPdPosition = 0x4E;     // three guides: 0 = shown, 1 = hidden
const size_t kPdFeint = 0x4F;           // automatic feints: 0 = on, 1 = off
const size_t kPdSlide = 0x50;           // automatic sliding tackles: 0 = assisted, 1 = semi-automatic, 2 = off
const size_t kPdTeammate = 0x51;        // teammate controls: 0 = assisted, 1 = manual
const size_t kPdSettings = 0x2E, kPdSettingsSize = 0x24;    // all of these in one piece: what "copy" and "defaults" are about
const size_t kPdIndex = 0x58;           // uint32: the number of the set, 0..31
// Three game plans are kept with a set. One that was saved begins with the name of its team (UTF-8, in 32 bytes).
const size_t kPdPlans = 0x5C, kPdPlanSize = 0x30C;
const int kPdPlanCount = 3;
extern const uint8_t kPdDefaults[kPdSettingsSize];      // kPdSettings as the game makes a new set
// True when the bytes can be set number `index` of the personal data: it says that it is that set, and everything
// in it that has a meaning here is within what it can be. A set is not written to before this said yes.
// index -1: a set from somewhere else, whatever number it carries.
bool PersonalLooksRight(const uint8_t* set, int index);

// The languages the game has commentary in, by the three letters the game's files carry.
struct Language {
    uint32_t id;                // what stands at kCommentary
    const wchar_t* code;        // "eng": its commentary is the file Data\dt41_eng_all.cpk of the game
    const wchar_t* name;
};
extern const Language kLanguages[16];
const Language* FindLanguage(uint32_t id);
// True when the game in this folder has the commentary of a language.
bool CommentaryInstalled(const std::wstring& gameFolder, const Language& language);

} // namespace sysdata

class SystemStore {
public:
    enum Source {
        None,       // nowhere to be had right now: Problem() says why
        Game,       // the memory of the running game
        File,       // the system save, while no game runs
    };

    // live: the game to look for; null when there is never one (the program works on a settings file that was
    // named to it, and then on the saves next to that). settingsFile: the saves are looked for next to it.
    void Init(LiveGame* live, const std::wstring& settingsFile);
    // Looks where the data is now and reads it. True when something is different from the last time: where it
    // is, why it is not there, what it says.
    bool Refresh();

    Source Where() const { return source_; }
    const std::wstring& Problem() const { return problem_; }
    // File: the save that is read and written, and the account it belongs to (the name of its folder).
    const std::wstring& Path() const { return path_; }
    std::wstring Account() const;

    // A piece of the data that is to be different: where, and what is to stand there.
    struct Patch {
        size_t offset;
        std::vector<uint8_t> bytes;
    };

    uint8_t Byte(size_t offset) const;
    uint32_t Word(size_t offset) const;
    // Changes bytes where the data is: in the game's memory, or in the save, which is written at once. False,
    // with the reason, when it did not get there. What the store holds is read again either way.
    bool Write(size_t offset, const void* bytes, size_t size, std::wstring& err);
    // The game's switch for the vibration of all pads (LiveGame::SetVibration).
    bool SetVibration(bool on, std::wstring& err);
    // The folder of the game that is running; empty when none is.
    std::wstring GameFolder() const;

    // One of the seven camera sets: its kCameraSize bytes as they were last read. Null when there is no data.
    const uint8_t* Camera(int place) const;
    // The camera set the running game uses right now, 0..6; -1 when no game runs or it cannot be told.
    int CameraPlace() const;
    // Makes a camera set what `set` says (its second byte, which is the game's, stays as it is). The data is
    // read again first, and nothing is written unless the seven sets are, right now, what they are taken for.
    // In a running game a match that is going on is given the change as well (LiveGame::WriteMatchCamera).
    // shown: what became of that.
    bool WriteCamera(int place, const uint8_t* set, std::wstring& err, sysdata::CameraShown* shown = nullptr);

    // A set of personal data, 0..31: its kPersonalSize bytes as they were last read. Null when there is no data.
    const uint8_t* Personal(int set) const;
    // Changes bytes of a set (offset: in the set). The data is read again first, and nothing is written unless
    // the set is, right now, what it is taken for.
    bool WritePersonal(int set, size_t offset, const void* bytes, size_t size, std::wstring& err);
    // Makes two sets change places: all of each goes along but the number of its place. With the same care.
    bool SwapPersonal(int a, int b, std::wstring& err);
    // Makes a set what `data` is (kPersonalSize bytes, as LoadPersonalFile gives them): its name, what is set
    // in it, its game plans. The number of its place stays. With the same care.
    bool ImportPersonal(int set, const uint8_t* data, std::wstring& err);
    // All 32 sets, one after the other as the game holds them (kPersonals * kPersonalSize bytes), read anew;
    // null, with the reason, when there is no data or a set is not what it is taken for.
    const uint8_t* AllPersonalNow(std::wstring& err);
    // Makes all 32 sets what `data` holds (as LoadAllPersonalFile gives them). The number of each place stays.
    // With the same care, for every set: nothing is written unless all of them are what they are taken for.
    bool ImportAllPersonal(const uint8_t* data, std::wstring& err);

private:
    const uint8_t* PersonalNow(int set, std::wstring& err);
    bool WriteGame(size_t offset, const void* bytes, size_t size);
    sysdata::CameraShown MatchCamera(const uint8_t* before, const uint8_t* after, int inUse, std::wstring& detail);
    bool Apply(const std::vector<Patch>& patches, std::wstring& err, int personalA = -1, int personalB = -1);

    LiveGame* live_ = nullptr;
    std::wstring settingsFile_;
    Source source_ = None;
    std::wstring problem_;
    std::vector<uint8_t> block_;        // the data, kSystemSize bytes; empty when there is none
    std::wstring path_;                 // File: the save
    uint64_t fileTime_ = 0;             // ... and when it was written, to notice that it changed
};

// Writes a save that this program changed. The save as the game left it is kept next to it as ".bak": that is
// made anew when the file is not what this program wrote last. ".orig.bak" is the save from before this program
// ever wrote one.
bool WriteChangedSave(const std::wstring& path, const std::vector<uint8_t>& data, std::wstring& err);

// A set of personal data as a file of its own, to hand it to somebody else: written, and read back as the
// kPersonalSize bytes of a set. False, with the reason, when the file could not be written, or is not such a
// file, or holds what cannot be a set.
bool SavePersonalFile(const std::wstring& path, const uint8_t* set, std::wstring& err);
bool LoadPersonalFile(const std::wstring& path, std::vector<uint8_t>& set, std::wstring& err);
// All 32 sets in one file, to carry them to another computer or to keep them: written from, and read back as,
// kPersonals sets of kPersonalSize bytes one after the other. False, with the reason, as above.
bool SaveAllPersonalFile(const std::wstring& path, const uint8_t* sets, std::wstring& err);
bool LoadAllPersonalFile(const std::wstring& path, std::vector<uint8_t>& sets, std::wstring& err);

// For the option "the radar colours go back to 'as the kits' whenever a match begins": makes the running game say
// so when it says something else. The game draws the radar from these bytes in every frame, so that is seen at
// once. Returns 1 when the colours were changed (was: what they were, home and away), 0 when they were "as the
// kits" already, -1 when the game's system data could not be read or written.
int ResetRadarColours(const LiveGame& live, int was[2]);
// Gives a team (0 home, 1 away) the next radar colour in the running game: as the kits, then the nine colours,
// then as the kits again. Returns the colour it has now, -1 when the game's system data could not be read or
// written.
int CycleRadarColour(const LiveGame& live, int team);
