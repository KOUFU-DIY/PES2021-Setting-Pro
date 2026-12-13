#include "sysdata.h"
#include "gamesave.h"
#include "live.h"
#include "log.h"
#include "settings.h"

namespace sysdata {

bool LooksRight(const uint8_t* options)
{
    const auto at = [&](size_t offset) { return options[offset - kOptions]; };
    if (at(kRadar) > 2 || at(kRadarColour) >= kRadarColours || at(kRadarColour + 1) >= kRadarColours) return false;
    for (size_t offset : { kNameBox, kGauge, kCursor, kStamina, kClock, kGuide })
        if (at(offset) > 1) return false;
    for (int i = 0; i < kVolumes; i++)
        if (at(kVolume + i) > kVolumeMax) return false;
    return at(kSpeed) < kSpeeds;
}

// By the number that stands in a set. The names are the texts of the game (its function at RVA 0xEA0820 gives
// the text for a number), the fixed values what its sliders show for these cameras (RVA 0x4D5CF0, 0x4D5D60,
// 0x4D5F40), which sliders there are from RVA 0x4D6030, 0x4D60D0, 0x4D6170.
const CameraKind kCameraKinds[kCameraTypes] = {
    { L"中距离", 3, -1, 4, { 9, 7, 0 } },
    { L"长", 3, -1, 4, { 5, 7, 0 } },
    { L"宽", 3, -1, 4, { 1, 7, 0 } },
    { L"场边", 3, -1, 4, { 2, 2, 0 } },
    { L"自定义", 3, 0, 4, {} },
    { L"动态广角镜", 2, -1, 6, { 2, 2, 0 } },
    { L"动态广角镜自定义", 2, 1, 6, {} },
    { L"实时广播", 0, -1, -1, {} },
    { L"扇形视图", 0, -1, -1, {} },
    { L"垂直", 0, -1, -1, {} },
    { L"球员", 0, -1, -1, {} },
    { L"俯瞰", 0, -1, -1, {} },
    { L"球场", 3, -1, 13, { 2, 3, 6 } },
    { L"球场(自定义)", 3, 2, 13, {} },
};
// The game's table at RVA 0x25B2B18.
const int kCameraOrder[kCameraTypes] = { 12, 13, 7, 5, 6, 0, 1, 2, 3, 11, 8, 9, 10, 4 };
// The game's function at RVA 0xEA07A0.
const wchar_t* const kCameraPlaces[kCameraSets] = {
    L"脱机模式(普通)", L"脱机模式(团队协作)", L"在线模式(普通)", L"在线模式(和访客玩家游戏时)", L"一球成名(比赛时)", L"团队协作大厅(固定球员)", L"观战",
};

int CameraValue(const uint8_t* set, int slider)
{
    if (set[kCamType] >= kCameraTypes) return -1;
    const CameraKind& kind = kCameraKinds[set[kCamType]];
    if (slider < 0 || slider >= kind.sliders) return -1;
    return kind.own >= 0 ? set[kCamOwn + 3 * kind.own + slider] : kind.fixed[slider];
}

bool CameraSetValue(uint8_t* set, int slider, int value)
{
    if (set[kCamType] >= kCameraTypes || value < 0 || value > kCameraMax) return false;
    const CameraKind& kind = kCameraKinds[set[kCamType]];
    if (slider < 0 || slider >= kind.sliders) return false;
    const int own = kCameraKinds[kind.made].own;
    if (kind.own < 0) {
        // A camera with fixed values becomes the one that is made from it, which takes over what the sliders
        // showed (RVA 0x4D6FF0: "stadium" -> "stadium (custom)", "dynamic wide" -> its custom one, the rest ->
        // "custom").
        for (int i = 0; i < kind.sliders; i++) set[kCamOwn + 3 * own + i] = kind.fixed[i];
        set[kCamType] = (uint8_t)kind.made;
        set[kCamMade + own] = 1;
    }
    set[kCamOwn + 3 * own + slider] = (uint8_t)value;
    return true;
}

bool CameraOffered(const uint8_t* set, int place, int type)
{
    if (type < 0 || type >= kCameraTypes) return false;
    // As the game fills its list (RVA 0x4D6B30).
    const CameraKind& kind = kCameraKinds[type];
    if (kind.own >= 0 && !set[kCamMade + kind.own]) return false;      // a camera that is made from another, and has not been yet
    if ((place == 1 || place == 3) && type == 7) return false;
    if ((place == 1 || place == 2 || place == 3 || place == 5) && type == 3) return false;
    // "Player" is only on the game's list while a single player takes part, which cannot be known here.
    return type != 10;
}

bool CameraLooksRight(const uint8_t* sets)
{
    for (int place = 0; place < kCameraSets; place++) {
        const uint8_t* set = sets + place * kCameraSize;
        if (set[kCamType] >= kCameraTypes || set[1] > 1) return false;
        for (int i = 0; i < 9; i++)
            if (set[kCamOwn + i] > kCameraMax) return false;
        for (int i = 0; i < 3; i++)
            if (set[kCamMade + i] > 1) return false;
    }
    return true;
}

// As the game's own function makes it (RVA 0x1FC31C0): the camera by the engine's number (RVA 0x1FC07F0), and
// zoom, height and angle as its three functions give them for a set (RVA 0x4D5CF0, 0x4D5D60, 0x4D5F40) - the
// fixed values, the camera's own, or, for a camera without any, the first three values the set holds.
void MatchCameraOf(const uint8_t* sets, int inUse, uint8_t out[kMatchCamera])
{
    static const uint8_t kEngine[kCameraTypes] = { 6, 7, 0, 2, 9, 10, 11, 5, 8, 3, 4, 1, 12, 13 };
    const int from[3] = { inUse, 6, 4 };
    for (int i = 0; i < 3; i++) {
        const uint8_t* set = sets + from[i] * kCameraSize;
        const CameraKind& kind = kCameraKinds[set[kCamType]];
        uint8_t* camera = out + i * kMatchCameraOne;
        camera[0] = kEngine[set[kCamType]];
        camera[1] = set[1] == 1 ? 1 : 0;
        for (int v = 0; v < 3; v++)
            camera[2 + v] = kind.own >= 0 ? set[kCamOwn + 3 * kind.own + v] : kind.sliders ? kind.fixed[v] : set[kCamOwn + v];
    }
}

// RVA 0xA74C60, by the engine's number of the camera.
uint8_t MatchCameraKind(const uint8_t* camera)
{
    static const uint8_t kKind[kCameraTypes] = { 1, 2, 1, 7, 8, 3, 1, 1, 4, 1, 5, 5, 6, 6 };
    return camera[0] < kCameraTypes ? kKind[camera[0]] : 1;
}

// RVA 0xA74140, 0xA74170, 0xA74190. In single precision, step by step as the game does it: what a match keeps
// is compared with these bit by bit.
void MatchCameraFractions(const uint8_t* camera, float out[3])
{
    const float ten = 10.0f, one = 1.0f;
    const float zoom = (float)camera[2] / ten;
    out[0] = one - zoom;
    out[1] = (float)camera[3] / ten;
    out[2] = (float)camera[4] / ten;
}

// The left stick, the standard buttons (and their table, attack then defence), the cursor semi-assisted (fixed
// where one footballer is played), its next footballer marked, no name on it, pass support 1, through balls and
// shots basic, the direction and the positioning guide shown and the target guide not, feints by themselves,
// sliding tackles semi-automatic, teammate controls assisted.
const uint8_t kPdDefaults[kPdSettingsSize] = {
    0, 0,
    1, 3, 2, 0, 4, 6, 5, 7, 8, 8,
    1, 3, 2, 0, 7, 5, 4, 6, 7, 7,
    1, 1, 3,
    0, 1, 1, 0, 0, 0, 1, 0, 0, 1, 0,
};

bool PersonalLooksRight(const uint8_t* set, int index)
{
    uint32_t number = 0;
    memcpy(&number, set + kPdIndex, sizeof number);
    // index < 0: a set from somewhere else (a file), which may carry any number.
    if ((index >= 0 ? number != (uint32_t)index : number >= (uint32_t)kPersonals) || !memchr(set, 0, kPdNameSize)) return false;
    // The table of buttons is left out: this program does not look into it.
    static const struct { size_t at; uint8_t most; } kRanges[] = {
        { kPdMove, 1 }, { kPdCommands, 2 }, { kPdCursor, 3 }, { kPdCursor + 1, 3 }, { kPdCursor + 2, 3 }, { kPdNextPlayer, 1 },
        { kPdCursorName, 4 }, { kPdPass, 3 }, { kPdThrough, 1 }, { kPdShot, 2 }, { kPdDirection, 1 }, { kPdTarget, 1 },
        { kPdPosition, 1 }, { kPdFeint, 1 }, { kPdSlide, 2 }, { kPdTeammate, 1 },
    };
    for (const auto& r : kRanges)
        if (set[r.at] > r.most) return false;
    return true;
}

// The numbers are those of the game's own table of languages (the three letters are read from it); the list is
// the languages the game has a commentary setting for.
const Language kLanguages[16] = {
    { 22, L"man", L"普通话" }, { 23, L"can", L"粤语" }, { 0, L"eng", L"英语" }, { 5, L"jpn", L"日语" },
    { 6, L"kor", L"韩语" }, { 1, L"fra", L"法语" }, { 2, L"ger", L"德语" }, { 3, L"ita", L"意大利语" },
    { 4, L"spa", L"西班牙语" }, { 11, L"mex", L"西班牙语（墨西哥）" }, { 20, L"ags", L"西班牙语（阿根廷）" }, { 21, L"chl", L"西班牙语（智利）" },
    { 10, L"por", L"葡萄牙语" }, { 16, L"bra", L"葡萄牙语（巴西）" }, { 13, L"gre", L"希腊语" }, { 19, L"ara", L"阿拉伯语" },
};

const Language* FindLanguage(uint32_t id)
{
    for (const Language& l : kLanguages)
        if (l.id == id) return &l;
    return nullptr;
}

bool CommentaryInstalled(const std::wstring& gameFolder, const Language& language)
{
    if (gameFolder.empty()) return false;
    return GetFileAttributesW((gameFolder + L"\\Data\\dt41_" + language.code + L"_all.cpk").c_str()) != INVALID_FILE_ATTRIBUTES;
}

} // namespace sysdata

