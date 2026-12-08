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
class Seats {
public:
    void Load();
    void Save() const;
    // Records the pads that sit in `s` now. With keepVacant, a controller that is empty in `s` keeps the record
    // of the pad it had, so that this pad can return to it; without, the record is dropped.
    void Remember(const SettingsData& s, const std::vector<PadDevice>& attached, bool keepVacant);
    // Makes the GUIDs in `s` follow the remembered pads. Returns true when `s` was changed.
    bool Reconcile(SettingsData& s, const std::vector<PadDevice>& attached) const;
    // The controller the pad with this device path sat on, 0 when it is not on record.
    int PreferredSlot(const std::wstring& path) const;
    // The controller of the pad that was on this pad's port and is not connected any more (by its path): where a
    // pad belongs that was plugged in again and came back as a new device. 0 when there is none.
    int ReturnSlot(const PadDevice& pad, const std::vector<PadDevice>& attached) const;
    // True when controller n is remembered for a pad that is not connected (by its path): a new pad leaves it
    // alone as long as another controller is free.
    bool Awaited(int n, const std::vector<PadDevice>& attached) const;

private:
    struct Seat {
        GUID guid = {};         // the GUID the settings had for this controller when the pad was recorded
        std::wstring path;      // the pad's device path, empty when unknown
        std::wstring port;      // what it was plugged into (PadDevice::port), empty when unknown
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
    };
    Op op = Update;
    int from = 1;                   // first controller to use (2 leaves controller 1 empty for the keyboard player)
    std::vector<GUID> order;
    const Seats* seats = nullptr;   // Add: lets a returning pad take the controller it had
};

struct AssignResult {
    bool ok = false;
    int placed = 0;             // connected pads that now have a controller
    int kept = 0;               // controllers still held for pads that are not connected
    int leftOut = 0;            // connected pads that did not fit
    std::wstring message;
};

// Computes the new settings from the current ones. `out` is only meaningful when the result is ok.
AssignResult BuildAssignment(const SettingsData& cur, const std::vector<PadDevice>& attached, const Roster& roster,
                             const Config& cfg, const AssignRequest& rq, SettingsData& out);
