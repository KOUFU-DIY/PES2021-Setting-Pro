#include "assign.h"
#include "log.h"
#include "mapping.h"
#include <algorithm>

namespace {

const PadDevice* FindAttached(const std::vector<PadDevice>& attached, const GUID& g)
{
    for (const PadDevice& d : attached)
        if (GuidEq(d.instance, g)) return &d;
    return nullptr;
}

bool Contains(const std::vector<GUID>& list, const GUID& g)
{
    for (const GUID& x : list)
        if (GuidEq(x, g)) return true;
    return false;
}

bool SamePath(const std::wstring& a, const std::wstring& b)
{
    return !a.empty() && _wcsicmp(a.c_str(), b.c_str()) == 0;
}

// The mapping a pad should get: what it has now; else what it had on the controller that is on record for this
// very pad (seat: that controller, 0 when there is none); else what was last kept under its GUID; else the
// official default for its name. Returns where the mapping came from, for the log.
const wchar_t* ChooseRules(const GUID& g, const std::wstring& productName, const SettingsData& cur, const Roster& roster, const Seats* seats,
                           int seat, HidRule out[24])
{
    for (int n = 1; n <= 8; n++) {
        if (GuidEq(cur.hid[n].guid, g) && !RulesBlank(cur.hid[n].rule)) {
            memcpy(out, cur.hid[n].rule, sizeof cur.hid[n].rule);
            return L"设置文件里已有";
        }
    }
    if (seats && seat && seats->RulesOf(seat, out)) return L"这只手柄上次入座时的";
    const KnownPad* k = roster.Find(g);
    if (k && k->hasRules) {
        memcpy(out, k->rules, sizeof k->rules);
        return L"以前记住的";
    }
    DefaultPadRules(productName, out);
    return L"按名称的官方默认";
}

// The connected pads that may be seated, the one that was plugged in first in front.
std::vector<const PadDevice*> ByArrival(const std::vector<PadDevice>& attached)
{
    std::vector<const PadDevice*> pads;
    for (const PadDevice& d : attached)
        if (!d.ignored) pads.push_back(&d);
    // Pads without a known arrival time keep their enumeration order, behind the others.
    std::stable_sort(pads.begin(), pads.end(), [](const PadDevice* a, const PadDevice* b) {
        return (a->arrival ? a->arrival : UINT64_MAX) < (b->arrival ? b->arrival : UINT64_MAX);
    });
    return pads;
}

std::wstring SeatsPath() { return AppDataDir() + L"\\seats.ini"; }

} // namespace

// ---------------------------------------------------------------- Seats

void Seats::Load()
{
    std::wstring file = SeatsPath();
    for (int n = 1; n <= 8; n++) {
        wchar_t buf[600];
        std::wstring key = Fmt(L"%d", n);
        seat_[n] = Seat();
        GetPrivateProfileStringW(L"Guid", key.c_str(), L"", buf, _countof(buf), file.c_str());
        GuidParse(buf, seat_[n].guid);
        GetPrivateProfileStringW(L"Path", key.c_str(), L"", buf, _countof(buf), file.c_str());
        seat_[n].path = buf;
        GetPrivateProfileStringW(L"Port", key.c_str(), L"", buf, _countof(buf), file.c_str());
        seat_[n].port = buf;
        GetPrivateProfileStringW(L"Rules", key.c_str(), L"", buf, _countof(buf), file.c_str());
        seat_[n].hasRules = RulesFromHex(buf, seat_[n].rules) && !RulesBlank(seat_[n].rules);
    }
}

void Seats::Save() const
{
    std::wstring file = SeatsPath();
    for (int n = 1; n <= 8; n++) {
        std::wstring key = Fmt(L"%d", n);
        WritePrivateProfileStringW(L"Guid", key.c_str(), GuidIsNull(seat_[n].guid) ? nullptr : GuidStr(seat_[n].guid).c_str(), file.c_str());
        WritePrivateProfileStringW(L"Path", key.c_str(), seat_[n].path.empty() ? nullptr : seat_[n].path.c_str(), file.c_str());
        WritePrivateProfileStringW(L"Port", key.c_str(), seat_[n].port.empty() ? nullptr : seat_[n].port.c_str(), file.c_str());
        WritePrivateProfileStringW(L"Rules", key.c_str(), seat_[n].hasRules ? RulesToHex(seat_[n].rules).c_str() : nullptr, file.c_str());
    }
}