void SystemStore::Init(LiveGame* live, const std::wstring& settingsFile)
{
    live_ = live;
    settingsFile_ = settingsFile;
    source_ = None;
    problem_.clear();
    block_.clear();
    path_.clear();
    fileTime_ = 0;
}

bool SystemStore::Refresh()
{
    Source source = None;
    std::wstring problem, path;
    uint64_t time = 0;
    std::vector<uint8_t> block;
    switch (live_ ? live_->Open() : LiveGame::NotRunning) {
    case LiveGame::NotRunning: {
        // The save that was written last is the one the game will read.
        const std::vector<std::wstring> saves = FindSystemSaves(settingsFile_);
        if (saves.empty()) {
            problem = L"没有找到游戏的系统存档：游戏还没有在这台电脑上保存过。";
            break;
        }
        path = saves[0];
        time = FileWriteTime(path);
        if (source_ == File && path == path_ && time == fileTime_) return false;       // the file that is held already
        std::vector<uint8_t> file;
        GameSave save;
        std::wstring why;
        if (!ReadWholeFile(path, file)) {
            problem = L"系统存档读不出来。";
        } else if (!DecodeSave(file, save, why)) {
            problem = L"系统存档打不开：" + why + L"。";
        } else if (const uint8_t* sys = SystemBlock(save)) {
            if (sysdata::LooksRight(sys + sysdata::kOptions)) {
                block.assign(sys, sys + kSystemSize);
                source = File;
            }
        }
        if (source == None && problem.empty()) problem = L"系统存档的内容和预期的不一样，不去动它。";
        break;
    }
    case LiveGame::Ready:
        if (live_->ReadSystem(block)) source = Game;
        else problem = L"游戏在运行，但它的系统设置现在读不到。";
        break;
    case LiveGame::NotReady: problem = L"游戏正在启动，稍等一下。"; break;
    case LiveGame::NoAccess: problem = L"游戏在运行，但无法访问它（游戏可能以管理员身份运行）。"; break;
    case LiveGame::WrongBuild: problem = L"游戏在运行，但不是已分析的版本（1.1.0.0），不去动它的系统设置。"; break;
    }
    if (source != File) {
        path.clear();
        time = 0;
    }
    const bool changed = source != source_ || problem != problem_ || path != path_ || block != block_;
    source_ = source;
    problem_.swap(problem);
    path_.swap(path);
    fileTime_ = time;
    block_.swap(block);
    return changed;
}

