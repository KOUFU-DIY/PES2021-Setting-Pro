// Controllers as DirectInput sees them (the same view the game uses), plus what this tool remembers about them.
#pragma once
#include "settings.h"

struct IDirectInput8W;
struct IDirectInputDevice8W;

// How a pad is connected, as far as the devices above it tell.
enum class PadLink {
    Unknown,
    Cable,
    Bluetooth,
    Wireless,       // through a receiver of its own (the Xbox wireless adapter)
    Virtual,        // made by a program: the pads of remote players (Parsec, UU), ViGEm
};
// "有线", "蓝牙", "无线", "虚拟"; "" when it is not known.
const wchar_t* LinkName(PadLink link);

// What a pad tells about its battery.
struct PadBattery {
    enum Kind {
        None,       // nothing: it has none, or does not tell
        Percent,    // value is 0..100
        Steps,      // value is one of four: 0 empty, 1 low, 2 medium, 3 full (all an Xbox-type pad tells)
    };
    Kind kind = None;
    int value = 0;
    bool charging = false;      // it hangs on a cable and takes charge
    bool full = false;          // ... and has all it can take
    bool Low() const { return kind == Percent ? value <= 20 && !charging && !full : kind == Steps && value <= 1; }
    bool Same(const PadBattery& o) const { return kind == o.kind && value == o.value && charging == o.charging && full == o.full; }
};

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
    PadLink link = PadLink::Unknown;
    bool playStation = false;   // a PS5 pad (DualSense, DualSense Edge): what ds5.h can talk to
    bool xbox = false;          // an Xbox-type pad: it has the driver interface that takes vibration (rumble.h)
    bool triggerMotors = false; // ... and motors in its triggers as well (Xbox One and later)
    PadBattery battery;         // as it was last read (PadInput::ReadBatteries)
    uint16_t firmware = 0;      // a PS5 pad on a cable: its "update version", 0x0630 for 6.30; 0 when not known
    bool ignored = false;       // on the ignore list of the settings ("Ignore=")
    bool active = false;        // some control is away from rest right now
    unsigned presses = 0;       // counts idle -> active transitions
};

// What a pad is known by in this tool's own records of single pads (whose vibration is switched off): what it is
// plugged into when that is known - it stays the same when the pad comes back as a new device - else its device.
std::wstring PadKey(const std::wstring& path);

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

// The Bluetooth address of the device behind a HID path, out of the name Windows gives the device above it
// ("BTHENUM\{00001124-...}_VID&..._PID&...\...&<twelve hex digits>_C00000000"). 0 when there is none: the path
// is not that of a device on classic Bluetooth.
uint64_t BluetoothAddressOf(const std::wstring& hidPath);
// Whether the computer has a Bluetooth link to that device right now, by its own records: nothing is asked of
// the device (the property {83DA6326-97A6-4088-9453-A1923F573B29} 15 of the node "BTHENUM\DEV_<address>": seen
// false with a PS5 pad switched off and true with it on). node: where the caller keeps that node between calls,
// 0 at first. True when Windows does not say.
bool BluetoothLinkUp(uint64_t address, unsigned long& node);
// True for a PS5 pad on Bluetooth that is switched off or out of reach. Once paired, such a pad stays a device of
// Windows: DirectInput goes on listing it and the game goes on holding it, with the controls as they last were -
// but nobody is there. False for every other device, and when Windows does not say. Any thread.
bool PadAsleep(const std::wstring& hidPath);

// Options stored in config.ini.
struct Config {
    bool keyboardFirst = false; // controller 1 is left empty for the keyboard player
    bool live = true;           // apply changes to a running game automatically
    // Vibration for pads in DirectInput mode, where the game itself sends none ("Rumble=off|normal|strong"):
    // Game = what the game works out, Strong = that plus the trigger motors of pads that have them.
    enum Vibration { VibrationOff, VibrationGame, VibrationStrong };
    Vibration vibration = VibrationGame;
    int triggerPercent = 20;    // Strong: strength of the trigger motors, in percent of the left motor ("TriggerRumble=")
    // During a match a pad also gets the vibration the game wants on the other controllers of its own team
    // ("ShareMates=0|1"), and on those of the other team ("ShareRivals=0|1"): what a team-mate or an opponent
    // feels, everybody feels. Off unless switched on.
    bool shareMates = false, shareRivals = false;
    enum Look { Auto, Light, Dark };
    Look theme = Auto;          // Auto follows Windows; only settable in the file ("Theme=auto|light|dark")
    bool checkRelease = true;   // look on GitHub for a newer release by itself; only settable in the file ("CheckUpdate=0|1")
    // What can be asked for on any pad with LT, "back" and a face button (see "asked for on a pad" in gui.cpp):
    // whether that is on. Only settable in the file ("HoldRefresh=0|1" - the name is from the time when it was
    // done by holding); the program never writes it, so that a default which changes reaches everybody who did
    // not choose a value.
    bool holdRefresh = true;
    std::wstring newerSeen;     // the newer release the last check found, "" when there was none ("[Update] Latest=")
    // The radar colours of both teams go back to "as the kits" whenever a match begins ("RadarReset=0|1"; the
    // switch is in the system settings window, the doing in gui.cpp). On where nothing was ever chosen.
    bool radarReset = true;
    // When the pad of the player who paused a match is gone, the pause menu - which takes nobody else's input -
    // is handed to controller 1, so that the match can go on (the doing is in gui.cpp). There is no switch for
    // it in any window; only the file can switch it off ("PauseHandover=0"), and the program never writes it.
    bool pauseHandover = true;
    std::wstring gameFolder;    // where the game was last seen running, to know what is installed there ("[Game] Folder=")
    std::vector<std::pair<uint16_t, uint16_t>> ignore;  // vid, pid (0xFFFF = any pid)

