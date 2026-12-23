// Vibration for pads in DirectInput mode.
// The game works out the same two motor strengths for every controller in both input modes, but only an XInput
// pad gets them; see doc/settings-protocol.md, section 7.6. The bridge reads those values from the running game
// (it never writes there) and sends them to the pad sitting on the controller - through the interface of the
// pad's driver, the one xinput*.dll itself uses, so XInput's limit of four pads does not apply.
// The "strong" mode adds the trigger motors of Xbox One type pads: their driver takes, on the same handle, the
// command of the pad's own protocol that sets all four motors.
// A PS5 pad on a cable gets the same two values in reports of its own (ds5.h); "strong" is its harder way of
// shaking. The same thread sets its lights: one pad takes reports from one sender only, or the one's report ends
// the vibration the other started.
// A PS5 pad on Bluetooth gets all of that unless it is switched off (Look::radio): the pad is then read and
// sent to by an object of its own (forward.h), which this thread tells what to do.
// Without a game there is no vibration to forward, but a PS5 pad shows its lights all the same, and can be given
// a sign: the thread then takes who sits where from this program's own table (SetPads). Other pads it leaves
// alone until a game has them.
#pragma once
#include "common.h"

struct Config;

// The driver interface of the Xbox-type pad behind a HID device path; empty when the pad has none (it is not an
// Xbox-type pad, or it is gone).
std::wstring XusbInterfaceOf(const std::wstring& hidPath);
// Opens a driver interface for sending vibration. INVALID_HANDLE_VALUE when that fails.
HANDLE XusbOpen(const std::wstring& interfacePath);
// The two main motors, strengths 0..255, as XInput sends them. False when the driver refused.
bool XusbVibrate(HANDLE h, uint8_t left, uint8_t right);
// What the driver gets for a strength of 0..1: the same byte XInput would send for it.
uint8_t XusbStrength(float value);

// What an Xbox-type pad reports, read from its driver the way XInput does. Unlike the pad's HID side, which is
// what DirectInput reads and which Xbox One type pads show only to the program whose window is in front, this is
// there for every program at all times.
struct XusbState {
    // XInput's bits: 0x0001 up, 0x0002 down, 0x0004 left, 0x0008 right, 0x0010 start, 0x0020 back, 0x0040 and
    // 0x0080 the sticks pressed, 0x0100 LB, 0x0200 RB, 0x0400 guide, 0x1000 A, 0x2000 B, 0x4000 X, 0x8000 Y
    uint16_t buttons = 0;
    uint8_t leftTrigger = 0, rightTrigger = 0;                  // 0..255
    int16_t leftX = 0, leftY = 0, rightX = 0, rightY = 0;       // -32768..32767, right and up are positive
};
// False when the driver does not answer, or says that no pad is there.
bool XusbRead(HANDLE h, XusbState& st);
// What the driver knows of the pad's battery, as XInput hands it out: type 0 no pad, 1 on a cable, 2 alkaline,
// 3 rechargeable, 0xFF not known; level 0 empty, 1 low, 2 medium, 3 full. False when the driver does not answer.
// (The same question xinput1_4.dll asks; its form is not documented. Real pads answer it as XInput does: tried on
// 2026-12-18. Over Bluetooth the driver knows of no battery.)
bool XusbBattery(HANDLE h, int& type, int& level);

// True for the interface of an Xbox One type pad (Xbox One, Series, Elite; on a cable, the wireless adapter or
// Bluetooth): those take the four-motor command. An Xbox 360 type pad, and the virtual pads modelled on it, has
// two motors and takes only the command above.
bool XusbHasTriggerMotors(const std::wstring& interfacePath);
// All four motors of an Xbox One type pad at once, strengths in percent (0..100). The pad stops by itself 2.55 s
// after the last command, so a vibration that is to go on is sent again before that. False when the driver refused.
bool XusbVibrate4(HANDLE h, uint8_t left, uint8_t right, uint8_t leftTrigger, uint8_t rightTrigger);
// A strength of 0..255 in percent, the way the pad's driver converts it for the two-motor command.
uint8_t XusbPercent(uint8_t strength);

// What one pad is told, round after round: decides from what the game wants which command goes out next. It sends
// nothing itself, so it can be tried out without a pad.
struct PadMotors {
    bool fourMotors = false;    // the pad takes the four-motor command

    struct Command {
        enum Kind { None, Two, Four };
        Kind kind = None;
        uint8_t left = 0, right = 0;    // Two: 0..255; Four: percent
        uint8_t trigger = 0;            // Four: both trigger motors, percent
        bool changed = false;           // false for the repetition that keeps a running vibration alive
        bool cutNow = false;            // the game's value has been on for too long and is silenced from now on
    };
    // wantLeft/wantRight: what the game wants on the two main motors (0..255). strong: the trigger motors are to
    // follow the left motor at triggerPercent of its strength. now: a millisecond clock.
    Command Next(uint8_t wantLeft, uint8_t wantRight, bool strong, int triggerPercent, ULONGLONG now);
    // The four-motor command was refused: from now on the pad gets the two-motor one.
    void GiveUpFourMotors();
    bool Running() const { return left || right; }

    uint8_t left = 0, right = 0;        // what the pad was last told for the main motors (0..255)
    uint8_t trigger = 0;                // ... and for the triggers (percent)
    bool viaFour = false;               // ... and with which command
    bool cut = false;                   // a value is being silenced until the game changes it
    uint8_t cutLeft = 0, cutRight = 0;
    ULONGLONG since = 0;                // when the main motors got their current value
    ULONGLONG sent = 0;                 // when the last command went out
    bool sentAny = false;               // ... if one has gone out at all
    bool handover = false;              // the other command has just stopped a vibration: the next one waits a moment
};

