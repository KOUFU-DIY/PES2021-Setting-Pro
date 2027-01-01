// "Unlocked pads": what the game lets one controller do alone, every connected pad can do (PES2021.exe 1.1.0.0).
//   - A menu that belongs to one controller - before a match that is controller 1, in a paused match whoever
//     paused - takes the input of every pad: the game's input manager can put the pads of several controllers
//     together into one "merged" pad, and the controller that has the menu is made to listen to that one.
//     The title screen ("press any button") is such a menu too, only that the game keeps no merged pad yet.
//   - Where each side chooses its team, and where it sets up its game plan - before a match, and from the pause
//     menu of one - the side's window belongs to its first controller, and so does every page, list and box the
//     game plan opens. That one is made to take its input from the pad of whoever on its side presses
//     something: the pads of a side take turns.
//   - In the side selection every controller has a window of its own, but only one of them may confirm it or
//     leave it: that is switched on in the windows of the others as well.
//   - In a running match the game does not even read the pads that are on no side. Their pause button works all
//     the same: the press is seen here and the game's own flag for "a pause is asked for" is set; the game then
//     pauses by itself, in the name of controller 1.
//   - A team takes its attack/defence level and its instruction switches from the first of its side's controllers
//     only. What the others of the side press for them is seen here as well, and carried out in the team's data
//     the way the game does it for that one.
// All of it is written into the running game and taken back again: when the screen changes, when the match goes
// on, when the option is switched off and when the program ends. What is where, and how it was found and tried,
// is in doc/settings-protocol.md, section 7.15.
#pragma once
#include "common.h"

namespace unlock {

// How the logic reaches the game. The program gives it the running game; the checks a made-up one.
struct Io {
    uint64_t base = 0;                  // where the game's image is loaded
    virtual ~Io() {}
    virtual bool Read(uint64_t at, void* buf, size_t size) = 0;
    virtual bool Write(uint64_t at, const void* buf, size_t size) = 0;
    // Holds the game still, and lets it go on. Nothing in between may wait for the game.
    virtual bool Freeze() = 0;
    virtual void Thaw() = 0;
    enum Wait {
        Short,      // inside something that is being done: a few milliseconds
        Watching,   // nothing is switched on, but a match runs and its pads are watched
        Idle,       // nothing is switched on and nothing can come of a moment's delay
        Long,       // something did not work: half a second before it is tried again
    };
    virtual void Nap(Wait wait = Short) = 0;
    virtual bool Gone() = 0;            // the game has ended
    virtual double Now() = 0;           // seconds
    virtual void Say(const std::wstring& text) = 0;
    virtual bool Stop() = 0;            // everything is to be put back now
    // The controllers whose pad is really there, as bits. (The game goes on holding a pad on Bluetooth that
    // was switched off, with the buttons as they last were: such a pad is left out of the merged one.)
    virtual uint32_t Present() { return 0xFF; }
};

// Something is not what it is expected to be: nothing is written.
struct Odd {
    std::wstring why;
};
// Not at this moment (the game is in the middle of something): try again.
struct Later {
    std::wstring why;
};
// The game could not be written to, or not be held still.
struct Failed {
    std::wstring why;
};

// What was switched on in a window of the side selection.
struct Right {
    int controller = 0;
    uint64_t window = 0, context = 0;
    int action = 0;
};

// The pieces: each can be called by itself, which is what the checks do.
// Makes the controller that has the menu listen to every pad. who, mask: that controller, and the controllers
// whose pads it listens to. rest: the mask the game had by itself, which is what SwitchOff is to leave behind.
void SwitchOn(Io& io, int& who, uint32_t& mask, uint32_t* rest = nullptr);
// Puts that back. Fine to call in any state. rest: the game's own mask as SwitchOn found it; -1 when that is not
// known (then it is told from the screen: 0 on the title screen, 1 everywhere else).
void SwitchOff(Io& io, int rest = -1);
// Lets every controller with a pad do in the side selection what the one in charge may, and takes that back.
std::vector<Right> OpenRights(Io& io);
void CloseRights(Io& io, const std::vector<Right>& changed);
// The whole of it, until Stop says so or the minutes are over; puts everything back before it returns, also
// when it throws. follow: on again whenever a menu belongs to one controller alone (what the program does).
void Run(Io& io, double minutes, bool follow);

} // namespace unlock

#ifndef UNLOCK_TEST
// The thread that does it for the running game. Like the vibration's (rumble.h) it looks for the game by itself
// and does nothing while none runs, or one in XInput mode.
class PadUnlock {
public:
    ~PadUnlock() { Stop(); }
    // Starts the thread, or tells a running one whether the option is on.
    void Start(bool on);
    // The controllers whose pad is connected, as bits (Io::Present).
    void SetPresent(uint32_t controllers);
    // Before the main window makes the game take all its pads in anew, or hands a menu to another controller:
    // everything is put back, and nothing is done until Release. Returns once that is so, or after a second.
    void Hold();
    void Release();
    // Puts everything back and ends the thread.
    void Stop();

private:
    static DWORD WINAPI Entry(void* self);
    void Run();
    bool Wanted() const;

    HANDLE thread_ = nullptr;
    HANDLE stop_ = nullptr;
    HANDLE wake_ = nullptr;         // set when something was asked for: the thread looks at once
    HANDLE quiet_ = nullptr;        // set while the thread has nothing switched on in the game and does nothing
    volatile LONG on_ = 1;
    volatile LONG holds_ = 0;
    volatile LONG present_ = 0xFF;
};
#endif