    // Single pads whose vibration is switched off, by PadKey ("[Pads] NoVibration=", the keys joined by "|").
    std::vector<std::wstring> quietPads;
    bool Quiet(const std::wstring& key) const;
    void SetQuiet(const std::wstring& key, bool quiet);

    // What a PS5 pad shows while it sits on a controller of the running game ("[Pads]").
    // The light bar ("Light=cursor|kit|radar|own|off"): the colour of the controller's cursor in the game
    // (kCursorLights); of the kit of the team it plays for; of that team on the radar; one colour of the user's
    // choosing; dark.
    enum Lightbar { BarCursor, BarKit, BarRadar, BarOwn, BarOff, BarCount };
    Lightbar lightbar = BarCursor;
    uint32_t lightColour = 0x00A0FF;    // BarOwn: 0xRRGGBB ("LightColour=")
    // The five small lights ("Leds=number|battery|off"): which controller; how full the battery is; dark.
    enum Leds { LedsNumber, LedsBattery, LedsOff, LedsCount };
    Leds leds = LedsOff;
    int ledBrightness = 1;              // 0 bright, 1 medium, 2 dim ("LedBrightness=")
    // A PS5 pad on Bluetooth gets vibration and lights too, and tells its battery ("Bluetooth=0|1"): this program
    // then reads the pad itself and writes its input into the game, which can no longer read it (forward.h). On
    // unless switched off.
    bool radio = true;
    // What the game lets one controller do alone, every connected pad can do: work a menu that belongs to one
    // controller, confirm or leave the side selection, pause a match while being on no side ("Unlock=0|1"; the
    // doing is in unlock.h). On unless switched off.
    bool unlock = true;
    // Co-op mode, "[Coop]" (the doing is in coop.h, which changes the running game's code): how many computer
    // partners a side with exactly one human gets ("Partners=2|1|0"); whether the cursor goes to the receiver of
    // a pass at once, as in an ordinary match ("FriendlyCursor=0|1"); whether a side may have more than three
    // players ("NoLimit=0|1"). The game's own - 2, 0, 0 - unless changed, and then nothing is touched.
    int coopPartners = 2;
    bool coopFriendly = false, coopNoLimit = false;

    void Load();
    void Save() const;
    bool Ignored(uint16_t vid, uint16_t pid) const;
};
// The colour of each controller's cursor in the game, 1..8, 0xRRGGBB, as it is on the screen: what this program
// draws the controllers' numbers on.
extern const uint32_t kCursorColours[8];
// The same eight as a PS5 pad's light bar has to be sent them to look like that (what it shows by default).
extern const uint32_t kCursorLights[8];

class PadInput {
public:
    ~PadInput();
    // hwnd may be null: enumeration still works, input polling is then unavailable.
    bool Init(HWND hwnd, std::wstring& err);
    void Shutdown();
    // Re-enumerates attached game controllers, keeping the ones that are still there open. A PS5 pad on Bluetooth
    // that is switched off (PadAsleep) is left out although DirectInput lists it: it counts as not connected, like
    // a pad that was unplugged.
    void Refresh(const Config& cfg);
    // Whether such a pad was switched on or off since the last Refresh - which nothing announces, so it is asked
    // for now and then, and the list is then to be made anew.
    bool LinkChanged() const;
    // The pads as the game has them: those of Devices() and, after them, the ones left out for being switched
    // off. The game holds on to those - it takes what DirectInput lists - so whatever is settled with the game
    // about its controllers (live.h) has to count them in, or it would look as if the game held a pad too many.
    std::vector<PadDevice> ForGame() const;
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
    // Asks the pads that tell about their battery - those that were not asked for a minute, or all of them.
    // True when something is different from before. A PS5 pad on Bluetooth is never asked: asking makes it
    // report in a form the game cannot read (ds5.h). What is known of one that is read for the game anyway
    // (forward.h) is taken from there.
    bool ReadBatteries(bool all);

private:
    struct Handle {
        IDirectInputDevice8W* dev = nullptr;
        HANDLE xusb = INVALID_HANDLE_VALUE;     // an Xbox-type pad: its driver interface, to read it (see Poll)
        bool formatSet = false;     // the joystick data format is set
        bool ready = false;         // and the cooperative level too: the device can be read
        bool hasBase = false;
        long base[8] = {};          // axis rest positions
        ULONGLONG firstTick = 0;    // when the device was first read (see Poll: the rest position waits for a real reading)
        ULONGLONG batteryTick = 0;  // when its battery was last asked for, 0 = never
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
    std::vector<PadDevice> asleep_;     // the PS5 pads on Bluetooth that were left out because they are switched off
};

// Which of a pad's axes is held away from where it rests - far enough to count as input: its number (0..7: X Y Z
// Rx Ry Rz and two sliders, as DirectInput has them) and how far away it is; -1 when none is.
// base: where the axes rested when the pad was first read - not used for a PS5 pad, whose rest position is known:
// the sticks (X Y Z Rz) in the middle, the two triggers (Rx Ry) at the low end. Sampling it went wrong for these
// pads. Until a pad's first report is in, DirectInput hands out a made-up state with every axis exactly in the
// middle, the triggers too; a PS5 pad on Bluetooth that nobody touches may send no report for a long time, so
// that state was taken for the rest position - and from the first real reading on both triggers counted as pulled,
// for good. (Every time since such a pad is taken over at once, 2026-12-24: what is read then is real.) For a PS5
// pad the made-up state itself counts as nothing held.
int HeldAxis(bool playStation, const long axis[8], const long base[8], long& delta);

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