std::wstring SystemStore::Account() const
{
    // ...\<account>\save\SYSTEM00000000
    const size_t save = path_.find_last_of(L'\\');
    const size_t folder = save == std::wstring::npos || !save ? std::wstring::npos : path_.find_last_of(L'\\', save - 1);
    const size_t account = folder == std::wstring::npos || !folder ? std::wstring::npos : path_.find_last_of(L'\\', folder - 1);
    return account == std::wstring::npos ? L"" : path_.substr(account + 1, folder - account - 1);
}

uint8_t SystemStore::Byte(size_t offset) const
{
    return offset < block_.size() ? block_[offset] : 0;
}

uint32_t SystemStore::Word(size_t offset) const
{
    uint32_t value = 0;
    if (offset + sizeof value <= block_.size()) memcpy(&value, &block_[offset], sizeof value);
    return value;
}

bool SystemStore::Write(size_t offset, const void* bytes, size_t size, std::wstring& err)
{
    const uint8_t* from = (const uint8_t*)bytes;
    return Apply({ { offset, std::vector<uint8_t>(from, from + size) } }, err);
}

const uint8_t* SystemStore::Camera(int place) const
{
    if (place < 0 || place >= sysdata::kCameraSets || block_.size() != kSystemSize) return nullptr;
    return &block_[sysdata::kCamera + place * sysdata::kCameraSize];
}

