// Looking for a newer release of this program on GitHub.
//
// One request and no download: "https://github.com/<owner>/<repository>/releases/latest" answers with a redirect
// to the page of the latest release, and the address of that page ends in the release's tag
// (".../releases/tag/v2.0.1"). The redirect is not followed; the tag is the only thing taken from the answer, and
// only digits and dots are read out of it. A release marked "pre-release" on GitHub is never the latest one, so
// such a release is not announced.
#include "release.h"
#include <shellapi.h>
#include <winhttp.h>

namespace {

const wchar_t kHost[] = L"github.com";
const wchar_t kLatestPath[] = L"/KOUFU-DIY/PES2021-Setting-Pro/releases/latest";
const wchar_t kTagMark[] = L"/releases/tag/";

struct Internet {
    HINTERNET h = nullptr;
    ~Internet() { if (h) WinHttpCloseHandle(h); }
};

std::wstring NetworkError(DWORD code)
{
    switch (code) {
    case ERROR_WINHTTP_TIMEOUT: return L"连接 GitHub 超时";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: return L"解析不了 github.com 的地址（没有联网？）";
    case ERROR_WINHTTP_CANNOT_CONNECT: return L"连不上 GitHub";
    case ERROR_WINHTTP_CONNECTION_ERROR: return L"和 GitHub 的连接被中断";
    case ERROR_WINHTTP_SECURE_FAILURE: return L"和 GitHub 建立不了安全连接";
    }
    return Fmt(L"网络错误 %lu", code);
}

// "https://github.com/a/b" -> "/a/b". False when the address is not an https address on github.com.
bool GitHubPath(const std::wstring& url, std::wstring& path)
{
    if (!url.empty() && url[0] == L'/') {       // relative to the same site
        path = url;
        return true;
    }
    static const wchar_t kSite[] = L"https://github.com/";
    const size_t length = wcslen(kSite);
    if (url.size() < length || _wcsnicmp(url.c_str(), kSite, length) != 0) return false;
    path = url.substr(length - 1);
    return true;
}

// One GET that does not follow redirects. Gives the status and, for a redirect, the address it points to.
bool Ask(HINTERNET session, const std::wstring& path, DWORD& status, std::wstring& location, std::wstring& error)
{
    Internet connection, request;
    connection.h = WinHttpConnect(session, kHost, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (connection.h)
        request.h = WinHttpOpenRequest(connection.h, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
            WINHTTP_FLAG_SECURE);
    DWORD noRedirects = WINHTTP_DISABLE_REDIRECTS;
    if (!request.h || !WinHttpSetOption(request.h, WINHTTP_OPTION_DISABLE_FEATURE, &noRedirects, sizeof noRedirects) ||
        !WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        error = NetworkError(GetLastError());
        return false;
    }
    DWORD size = sizeof status;
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
            WINHTTP_NO_HEADER_INDEX)) {
        error = NetworkError(GetLastError());
        return false;
    }
    wchar_t where[1024] = L"";
    size = sizeof where;
    location.clear();
    if (WinHttpQueryHeaders(request.h, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, where, &size, WINHTTP_NO_HEADER_INDEX))
        location = where;
    return true;
}

bool LatestTag(std::wstring& tag, std::wstring& error)
{
    const std::wstring agent = std::wstring(L"PES2021SettingsPro/") + APP_VERSION;
    Internet session;
    // The proxy Windows is set to use, if any (Windows 8.1 and later; before that only the WinHTTP one).
    session.h = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) session.h = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) {
        error = NetworkError(GetLastError());
        return false;
    }
    WinHttpSetTimeouts(session.h, 8000, 8000, 8000, 8000);

    std::wstring path = kLatestPath;
    for (int hop = 0; hop < 4; hop++) {
        DWORD status = 0;
        std::wstring location;
        if (!Ask(session.h, path, status, location, error)) return false;
        if (status < 300 || status >= 400 || location.empty()) {
            // 200 is the list of releases itself: nothing has been released yet.
            error = status == 200 ? L"GitHub 上还没有发布过版本" : status == 404 ? L"GitHub 上找不到这个项目的发布页" : Fmt(L"GitHub 回答了 %lu", status);
            return false;
        }
        if (TagFromReleaseUrl(location, tag)) return true;
        // Sent on to another page of GitHub (the repository was renamed or moved): ask there.
        if (!GitHubPath(location, path)) {
            error = L"被转到了 GitHub 以外的地址";
            return false;
        }
    }
    error = L"GitHub 转了太多次";
    return false;
}

} // namespace

const wchar_t kReleasePage[] = L"https://github.com/KOUFU-DIY/PES2021-Setting-Pro/releases/latest";

bool ParseVersion(const std::wstring& text, AppVersion& v)
{
    v = AppVersion();
    size_t i = 0;
    while (i < text.size() && (text[i] == L' ' || text[i] == L'\t')) i++;
    if (i < text.size() && (text[i] == L'v' || text[i] == L'V')) i++;
    int parts = 0;
    for (;;) {
        if (parts == 4 || i >= text.size() || text[i] < L'0' || text[i] > L'9') return false;
        int value = 0, digits = 0;
        while (i < text.size() && text[i] >= L'0' && text[i] <= L'9') {
            if (++digits > 6) return false;
            value = value * 10 + (text[i++] - L'0');
        }
        v.part[parts++] = value;
        if (i < text.size() && text[i] == L'.') {
            i++;
            continue;
        }
        break;
    }
    // What may follow the number: nothing, or a suffix like "-beta" or "+build5", which is not looked at.
    while (i < text.size() && (text[i] == L' ' || text[i] == L'\t')) i++;
    return i == text.size() || text[i] == L'-' || text[i] == L'+';
}

int CompareVersion(const AppVersion& a, const AppVersion& b)
{
    for (int i = 0; i < 4; i++)
        if (a.part[i] != b.part[i]) return a.part[i] < b.part[i] ? -1 : 1;
    return 0;
}

std::wstring VersionText(const AppVersion& v)
{
    std::wstring text = Fmt(L"%d.%d.%d", v.part[0], v.part[1], v.part[2]);
    if (v.part[3]) text += Fmt(L".%d", v.part[3]);
    return text;
}

AppVersion ThisVersion()
{
    AppVersion v;
    v.part[0] = APP_VERSION_MAJOR;
    v.part[1] = APP_VERSION_MINOR;
    v.part[2] = APP_VERSION_PATCH;
    return v;
}

bool TagFromReleaseUrl(const std::wstring& url, std::wstring& tag)
{
    std::wstring path;
    if (!GitHubPath(url, path)) return false;
    const size_t mark = path.find(kTagMark);
    if (mark == std::wstring::npos) return false;
    const size_t start = mark + wcslen(kTagMark);
    const size_t end = path.find_first_of(L"/?#", start);
    tag = path.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
    return !tag.empty();
}

ReleaseCheck CheckRelease()
{
    ReleaseCheck r;
    std::wstring tag;
    if (!LatestTag(tag, r.error)) return r;
    if (!ParseVersion(tag, r.latest)) {
        r.error = L"最新发布的版本号看不懂（" + tag.substr(0, 40) + L"）";
        return r;
    }
    r.result = CompareVersion(r.latest, ThisVersion()) > 0 ? ReleaseCheck::Newer : ReleaseCheck::UpToDate;
    return r;
}

bool OpenReleasePage()
{
    // ShellExecute reports success with a value above 32.
    return (INT_PTR)ShellExecuteW(nullptr, L"open", kReleasePage, nullptr, nullptr, SW_SHOWNORMAL) > 32;
}
