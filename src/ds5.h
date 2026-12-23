// Sony's PS5 pad (DualSense, DualSense Edge) through its own HID reports: what DirectInput - and with it the
// game - knows nothing about. Vibration, the light bar, the five player lights, the light of the mute key, the
// resistance of the two triggers; and what the pad tells about itself (battery, what is plugged in).
//
// On a cable the pad stays the DirectInput device it was: these reports do not change what it reports to the
// game (tried). Over Bluetooth the first report sent to it - and already a feature report asked of it - makes it
// report in a format DirectInput cannot read, until it is switched off and on again (tried 2026-12-15, and so
// says SDL's documentation) - so over Bluetooth nothing is sent or asked unless the caller says so (see Open).
// The Bluetooth form of the report is as the Linux driver has it: the pad shook when it was sent one (tried);
// its light bar did not change until it had been sent that driver's set-up report first (LightbarSetup; tried
// 2026-12-18). What makes a pad on Bluetooth usable in the game while it is sent reports is in forward.h.
//
// One object per pad: every report repeats the vibration that is running, because a report without it ends
// the vibration (tried). A second object setting a light would stop what the first one started. And one thread
// per object: nothing in it is locked.
//
// Reports go out without waiting: each call hands its report to Windows and returns (0.05 ms; a report takes
// 2..4 ms to reach the pad, and reports sent one right after the other arrive one by one, 4 ms apart, in the
// order they were sent - tried). Up to four can be on their way; a fifth waits for the oldest.
//
// Layout of the reports: Linux, drivers/hid/hid-playstation.c; SDL, SDL_hidapi_ps5.c. Trigger effects:
// "DualSense trigger effect factory" by Nielk1. What is marked "tried" was tried on a DualSense (054C:0CE6,
// firmware of July 2025, update version 0x0630) on a cable, 2026-12-14.
#pragma once
#include "common.h"

namespace ds5 {

enum Model { NotThis, DualSense, DualSenseEdge };
Model ModelOf(uint16_t vid, uint16_t pid);

// The eleven bytes that set one trigger's resistance.
struct TriggerEffect {
    uint8_t b[11] = { 0x05 };    // off
};
TriggerEffect TriggerOff();
// Resistance from a point of the travel on: from 0 (top) to 9, strength 1..8.
TriggerEffect TriggerFeedback(int from, int strength);
// A click like a gun's trigger: resistance between two points (from 2..7, to above it up to 8), strength 1..8.
TriggerEffect TriggerWeapon(int from, int to, int strength);
// The trigger shakes from a point of the travel on: from 0..9, amplitude 1..8, frequency in Hz (1..255).
TriggerEffect TriggerVibration(int from, int amplitude, int frequency);

// The five lights below the touch pad, left to right, as Sony's consoles show the player number (1..5; 0 = none).
uint8_t PlayerLights(int player);

struct State {
    uint8_t leftX = 128, leftY = 128, rightX = 128, rightY = 128, l2 = 0, r2 = 0;
    // The bits of the report, see ds5.cpp. As made: nothing pressed - which for the cross keys, the low four
    // bits of the first byte, is 8 and not 0 (0 is "up").
    uint8_t buttons[4] = { 8 };
    int16_t gyro[3] = {}, accel[3] = {};
    int battery = -1;               // percent, -1 when the pad did not say
    enum Power { OnBattery, Charging, Full, Fault } power = OnBattery;
    bool headphones = false, micMuted = false;
    uint8_t triggerState[2] = {};   // right, left: low four bits where the resistance stands, bit 4 "it is pushing"
    uint8_t triggerEffect[2] = {};  // right, left: 0 none, 1 feedback, 2 weapon, 3 vibration
};

class Pad {
public:
    ~Pad() { Close(); }
    Pad() = default;
    Pad(const Pad&) = delete;
    Pad& operator=(const Pad&) = delete;

