#include "gamesave.h"
#include "settings.h"
#include <algorithm>
#include <wincrypt.h>

namespace {

const size_t kHashes = 0x100, kMetaAt = 0x140, kMetaSize = 0xD0, kBodyAt = 0x210;
const size_t kHash = 64;

bool Sha512(const uint8_t* data, size_t size, uint8_t out[kHash])
{
    HCRYPTPROV provider = 0;
    HCRYPTHASH hash = 0;
    DWORD length = kHash;
    bool ok = false;
    if (CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) {
        if (CryptCreateHash(provider, CALG_SHA_512, 0, 0, &hash)) {
            ok = CryptHashData(hash, data, (DWORD)size, 0) && CryptGetHashParam(hash, HP_HASHVAL, out, &length, 0) && length == kHash;
            CryptDestroyHash(hash);
        }
        CryptReleaseContext(provider, 0);
    }
    return ok;
}

bool Random(uint8_t* out, size_t size)
{
    HCRYPTPROV provider = 0;
    if (!CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) return false;
    const bool ok = CryptGenRandom(provider, (DWORD)size, out) != 0;
    CryptReleaseContext(provider, 0);
    return ok;
}

// The salt every save of this game carries: the SHA-512 of the product's name as UTF-16.
const uint8_t* MasterSalt()
{
    static uint8_t salt[kHash];
    static bool made = false;
    if (!made) {
        static const wchar_t kProduct[] = L"eFootball PES 2021 SEASON UPDATE";
        made = Sha512((const uint8_t*)kProduct, sizeof kProduct - sizeof(wchar_t), salt);
    }
    return salt;
}

// The Mersenne Twister, seeded from a key of 64 bytes the way the game does it.
class Twister {
public:
    explicit Twister(const uint8_t key64[kHash])
    {
        uint32_t key[16];
        memcpy(key, key64, sizeof key);
        mt_[0] = 0x012BD6AA;
        for (int i = 1; i < 624; i++) mt_[i] = 0x6C078965u * (mt_[i - 1] ^ (mt_[i - 1] >> 30)) + (uint32_t)i;
        int i = 1, j = 0;
        for (int n = 0; n < 624; n++) {
            const uint32_t p = mt_[i - 1];
            mt_[i] = (mt_[i] ^ ((p ^ (p >> 30)) * 0x0019660Du)) + key[j] + (uint32_t)j;
            j = (j + 1) & 15;
            if (++i >= 624) {
                mt_[0] = mt_[623];
                i = 1;
            }
        }
        for (int n = 0; n < 623; n++) {
            const uint32_t p = mt_[i - 1];
            mt_[i] = (mt_[i] ^ ((p ^ (p >> 30)) * 0x5D588B65u)) - (uint32_t)i;
            if (++i >= 624) {
                mt_[0] = mt_[623];
                i = 1;
            }
        }
        mt_[0] = 0x80000000u;
        at_ = 624;
    }

