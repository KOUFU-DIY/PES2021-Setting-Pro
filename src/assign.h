// Deciding which pad goes onto which controller.
#pragma once
#include "devices.h"

// What is known about the pad behind an instance GUID.
struct PadLabel {
    std::wstring name;      // display name, numbered when several attached pads share a product name
    uint16_t vid = 0, pid = 0;
    bool attached = false;
    bool active = false;
    bool ignored = false;
    bool known = false;     // found among attached pads, in the roster or in the registry
};
PadLabel DescribePad(const GUID& instance, const std::vector<PadDevice>& attached, const Roster& roster, const Config& cfg);

// Which physical pad sits on which controller.
// settings.dat only stores DirectInput instance GUIDs, and DirectInput numbers pads of one model by position:
// when one of several identical pads leaves, the others move up and take over its GUID. The device path of a pad
// does not change, so the seats are remembered by path and the GUIDs in the settings are corrected to follow.
// The button table a pad had on its controller is remembered with the seat, for the same reason: what is kept
// under a GUID (Roster) belongs to whichever pad of the model carries that GUID next.
class Seats {
public:
    void Load();
    void Save() const;
    // Records the pads that sit in `s` now. With keepVacant, a controller that is empty in `s` keeps the record
    // of the pad it had, so that this pad can return to it; without, the record is dropped.
    void Remember(const SettingsData& s, const std::vector<PadDevice>& attached, bool keepVacant);
    // Makes the GUIDs in `s` follow the remembered pads. Returns true when `s` was changed.
    // waiting: device paths of connected pads that are deliberately without a controller (they wait for their
    // player to press something). Such a pad is never taken for the pad of a controller, whatever GUID it carries.
    bool Reconcile(SettingsData& s, const std::vector<PadDevice>& attached, const std::vector<std::wstring>* waiting = nullptr) const;
    // The controller the pad with this device path sat on, 0 when it is not on record.
    int PreferredSlot(const std::wstring& path) const;
    // The controller of the pad that was on this pad's port and is not connected any more (by its path): where a
    // pad belongs that was plugged in again and came back as a new device. 0 when there is none.
    int ReturnSlot(const PadDevice& pad, const std::vector<PadDevice>& attached) const;
    // True when controller n is remembered for a pad that is not connected (by its path): a new pad leaves it
    // alone as long as another controller is free.
    bool Awaited(int n, const std::vector<PadDevice>& attached) const;
    // The button table the pad on record for controller n had when it sat there. False when none is on record.
    bool RulesOf(int n, HidRule out[24]) const;

private:
    struct Seat {
        GUID guid = {};         // the GUID the settings had for this controller when the pad was recorded
        std::wstring path;      // the pad's device path, empty when unknown
        std::wstring port;      // what it was plugged into (PadDevice::port), empty when unknown
        bool hasRules = false;  // the button table it had there is known
        HidRule rules[24] = {};
    };
    Seat seat_[9];
};

struct AssignRequest {
    enum Op {
        Update,     // "update all pads": the pads connected now, in the order they were plugged in, from the first
                    // controller on. Pads that are not connected lose their controller.
        Add,        // a pad was plugged in: everybody keeps their controller, new pads take free ones
        Ordered,    // exactly the pads in `order` (chosen by pressing a button)
        Clear,      // empty all eight controllers
        Settle,     // asked for on a pad (order[0]) while there is a controller for everybody: all keep their
                    // controller and pads without one take free ones, as with Add - but the first controller is put
                    // right. With `from` 1 somebody has to sit there: when no connected pad does, the pad that asked
                    // moves onto it. With `from` 2 it is the keyboard's: a connected pad that sits there moves to a
                    // free controller.
        Grab,       // asked for on a pad (order[0]): it takes controller 1, whoever sits there and whatever `from`
                    // says. What was on controller 1 goes to where the pad came from; when the pad had no controller,
                    // to a free one, and failing that it is left without (it counts in leftOut). Everybody else
                    // stays, and pads without a controller take free ones, as with Add.
        Yield,      // asked for on a pad (order[0]) that does not want controller 1, which is not to be empty
                    // either: when the pad sits there, it changes places with the connected pad on the lowest
                    // controller behind it; when nobody sits there, that pad moves up (the pad that asked only if
                    // there is no other). Everybody else stays, and pads without a controller take free ones.
    };
    Op op = Update;
    int from = 1;                   // first controller to use (2 leaves controller 1 empty for the keyboard player)
    std::vector<GUID> order;
    const Seats* seats = nullptr;   // Add: lets a returning pad take the controller it had
    // Add: connected pads that are not to be seated now. They wait until their player presses something (see
    // "press to take a seat" in gui.cpp).
    std::vector<GUID> waiting;
    // Button tables that pads bring along, by device path: what a pad had before it was taken off its controller.
    // Looked at before what the seats and the roster remember.
    struct Carried {
        std::wstring path;
        HidRule rules[24];
    };
    std::vector<Carried> carried;
};

struct AssignResult {
    bool ok = false;
    int placed = 0;             // connected pads that now have a controller
    int kept = 0;               // controllers still held for pads that are not connected
    int leftOut = 0;            // connected pads that did not fit
    int moved = 0;              // Settle, Grab, Yield: the controller a pad was moved to for the sake of the first one; 0 = nobody was
    GUID movedPad = {};         // ... and which pad (Yield: always the pad that asked)
    GUID displaced = {};        // Grab: the pad that sat on controller 1 before, all zero when there was none.
                                // Yield: the other pad that sits on controller 1 from now on, all zero when none moved there
    std::wstring message;
};

// The button table a pad has, or would get if it were seated now: what the settings hold for it; else what it
// had on the controller that is on record for it; else what was last kept under its GUID; else the official
// default for its name.
void RulesFor(const PadDevice& pad, const SettingsData& cur, const Roster& roster, const Seats* seats, HidRule out[24]);

// Computes the new settings from the current ones. `out` is only meaningful when the result is ok.
AssignResult BuildAssignment(const SettingsData& cur, const std::vector<PadDevice>& attached, const Roster& roster,
                             const Config& cfg, const AssignRequest& rq, SettingsData& out);
