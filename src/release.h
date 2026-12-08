// Looking for a newer release of this program on GitHub.
// The program never downloads or replaces anything: it learns the number of the latest release and can open the
// release page in the browser.
#pragma once
#include "common.h"

struct AppVersion {
    int part[4] = {};           // 2.0.1 -> { 2, 0, 1, 0 }
};

// "v2.0.1", "2.0.1", "2.0", "2.0.1-beta" -> the numbers. False when the text is not a version number.
bool ParseVersion(const std::wstring& text, AppVersion& v);
// Negative, zero or positive, like strcmp.
int CompareVersion(const AppVersion& a, const AppVersion& b);
// "2.0.1" (three parts, a fourth only when it is not zero)
std::wstring VersionText(const AppVersion& v);
// The version of this program.
AppVersion ThisVersion();

// The tag of a release, out of the address GitHub redirects ".../releases/latest" to:
// "https://github.com/<owner>/<repository>/releases/tag/v2.0.1" -> "v2.0.1". False for any other address.
bool TagFromReleaseUrl(const std::wstring& url, std::wstring& tag);

struct ReleaseCheck {
    enum Result { Failed, UpToDate, Newer };
    Result result = Failed;
    AppVersion latest;          // the latest release (UpToDate, Newer)
    std::wstring error;         // Failed: why, in words for the status line and the log
};
// Asks GitHub which release is the latest. Waits for the network (up to about 30 seconds when GitHub does not
// answer), so the window calls it from a thread of its own.
ReleaseCheck CheckRelease();

// The page the latest release is downloaded from. It is the address compiled into the program; nothing that
// came over the network decides what is opened.
extern const wchar_t kReleasePage[];
// Opens it in the default browser. False when Windows could not open it.
bool OpenReleasePage();