    uint32_t Next()
    {
        if (at_ >= 624) {
            for (int k = 0; k < 624; k++) {
                const uint32_t y = (mt_[k] & 0x80000000u) | (mt_[(k + 1) % 624] & 0x7FFFFFFFu);
                mt_[k] = mt_[(k + 397) % 624] ^ (y >> 1) ^ ((y & 1) ? 0x9908B0DFu : 0);
            }
            at_ = 0;
        }
        uint32_t y = mt_[at_++];
        y ^= y >> 11;
        y ^= (y << 7) & 0x9D2C5680u;
        y ^= (y << 15) & 0xEFC60000u;
        y ^= y >> 18;
        return y;
    }

private:
    uint32_t mt_[624];
    int at_;
};

uint32_t Rol(uint32_t v, int s) { return (v << s) | (v >> (32 - s)); }
uint32_t Ror(uint32_t v, int s) { return (v >> s) | (v << (32 - s)); }

// The game's stream cipher: the same call encrypts and decrypts. in and out may be the same.
void Crypt(const uint8_t key[kHash], const uint8_t* in, uint8_t* out, size_t size)
{
    Twister mt(key);
    uint32_t w0 = mt.Next(), w1 = mt.Next(), w2 = mt.Next(), w3 = mt.Next();
    const size_t words = size / 4;
    for (size_t i = 0; i < words; i++) {
        uint32_t s;
        memcpy(&s, in + 4 * i, 4);
        const uint32_t w4 = mt.Next();
        const uint32_t o = s ^ w0 ^ w1 ^ w2 ^ w3 ^ w4;
        memcpy(out + 4 * i, &o, 4);
        w0 = Ror(w1, 15);
        w1 = Rol(w2, 11);
        w2 = Rol(w3, 7);
        w3 = Ror(w4, 13);
    }
    if (const size_t rest = size & 3) {
        const uint32_t stream = w0 ^ w1 ^ w2 ^ w3 ^ mt.Next();
        uint8_t bytes[4];
        memcpy(bytes, &stream, 4);
        for (size_t j = 0; j < rest; j++) out[words * 4 + j] = in[words * 4 + j] ^ bytes[j];
    }
}

void Xor(uint8_t out[kHash], const uint8_t a[kHash], const uint8_t b[kHash])
{
    for (size_t i = 0; i < kHash; i++) out[i] = a[i] ^ b[i];
}

// The key of one part of the file: the file's key with a number mixed into each of its eight 64-bit words.
void PartKey(uint8_t out[kHash], const uint8_t key[kHash], uint8_t number)
{
    memcpy(out, key, kHash);
    for (size_t i = 0; i < kHash; i += 8) out[i] ^= number;
}

uint32_t U32(const uint8_t* p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

} // namespace

bool DecodeSave(const std::vector<uint8_t>& file, GameSave& save, std::wstring& err)
{
    save = GameSave();
    if (file.size() < kBodyAt) {
        err = L"文件太小，不是存档";
        return false;
    }
    // The hashes of the four sections are encrypted with the hash of the header, which stands in the clear.
    const uint8_t* metaHash = file.data() + kHashes;
    uint8_t key[kHash], hashes[kHashes];
    Xor(key, metaHash, MasterSalt());
    Crypt(key, file.data(), hashes, kHashes);

    // The key of everything else is all five hashes together.
    uint8_t fileKey[kHash], partKey[kHash], check[kHash];
    memcpy(fileKey, metaHash, kHash);
    for (int i = 0; i < 4; i++) Xor(fileKey, fileKey, hashes + i * kHash);

    save.meta.resize(kMetaSize);
    PartKey(partKey, fileKey, (uint8_t)kMetaSize);
    Crypt(partKey, file.data() + kMetaAt, save.meta.data(), kMetaSize);
    if (!Sha512(save.meta.data(), kMetaSize, check) || memcmp(check, metaHash, kHash) != 0 || memcmp(save.meta.data(), MasterSalt(), kHash) != 0) {
        err = L"不是这个游戏的存档，或者文件已经损坏";
        return false;
    }
    // The lengths stand in the order 2, 1, 0, 3 - the last one in characters of two bytes.
    const size_t sizes[4] = { U32(&save.meta[0x48]), U32(&save.meta[0x44]), U32(&save.meta[0x40]), (size_t)U32(&save.meta[0x4C]) * 2 };
    if (kBodyAt + sizes[0] + sizes[1] + sizes[2] + sizes[3] != file.size()) {
        err = L"存档里记的长度和文件大小对不上";
        return false;
    }
    size_t at = kBodyAt;
    static const uint8_t kNone[kHash] = {};
    for (int i = 0; i < 4; i++) {
        const uint8_t* expect = hashes + i * kHash;
        if (!sizes[i]) {
            if (memcmp(expect, kNone, kHash) != 0) {
                err = L"存档的校验对不上";
                return false;
            }
            continue;
        }
        save.section[i].resize(sizes[i]);
        PartKey(partKey, fileKey, (uint8_t)i);
        Crypt(partKey, file.data() + at, save.section[i].data(), sizes[i]);
        if (!Sha512(save.section[i].data(), sizes[i], check) || memcmp(check, expect, kHash) != 0) {
            err = L"存档的校验对不上";
            return false;
        }
        at += sizes[i];
    }
    return true;
}

std::vector<uint8_t> EncodeSave(const GameSave& save, bool freshSalt)
{
    std::vector<uint8_t> meta = save.meta;
    meta.resize(kMetaSize);
    memcpy(meta.data(), MasterSalt(), kHash);
    const uint32_t lengths[4] = { (uint32_t)save.section[2].size(), (uint32_t)save.section[1].size(), (uint32_t)save.section[0].size(),
                                  (uint32_t)(save.section[3].size() / 2) };
    memcpy(&meta[0x40], lengths, sizeof lengths);
    if (freshSalt) Random(&meta[0x50], kHash);

    uint8_t hashes[kHashes] = {}, metaHash[kHash], fileKey[kHash], key[kHash];
    bool hashed = Sha512(meta.data(), kMetaSize, metaHash);
    for (int i = 0; i < 4; i++)
        if (!save.section[i].empty()) hashed = Sha512(save.section[i].data(), save.section[i].size(), hashes + i * kHash) && hashed;
    if (!hashed) return std::vector<uint8_t>();
    memcpy(fileKey, metaHash, kHash);
    for (int i = 0; i < 4; i++) Xor(fileKey, fileKey, hashes + i * kHash);

    size_t size = kBodyAt;
    for (int i = 0; i < 4; i++) size += save.section[i].size();
    std::vector<uint8_t> file(size);
    Xor(key, metaHash, MasterSalt());
    Crypt(key, hashes, file.data(), kHashes);
    memcpy(file.data() + kHashes, metaHash, kHash);
    PartKey(key, fileKey, (uint8_t)kMetaSize);
    Crypt(key, meta.data(), file.data() + kMetaAt, kMetaSize);
    size_t at = kBodyAt;
    for (int i = 0; i < 4; i++) {
        if (save.section[i].empty()) continue;
        PartKey(key, fileKey, (uint8_t)i);
        Crypt(key, save.section[i].data(), file.data() + at, save.section[i].size());
        at += save.section[i].size();
    }
    return file;
}

uint8_t* SystemBlock(GameSave& save)
{
    // The data section begins with a header of its own: the kind of save (0x10 = system), the length of this
    // header, the length of what follows.
    const size_t kHeader = 0x50;
    std::vector<uint8_t>& data = save.section[2];
    if (data.size() != kHeader + kSystemSize || U32(&data[0]) != 0x10 || U32(&data[4]) != kHeader || U32(&data[8]) != kSystemSize) return nullptr;
    return data.data() + kHeader;
}

std::vector<std::wstring> FindSystemSaves(const std::wstring& settingsFile)
{
    const size_t slash = settingsFile.find_last_of(L"\\/");
    const std::wstring root = slash == std::wstring::npos ? L"" : settingsFile.substr(0, slash + 1);
    std::vector<std::pair<uint64_t, std::wstring>> found;
    WIN32_FIND_DATAW entry;
    HANDLE find = FindFirstFileW((root + L"*").c_str(), &entry);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || entry.cFileName[0] == L'.') continue;
            const std::wstring path = root + entry.cFileName + L"\\save\\SYSTEM00000000";
            if (const uint64_t written = FileWriteTime(path)) found.emplace_back(written, path);
        } while (FindNextFileW(find, &entry));
        FindClose(find);
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<std::wstring> paths;
    for (const auto& f : found) paths.push_back(f.second);
    return paths;
}

