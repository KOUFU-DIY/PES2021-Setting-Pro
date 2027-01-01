#include "coop.h"
#include <cstring>

namespace coop {

namespace {

enum What { Partners, Cursor, Limit };

// A byte of the game's code: where it is, what the game has there, what it is changed to, and the bytes in front
// of it and after it by which the place is known (each of these stretches occurs once in the game's code).
struct Place {
    What what;
    uint32_t rva;
    uint8_t own, other;
    const char* before;
    const char* after;
    const wchar_t* name;
};

const Place kTable[Patcher::kPlaces] = {
    // The cursors of a match are set up in exe+0x1FB9040. In co-op a side with exactly one human gets two computer
    // partners: "mov esi, 2" for the home side, "mov edi, 2" for the away side. The number is changed.
    { Partners, 0x1FB938C, 0x02, 0x00, "413BF07405418BF4EB0EBE", "000000EB074584F6410F44F185FF74", L"主队的计算机搭档数" },
    { Partners, 0x1FB93A8, 0x02, 0x00, "413BF87405418BFCEB0EBF", "000000EB074584F6410F44F985F675", L"客队的计算机搭档数" },
    // Which cursor takes the player a ball is played to (in exe+0x43FD10): co-op wants that player to be near
    // first - "cmp byte ptr [MatchInfo+0x1777], 0 / je". The "je" becomes "jno", always taken after a compare with
    // 0, so that it goes as in an ordinary match. The same for a term co-op adds when the candidates for a change
    // of cursor are scored (exe+0x4392C2).
    { Cursor, 0x4400A3, 0x84, 0x81, "80B877170000000F", "C30000008BD7E861896000410F28", L"传球后的光标" },
    { Cursor, 0x4392CA, 0x84, 0x81, "80B877170000000F", "8A000000498B4608448BC7F30F2C", L"换光标时的打分" },
    // The side selection (menu::SideSelect) carries a flag for co-op (+0xD4). With it set, the gate for moving an
    // icon to a side (exe+0xABF820) counts that side's icons and refuses the fourth: the "jne" that leads to the
    // counting becomes "jo", never taken after a compare with 0. (Not the number 3 itself: the loop's count is
    // worked out from it - lea esi,[rdi+5] - and the loop would run past the eight windows.) And "the side is
    // full" (exe+0xABFAA0) presses its limit of 8 to 3 with lea ebp,[rsi-5]: the displacement becomes 0.
    { Limit, 0xABF82F, 0x75, 0x70, "80B9D4000000008BEA", "08B0014883C4205DC3", L"选边时的人数闸门" },
    { Limit, 0xABFAF0, 0xFB, 0x00, "3881D40000000F857E00000083FD0376798D6E", "48895C2440488D9990000000", L"一方已满的上限" },
};

size_t Bytes(const char* hex, uint8_t* out)
{
    size_t n = 0;
    for (; hex[2 * n] && hex[2 * n + 1]; n++) {
        const auto digit = [](char c) { return (uint8_t)(c <= '9' ? c - '0' : c - 'A' + 10); };
        out[n] = (uint8_t)(digit(hex[2 * n]) << 4 | digit(hex[2 * n + 1]));
    }
    return n;
}

uint8_t ValueFor(const Place& p, const Wanted& w)
{
    switch (p.what) {
    case Partners: return (uint8_t)(w.partners < 0 ? 0 : w.partners > 2 ? 2 : w.partners);
    case Cursor: return w.friendly ? p.other : p.own;
    default: return w.noLimit ? p.other : p.own;
    }
}

enum Seen { Fine, Unreadable, Strange };

// What the place holds now. Strange: the bytes around it are not the known ones, or it holds a value this
// program knows nothing of.
Seen Look(Io& io, const Place& p, uint8_t& now)
{
    uint8_t before[32], after[32], have[65];
    const size_t nb = Bytes(p.before, before), na = Bytes(p.after, after);
    if (!io.Read(io.base + p.rva - nb, have, nb + 1 + na)) return Unreadable;
    if (memcmp(have, before, nb) != 0 || memcmp(have + nb + 1, after, na) != 0) return Strange;
    now = have[nb];
    return (p.what == Partners ? now <= 2 : now == p.own || now == p.other) ? Fine : Strange;
}

bool Put(Io& io, const Place& p, uint8_t value)
{
    uint8_t now = 0;
    return io.WriteCode(io.base + p.rva, value) && Look(io, p, now) == Fine && now == value;
}

std::wstring Where(const Place& p)
{
    return Fmt(L"%s（exe+0x%X）", p.name, p.rva);
}

} // namespace

Report Patcher::Sync(Io& io, const Wanted& wanted, unsigned long game)
{
    if (game != game_) {
        Forget();
        game_ = game;
    }
    Report r;
    uint8_t now[kPlaces] = {};
    Seen seen[kPlaces] = {};
    bool whole[3] = { true, true, true };       // every place of the thing is as it is known
    for (int i = 0; i < kPlaces; i++) {
        seen[i] = Look(io, kTable[i], now[i]);
        if (seen[i] != Fine) whole[kTable[i].what] = false;
    }
    for (int i = 0; i < kPlaces; i++) {
        const Place& p = kTable[i];
        const uint8_t want = ValueFor(p, wanted);
        // What is in the way is said once, and again only after it was out of the way.
        const wchar_t* trouble = nullptr;
        if (seen[i] != Fine) {
            // What is there cannot be told. Nothing is done - which is a failure when something was to be done.
            if (want != p.own || ours_[i]) r.undone++;
            trouble = seen[i] == Strange ? L"周围的代码不是预期的样子，不改" : L"读不到，不改";
        } else {
            if (now[i] == want) {
                // as it is wanted: by this program earlier, by something else, or by the game itself
            } else if (want == p.own && !ours_[i]) {
                // Something else changed it and the game's own is wanted: this program leaves the game alone.
            } else if (want != p.own && !whole[p.what]) {
                // The other place of the same thing is not as it is known: half a change is not made.
                r.undone++;
                trouble = L"同一项的另一处不对，这一处也不改";
            } else if (Put(io, p, want)) {
                r.written++;
                r.lines.push_back(Fmt(L"写入：%s %02X -> %02X%s", Where(p).c_str(), now[i], want, want == p.own ? L"，游戏原来的值" : L""));
                now[i] = want;
            } else {
                r.undone++;
                trouble = L"没有写进去";
                // (what is there now is looked at again the next time)
            }
            // This program's to put back: what it wrote, and what it found as it is wanted. It stays so while
            // the place holds something else than the game's own.
            ours_[i] = now[i] != p.own && ((want != p.own && now[i] == want) || ours_[i]);
            if (ours_[i]) r.ours++;
            else if (now[i] != p.own) r.foreign++;
        }
        if (trouble && !told_[i]) r.lines.push_back(Where(p) + L"：" + trouble);
        told_[i] = trouble != nullptr;
    }
    return r;
}

Report Patcher::Restore(Io& io)
{
    Report r;
    for (int i = 0; i < kPlaces; i++) {
        if (!ours_[i]) continue;
        const Place& p = kTable[i];
        uint8_t now = 0;
        const Seen seen = Look(io, p, now);
        if (seen != Fine) {
            r.undone++;
            r.lines.push_back(Where(p) + (seen == Strange ? L"：周围的代码不是预期的样子，没有改回去" : L"：读不到，没有改回去"));
            continue;
        }
        if (now != p.own) {
            if (!Put(io, p, p.own)) {
                r.undone++;
                r.ours++;
                r.lines.push_back(Where(p) + L"：没有改回去");
                continue;
            }
            r.written++;
            r.lines.push_back(Fmt(L"写入：%s %02X -> %02X，游戏原来的值", Where(p).c_str(), now, p.own));
        }
        ours_[i] = false;
    }
    return r;
}

std::vector<std::wstring> Describe(Io& io)
{
    std::vector<std::wstring> lines;
    for (const Place& p : kTable) {
        uint8_t now = 0;
        const Seen seen = Look(io, p, now);
        // (A value nobody knows is strange too; whether the bytes around the place are right is what matters here.)
        if (seen == Unreadable) lines.push_back(Where(p) + L"：读不到");
        else if (seen == Strange) lines.push_back(Where(p) + L"：周围的代码或这个字节不是预期的样子");
        else lines.push_back(Where(p) + Fmt(L"：%02X，%s", now, now == p.own ? L"游戏原来的值" : L"改过"));
    }
    return lines;
}

void Patcher::Forget()
{
    game_ = 0;
    for (int i = 0; i < kPlaces; i++) ours_[i] = told_[i] = false;
}

bool GameCode::Read(uint64_t at, void* buf, size_t size)
{
    SIZE_T got = 0;
    return process && ReadProcessMemory((HANDLE)process, (LPCVOID)at, buf, size, &got) && got == size;
}

// One byte: the page is made writable for the moment of the write and given its own protection back.
bool GameCode::WriteCode(uint64_t at, uint8_t value)
{
    if (!process) return false;
    DWORD old = 0, back = 0;
    if (!VirtualProtectEx((HANDLE)process, (LPVOID)at, 1, PAGE_EXECUTE_READWRITE, &old)) return false;
    SIZE_T done = 0;
    const bool wrote = WriteProcessMemory((HANDLE)process, (LPVOID)at, &value, 1, &done) && done == 1;
    VirtualProtectEx((HANDLE)process, (LPVOID)at, 1, old, &back);
    FlushInstructionCache((HANDLE)process, (LPCVOID)(at - 8), 16);
    return wrote;
}

} // namespace coop
