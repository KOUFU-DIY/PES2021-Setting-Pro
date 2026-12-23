// Pushing controller settings into a running PES2021.exe so that a restart is not needed.
// The mechanism and the addresses are described in doc/settings-protocol.md, section 7.
#pragma once
#include "devices.h"
#include "sysdata.h"

class LiveGame {
public:
    enum State {
        NotRunning,
        NoAccess,       // the process cannot be opened (e.g. it runs elevated and this tool does not)
        WrongBuild,     // not the analysed PES2021.exe build, nothing is written
        NotReady,       // still starting up
        Ready,
    };

    ~LiveGame() { Close(); }
    // Finds the game and checks that it is the build the addresses belong to. Cheap enough to call every second or two.
    State Open();
    void Close();
    DWORD Pid() const { return pid_; }

    // The settings as the game holds them in memory (what it read from settings.dat when it started).
    bool ReadSettings(SettingsData& s) const;

    // How far Apply may go. The game can take a pad onto an empty controller without noticing anything else
    // ("light"). Everything beyond that needs the game to re-apply its controller settings, which makes it drop
    // and re-create the devices of all eight controllers: side selections are reset and a running match is
    // interrupted ("full").
    enum ApplyMode {
        LightOnly,  // for what happens by itself (a pad was plugged in): never disturb the pads in use
        Auto,       // for what the user asked for: light when that is enough, otherwise full
        Full,       // make the game match all connected pads again, even when it already holds the table
    };

    struct ApplyResult {
        State state = NotRunning;
        bool applied = false;       // the game holds the new controller table
        bool pending = false;       // written, but the game has not picked it up yet (paused or in the background)
        bool unchanged = false;     // the game already had this table
        bool xinput = false;        // the game runs in XInput mode, slot GUIDs cannot take effect until it restarts
        bool rematched = false;     // full: the game matched all connected pads against the new table again
        bool light = false;         // done without touching the controllers that already had their pad
        bool needsFull = false;     // LightOnly: nothing was done, because it takes the full way
        bool retryLater = false;    // LightOnly: nothing was done, because the game's pads were changing just then
        std::wstring whyFull;       // what makes the full way necessary
        bool bound[8] = {};         // after the update: controller n+1 has a device
        bool translated[8] = {};    // controller n+1's pad is known to the game under another GUID, which was used
        bool missing[8] = {};       // controller n+1's pad is connected, but the game does not hold it
        bool announced[8] = {};     // the game was told again that this pad arrived
        std::wstring conflictWith[8];   // missing because the game holds this other device (path) under the pad's GUID
        int renamed = 0;            // pads that got another GUID in the game's books, to make room for such a pad
        SettingsData want = {};     // the table that was given to the game (the file's, with the game's own GUIDs)
        std::vector<GUID> rebind;   // only without rematching: pads whose slot changed, to be re-plugged if attached
        std::wstring note;
    };
    // Makes the running game adopt the controller table (keyboard + controllers 1..8) of `file`.
    // attached: the pads connected right now, as this tool sees them.
    ApplyResult Apply(const SettingsData& file, ApplyMode mode, const std::vector<PadDevice>& attached);
    // True when the game holds the table and has every connected pad of it on its controller.
    bool InSync(const SettingsData& file, const std::vector<PadDevice>& attached);
    // A table without any pad normally makes the game hand out its devices in order, as after a start with
    // nothing assigned. While pads wait to take a seat (see "press to take a seat" in gui.cpp) it means what it
    // says: no controller has a pad.
    void KeepEmptySeats(bool on) { keepEmpty_ = on; }