int SystemStore::CameraPlace() const
{
    int place = -1;
    return source_ == Game && live_ && live_->ReadCameraPlace(place) ? place : -1;
}

bool SystemStore::WriteCamera(int place, const uint8_t* set, std::wstring& err, sysdata::CameraShown* shown)
{
    err.clear();
    if (shown) *shown = sysdata::CameraNoMatch;
    // As it is right now: the game's own menu changes it too.
    Refresh();
    const uint8_t* now = Camera(place);
    if (!now) {
        err = problem_.empty() ? L"现在没有可以改的镜头设置" : problem_;
        return false;
    }
    uint8_t was[sysdata::kCameraSize], next[sysdata::kCameraSize];
    memcpy(was, now, sizeof was);       // `now` is gone once the data is read again
    memcpy(next, set, sizeof next);
    next[1] = was[1];
    // All seven sets, as they are and as they will be.
    const std::vector<uint8_t> before(block_.begin() + sysdata::kCamera, block_.begin() + sysdata::kCamera + sysdata::kCameraSets * sysdata::kCameraSize);
    std::vector<uint8_t> after(before);
    memcpy(&after[place * sysdata::kCameraSize], next, sizeof next);
    if (!sysdata::CameraLooksRight(before.data()) || !sysdata::CameraLooksRight(after.data())) {
        err = L"镜头设置的内容和预期的不一样，不去动它";
        return false;
    }
    if (memcmp(was, next, sizeof next) == 0) return true;
    // What comes after the byte that is the game's, then the camera itself - each only when it is different.
    const size_t at = sysdata::kCamera + place * sysdata::kCameraSize;
    std::vector<Patch> patches;
    if (memcmp(was + 2, next + 2, sizeof next - 2) != 0) patches.push_back({ at + 2, std::vector<uint8_t>(next + 2, next + sizeof next) });
    if (was[0] != next[0]) patches.push_back({ at, std::vector<uint8_t>(next, next + 1) });
    const int inUse = source_ == Game ? CameraPlace() : -1;
    if (!Apply(patches, err)) return false;
    // A match that is running has made its own copy of the cameras: it is given the change as well, so that it
    // shows at once and not only after the next visit to the pause menu.
    if (inUse >= 0) {
        std::wstring detail;
        const sysdata::CameraShown outcome = MatchCamera(before.data(), after.data(), inUse, detail);
        if (!detail.empty()) Log(L"镜头: %s", detail.c_str());
        if (shown) *shown = outcome;
    }
    return true;
}

sysdata::CameraShown SystemStore::MatchCamera(const uint8_t* before, const uint8_t* after, int inUse, std::wstring& detail)
{
    return live_ ? live_->WriteMatchCamera(before, after, inUse, detail) : sysdata::CameraNoMatch;
}

const uint8_t* SystemStore::Personal(int set) const
{
    if (set < 0 || set >= sysdata::kPersonals || block_.size() != kSystemSize) return nullptr;
    return &block_[sysdata::kPersonal + set * sysdata::kPersonalSize];
}