void Seats::Remember(const SettingsData& s, const std::vector<PadDevice>& attached, bool keepVacant)
{
    for (int n = 1; n <= 8; n++) {
        const GUID& g = s.hid[n].guid;
        if (GuidIsNull(g)) {
            // An empty controller: the pad it had may come back to it, unless the seats were laid out anew.
            seat_[n].guid = GUID();
            if (!keepVacant) {
                seat_[n].path.clear();
                seat_[n].port.clear();
                seat_[n].hasRules = false;
            }
            continue;
        }
        if (const PadDevice* d = FindAttached(attached, g)) {
            if (!d->path.empty()) {
                seat_[n].path = d->path;
                seat_[n].port = d->port;
                // The buttons it has here go on record with it: they are what it gets when it comes back.
                memcpy(seat_[n].rules, s.hid[n].rule, sizeof seat_[n].rules);
                seat_[n].hasRules = !RulesBlank(seat_[n].rules);
            } else if (!GuidEq(seat_[n].guid, g)) {
                seat_[n].path.clear();
                seat_[n].port.clear();
                seat_[n].hasRules = false;
            }
            // (A pad without a path was just being unplugged when the list was made. If it is the pad on record,
            // the record stays: it is what brings the pad back to this controller.)
            seat_[n].guid = g;
        } else if (!GuidEq(seat_[n].guid, g)) {
            // Another pad than the one recorded, and it is not connected: nothing to follow.
            seat_[n].guid = g;
            seat_[n].path.clear();
            seat_[n].port.clear();
            seat_[n].hasRules = false;
        }
    }
}

bool Seats::RulesOf(int n, HidRule out[24]) const
{
    if (n < 1 || n > 8 || !seat_[n].hasRules) return false;
    memcpy(out, seat_[n].rules, sizeof seat_[n].rules);
    return true;
}

int Seats::PreferredSlot(const std::wstring& path) const
{
    for (int n = 1; n <= 8; n++)
        if (SamePath(seat_[n].path, path)) return n;
    return 0;
}

bool Seats::Awaited(int n, const std::vector<PadDevice>& attached) const
{
    if (n < 1 || n > 8 || seat_[n].path.empty()) return false;
    for (const PadDevice& d : attached)
        if (SamePath(d.path, seat_[n].path)) return false;
    return true;
}

int Seats::ReturnSlot(const PadDevice& pad, const std::vector<PadDevice>& attached) const
{
    if (pad.port.empty()) return 0;
    for (int n = 1; n <= 8; n++) {
        if (!SamePath(seat_[n].port, pad.port)) continue;
        // The pad on record must be gone: two pads cannot be on one port, so this one took its place there.
        bool present = false;
        for (const PadDevice& d : attached)
            if (SamePath(d.path, seat_[n].path)) present = true;
        if (!present) return n;
    }
    return 0;
}