bool ReadWholeFile(const std::wstring& path, std::vector<uint8_t>& data)
{
    data.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size = {};
    DWORD got = 0;
    bool ok = GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < (64 << 20);
    if (ok) {
        data.resize((size_t)size.QuadPart);
        ok = ReadFile(h, data.data(), (DWORD)data.size(), &got, nullptr) && got == data.size();
    }
    CloseHandle(h);
    if (!ok) data.clear();
    return ok;
}

bool WriteSaveFile(const std::wstring& path, const std::vector<uint8_t>& data, bool backup, std::wstring& err)
{
    if (backup && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        CopyFileW(path.c_str(), (path + L".orig.bak").c_str(), TRUE);       // only the first time
        if (!CopyFileW(path.c_str(), (path + L".bak").c_str(), FALSE)) {
            err = L"无法备份原来的存档：" + WinErr(GetLastError());
            return false;
        }
    }
    const std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = L"无法写入存档：" + WinErr(GetLastError());
        return false;
    }
    DWORD put = 0;
    bool ok = WriteFile(h, data.data(), (DWORD)data.size(), &put, nullptr) && put == data.size();
    DWORD e = GetLastError();
    CloseHandle(h);
    if (ok) {
        ok = MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
        e = GetLastError();
    }
    if (!ok) {
        DeleteFileW(tmp.c_str());
        err = L"无法写入存档：" + WinErr(e);
        return false;
    }
    std::vector<uint8_t> written;
    if (!ReadWholeFile(path, written) || written != data) {
        err = L"存档写进去了，但读回来的内容不对";
        return false;
    }
    return true;
}