    // A game controller as the game itself holds it.
    struct GameDevice {
        int index = 0;          // the game's device number
        GUID guid = {};         // its DirectInput instance GUID as the game got it when it opened the device
        bool hasGuid = false;
        bool connected = false;
        int slot = -1;          // controller slot (0-based) it is bound to, -1 when none
        std::wstring path;      // HID interface path: identifies the device whatever its GUID is
        uint64_t record = 0;    // its record in the game's DirectInput layer (see PadRecord), 0 when not read
        bool named = false;     // a controller's place in the game's table carries its GUID
        bool spare = false;     // the game holds the pad twice, and this is not the device in use (see MarkSpares)
    };
    // The devices the game currently holds. False when the game is not ready or cannot be read.
    bool ReadDevices(std::vector<GameDevice>& out);
    // The game can come to hold one pad twice. It opens a pad that Windows announces when the pad's GUID is not
    // in its books - and the entry of a pad this tool gave a private GUID (RenameDevices) no longer says so.
    // That happens when Windows takes a pad's device away and sets it up again within a moment, as it does at
    // times when a pad on Bluetooth is switched on: DirectInput opens a device by its path whenever it is
    // acquired, so the game's old device goes on working, and the game opens a second one next to it.
    // Both read the pad. The one in use is the one bound to a controller; while none is, the one whose GUID a
    // controller's place carries (the game binds that one by itself), then one with a private GUID, then the
    // last. Every other device of the same path is marked `spare`: it is nobody's pad, takes part in nothing,
    // and keeps the real GUID it came with - which stops the game from opening the pad yet another time, as long
    // as Windows gives the pad that GUID.
    static void MarkSpares(std::vector<GameDevice>& devices);

    // What the thread that writes a pad's input into the game needs (forward.h): the pad's record in the game's
    // DirectInput layer, which holds the DirectInput device the game reads the pad through.
    struct PadRecord {
        uint64_t record = 0;
        uint64_t device = 0;    // IDirectInputDevice8W*
        uint64_t layer = 0;     // the layer the record belongs to
    };
    // The record of the pad with this device path - of several, the one of the device in use (MarkSpares).
    // False when the game holds no such pad, or its list of devices is being changed right now. Never writes.
    bool FindPadRecord(const std::wstring& path, PadRecord& out) const;
    // Whether a record is still what FindPadRecord found: the game has not let go of the pad. Never writes.
    bool PadRecordHolds(const PadRecord& r) const;
    // Whether a thread of the game holds the lock of its list of devices at this moment: it may be taking a
    // device out. True as well when that cannot be told. Never writes.
    bool PadListBusy(const PadRecord& r) const;
    // The game's process as it is opened here, where its executable is in it, and whether it can be written.
    // The handle is this object's: it is gone with the next Open that finds another game, and with Close.
    HANDLE Process() const { return process_; }
    uint64_t Base() const { return base_; }
    bool Writable() const { return writable_; }

    // The vibration the game wants on each controller right now: the two motor strengths (0..1) it hands to the
    // controller's pad every frame. An XInput pad gets both; a DirectInput pad gets nothing an Xbox-type pad
    // could use (doc/settings-protocol.md, section 7.6).
    struct Vibration {
        bool off[8] = {};           // the game's own "controller vibration" option is off
        float left[8] = {}, right[8] = {};
    };
    // Reads it from the game opened by Open(). False when the memory cannot be read. Never writes.
    bool ReadVibration(Vibration& v) const;

    // Who plays on each controller. Each controller that takes part has a side and one of the 32 sets of personal
    // data, which is how the game knows its players. While sides are being chosen this is read from the side
    // selection screen itself, where it changes with every move of a pad. The game writes it into its system data
    // when the choice is confirmed, and that is what is read otherwise: who plays, during a match - and still the
    // same after it, until sides are confirmed again (doc/system-save-protocol.md, sections 3.5 and 3.6).
    // The two teams are those of the match that is set up.
    struct Players {
        struct Seat {
            bool taken = false;         // the controller takes part
            int side = 0;               // 0 = in the middle, 1 = home, 2 = away
            int data = -1;              // the personal data it plays with, 0..31; -1 when none is chosen
            std::wstring name;          // ... and its name; "玩家 3" when it was not given one, as the game writes it
        };
        struct Team {
            std::wstring name, tag;     // "ARSENAL" and "ARS"; empty when they could not be read
            bool hasColour = false;     // the main colour of the kit it plays in is known
            uint8_t r = 0, g = 0, b = 0;
        };
        Seat seat[8];                   // by controller, 0-based
        Team team[2];                   // home, away
        bool choosing = false;          // read from the side selection screen, which is open
        bool inMatch = false;           // a match is running
        bool Any() const;               // a controller takes part
        bool Same(const Players& other) const;
    };
    // Reads it from the game opened by Open(). False when the memory cannot be read or does not look like what
    // it should be (the game is still starting). Never writes.
    bool ReadPlayers(Players& p) const;