bool Seats::Reconcile(SettingsData& s, const std::vector<PadDevice>& attached, const std::vector<std::wstring>* waiting) const
{
    bool changed = false;
    bool anchored[9] = {};      // the controller's recorded pad is connected (found by its path)
    std::wstring detail;
    for (int n = 1; n <= 8; n++) {
        const Seat& seat = seat_[n];
        // Only follow when the settings still hold what was recorded (they may have been edited elsewhere).
        if (seat.path.empty() || GuidIsNull(s.hid[n].guid) || !GuidEq(seat.guid, s.hid[n].guid)) continue;
        for (const PadDevice& d : attached) {
            if (!SamePath(d.path, seat.path)) continue;
            anchored[n] = true;
            if (!GuidEq(d.instance, s.hid[n].guid)) {
                detail += Fmt(L"控制器%d: %s -> %s（%s）\r\n", n, GuidStr(s.hid[n].guid).c_str(), GuidStr(d.instance).c_str(), d.path.c_str());
                s.hid[n].guid = d.instance;
                changed = true;
            }
        }
    }
    // A pad that has a controller of its own which was not found above. That is the controller where the pad
    // itself is on record, emptied meanwhile because its GUID went to another pad; or the controller of a
    // recorded pad that is gone from the port this pad sits on - that pad, plugged in again and a new device to
    // Windows. The pad goes back there whatever GUID it got this time, and a controller where its present GUID
    // stands was waiting for another pad, not for this one.
    for (const PadDevice& d : attached) {
        if (d.ignored) continue;
        int n = PreferredSlot(d.path);
        if (!n && !d.port.empty()) n = ReturnSlot(d, attached);
        if (!n || anchored[n]) continue;
        if (!GuidIsNull(s.hid[n].guid) && !GuidEq(seat_[n].guid, s.hid[n].guid)) continue;     // edited elsewhere
        for (int m = 1; m <= 8; m++) {
            if (m == n || anchored[m] || !GuidEq(s.hid[m].guid, d.instance)) continue;
            detail += Fmt(L"控制器%d: 编号 %s 现在在另一只手柄上（它回到控制器%d），已清空\r\n", m, GuidStr(d.instance).c_str(), n);
            s.hid[m].guid = GUID();
            DefaultPadRules(L"", s.hid[m].rule);
            changed = true;
        }
        if (GuidIsNull(s.hid[n].guid)) continue;    // an empty controller: the pad is seated there with a mapping, see BuildAssignment
        if (!GuidEq(s.hid[n].guid, d.instance)) {
            detail += Fmt(L"控制器%d: 同一个端口回来的手柄 %s -> %s（%s）\r\n", n, GuidStr(s.hid[n].guid).c_str(), GuidStr(d.instance).c_str(), d.path.c_str());
            s.hid[n].guid = d.instance;
            changed = true;
        }
        anchored[n] = true;
    }
    // A controller whose own pad is not there must not keep a GUID that now belongs to a seated pad: that pad
    // would otherwise appear on two controllers.
    // A pad that carries the GUID and has no seat of its own takes the controller over instead: that is a pad
    // coming back as a new device instance (it gets the GUID it had before), and a running game puts it on this
    // controller by itself the moment it is plugged in.
    for (int n = 1; n <= 8; n++) {
        if (anchored[n] || GuidIsNull(s.hid[n].guid)) continue;
        std::wstring why;
        for (int m = 1; m <= 8; m++)
            if (m != n && anchored[m] && GuidEq(s.hid[m].guid, s.hid[n].guid)) why = Fmt(L"现在属于控制器%d 的手柄", m);
        if (why.empty()) continue;
        detail += Fmt(L"控制器%d: 原来的手柄不在了，它的编号 %s %s，已清空\r\n", n, GuidStr(s.hid[n].guid).c_str(), why.c_str());
        s.hid[n].guid = GUID();
        DefaultPadRules(L"", s.hid[n].rule);
        changed = true;
    }
    // A controller whose own pad is not there, while a pad that waits for a seat carries its GUID: without this,
    // the waiting pad would count as sitting there. The controller is emptied; its record stays, so its own pad
    // finds it again.
    for (int n = 1; waiting && n <= 8; n++) {
        if (anchored[n] || GuidIsNull(s.hid[n].guid)) continue;
        for (const PadDevice& d : attached) {
            if (!GuidEq(d.instance, s.hid[n].guid)) continue;
            bool waits = false;
            for (const std::wstring& path : *waiting) waits = waits || SamePath(path, d.path);
            if (!waits) continue;
            detail += Fmt(L"控制器%d: 原来的手柄不在了，它的编号 %s 现在在一只等着入座的手柄上，已清空\r\n", n, GuidStr(s.hid[n].guid).c_str());
            s.hid[n].guid = GUID();
            DefaultPadRules(L"", s.hid[n].rule);
            changed = true;
            break;
        }
    }
    if (changed) LogText(L"同型号手柄的 GUID 变了，或者有手柄回到了原来的端口，座位跟随设备调整:", detail);
    return changed;
}

// ---------------------------------------------------------------- labels

PadLabel DescribePad(const GUID& instance, const std::vector<PadDevice>& attached, const Roster& roster, const Config& cfg)
{
    PadLabel label;
    if (const PadDevice* d = FindAttached(attached, instance)) {
        int same = 0, ordinal = 0;
        for (const PadDevice& o : attached) {
            if (o.name == d->name) {
                same++;
                if (&o == d) ordinal = same;
            }
        }
        label.name = same > 1 ? Fmt(L"%s #%d", d->name.c_str(), ordinal) : d->name;
        label.vid = d->vid;
        label.pid = d->pid;
        label.attached = true;
        label.active = d->active;
        label.ignored = d->ignored;
        label.known = true;
        return label;
    }
    if (const KnownPad* k = roster.Find(instance)) {
        label.name = k->name;
        label.vid = k->vid;
        label.pid = k->pid;
        label.known = true;
    } else if (RegistryFindPad(instance, label.vid, label.pid, label.name)) {
        label.known = true;
    }
    if (label.name.empty()) label.name = label.known ? L"(未命名设备)" : L"(未知设备)";
    label.ignored = label.known && cfg.Ignored(label.vid, label.pid);
    return label;
}