// Reads the data anew and makes sure that a set is what it is taken for. Null, with the reason, when it is not.
const uint8_t* SystemStore::PersonalNow(int set, std::wstring& err)
{
    err.clear();
    Refresh();      // as it is right now: the game's own menus change it too
    const uint8_t* now = Personal(set);
    if (!now) err = set < 0 || set >= sysdata::kPersonals ? L"没有这套个人数据" : problem_.empty() ? L"现在没有可以改的个人数据" : problem_;
    else if (!sysdata::PersonalLooksRight(now, set)) err = Fmt(L"玩家 %d 的个人数据内容和预期的不一样，不去动它", set + 1);
    return err.empty() ? now : nullptr;
}

bool SystemStore::WritePersonal(int set, size_t offset, const void* bytes, size_t size, std::wstring& err)
{
    if (!PersonalNow(set, err)) return false;
    if (!size || offset + size > sysdata::kPersonalSize) {
        err = L"没有这套个人数据";
        return false;
    }
    const uint8_t* from = (const uint8_t*)bytes;
    return Apply({ { sysdata::kPersonal + set * sysdata::kPersonalSize + offset, std::vector<uint8_t>(from, from + size) } }, err, set);
}

// What of a set goes along when it is put somewhere else: all of it but the number of the place, which stays.
static void MovePersonal(std::vector<SystemStore::Patch>& patches, int to, const uint8_t* data)
{
    const size_t at = sysdata::kPersonal + to * sysdata::kPersonalSize, behind = sysdata::kPdIndex + sizeof(uint32_t);
    patches.push_back({ at, std::vector<uint8_t>(data, data + sysdata::kPdIndex) });
    patches.push_back({ at + behind, std::vector<uint8_t>(data + behind, data + sysdata::kPersonalSize) });
}

bool SystemStore::SwapPersonal(int a, int b, std::wstring& err)
{
    if (a == b) {
        err = L"这是同一套个人数据";
        return false;
    }
    if (!PersonalNow(a, err)) return false;
    const uint8_t* second = PersonalNow(b, err);     // the second look reads everything again: the first set is taken after it
    const uint8_t* first = second ? Personal(a) : nullptr;
    if (!first || !sysdata::PersonalLooksRight(first, a)) return false;
    std::vector<Patch> patches;
    MovePersonal(patches, a, second);
    MovePersonal(patches, b, first);
    return Apply(patches, err, a, b);
}

bool SystemStore::ImportPersonal(int set, const uint8_t* data, std::wstring& err)
{
    if (!PersonalNow(set, err)) return false;
    if (!sysdata::PersonalLooksRight(data, -1)) {
        err = L"要导入的内容不像一套个人数据";
        return false;
    }
    std::vector<Patch> patches;
    MovePersonal(patches, set, data);
    return Apply(patches, err, set);
}

// For Apply: every set of personal data is written into.
static const int kEveryPersonal = -2;

const uint8_t* SystemStore::AllPersonalNow(std::wstring& err)
{
    err.clear();
    Refresh();      // as it is right now: the game's own menus change it too
    if (!Personal(0)) {
        err = problem_.empty() ? L"现在没有可以读的个人数据" : problem_;
        return nullptr;
    }
    for (int set = 0; set < sysdata::kPersonals; set++) {
        if (sysdata::PersonalLooksRight(Personal(set), set)) continue;
        err = Fmt(L"玩家 %d 的个人数据内容和预期的不一样，不去动它", set + 1);
        return nullptr;
    }
    return Personal(0);
}

bool SystemStore::ImportAllPersonal(const uint8_t* data, std::wstring& err)
{
    const uint8_t* now = AllPersonalNow(err);
    if (!now) return false;
    // One piece for all of them, so that the game never has half of it. In every set the number of its place
    // stays what it is here, whatever the file says.
    std::vector<uint8_t> all(data, data + sysdata::kPersonals * sysdata::kPersonalSize);
    for (int set = 0; set < sysdata::kPersonals; set++) {
        uint8_t* one = &all[set * sysdata::kPersonalSize];
        if (!sysdata::PersonalLooksRight(one, -1)) {
            err = L"要导入的内容不像个人数据";
            return false;
        }
        memcpy(one + sysdata::kPdIndex, now + set * sysdata::kPersonalSize + sysdata::kPdIndex, sizeof(uint32_t));
    }
    return Apply({ { sysdata::kPersonal, all } }, err, kEveryPersonal);
}