// The vibration every controller's pad gets once that of other controllers is shared with it. It sends nothing
// and reads nothing, so it can be tried out without a game.
struct SharedVibration {
    float left[8] = {}, right[8] = {};      // by controller, 0..1
    bool shared[8] = {};                    // somebody else's vibration made it stronger than its own
};
// left, right: what the game wants on each controller (0..1). off: the game's vibration is off for that
// controller - it has none to give, and takes none. side: 1 = home, 2 = away, 0 = it does not play, or that is not
// known: nothing is shared with it or from it. mates: the controllers of its own side share with a controller;
// rivals: those of the other side do. A motor gets the strongest of what is meant for it.
SharedVibration ShareVibration(const float left[8], const float right[8], const bool off[8], const int side[8], bool mates, bool rivals);

class RumbleBridge {
public:
    enum Mode {
        Off,        // no vibration; the thread still looks after what PS5 pads show
        Game,       // the two motors, as the game drives them
        Strong,     // ... and the trigger motors follow the left motor; a PS5 pad shakes the harder way
    };
    // What PS5 pads show while they sit on a controller - of the running game, or without a game of this
    // program's own table (the numbers are those of Config: Lightbar, Leds).
    struct Look {
        int lightbar = 0;
        uint32_t lightColour = 0;           // 0xRRGGBB, for the bar in one colour of the user's choosing
        int leds = 0, ledBrightness = 1;
        bool radio = false;                 // PS5 pads on Bluetooth too: they are read here and written into the game
    };
    // What the options say about it.
    static Look LookOf(const Config& cfg);

    // A connected pad as the window lists it, with the controller it sits on in this program's own table (1..8;
    // 0 = none).
    struct Pad {
        std::wstring path;
        int seat = 0;
    };

    ~RumbleBridge() { Stop(); }
    // Runs on a thread of its own until Stop. While no game runs, or the game is in XInput mode, it forwards no
    // vibration; what it does then is said at SetPads.
    void Start(Mode mode, int triggerPercent);
    // The connected pads and where they sit. While no game is read this is what says on which controller a PS5
    // pad sits, for its lights; and the PS5 pads on Bluetooth among them are taken on (forward.h) wherever they
    // sit, so that they shake, shine and tell their battery without a game. While a game is read, the game says
    // who sits where. Never called: nothing is done without a game.
    void SetPads(const std::vector<Pad>& pads);
    // Changes what a running bridge does.
    void Set(Mode mode, int triggerPercent);
    // Whether, during a match, a pad also gets the vibration of the other controllers of its own team (mates)
    // and of the other team (rivals).
    void SetShare(bool mates, bool rivals);
    void SetLook(const Look& look);
    // The pads that are not to vibrate, by PadKey (devices.h).
    void SetQuiet(const std::vector<std::wstring>& keys);
    // Shakes one pad shortly, this many times: a sign to its player, or to find out which pad is which. True
    // when the thread holds the pad and does it: the pad sits on a controller (see SetPads for what that means
    // without a game), or it is a PS5 pad on Bluetooth that was taken on. False when it does not: then nobody
    // else talks to the pad, and the caller can do it itself.
    bool Pulse(const std::wstring& hidPath, int pulses);
    void Stop();
    bool Running() const { return thread_ != nullptr; }

    struct Status {
        bool watching = false;      // a game in DirectInput mode is being read
        bool gameOff = false;       // ... and its own "controller vibration" option is off
        int bound = 0;              // controllers that have a pad in the game
        int pads = 0;               // of those: pads that are given vibration
        int triggerPads = 0;        // of those: pads whose trigger motors are driven as well
        int lit = 0;                // PS5 pads whose lights are looked after
        int radios = 0;             // of those: pads on Bluetooth, read here and written into the game
        unsigned long long commands = 0;    // vibration commands sent so far (starts and stops)
    };
    Status GetStatus();

private:
    static DWORD WINAPI Entry(void* self);
    void Run();

    HANDLE thread_ = nullptr;
    HANDLE stop_ = nullptr;
    HANDLE wake_ = nullptr;         // set when something was asked for: the thread looks at once
    SRWLOCK lock_ = SRWLOCK_INIT;
    Status status_;
    volatile LONG mode_ = Game;
    volatile LONG triggerPercent_ = 20;
    volatile LONG share_ = 0;       // 1: with the own team, 2: with the other team
    // Behind the lock; `changes_` goes up with every change, so that the thread only looks when there is one.
    volatile LONG changes_ = 0;
    Look look_;
    std::vector<std::wstring> quiet_;
    std::vector<Pad> pads_;
    struct Sign {
        std::wstring path;
        int pulses;
    };
    std::vector<Sign> signs_;               // asked for with Pulse, not yet taken up by the thread
    std::vector<std::wstring> held_;        // the pads the thread can shake right now, by device path
};

// Whether a device path is that of a PS5 pad (DualSense, DualSense Edge), and of one on Bluetooth - told from the
// path alone, before anything is opened: a PS5 pad on Bluetooth is not to be touched by anybody but what looks
// after it (ds5.h, forward.h).
bool Ps5Path(const std::wstring& path, bool& bluetooth);
// The pad on a controller (1..8) when no game says who sits where: the PS5 pad this program's table has there,
// "" when it has none there or another kind of pad. Only a PS5 pad has something to show without a game; any
// other pad is left to whoever wants to shake it.
std::wstring Ps5PadOnSeat(const std::vector<RumbleBridge::Pad>& pads, int seat);
