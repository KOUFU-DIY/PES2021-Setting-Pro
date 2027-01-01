// Co-op mode: three things the game decides in its own code, changed there while this program runs
// (PES2021.exe 1.1.0.0).
//   - The computer partners of a side with exactly one human: two as the game has it, or one, or none.
//   - The cursor after a pass: co-op moves it to the receiver only once he is near the ball; it can go at once,
//     as in an ordinary match.
//   - The side selection's limit of three players a side, which an ordinary match does not have.
// Each is two single bytes of code - a number, or the jump after a compare - and a byte is changed only after
// the bytes around it, and around the other byte of the same thing, were found as they are known. Whatever is
// changed is put back when the setting goes back to the game's own, and when this program ends; a place whose
// setting is the game's own and that this program did not change is never touched, so that what something else
// changed there stays.
// This is the only part of the program that writes code. Everything else writes data.
// Where the places are, how they were found and tried, is in doc/settings-protocol.md, section 7.17.
#pragma once
#include "common.h"
#include <vector>

namespace coop {

// What is wanted. The game's own is 2, false, false.
struct Wanted {
    int partners = 2;           // the computer partners a side with exactly one human gets: 2, 1 or 0
    bool friendly = false;      // the cursor goes to the receiver of a pass at once
    bool noLimit = false;       // a side may have more than three players
    bool Own() const { return partners == 2 && !friendly && !noLimit; }
};

// How the game's code is reached. The program gives the running game; the checks a made-up one.
struct Io {
    uint64_t base = 0;          // where the game's image is loaded
    virtual ~Io() {}
    virtual bool Read(uint64_t at, void* buf, size_t size) = 0;
    virtual bool WriteCode(uint64_t at, uint8_t value) = 0;    // one byte, in a page of code
};

// What a look at the game's code came to.
struct Report {
    int written = 0;            // bytes that were changed now
    int undone = 0;             // places that are not as they are wanted, and could not be made so
    int ours = 0;               // places that hold what this program put there, or found there as it is wanted
    int foreign = 0;            // places something else changed, where the game's own is wanted: left alone
    std::vector<std::wstring> lines;    // what was done and what was in the way, for the log
};

class Patcher {
public:
    // Makes the game's code say what is wanted. `game`: the game's process id - with another one everything
    // starts afresh.
    Report Sync(Io& io, const Wanted& wanted, unsigned long game);
    // Puts back what this object changed.
    Report Restore(Io& io);
    // The game is gone, and what was changed with it.
    void Forget();

    static const int kPlaces = 6;

private:
    unsigned long game_ = 0;
    bool ours_[kPlaces] = {};       // the place holds what is wanted, not the game's own: it is to be put back
    bool told_[kPlaces] = {};       // what is in the way at a place has been said
};

// What the six places hold right now, a line each, for a report. Only reads.
std::vector<std::wstring> Describe(Io& io);

// The running game's code, through a process handle with the rights to write it.
struct GameCode : Io {
    void* process = nullptr;
    GameCode(void* processHandle, uint64_t imageBase)
    {
        process = processHandle;
        base = imageBase;
    }
    bool Read(uint64_t at, void* buf, size_t size) override;
    bool WriteCode(uint64_t at, uint8_t value) override;
};

} // namespace coop
