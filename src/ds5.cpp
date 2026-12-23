#include "ds5.h"
#include <algorithm>
#include <cstring>
#include <vector>
extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}

namespace ds5 {

namespace {

const uint16_t kSony = 0x054C;
const uint16_t kPidDualSense = 0x0CE6, kPidEdge = 0x0DF2;

// Report numbers and lengths.
const uint8_t kInCable = 0x01;          // 64 bytes: the number, then the state
const uint8_t kInBluetooth = 0x31;      // 78 bytes: the number, one byte, the state, a checksum
const uint8_t kOutCable = 0x02;         // the number, then the 47 bytes below
const uint8_t kOutBluetooth = 0x31;     // the number, sequence, 0x10, the 47 bytes, filler, a checksum: 78 in all
const uint8_t kFeatureFirmware = 0x20;
const int kStateLen = 54;               // as much of the state as is read here

// Places inside the 47 bytes both connections share.
enum {
    kFlags0 = 0,            // 01 vibration (firmware before 2.21), 02 the motors, not sound; 04 right trigger, 08 left trigger
    kFlags1 = 1,            // 01 mute light, 04 light bar, 08 lights back to the pad, 10 player lights
    kMotorRight = 2,
    kMotorLeft = 3,
    kMuteLed = 8,
    kTriggerRight = 10,     // 11 bytes
    kTriggerLeft = 21,      // 11 bytes
    kFlags2 = 38,           // 01 brightness of the player lights, 02 light bar set-up, 04 vibration (firmware from 2.21 on)
    kLightbarSetup = 41,
    kBrightness = 42,
    kPlayerLeds = 43,       // five lights; 0x20 = at once, without fading in
    kRed = 44,
    kGreen = 45,
    kBlue = 46,
    kCommonLen = 47,
};

uint32_t Crc32(const uint8_t* p, size_t n, uint32_t crc = 0)
{
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

void Zones(TriggerEffect& e, int from, int value)
{
    uint32_t values = 0;
    uint16_t zones = 0;
    for (int i = from; i < 10; i++) {
        values |= (uint32_t)(value & 7) << (3 * i);
        zones |= (uint16_t)(1u << i);
    }
    e.b[1] = (uint8_t)zones;
    e.b[2] = (uint8_t)(zones >> 8);
    e.b[3] = (uint8_t)values;
    e.b[4] = (uint8_t)(values >> 8);
    e.b[5] = (uint8_t)(values >> 16);
    e.b[6] = (uint8_t)(values >> 24);
}

} // namespace

Model ModelOf(uint16_t vid, uint16_t pid)
{
    if (vid != kSony) return NotThis;
    return pid == kPidDualSense ? DualSense : pid == kPidEdge ? DualSenseEdge : NotThis;
}

TriggerEffect TriggerOff()
{
    return TriggerEffect();
}

TriggerEffect TriggerFeedback(int from, int strength)
{
    TriggerEffect e;
    if (from < 0 || from > 9 || strength < 1 || strength > 8) return e;
    e.b[0] = 0x21;
    Zones(e, from, strength - 1);
    return e;
}

TriggerEffect TriggerWeapon(int from, int to, int strength)
{
    TriggerEffect e;
    if (from < 2 || from > 7 || to <= from || to > 8 || strength < 1 || strength > 8) return e;
    const uint16_t zones = (uint16_t)((1u << from) | (1u << to));
    e.b[0] = 0x25;
    e.b[1] = (uint8_t)zones;
    e.b[2] = (uint8_t)(zones >> 8);
    e.b[3] = (uint8_t)(strength - 1);
    return e;
}

TriggerEffect TriggerVibration(int from, int amplitude, int frequency)
{
    TriggerEffect e;
    if (from < 0 || from > 9 || amplitude < 1 || amplitude > 8 || frequency < 1 || frequency > 255) return e;
    e.b[0] = 0x26;
    Zones(e, from, amplitude - 1);
    e.b[9] = (uint8_t)frequency;
    return e;
}

uint8_t PlayerLights(int player)
{
    static const uint8_t lights[6] = { 0x00, 0x04, 0x0A, 0x15, 0x1B, 0x1F };
    return player >= 0 && player <= 5 ? lights[player] : 0;
}

bool Pad::Open(const std::wstring& hidPath, bool overBluetoothToo)
{
    Close();
    HANDLE h = CreateFileW(hidPath.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        lastError = GetLastError();
        return false;
    }
    HIDD_ATTRIBUTES a = {};
    a.Size = sizeof a;
    PHIDP_PREPARSED_DATA parsed = nullptr;
    HIDP_CAPS caps = {};
    const bool ok = HidD_GetAttributes(h, &a) && ModelOf(a.VendorID, a.ProductID) != NotThis && HidD_GetPreparsedData(h, &parsed) &&
        HidP_GetCaps(parsed, &caps) == HIDP_STATUS_SUCCESS;
    if (parsed) HidD_FreePreparsedData(parsed);
    // On a cable the pad has one report in each direction; over Bluetooth several, the longest ones count.
    const bool cable = ok && caps.InputReportByteLength == 64 && caps.OutputReportByteLength >= 1 + kCommonLen;
    const bool radio = ok && caps.InputReportByteLength == 78 && caps.OutputReportByteLength >= 78;
    if (!cable && !radio) {
        lastError = ok ? ERROR_NOT_SUPPORTED : GetLastError();
        CloseHandle(h);
        return false;
    }
    model_ = ModelOf(a.VendorID, a.ProductID);
    bluetooth_ = radio;
    overBluetooth_ = overBluetoothToo;
    inLen_ = caps.InputReportByteLength;
    outLen_ = caps.OutputReportByteLength;

    // Which vibration command the firmware knows. Asking is itself something a pad on Bluetooth reacts to, so
    // there it is only done when reports may be sent anyway. (On the plain handle: the overlapped ones below
    // want every request made with an OVERLAPPED.)
    firmware_ = 0;
    answered_ = false;
    oldFirmware = false;
    left_ = right_ = 0;
    if ((!bluetooth_ || overBluetooth_) && caps.FeatureReportByteLength >= 64) {
        std::vector<uint8_t> f(caps.FeatureReportByteLength, 0);
        f[0] = kFeatureFirmware;
        if (HidD_GetFeature(h, f.data(), (ULONG)f.size())) {
            answered_ = true;
            firmware_ = (uint16_t)(f[44] | (f[45] << 8));
            oldFirmware = model_ == DualSense && firmware_ < 0x0215;
        }
    }
    CloseHandle(h);

    out_ = CreateFileW(hidPath.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED,
        nullptr);
    if (out_ == INVALID_HANDLE_VALUE) {
        lastError = GetLastError();
        Close();
        return false;
    }
    for (Write& w : writes_) {
        w.ov = OVERLAPPED();
        w.ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        w.report.assign(outLen_, 0);
        w.busy = false;
    }
    in_ = CreateFileW(hidPath.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED,
        nullptr);
    event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    return true;
}

void Pad::Finish(Write& w, DWORD waitMs)
{
    if (!w.busy) return;
    // One that does not come back in time is given up: Windows is told to drop it.
    if (waitMs && WaitForSingleObject(w.ov.hEvent, waitMs) != WAIT_OBJECT_0) CancelIoEx(out_, &w.ov);
    DWORD n = 0;
    if (!GetOverlappedResult(out_, &w.ov, &n, TRUE)) {
        lastError = GetLastError();
        failedWrites++;
    }
    w.busy = false;
}

Pad::Write* Pad::FreeWrite()
{
    Write* oldest = nullptr;
    for (Write& w : writes_) {
        if (w.busy && HasOverlappedIoCompleted(&w.ov)) Finish(w, 0);
        if (w.busy && (!oldest || w.order < oldest->order)) oldest = &w;
    }
    for (Write& w : writes_)
        if (!w.busy) return &w;
    // All four on their way (16 ms of reports): the oldest is waited for.
    Finish(*oldest, 100);
    return oldest;
}

void Pad::Flush()
{
    if (out_ == INVALID_HANDLE_VALUE) return;
    for (int round = 0; round < kWrites; round++) {
        Write* oldest = nullptr;
        for (Write& w : writes_)
            if (w.busy && (!oldest || w.order < oldest->order)) oldest = &w;
        if (!oldest) return;
        Finish(*oldest, 100);
    }
}

void Pad::Close()
{
    Flush();
    for (Write& w : writes_) {
        if (w.ov.hEvent) CloseHandle(w.ov.hEvent);
        w = Write();
    }
    if (out_ != INVALID_HANDLE_VALUE) CloseHandle(out_);
    if (in_ != INVALID_HANDLE_VALUE) CloseHandle(in_);
    if (event_) CloseHandle(event_);
    out_ = in_ = INVALID_HANDLE_VALUE;
    event_ = nullptr;
    model_ = NotThis;
    bluetooth_ = overBluetooth_ = false;
    firmware_ = 0;
    answered_ = false;
    inLen_ = outLen_ = 0;
}

bool Pad::Send(uint8_t common[47])
{
    if (!CanSend()) {
        lastError = ERROR_NOT_SUPPORTED;
        return false;
    }
    // A report that does not say "the motors are in use" ends a running vibration (tried: a report that only
    // set the light bar did): so every report repeats the vibration that is running.
    if (left_ || right_) {
        common[kFlags0] |= 0x02;
        if (crisp || oldFirmware) common[kFlags0] |= 0x01;
        else common[kFlags2] |= 0x04;
        // Firmware that knows the older command only: half the value comes out as hard as the newer command's
        // full value does (so SDL; here the older command of current firmware measured about twice as hard).
        const bool halve = oldFirmware && !crisp;
        common[kMotorLeft] = halve ? (uint8_t)(left_ >> 1) : left_;
        common[kMotorRight] = halve ? (uint8_t)(right_ >> 1) : right_;
    }
    Write* w = FreeWrite();
    // Windows wants the full length of the longest report the pad declares; the rest stays zero.
    std::vector<uint8_t>& r = w->report;
    std::fill(r.begin(), r.end(), (uint8_t)0);
    if (bluetooth_) {
        r[0] = kOutBluetooth;
        r[1] = (uint8_t)(sequence_ << 4);
        sequence_ = (uint8_t)((sequence_ + 1) & 15);
        r[2] = 0x10;
        memcpy(r.data() + 3, common, kCommonLen);
        // The checksum covers a byte that says "to the pad" and the 74 bytes before it.
        const uint8_t lead = 0xA2;
        const uint32_t crc = Crc32(r.data(), 74, Crc32(&lead, 1));
        r[74] = (uint8_t)crc;
        r[75] = (uint8_t)(crc >> 8);
        r[76] = (uint8_t)(crc >> 16);
        r[77] = (uint8_t)(crc >> 24);
    } else {
        r[0] = kOutCable;
        memcpy(r.data() + 1, common, kCommonLen);
    }
    HANDLE done = w->ov.hEvent;
    w->ov = OVERLAPPED();
    w->ov.hEvent = done;
    ResetEvent(done);
    if (!WriteFile(out_, r.data(), (DWORD)r.size(), nullptr, &w->ov) && GetLastError() != ERROR_IO_PENDING) {
        lastError = GetLastError();
        return false;
    }
    w->busy = true;
    w->order = ++sent_;
    return true;
}

bool Pad::Vibrate(uint8_t left, uint8_t right)
{
    left_ = left;
    right_ = right;
    uint8_t c[kCommonLen] = {};
    if (!left && !right) {
        // The stop is said outright, with both commands' marks: whichever started the vibration, it ends.
        c[kFlags0] = 0x02 | 0x01;
        c[kFlags2] = 0x04;
    }
    return Send(c);
}

bool Pad::Lightbar(uint8_t r, uint8_t g, uint8_t b)
{
    uint8_t c[kCommonLen] = {};
    c[kFlags1] = 0x04;
    c[kRed] = r;
    c[kGreen] = g;
    c[kBlue] = b;
    return Send(c);
}

bool Pad::PlayerLeds(uint8_t lights, int brightness)
{
    uint8_t c[kCommonLen] = {};
    c[kFlags1] = 0x10;
    c[kFlags2] = 0x01;
    c[kPlayerLeds] = (uint8_t)((lights & 0x1F) | 0x20);
    c[kBrightness] = (uint8_t)(brightness < 0 ? 0 : brightness > 2 ? 2 : brightness);
    return Send(c);
}

bool Pad::MuteLed(int mode)
{
    uint8_t c[kCommonLen] = {};
    c[kFlags1] = 0x01;
    c[kMuteLed] = (uint8_t)(mode < 0 ? 0 : mode > 2 ? 2 : mode);
    return Send(c);
}

bool Pad::Triggers(const TriggerEffect& right, const TriggerEffect& left)
{
    uint8_t c[kCommonLen] = {};
    c[kFlags0] = 0x04 | 0x08;
    memcpy(c + kTriggerRight, right.b, sizeof right.b);
    memcpy(c + kTriggerLeft, left.b, sizeof left.b);
    return Send(c);
}

bool Pad::Release()
{
    left_ = right_ = 0;
    uint8_t c[kCommonLen] = {};
    c[kFlags0] = 0x01 | 0x02 | 0x04 | 0x08;
    c[kFlags2] = 0x04;
    c[kFlags1] = 0x01 | 0x08;
    const TriggerEffect off;
    memcpy(c + kTriggerRight, off.b, sizeof off.b);
    memcpy(c + kTriggerLeft, off.b, sizeof off.b);
    return Send(c);
}

bool Pad::LightbarSetup()
{
    uint8_t c[kCommonLen] = {};
    c[kFlags2] = 0x02;
    c[kLightbarSetup] = 0x02;       // "light out"
    return Send(c);
}

bool Pad::Read(State& st, DWORD timeoutMs)
{
    lastReport = 0;
    if (in_ == INVALID_HANDLE_VALUE || !event_) {
        lastError = ERROR_INVALID_HANDLE;
        return false;
    }
    // Reports wait in a queue per handle: what is wanted is the next one, not one from a while ago.
    HidD_FlushQueue(in_);
    std::vector<uint8_t> r(inLen_, 0);
    OVERLAPPED ov = {};
    ov.hEvent = event_;
    ResetEvent(event_);
    DWORD got = 0;
    BOOL ok = ReadFile(in_, r.data(), (DWORD)r.size(), &got, &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        if (WaitForSingleObject(event_, timeoutMs) != WAIT_OBJECT_0) {
            CancelIo(in_);
            GetOverlappedResult(in_, &ov, &got, TRUE);
            lastError = WAIT_TIMEOUT;
            return false;
        }
        ok = GetOverlappedResult(in_, &ov, &got, FALSE);
    }
    if (!ok) {
        lastError = GetLastError();
        return false;
    }
    lastReport = got ? r[0] : (uint8_t)0;

    const uint8_t* p = nullptr;
    if (r[0] == kInCable && got >= 1 + (DWORD)kStateLen && !bluetooth_) p = r.data() + 1;
    if (r[0] == kInBluetooth && got >= 2 + (DWORD)kStateLen) p = r.data() + 2;
    st = State();
    if (!p) {
        // Over Bluetooth, as long as nothing was sent to the pad: the short report DirectInput reads.
        if (r[0] != 0x01 || got < 10) {
            lastError = ERROR_INVALID_DATA;
            return false;
        }
        st.leftX = r[1];
        st.leftY = r[2];
        st.rightX = r[3];
        st.rightY = r[4];
        st.buttons[0] = r[5];
        st.buttons[1] = r[6];
        st.buttons[2] = (uint8_t)(r[7] & 3);
        st.l2 = r[8];
        st.r2 = r[9];
        return true;
    }
    st.leftX = p[0];
    st.leftY = p[1];
    st.rightX = p[2];
    st.rightY = p[3];
    st.l2 = p[4];
    st.r2 = p[5];
    // [0] low four bits the cross keys (0 up, clockwise, 8 none), 10 square, 20 cross, 40 circle, 80 triangle
    // [1] 01 L1, 02 R1, 04 L2, 08 R2, 10 create, 20 options, 40 L3, 80 R3
    // [2] 01 PS, 02 touch pad, 04 mute; the Edge: 10 left Fn, 20 right Fn, 40 left paddle, 80 right paddle
    memcpy(st.buttons, p + 7, 4);
    memcpy(st.gyro, p + 15, 6);
    memcpy(st.accel, p + 21, 6);
    st.triggerState[0] = p[41];
    st.triggerState[1] = p[42];
    st.triggerEffect[0] = (uint8_t)(p[47] & 15);
    st.triggerEffect[1] = (uint8_t)(p[47] >> 4);
    const int level = p[52] & 15, power = p[52] >> 4;
    const int percent = level * 10 + 5 > 100 ? 100 : level * 10 + 5;
    st.power = power == 0 ? State::OnBattery : power == 1 ? State::Charging : power == 2 ? State::Full : State::Fault;
    st.battery = power == 2 ? 100 : power <= 1 ? percent : -1;
    st.headphones = (p[53] & 1) != 0;
    st.micMuted = (p[53] & 4) != 0;
    return true;
}

} // namespace ds5