    // hidPath: the pad's HID path, the one DirectInput gives (DIPROP_GUIDANDPATH). False when that is no PS5 pad
    // or cannot be opened. overBluetoothToo: a pad on Bluetooth may be sent reports, which ends DirectInput
    // seeing its input (see above); without it such a pad is opened, but every Set... returns false.
    bool Open(const std::wstring& hidPath, bool overBluetoothToo = false);
    void Close();
    bool IsOpen() const { return out_ != INVALID_HANDLE_VALUE; }
    Model Kind() const { return model_; }
    bool Bluetooth() const { return bluetooth_; }
    bool CanSend() const { return IsOpen() && (!bluetooth_ || overBluetooth_); }
    uint16_t Firmware() const { return firmware_; }     // the "update version", 0 when it was not asked
    // The pad was asked for its firmware when it was opened, and answered. (Over Bluetooth the question is what
    // makes the pad report the full way: one that did not answer has not changed.)
    bool Answered() const { return answered_; }

    // The two motors as an Xbox pad has them: left the heavy slow one, right the light fast one, 0..255.
    // The pad stops by itself 5 s after the last report it got (tried), so a vibration that is to last longer
    // has to be sent again before that.
    bool Vibrate(uint8_t left, uint8_t right);
    // How the pad turns the two values into shaking (tried; the numbers are in the notes that go with this file):
    //   false  the way current firmware does it for games written for the PS4 pad. Like heavy motors: at full
    //          value 0.2..0.3 s to full strength and 0.5 s to come to rest; the right motor is the weaker one.
    //   true   the way firmware before 2.21 did it, which current firmware still takes. 1.5 to 2.7 times as
    //          hard, 0.1..0.15 s to full strength, dies down in half the time; but small and large values, and
    //          the two motors, differ far less.
    // Takes effect with the next Vibrate.
    bool crisp = false;
    bool Lightbar(uint8_t r, uint8_t g, uint8_t b);
    // lights: PlayerLights() or any five bits; brightness 0 bright, 1 medium, 2 dim.
    bool PlayerLeds(uint8_t lights, int brightness = 0);
    // 0 off, 1 on, 2 breathing.
    bool MuteLed(int mode);
    bool Triggers(const TriggerEffect& right, const TriggerEffect& left);
    // Everything back as the pad had it: motors and trigger resistance off, the lights returned to the pad.
    bool Release();
    // Over Bluetooth the pad shows a light of its own on the bar and takes no colour (tried 2026-12-15) until it
    // has been sent this: the set-up report that puts the pad's own light out, as the Linux driver sends it
    // (tried 2026-12-18: a colour sent 0.3 s after it showed). Once after the pad was switched on, and again
    // after Release. On a cable it is not needed.
    bool LightbarSetup();
    // Waits until every report sent so far has reached the pad (at most a moment: one that hangs is given up).
    // Close does this by itself.
    void Flush();

    // What the pad reports right now. False when no report came within the time.
    bool Read(State& st, DWORD timeoutMs = 100);

    // The number of the report the last Read got: 0x31 the full report of Bluetooth; 0x01 the cable's report or,
    // over Bluetooth, the short one that DirectInput reads; 0 when nothing was read.
    uint8_t lastReport = 0;

    DWORD lastError = 0;    // of the last call that returned false, or of a report that did not reach the pad
    unsigned failedWrites = 0;      // reports that Windows took but could not hand to the pad (it was unplugged...)
    // Firmware that knows the older vibration command only (set by Open): a DualSense whose update version is
    // below 2.21 (so Linux; SDL draws the line at 2.24 - not tried, the pad here has 6.30). Never an Edge.
    bool oldFirmware = false;

private:
    bool Send(uint8_t common[47]);

    // A report on its way to the pad.
    struct Write {
        OVERLAPPED ov = {};
        std::vector<uint8_t> report;
        bool busy = false;
        unsigned long long order = 0;
    };
    static const int kWrites = 4;
    Write* FreeWrite();
    void Finish(Write& w, DWORD waitMs);

    HANDLE out_ = INVALID_HANDLE_VALUE;     // overlapped handle: reports to the pad
    HANDLE in_ = INVALID_HANDLE_VALUE;      // overlapped handle of its own: reports from the pad
    HANDLE event_ = nullptr;
    Write writes_[kWrites];
    unsigned long long sent_ = 0;
    Model model_ = NotThis;
    bool bluetooth_ = false, overBluetooth_ = false;
    uint16_t firmware_ = 0;
    bool answered_ = false;
    uint16_t inLen_ = 0, outLen_ = 0;
    uint8_t sequence_ = 0;
    uint8_t left_ = 0, right_ = 0;          // the vibration that is running
};

} // namespace ds5