bool SystemStore::WriteGame(size_t offset, const void* bytes, size_t size)
{
    return live_ && live_->WriteSystem(offset, bytes, size);
}

// Makes the changes where the data is: in the game's memory one after the other, in the save all at once.
// personalA, personalB: sets of personal data that are written into, which have to look right in the save as it
// is read for this; -1 for none, kEveryPersonal for all of them. (For the game's memory whoever calls this has
// looked already.)
bool SystemStore::Apply(const std::vector<Patch>& patches, std::wstring& err, int personalA, int personalB)
{
    bool ok = false;
    err.clear();
    bool fits = block_.size() == kSystemSize && !patches.empty(), camera = false;
    for (const Patch& p : patches) {
        fits = fits && !p.bytes.empty() && p.offset + p.bytes.size() <= kSystemSize;
        camera = camera || (p.offset >= sysdata::kCamera && p.offset < sysdata::kCamera + sysdata::kCameraSets * sysdata::kCameraSize);
    }
    if (!fits) {
        err = problem_.empty() ? L"现在没有可以改的系统设置" : problem_;
    } else if (source_ == Game) {
        ok = true;
        for (const Patch& p : patches) ok = ok && WriteGame(p.offset, p.bytes.data(), p.bytes.size());
        if (!ok) err = L"没有写进游戏的内存";
    } else if (source_ == File) {
        // The save is read again for this: the change has to go into the file as it is now.
        std::vector<uint8_t> file;
        GameSave save;
        if (live_ && live_->Open() != LiveGame::NotRunning) {
            err = L"游戏刚刚启动了，存档现在归它管";
        } else if (!ReadWholeFile(path_, file)) {
            err = L"存档读不出来";
        } else if (DecodeSave(file, save, err)) {
            uint8_t* sys = SystemBlock(save);
            // What is written into has to be what it is taken for in the file as well.
            const auto personal = [&](int set) {
                if (set == kEveryPersonal) {
                    for (int i = 0; i < sysdata::kPersonals; i++)
                        if (!sysdata::PersonalLooksRight(sys + sysdata::kPersonal + i * sysdata::kPersonalSize, i)) return false;
                    return true;
                }
                return set < 0 || sysdata::PersonalLooksRight(sys + sysdata::kPersonal + set * sysdata::kPersonalSize, set);
            };
            if (sys && sysdata::LooksRight(sys + sysdata::kOptions) && (!camera || sysdata::CameraLooksRight(sys + sysdata::kCamera)) &&
                personal(personalA) && personal(personalB)) {
                for (const Patch& p : patches) memcpy(sys + p.offset, p.bytes.data(), p.bytes.size());
                ok = WriteChangedSave(path_, EncodeSave(save, true), err);
            } else {
                err = L"存档的内容和预期的不一样";
            }
        }
    }
    Refresh();
    return ok;
}

bool SystemStore::SetVibration(bool on, std::wstring& err)
{
    if (source_ == Game) {
        err.clear();
        const bool ok = live_ && live_->SetVibration(on);
        if (!ok) err = L"没有写进游戏的内存";
        Refresh();
        return ok;
    }
    // In the save it is only the bit; the game makes its table from that when it starts.
    const uint32_t flags = on ? (Word(sysdata::kFlags) | 1) : (Word(sysdata::kFlags) & ~1u);
    return Write(sysdata::kFlags, &flags, sizeof flags, err);
}

std::wstring SystemStore::GameFolder() const
{
    return source_ == Game && live_ ? live_->Folder() : L"";
}

bool WriteChangedSave(const std::wstring& path, const std::vector<uint8_t>& data, std::wstring& err)
{
    // Nothing goes to the disk that this program could not read back as a save.
    GameSave check;
    if (data.empty() || !DecodeSave(data, check, err)) {
        if (err.empty()) err = L"存档没有生成出来";
        return false;
    }
    // The files this program wrote, and when: one that still is what it wrote is not what the game left.
    static std::vector<std::pair<std::wstring, uint64_t>> mine;
    size_t known = mine.size();
    for (size_t i = 0; i < mine.size(); i++)
        if (_wcsicmp(mine[i].first.c_str(), path.c_str()) == 0) known = i;
    const bool backup = known == mine.size() || mine[known].second != FileWriteTime(path);
    if (!WriteSaveFile(path, data, backup, err)) return false;
    if (known == mine.size()) mine.emplace_back(path, 0);
    mine[known].second = FileWriteTime(path);
    return true;
}

