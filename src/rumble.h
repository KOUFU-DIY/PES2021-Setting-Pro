// Vibration for pads in DirectInput mode.
// The game works out the same two motor strengths for every controller in both input modes, but only an XInput
// pad gets them; see doc/settings-protocol.md, section 7.6. The bridge reads those values from the running game
// (it never writes there) and sends them to the pad sitting on the controller - through the interface of the
// pad's driver, the one xinput*.dll itself uses, so XInput's limit of four pads does not apply.
// The "strong" mode adds the trigger motors of Xbox One type pads: their driver takes, on the same handle, the
// command of the pad's own protocol that sets all four motors.
#pragma once
#include "common.h"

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

class RumbleBridge {
public:
    enum Mode {
        Game,       // the two motors, as the game drives them
        Strong,     // ... and the trigger motors follow the left motor
    };

    ~RumbleBridge() { Stop(); }
    // Runs on a thread of its own until Stop. Does nothing while no game runs or the game is in XInput mode.
    void Start(Mode mode, int triggerPercent);
    // Changes what a running bridge does.
    void Set(Mode mode, int triggerPercent);
    void Stop();
    bool Running() const { return thread_ != nullptr; }

    struct Status {
        bool watching = false;      // a game in DirectInput mode is being read
        bool gameOff = false;       // ... and its own "controller vibration" option is off
        int bound = 0;              // controllers that have a pad in the game
        int pads = 0;               // of those: pads that can be given vibration
        int triggerPads = 0;        // of those: pads whose trigger motors are driven as well
        unsigned long long commands = 0;    // vibration commands sent so far (starts and stops)
    };
    Status GetStatus();

private:
    static DWORD WINAPI Entry(void* self);
    void Run();

    HANDLE thread_ = nullptr;
    HANDLE stop_ = nullptr;
    SRWLOCK lock_ = SRWLOCK_INIT;
    Status status_;
    volatile LONG mode_ = Game;
    volatile LONG triggerPercent_ = 20;
};
