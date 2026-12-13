// Controllers as DirectInput sees them (the same view the game uses), plus what this tool remembers about them.
#pragma once
#include "settings.h"

struct IDirectInput8W;
struct IDirectInputDevice8W;

struct PadDevice {
    GUID instance = {};         // what settings.dat stores
    GUID product = {};
    std::wstring name;          // product name
    std::wstring instanceName;
    std::wstring path;          // HID interface path, may be empty
    std::wstring port;          // what the pad is plugged into (see PortOf), empty when unknown
    std::wstring axisNames;     // axes the device really has, e.g. "X Y Z Rx Ry"
    bool hasAxis[8] = {};       // the same, in the order the game numbers a pad's axes: X Y Rx Ry slider1 slider2 Z Rz
    uint16_t vid = 0, pid = 0;
    uint32_t devType = 0;       // DIDEVICEINSTANCE.dwDevType
    uint32_t capsFlags = 0;     // DIDEVCAPS.dwFlags
    uint16_t usagePage = 0, usage = 0;
    int joystickId = -1;
    int axes = 0, buttons = 0, povs = 0;
    uint64_t arrival = 0;       // when Windows last saw the pad being connected (FILETIME), 0 when unknown
    bool ignored = false;       // on the ignore list (e.g. the old tool's virtual pads)
    bool active = false;        // some control is away from rest right now
    unsigned presses = 0;       // counts idle -> active transitions
};

// What a pad's controls are doing at one moment: what is needed to tell which control somebody just pressed.
struct PadState {
    long axis[8] = {};          // 0..65535, in the order of PadDevice::hasAxis
    bool button[128] = {};
    int hat = -1;               // the first hat: 0 up, 1 right, 2 down, 3 left; -1 when centred or in between
    int hatWays = 0;            // the same hat as the ways it is pushed, in between too: 1 up + 2 right + 4 down + 8 left
};

// "\\?\hid#vid_045e&pid_0b12&ig_00#8&24063626&0&0000#{...}" -> "HID\VID_045E&PID_0B12&IG_00\8&24063626&0&0000"
std::wstring PathToInstanceId(const std::wstring& path);

// The topmost device above a pad's HID device that still is this pad: "USB\VID_045E&PID_028E\03" for a virtual
// Xbox 360 pad on port 3 of its bus, the USB device with its serial number for a real one. A pad that is plugged
// in again can be a new HID device to Windows (the "IG_nn" part of its path is handed out anew) and still sits
// on the same port, so this tells that it is the same pad. Empty when the path has no such device above it.
std::wstring PortOf(const std::wstring& path);

// Options stored in config.ini.
struct Config {
    bool keyboardFirst = false; // controller 1 is left empty for the keyboard player
    bool live = true;           // apply changes to a running game automatically
    // Vibration for pads in DirectInput mode, where the game itself sends none ("Rumble=off|normal|strong"):
    // Game = what the game works out, Strong = that plus the trigger motors of pads that have them.
    enum Vibration { VibrationOff, VibrationGame, VibrationStrong };
    Vibration vibration = VibrationGame;
    int triggerPercent = 20;    // Strong: strength of the trigger motors, in percent of the left motor ("TriggerRumble=")
    enum Look { Auto, Light, Dark };
    Look theme = Auto;          // Auto follows Windows; only settable in the file ("Theme=auto|light|dark")
    bool checkRelease = true;   // look on GitHub for a newer release by itself; only settable in the file ("CheckUpdate=0|1")
    // What can be asked for on any pad with LT, "back" and the right stick (see "asked for on a pad" in gui.cpp):
    // whether that is on, and how long a long press takes. Only settable in the file ("HoldRefresh=0|1",
    // "HoldRefreshSeconds=" 1..30); the program never writes them, so that a default which changes reaches
    // everybody who did not choose a value.
    bool holdRefresh = true;
    int holdSeconds = 2;
    std::wstring newerSeen;     // the newer release the last check found, "" when there was none ("[Update] Latest=")
    // The radar colours of both teams go back to "as the kits" whenever a match begins ("RadarReset=0|1"; the
    // switch is in the system settings window, the doing in gui.cpp). On where nothing was ever chosen.
    bool radarReset = true;
    std::wstring gameFolder;    // where the game was last seen running, to know what is installed there ("[Game] Folder=")
    std::vector<std::pair<uint16_t, uint16_t>> ignore;  // vid, pid (0xFFFF = any pid)