int ResetRadarColours(const LiveGame& live, int was[2])
{
    // ReadSystem and WriteSystem both make sure that what they take for the game's options can be options.
    std::vector<uint8_t> block;
    was[0] = was[1] = 0;
    if (!live.ReadSystem(block)) return -1;
    was[0] = block[sysdata::kRadarColour];
    was[1] = block[sysdata::kRadarColour + 1];
    if (!was[0] && !was[1]) return 0;
    const uint8_t asTheKits[2] = { 0, 0 };
    return live.WriteSystem(sysdata::kRadarColour, asTheKits, sizeof asTheKits) ? 1 : -1;
}

int CycleRadarColour(const LiveGame& live, int team)
{
    std::vector<uint8_t> block;
    if (team < 0 || team > 1 || !live.ReadSystem(block)) return -1;
    const uint8_t next = (uint8_t)((block[sysdata::kRadarColour + team] + 1) % sysdata::kRadarColours);
    return live.WriteSystem(sysdata::kRadarColour + team, &next, 1) ? next : -1;
}

// ---------------------------------------------------------------- personal data as files
//
// One set: "PES21PD", a 0 and the version of this layout (1); the size of a set; the set as the game holds it; a
// CRC-32 of the set.
// All 32 sets: "PES21PS", a 0 and the version of this layout (1); how many sets (32); the size of a set; the sets
// one after the other as the game holds them; a CRC-32 of the sets.
// All numbers are little-endian uint32.

namespace {

const char kPersonalMagic[8] = { 'P', 'E', 'S', '2', '1', 'P', 'D', 0 };
const uint32_t kPersonalVersion = 1;
const size_t kPersonalFileSize = sizeof kPersonalMagic + 2 * sizeof(uint32_t) + sysdata::kPersonalSize + sizeof(uint32_t);

const char kAllPersonalMagic[8] = { 'P', 'E', 'S', '2', '1', 'P', 'S', 0 };
const uint32_t kAllPersonalVersion = 1;
const size_t kAllPersonalBytes = sysdata::kPersonals * sysdata::kPersonalSize;
const size_t kAllPersonalHead = sizeof kAllPersonalMagic + 3 * sizeof(uint32_t);
const size_t kAllPersonalFileSize = kAllPersonalHead + kAllPersonalBytes + sizeof(uint32_t);

uint32_t Crc32(const uint8_t* data, size_t size)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return ~crc;
}

bool WriteNewFile(const std::wstring& path, const std::vector<uint8_t>& file, std::wstring& err)
{
    err.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD written = 0;
    const bool ok = h != INVALID_HANDLE_VALUE && WriteFile(h, file.data(), (DWORD)file.size(), &written, nullptr) && written == file.size();
    if (!ok) err = WinErr(GetLastError());
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (!ok && h != INVALID_HANDLE_VALUE) DeleteFileW(path.c_str());       // not half a file
    return ok;
}

// True when what a file holds for a set can be one: what PersonalLooksRight looks at, and the set's own table of
// buttons - the game knows buttons 0..8.
bool FiledSetLooksRight(const uint8_t* data)
{
    for (size_t i = sysdata::kPdCommands + 1; i < sysdata::kPdCursor; i++)
        if (data[i] > 8) return false;
    return sysdata::PersonalLooksRight(data, -1);
}

} // namespace

bool SavePersonalFile(const std::wstring& path, const uint8_t* set, std::wstring& err)
{
    std::vector<uint8_t> file(kPersonalFileSize);
    uint8_t* at = file.data();
    const uint32_t size = (uint32_t)sysdata::kPersonalSize, crc = Crc32(set, sysdata::kPersonalSize);
    memcpy(at, kPersonalMagic, sizeof kPersonalMagic);
    memcpy(at + 8, &kPersonalVersion, 4);
    memcpy(at + 12, &size, 4);
    memcpy(at + 16, set, sysdata::kPersonalSize);
    memcpy(at + 16 + sysdata::kPersonalSize, &crc, 4);
    return WriteNewFile(path, file, err);
}

