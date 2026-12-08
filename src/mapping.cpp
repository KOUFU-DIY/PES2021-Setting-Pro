#include "mapping.h"

namespace {

// Tables are written as "type index" byte pairs, in the 24-slot order of doc/settings-protocol.md.
const char kKeyRule[] =
    "101E 102D 1020 1011 102C 102E 1010 1012 102F 1030 1100 1100 "
    "1048 1050 104B 104D 10C8 10D0 10CB 10CD 1100 1100 1100 1100";

const char kDefaultPad[] =
    "0000 0001 0002 0003 0004 0005 0006 0007 0008 0009 000A 000B "
    "0C00 0D00 0E00 0F00 0601 0401 0600 0400 0603 0403 0602 0402";

#define STD_TAIL "0C00 0D00 0E00 0F00 0601 0401 0600 0400 0603 0403 0602 0402"

struct Preset {
    const wchar_t* names[5];
    const char* rule;
};

const Preset kPresets[] = {
    { { L"PSX-USB" },
      "0003 0002 0001 0000 0004 0005 0006 0007 0009 0008 000A 000B "
      "000C 000E 000F 000D 0601 0401 0600 0400 0602 0402 0603 0403" },
    { { L"BUFFALO", L"BGC-", L"LOAS", L"JOX-", L"PS TO PC" },
      "0003 0002 0001 0000 0004 0005 0006 0007 0009 0008 000A 000B " STD_TAIL },
    { { L"JC-PS" },
      "0003 0002 0001 0000 0004 0005 0006 0007 0008 0009 000A 000B " STD_TAIL },
    { { L"JC-U", L"JC - U" },
      "0000 0002 0003 0001 0006 0007 0004 0005 000B 000A 0008 0009 " STD_TAIL },
    { { L"LOGICOOL", L"Logitech", L"RumblePad" },
      "0000 0001 0002 0003 0006 0007 0004 0005 0009 0008 000A 000B " STD_TAIL },
    { { L"SANWA", L"USB Dual Vibration Joystick" },
      "0002 0000 0001 0003 0005 0007 0004 0006 0009 0008 000A 000B " STD_TAIL },
    { { L"JY-", L"MICRO GRIP" },
      "0001 0000 0002 0003 0005 0007 0004 0006 0009 0008 000A 000B " STD_TAIL },
    { { L"Xbox 360", L"XBOX" },
      "0002 0000 0001 0003 0404 0604 0004 0005 0007 0006 0008 0009 " STD_TAIL },
    { { L"Wireless Controller" },
      "0000 0001 0002 0003 0006 0007 0004 0005 0009 0008 000A 000B "
      "0C00 0D00 0E00 0F00 0601 0401 0600 0400 0605 0405 0604 0404" },
    { { L"Controller (Xbox One For Windows" },
      "0002 0000 0001 0003 0404 0604 0004 0005 0007 0006 0008 0009 " STD_TAIL },
    { { L"Wireless Gamepad" },
      "0002 0000 0001 0003 0006 0007 0004 0005 0009 0008 000A 000B " STD_TAIL },
    { { L"Gamesir-G" },
      "0003 0000 0001 0004 0008 0009 0006 0007 000B 000A 000D 000E " STD_TAIL },
    { { L"Gamesir-T" },
      "0003 0002 0001 0000 0006 0007 0004 0005 0009 0008 000A 000B " STD_TAIL },
};

int HexVal(wchar_t c)
{
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return c - L'a' + 10;
    if (c >= L'A' && c <= L'F') return c - L'A' + 10;
    return -1;
}

// Parses 48 bytes of hex, ignoring blanks. Returns false when the text is not exactly 24 rules.
template <class Ch> bool ParseRules(const Ch* text, HidRule out[24])
{
    uint8_t bytes[48];
    int n = 0, hi = -1;
    for (; *text; ++text) {
        if (*text == ' ') continue;
        int v = HexVal((wchar_t)*text);
        if (v < 0) return false;
        if (hi < 0) {
            hi = v;
        } else {
            if (n >= 48) return false;
            bytes[n++] = (uint8_t)(hi * 16 + v);
            hi = -1;
        }
    }
    if (n != 48 || hi >= 0) return false;
    memcpy(out, bytes, 48);
    return true;
}

} // namespace

const HidRule* DefaultKeyRules()
{
    static HidRule rules[24];
    static bool ready = ParseRules(kKeyRule, rules);
    (void)ready;
    return rules;
}

void DefaultPadRules(const std::wstring& productName, HidRule out[24])
{
    ParseRules(kDefaultPad, out);
    for (const Preset& p : kPresets) {
        for (const wchar_t* name : p.names) {
            if (name && wcsstr(productName.c_str(), name)) {
                ParseRules(p.rule, out);
                return;
            }
        }
    }
}

bool RulesBlank(const HidRule r[24])
{
    for (int i = 0; i < 24; i++)
        if (r[i].type != 0 || r[i].index != 0) return false;
    return true;
}

std::wstring RulesToHex(const HidRule r[24])
{
    std::wstring s;
    wchar_t b[8];
    for (int i = 0; i < 24; i++) {
        swprintf(b, 8, L"%02X%02X", (unsigned)r[i].type, (unsigned)r[i].index);
        s += b;
    }
    return s;
}

bool RulesFromHex(const std::wstring& hex, HidRule out[24])
{
    return ParseRules(hex.c_str(), out);
}