    // Whether a match is going on: the game has a match object from when it sets a match up until that match is
    // over. False when that cannot be told (the memory cannot be read) - which is not "no match". Never writes.
    bool ReadMatch(bool& running) const;

    // A pause of the match. While it lasts the game has a record of it that names the controller that paused,
    // and the pause menu takes the input of that controller alone: should its pad be gone, nobody can go on
    // (doc/settings-protocol.md, section 7.14).
    struct Pause {
        bool paused = false;        // a match is paused
        int by = -1;                // the controller that paused, 0-based; -1 when the game names none of the eight
        int kind = 0;               // 0 = the plain pause with its menu; the game has others (the game plan, the sides ...)
        int menu = -1;              // the controller the pause menu belongs to, 0-based - when it is the plain pause,
                                    // its menu is in front with nothing opened from it, and all that the game keeps
                                    // about whose it is agrees. -1 otherwise.
        bool room[8] = {};          // with a menu: the menu could be handed to this controller (see HandPause)
        std::wstring note;          // paused without a menu: why there is none, for the log
    };
    // Reads it from the game opened by Open(). False when it cannot be told. Never writes.
    bool ReadPause(Pause& p) const;

    enum PauseHandover {
        HandedOver,             // done, and read back as it should be
        HandoverNotPaused,      // no match is paused
        HandoverNoMenu,         // paused, but not with the plain pause menu in front
        HandoverSame,           // the menu is that controller's already
        HandoverBusy,           // that controller has a window of its own open
        HandoverNoRoom,         // its list of windows has no room for one more: only the game itself can make room
        HandoverOdd,            // something is not as it is known, or cannot be read or written: nothing was written
        HandoverFailed,         // a write did not get there, or what was written is not what is read back
    };
    // Hands the pause menu to another controller (0-based), which the game itself never does: the menu is put
    // among that controller's windows and made the one that gets its input, the menu and the record of the pause
    // are told whose it is now, and it is taken from the controller that had it. Only ever for something the user
    // asked for or switched on. Everything is looked at first, with the game held still, and nothing is written
    // unless all of it is as it is known. detail: what was found and done, for the log.
    PauseHandover HandPause(int to, std::wstring& detail);
    static const wchar_t* HandoverText(PauseHandover r);

    // The game's system data (doc/system-save-protocol.md): what it keeps in memory of its system save - the
    // options of its own "system settings" and the 32 sets of personal data. The first kSystemSize bytes
    // (gamesave.h) are what goes into the save, and what is read and written here.
    // Reads all of it. False when the memory cannot be read or does not look like what it should be.
    bool ReadSystem(std::vector<uint8_t>& block) const;
    // Changes bytes of it, and marks the data as changed, which makes the game save it when it next passes a
    // menu. Only ever for something the user asked for. False when it did not get there.
    bool WriteSystem(size_t offset, const void* bytes, size_t size) const;
    // The game's own switch for the vibration of all pads. The game keeps it twice - as a bit of the system data
    // and in the table that ReadVibration reads - and with both written it holds at once.
    bool SetVibration(bool on) const;
    // The colour chosen for the home and for the away team on the radar: 0 = as the kits, 1..9 one of the game's
    // nine colours. False when it cannot be read. Never writes.
    bool ReadRadarColours(int colour[2]) const;
    // Which of its seven camera sets (sysdata.h) the game uses right now, 0..6. False when that cannot be told.
    bool ReadCameraPlace(int& place) const;
    // Gives a running match a change of the camera sets, so that it shows at once: what the match keeps of the
    // cameras (sysdata.h, "what a running match keeps") is made what the game itself would make of the sets as
    // they are now, written the way the game writes it. Only ever after the sets themselves were changed for
    // something the user asked for.
    // before, after: all seven sets as they were and as they are now. inUse: the set the game uses.
    // Nothing is written unless what the match keeps is, right now, exactly what the game made of `before`.
    // detail: what was found and done, for the log.
    sysdata::CameraShown WriteMatchCamera(const uint8_t* before, const uint8_t* after, int inUse, std::wstring& detail) const;
    // The folder the game runs from, without a "\" at its end; empty when it cannot be told.
    std::wstring Folder() const;