bool SaveAllPersonalFile(const std::wstring& path, const uint8_t* sets, std::wstring& err)
{
    std::vector<uint8_t> file(kAllPersonalFileSize);
    uint8_t* at = file.data();
    const uint32_t count = (uint32_t)sysdata::kPersonals, size = (uint32_t)sysdata::kPersonalSize, crc = Crc32(sets, kAllPersonalBytes);
    memcpy(at, kAllPersonalMagic, sizeof kAllPersonalMagic);
    memcpy(at + 8, &kAllPersonalVersion, 4);
    memcpy(at + 12, &count, 4);
    memcpy(at + 16, &size, 4);
    memcpy(at + kAllPersonalHead, sets, kAllPersonalBytes);
    memcpy(at + kAllPersonalHead + kAllPersonalBytes, &crc, 4);
    return WriteNewFile(path, file, err);
}

bool LoadAllPersonalFile(const std::wstring& path, std::vector<uint8_t>& sets, std::wstring& err)
{
    std::vector<uint8_t> file;
    uint32_t version = 0, count = 0, size = 0, crc = 0;
    sets.clear();
    err.clear();
    if (!ReadWholeFile(path, file)) {
        err = L"文件读不出来";
    } else if (file.size() >= sizeof kPersonalMagic && memcmp(file.data(), kPersonalMagic, sizeof kPersonalMagic) == 0) {
        err = L"这个文件里只有一套个人数据：选好要换掉的那一套，用上面的「导入…」";
    } else if (file.size() < kAllPersonalHead || memcmp(file.data(), kAllPersonalMagic, sizeof kAllPersonalMagic) != 0) {
        err = L"这不是本工具导出的玩家资料文件";
    } else {
        memcpy(&version, &file[8], 4);
        memcpy(&count, &file[12], 4);
        memcpy(&size, &file[16], 4);
        if (version != kAllPersonalVersion || count != (uint32_t)sysdata::kPersonals || size != sysdata::kPersonalSize ||
            file.size() != kAllPersonalFileSize) {
            err = L"这个文件是别的版本导出的，这里读不了";
        } else {
            memcpy(&crc, &file[kAllPersonalHead + kAllPersonalBytes], 4);
            const uint8_t* data = &file[kAllPersonalHead];
            if (crc != Crc32(data, kAllPersonalBytes)) err = L"文件坏了（校验对不上）";
            for (int i = 0; i < sysdata::kPersonals && err.empty(); i++)
                if (!FiledSetLooksRight(data + i * sysdata::kPersonalSize)) err = Fmt(L"文件里第 %d 套的内容不像个人数据", i + 1);
            if (err.empty()) sets.assign(data, data + kAllPersonalBytes);
        }
    }
    return err.empty();
}

bool LoadPersonalFile(const std::wstring& path, std::vector<uint8_t>& set, std::wstring& err)
{
    std::vector<uint8_t> file;
    uint32_t version = 0, size = 0, crc = 0;
    set.clear();
    err.clear();
    if (!ReadWholeFile(path, file)) {
        err = L"文件读不出来";
    } else if (file.size() >= sizeof kAllPersonalMagic && memcmp(file.data(), kAllPersonalMagic, sizeof kAllPersonalMagic) == 0) {
        err = L"这个文件里是全部 32 套个人数据：用下面的「全部导入…」";
    } else if (file.size() < 16 || memcmp(file.data(), kPersonalMagic, sizeof kPersonalMagic) != 0) {
        err = L"这不是本工具导出的玩家资料文件";
    } else {
        memcpy(&version, &file[8], 4);
        memcpy(&size, &file[12], 4);
        if (version != kPersonalVersion || size != sysdata::kPersonalSize || file.size() != kPersonalFileSize) {
            err = L"这个文件是别的版本导出的，这里读不了";
        } else {
            memcpy(&crc, &file[16 + sysdata::kPersonalSize], 4);
            const uint8_t* data = &file[16];
            if (crc != Crc32(data, sysdata::kPersonalSize)) err = L"文件坏了（校验对不上）";
            else if (!FiledSetLooksRight(data)) err = L"文件里的内容不像一套个人数据";
            else set.assign(data, data + sysdata::kPersonalSize);
        }
    }
    return err.empty();
}