    void Load();
    void Save() const;
    bool Ignored(uint16_t vid, uint16_t pid) const;
};

class PadInput {
public:
    ~PadInput();
    // hwnd may be null: enumeration still works, input polling is then unavailable.
    bool Init(HWND hwnd, std::wstring& err);
    void Shutdown();
    // Re-enumerates attached game controllers, keeping the ones that are still there open.
    void Refresh(const Config& cfg);
    // Reads every open device and updates active / presses. Xbox-type pads are read from their driver, which
    // also answers while another program's window is in front; DirectInput shows Xbox One type pads only to the
    // program in front.
    void Poll();
    const std::vector<PadDevice>& Devices() const { return devices_; }
    const PadDevice* Find(const GUID& instance) const;
    // Reads one pad now, through DirectInput: exactly what the game will see. It takes this program's window to
    // be in front. False when the pad is not there or cannot be read.
    bool Read(const GUID& instance, PadState& st);
    // What the last Poll read from a pad. False when it is not there or could not be read then.
    bool Last(const GUID& instance, PadState& st) const;

private:
    struct Handle {
        IDirectInputDevice8W* dev = nullptr;
        HANDLE xusb = INVALID_HANDLE_VALUE;     // an Xbox-type pad: its driver interface, to read it (see Poll)
        bool formatSet = false;     // the joystick data format is set
        bool ready = false;         // and the cooperative level too: the device can be read
        bool hasBase = false;
        long base[8] = {};          // axis rest positions
        bool hasLast = false;       // the last Poll could read the pad
        PadState last;              // ... and this is what it read
        ULONGLONG edgeTick = 0;     // when the pad last went from idle to active
        ULONGLONG loggedTick = 0;   // when such a change was last written to the log
        unsigned unlogged = 0;      // changes since then that were not written
    };
    void Release(Handle& h);

    IDirectInput8W* di_ = nullptr;
    HWND hwnd_ = nullptr;
    bool listLogged_ = false;
    std::vector<PadDevice> devices_;
    std::vector<Handle> handles_;   // parallel to devices_
};

// A pad this tool has seen before.
struct KnownPad {
    GUID instance = {};
    std::wstring name;
    uint16_t vid = 0, pid = 0;
    uint64_t lastSeen = 0;      // FILETIME
    bool hasRules = false;
    HidRule rules[24] = {};
};

class Roster {
public:
    void Load();
    void Save();
    const KnownPad* Find(const GUID& instance) const;
    // Records that a pad is attached now.
    void Seen(const PadDevice& d);
    // Remembers the mapping a pad currently has in settings.dat.
    void RememberRules(const GUID& instance, const HidRule rules[24]);
    const std::vector<KnownPad>& Items() const { return items_; }

private:
    KnownPad* FindMutable(const GUID& instance);
    std::vector<KnownPad> items_;
    bool dirty_ = false;
};

// Looks an instance GUID up in DirectInput's own registry records, for pads this tool has never seen.
bool RegistryFindPad(const GUID& instance, uint16_t& vid, uint16_t& pid, std::wstring& name);
// How many instance GUIDs DirectInput has on record for the model this GUID belongs to; 0 when it is not on record.
// With more than one, the GUID does not stand for a particular pad: DirectInput hands the GUIDs of a model out by
// position, so the next pad of that model to arrive may carry it.
int RegistryModelCount(const GUID& instance);