    // Text dump of the game-side structures, for checking the analysis against a live process.
    std::wstring Diagnostics(bool deep);

    static const wchar_t* StateText(State s);

    // For what works on the game's memory by itself (unlock.h): plain reads and writes.
    bool ReadAt(uint64_t address, void* buf, size_t size) const { return Read(address, buf, size); }
    bool WriteAt(uint64_t address, const void* buf, size_t size) const { return Write(address, buf, size); }
    // Holds the game still, and lets it go on. Whoever looks at the game and then writes what it saw does both
    // in between: from Freeze to Thaw nobody else in this program - the main window, the threads beside it -
    // holds the game or gets between the look and the write. Nothing in between may wait for the game.
    bool Freeze() const;
    void Thaw() const;

private:
    bool Read(uint64_t address, void* buf, size_t size) const;
    bool Write(uint64_t address, const void* buf, size_t size) const;
    template <class T> bool ReadValue(uint64_t address, T& v) const { return Read(address, &v, sizeof v); }
    bool CheckBuild() const;
    int ResetBindings(const SettingsData& file, bool keepGuidMode);
    SettingsData Translate(const SettingsData& file, const std::vector<PadDevice>& attached, const std::vector<GameDevice>& game,
                           ApplyResult* info) const;
    HWND GameWindow() const;
    bool AnnounceDevice(const std::wstring& path) const;

    // One entry of the map in which the game's DirectInput layer keeps the devices it has opened.
    struct MapEntry {
        uint64_t node = 0;      // address of the tree node
        GUID key = {};          // the instance GUID the device was opened under
        uint64_t record = 0;    // the device record
    };
    bool ReadDeviceMap(std::vector<MapEntry>& out) const;
    bool ReadDeviceTable(std::vector<GameDevice>& out) const;
    std::wstring ReadPathAt(uint64_t address) const;
    // A device that is to be renamed: its record, and the path of the pad it has to be (as both were read a moment
    // ago; the game may hold a pad twice, so the path alone does not say which device is meant).
    struct Holder {
        std::wstring path;
        uint64_t record = 0;
    };
    int RenameDevices(const std::vector<Holder>& holders, bool& busy, bool& broken);

    // What one controller holds inside the game's pad manager.
    struct ControllerState {
        uint64_t at = 0;            // address of the controller's entry
        uint64_t pad = 0;           // its pad object, 0 when no pad is attached
        uint32_t kinds = 0;         // device kinds its mapping mentions (1 = pad, 2 = keyboard)
        uint64_t textAt = 0;        // where the characters of the mapping string are
        uint64_t capacity = 0;      // characters that fit there
        std::string mapping;
    };
    bool ReadController(uint64_t manager, int slot, ControllerState& c) const;
    bool ActionNames();
    std::string PadMapping(const HidRule rule[24]) const;
    struct LightPlan;
    bool PlanLight(const SettingsData& mem, const SettingsData& file, const SettingsData& want, const std::vector<PadDevice>& attached,
                   const std::vector<GameDevice>& game, LightPlan& plan);
    int ApplyLight(const SettingsData& want, const LightPlan& plan);
    void ReadBound(bool bound[8]) const;
    bool SystemAt(uint64_t& sys) const;
    bool FindMatchCamera(uint64_t camera[2], uint64_t view[2], bool& running) const;
    struct PauseLook;
    enum PauseFound { PauseUnread, PauseNone, PauseNoMenu, PauseOdd, PauseMenu };
    PauseFound LookAtPause(PauseLook& look, std::wstring& why) const;

    HANDLE process_ = nullptr;
    DWORD pid_ = 0;
    uint64_t base_ = 0;
    bool writable_ = false;
    bool buildOk_ = false;
    bool namesFail_ = false;    // this game's device map could not be read: no pad of it gets a private GUID
    bool keepEmpty_ = false;    // see KeepEmptySeats
    std::vector<std::vector<std::string>> names_;   // per button slot: the action names the game puts into a mapping
};
