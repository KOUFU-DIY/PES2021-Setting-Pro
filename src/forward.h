// A PS5 pad on Bluetooth that is sent vibration and lights after all.
//
// Over Bluetooth the pad answers the first report sent to it - even a feature report asked of it - by changing to
// its full input report, which DirectInput does not read: the game loses the pad until it is switched off and on
// (ds5.h). The way round it: from then on this program reads the pad itself and writes what its controls are
// doing into the place inside the game's process where DirectInput keeps the pad's state. DirectInput no longer
// touches that state (it throws the reports it cannot read away), and the game's own GetDeviceState hands out
// what was written - the game cannot tell (doc/settings-protocol.md, section 7.13; tried with the real pad and
// the running game on 2026-12-18 and -19).
//
// On unless the user switches it off ("[Pads] Bluetooth=0"; "蓝牙完整功能" in the advanced settings window). A pad is taken -
// opened, which is what makes it change - once its link has been up for half a second and one of two things
// holds. Either no game runs: the pad then shakes, shines and tells its battery without a game, and its input is
// written as soon as a game holds it (since 2026-12-24; before that a pad was only taken in a running game, and
// users took the dark pad for a fault). Or the game that runs has the pad, DirectInput's objects in that game are
// found where they are known to be and laid out the way they are known, and the game's memory can be written.
// While a game runs for which that does not hold, a pad is left as it is: read by the game itself, silent and
// dark. And a pad that was taken before such a game started is given back to it: its link is dropped, which
// switches the pad off, and switched on again it reports the short way (MayTake, GameRefuses).
//
// Every write is checked first: the game still holds the pad's record, the record the same DirectInput device,
// that device the same state - or nothing is written and the way is looked for anew. Half a second without a
// report from the pad, and its controls are written as let go.
//
// A pad that is switched off and on again is taken again. Windows sometimes sets its device up anew just then:
// the handles to the old one are given up, and of the two devices the game may hold for the pad from then on the
// one its controller reads is written (LiveGame::MarkSpares).
//
// When it ends - the switch goes off, the program closes - the controls are written as let go, and the computer
// is told to drop the Bluetooth link, which switches the pad off: switched on again (the PS key) it reports the
// short way, and the game reads it by itself as before.
#pragma once
#include "common.h"
#include "ds5.h"

struct DIJOYSTATE2;

namespace forward {

// What is known of a pad that is looked after here.
struct Info {
    enum State {
        Idle,           // nothing was sent to the pad: the game reads it by itself
        Forwarding,     // the pad is read here, and what it does is written into the game
        NoGame,         // the pad is read here; there is no game to write to right now (nothing wrong with that)
        Asleep,         // the pad is switched off, or out of reach
        NotHeld,        // the game does not have the pad (yet)
        Unknown,        // DirectInput is not laid out the way this program knows it: nothing is sent to the pad
        NoAccess,       // the game's memory cannot be written
        Failed,         // the pad cannot be opened
    };
    State state = Idle;
    std::wstring why;           // Unknown, Failed: what was found
    bool sending = false;       // the pad takes vibration and lights right now
    bool gameOnly = false;      // it is not taken while no game runs: it has no address by which it could be given
                                // back, or it had to be given back to a game once (see GameRefuses)
    int battery = -1;           // percent; -1 while the pad has not said
    bool charging = false, full = false;
    uint16_t firmware = 0;      // its "update version", 0 while not known
};
// Whether a pad may be opened, which makes it report the full way. found: its place in the running game is known
// and can be written. away: without that, what is in the way (NoGame: no game runs, or one that is still
// starting). alone: the pad may be taken while no game runs.
bool MayTake(bool found, Info::State away, bool alone);
// A game runs that cannot be given the pad's input - its memory cannot be written, DirectInput is not laid out
// as known, or it is another build: it has to read the pad itself, so the pad is not taken, and one that was
// taken before that game started is given back to it.
bool GameRefuses(Info::State away);

// False for a pad nobody looks after. Any thread.
bool Lookup(const std::wstring& hidPath, Info& out);
// One line for the user about a pad in this state; "" for Idle.
std::wstring StateText(const Info& info);
// What would be found for a pad right now, in a line for the diagnostics. Only reads: the computer's own records
// of the pad and the game's memory - the pad itself is neither opened nor asked anything.
std::wstring Check(const std::wstring& hidPath);

// What the pad's controls are doing, for a pad that DirectInput cannot be asked about: it is in the full format
// by this program's doing, so that DirectInput - this program's own as well - still holds what the pad last
// reported the short way. False for every other pad: then DirectInput knows. Any thread.
bool Controls(const std::wstring& hidPath, DIJOYSTATE2& st);

// One pad. Made, used and ended by one thread (the one that forwards the vibration); the pad itself is read and
// sent to on a thread of this object's own, so everything below returns at once.
class Radio {
public:
    explicit Radio(const std::wstring& hidPath);
    ~Radio() { Stop(false); }
    Radio(const Radio&) = delete;
    Radio& operator=(const Radio&) = delete;

    const std::wstring& Path() const { return path_; }
    // Ends it: the pad's controls are let go in the game, its motors stopped, its lights its own again.
    // switchOff: and the Bluetooth link is dropped, so that the pad comes back as the game reads it (see above) -
    // only when it is in the full format by this object's doing.
    void Stop(bool switchOff);
    // The pad takes reports right now.
    bool Sending() const { return sending_ != 0; }
    // What the pad is to do and show. Taken up by its thread at once - and again whenever the pad comes back
    // after having been off.
    void Vibrate(uint8_t left, uint8_t right, bool crisp);
    void Leds(uint8_t lights, int brightness);
    void Lightbar(uint32_t rgb);
    // Motors off, the lights the pad's own again - until something above is asked for again.
    void LetGo();
    // Percent, as the pad last said; -1 when it has not.
    int Battery() const { return (int)battery_; }

private:
    // What the pad is to do and show.
    struct Wants {
        uint8_t left = 0, right = 0;
        bool crisp = false;
        bool leds = false;              // the five lights are set from here
        uint8_t lights = 0;
        int brightness = 0;
        bool bar = false;               // ... and so is the light bar
        uint32_t colour = 0;
        unsigned letGo = 0;             // goes up with every LetGo
    };
    static DWORD WINAPI Entry(void* self);
    void Run();

    std::wstring path_;
    HANDLE thread_ = nullptr, stop_ = nullptr;
    SRWLOCK lock_ = SRWLOCK_INIT;
    Wants wants_;                       // behind the lock; `changes_` goes up with every change
    volatile LONG changes_ = 0;
    volatile LONG sending_ = 0;
    volatile LONG battery_ = -1;
    volatile LONG switchOff_ = 0;
};

} // namespace forward