// ---------------------------------------------------------------- assignment

void RulesFor(const PadDevice& pad, const SettingsData& cur, const Roster& roster, const Seats* seats, HidRule out[24])
{
    ChooseRules(pad.instance, pad.name, cur, roster, seats, seats ? seats->PreferredSlot(pad.path) : 0, out);
}

AssignResult BuildAssignment(const SettingsData& cur, const std::vector<PadDevice>& attached, const Roster& roster,
                             const Config& cfg, const AssignRequest& rq, SettingsData& out)
{
    AssignResult r;
    out = cur;
    const int from = std::min(std::max(rq.from, 1), 8);
    const int capacity = 8 - from + 1;
    GUID slot[9] = {};
    bool returned[9] = {};      // Add: the controller went to a pad that came back to its port as a new device

    auto seated = [&](const GUID& g) {
        for (int n = 1; n <= 8; n++)
            if (GuidEq(slot[n], g)) return true;
        return false;
    };
    auto firstEmpty = [&]() {
        for (int n = from; n <= 8; n++)
            if (GuidIsNull(slot[n])) return n;
        return 0;
    };

    if (rq.op == AssignRequest::Update || rq.op == AssignRequest::Ordered) {
        std::vector<GUID> list;
        if (rq.op == AssignRequest::Update) {
            for (const PadDevice* d : ByArrival(attached)) list.push_back(d->instance);
        } else {
            for (const GUID& g : rq.order)
                if (FindAttached(attached, g) && !Contains(list, g)) list.push_back(g);
        }
        if (rq.op == AssignRequest::Update && (int)list.size() > capacity) {
            // More pads than controllers: the players have to say which ones are in use.
            r.leftOut = (int)list.size() - capacity;
            r.message = Fmt(L"已连接 %d 个手柄，但只有 %d 个位置，请每位玩家按一下自己的手柄来入座。", (int)list.size(), capacity);
            Log(L"分配: 更新所有手柄放不下，%s", r.message.c_str());
            return r;
        }
        if ((int)list.size() > capacity) list.resize(capacity);
        for (size_t i = 0; i < list.size(); i++) slot[from + (int)i] = list[i];
    } else if (rq.op == AssignRequest::Add || rq.op == AssignRequest::Settle || rq.op == AssignRequest::Grab || rq.op == AssignRequest::Yield) {
        // Everybody stays, connected or not; only the new pads look for a controller.
        for (int n = 1; n <= 8; n++) slot[n] = cur.hid[n].guid;
        if (rq.op == AssignRequest::Settle) {
            // The first controller is put right. A pad that moves takes its buttons along: they are found by its GUID.
            auto present = [&](int n) { return !GuidIsNull(slot[n]) && FindAttached(attached, slot[n]); };
            const GUID asked = !rq.order.empty() && FindAttached(attached, rq.order[0]) ? rq.order[0] : GUID();
            if (from == 1 && !present(1) && !GuidIsNull(asked)) {
                // Nobody sits on controller 1: the pad that asked does from now on. What was held there for a pad
                // that is not connected goes to where the pad came from, or to a free controller.
                int was = 0, spare = 0;      // where the pad sits now; the lowest empty controller
                for (int n = 8; n >= 2; n--) {
                    if (GuidEq(slot[n], asked)) was = n;
                    if (GuidIsNull(slot[n])) spare = n;
                }
                const GUID held = slot[1];
                if (was) slot[was] = held;
                else if (spare) slot[spare] = held;
                slot[1] = asked;
                r.moved = 1;
                r.movedPad = asked;
            } else if (from == 2 && present(1)) {
                // Controller 1 is left to the keyboard: its pad goes to the lowest free controller, or else takes
                // the lowest one that is held for a pad which is not connected.
                int to = 0;
                for (int n = 2; n <= 8 && !to; n++)
                    if (GuidIsNull(slot[n])) to = n;
                for (int n = 2; n <= 8 && !to; n++)
                    if (!present(n)) to = n;
                if (to) {
                    r.moved = to;
                    r.movedPad = slot[1];
                    slot[to] = slot[1];
                    slot[1] = GUID();
                }
            }
        }
        if (rq.op == AssignRequest::Grab && !rq.order.empty() && FindAttached(attached, rq.order[0]) && !GuidEq(slot[1], rq.order[0])) {
            // The pad that asked takes controller 1. What was there changes places with it; when the pad came from
            // nowhere, a pad that sat there looks for a controller like any pad without one (below), and a
            // controller that was only held for a pad which is not connected goes to a free one or is given up.
            const GUID asked = rq.order[0], holder = slot[1];
            int was = 0, spare = 0;
            for (int n = 8; n >= 2; n--) {
                if (GuidEq(slot[n], asked)) was = n;
                if (GuidIsNull(slot[n])) spare = n;
            }
            slot[1] = asked;
            if (was) slot[was] = holder;
            else if (spare && !GuidIsNull(holder) && !FindAttached(attached, holder)) slot[spare] = holder;
            if (FindAttached(attached, holder)) r.displaced = holder;
            r.moved = 1;
            r.movedPad = asked;
        }
        if (rq.op == AssignRequest::Yield && !rq.order.empty() && FindAttached(attached, rq.order[0])) {
            // The pad that asked leaves controller 1 to the connected pad on the lowest controller behind it and
            // takes that one's; without such a pad, to a connected pad that has no controller yet. A controller 1
            // that nobody sits on is filled the same way - what was held there for a pad that is not connected
            // goes to where its new pad came from.
            const GUID asked = rq.order[0];
            auto present = [&](int n) { return !GuidIsNull(slot[n]) && FindAttached(attached, slot[n]); };
            int heir = 0, spare = 0, was = 0;       // the controller of the pad that takes over; the lowest empty one; where the pad that asked sits
            for (int n = 8; n >= 2; n--) {
                if (present(n) && !GuidEq(slot[n], asked)) heir = n;
                if (GuidIsNull(slot[n])) spare = n;
                if (GuidEq(slot[n], asked)) was = n;
            }
            const PadDevice* loose = nullptr;       // a connected pad without a controller
            for (const PadDevice* d : ByArrival(attached))
                if (!loose && !d->ignored && !seated(d->instance) && !GuidEq(d->instance, asked) && !Contains(rq.waiting, d->instance)) loose = d;
            if (GuidEq(slot[1], asked)) {
                if (heir) {
                    r.displaced = slot[heir];
                    slot[1] = slot[heir];
                    slot[heir] = asked;
                    r.moved = heir;
                    r.movedPad = asked;
                } else if (loose && spare) {
                    r.displaced = loose->instance;
                    slot[1] = loose->instance;
                    slot[spare] = asked;
                    r.moved = spare;
                    r.movedPad = asked;
                }
            } else if (!present(1)) {
                const GUID held = slot[1];
                if (heir) {
                    r.displaced = slot[heir];
                    slot[1] = slot[heir];
                    slot[heir] = held;
                } else if (loose) {
                    r.displaced = loose->instance;
                    slot[1] = loose->instance;
                    if (spare) slot[spare] = held;
                } else {
                    // Nobody but the pad that asked: it is the one that sits there.
                    if (was) slot[was] = held;
                    else if (spare) slot[spare] = held;
                    slot[1] = asked;
                    r.moved = 1;
                    r.movedPad = asked;
                }
            }
        }
        const std::vector<const PadDevice*> pads = ByArrival(attached);
        // First the pads that have a controller to return to, so that no other new pad takes it.
        // Pads that wait for their player to press something are left where they are: nowhere.
        auto waits = [&](const PadDevice* d) { return Contains(rq.waiting, d->instance); };
        for (const PadDevice* d : pads) {
            if (seated(d->instance) || !rq.seats || waits(d)) continue;
            // 1. the controller this very pad had before, if it is still free
            const int had = rq.seats->PreferredSlot(d->path);
            if (had >= from && GuidIsNull(slot[had])) {
                slot[had] = d->instance;
                continue;
            }
            // 2. the controller of the pad that was on this port before and is gone: that is this pad, plugged in
            //    again and a new device to Windows. The controller is empty by now or still held for the old device.
            const int back = rq.seats->ReturnSlot(*d, attached);
            if (back >= from && !FindAttached(attached, slot[back])) {
                slot[back] = d->instance;
                returned[back] = true;
            }
        }
        for (const PadDevice* d : pads) {
            if (seated(d->instance) || waits(d)) continue;
            // 3. the lowest free controller - one that no absent pad is remembered for, as long as there is one
            int n = 0;
            for (int k = from; k <= 8 && !n; k++)
                if (GuidIsNull(slot[k]) && !(rq.seats && rq.seats->Awaited(k, attached))) n = k;
            if (!n) n = firstEmpty();
            // 4. the lowest controller held for a pad that is not connected
            for (int k = from; k <= 8 && !n; k++)
                if (!FindAttached(attached, slot[k])) n = k;
            if (!n) {
                r.leftOut++;
                continue;
            }
            slot[n] = d->instance;
        }
    }

    std::wstring detail;
    for (int n = 1; n <= 8; n++) {
        HidBlock& b = out.hid[n];
        if (GuidIsNull(slot[n])) {
            b.guid = GUID();
            DefaultPadRules(L"", b.rule);
            continue;
        }
        const PadDevice* d = FindAttached(attached, slot[n]);
        if (d) r.placed++;
        else r.kept++;
        std::wstring product = d ? d->name : DescribePad(slot[n], attached, roster, cfg).name;
        HidRule rules[24];
        const wchar_t* source;
        if (returned[n] && !GuidIsNull(cur.hid[n].guid) && !RulesBlank(cur.hid[n].rule)) {
            // The controller was held for this pad under the GUID it had: its mapping is still there.
            memcpy(rules, cur.hid[n].rule, sizeof rules);
            source = L"这个位置原来的";
        } else {
            // The controller on record for this very pad: where it sat last (found by its device path), or the
            // one it just returned to by its port.
            int seat = d && rq.seats ? rq.seats->PreferredSlot(d->path) : 0;
            if (!seat && returned[n]) seat = n;
            source = ChooseRules(slot[n], product, cur, roster, rq.seats, seat, rules);
            // A pad that is not in the settings now brings the buttons it had when it was taken off its controller.
            bool inFile = false;
            for (int k = 1; k <= 8; k++) inFile = inFile || (GuidEq(cur.hid[k].guid, slot[n]) && !RulesBlank(cur.hid[k].rule));
            for (const AssignRequest::Carried& c : rq.carried) {
                if (inFile || !d || !SamePath(c.path, d->path) || RulesBlank(c.rules)) continue;
                memcpy(rules, c.rules, sizeof rules);
                source = L"离座时带着的";
            }
        }
        b.guid = slot[n];
        memcpy(b.rule, rules, sizeof rules);
        detail += Fmt(L"控制器%d <- %s %s [%s%s] 映射=%s %s\r\n", n, GuidStr(slot[n]).c_str(), product.c_str(), d ? L"已连接" : L"未连接",
            returned[n] ? L"，同一个端口回来的手柄" : L"", source, RulesToHex(rules).c_str());
    }
    static const wchar_t* kOpName[] = { L"更新所有手柄", L"新手柄补位", L"按键入座", L"清空", L"原位重置", L"抢占 1 号", L"让出 1 号" };
    LogText(Fmt(L"分配: 操作=%s 起始位=%d 已连接手柄=%d 个", kOpName[rq.op], from, (int)attached.size()), detail.empty() ? L"(8 个位置全空)" : detail);

    r.ok = true;
    if (rq.op == AssignRequest::Clear) {
        r.message = L"已清空控制器 1~8。";
        return r;
    }
    out.flags &= ~(uint32_t)F_XINPUT;   // the GUIDs only count in DirectInput mode
    if (r.placed == 0 && r.kept == 0) {
        r.message = L"没有发现已连接的手柄。";
    } else {
        r.message = Fmt(L"已安排 %d 个手柄", r.placed);
        if (from > 1) r.message += L"（1 号控制器留空）";
        if (r.kept) r.message += Fmt(L"，保留 %d 个已断开手柄的位置", r.kept);
        r.message += L"。";
    }
    if (r.leftOut) r.message += Fmt(L"位置已满，另有 %d 个手柄没有位置。", r.leftOut);
    if (cur.flags & F_XINPUT) r.message += L"已从 XInput 切换为 DirectInput 模式，游戏要重启一次才生效。";
    return r;
}
