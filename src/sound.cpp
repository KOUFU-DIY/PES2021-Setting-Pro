#include "sound.h"
#include <mmdeviceapi.h>
#include <objbase.h>
#include <propidl.h>

namespace {

// The device enumerator of Windows' sound system, and the two things asked about a device: its name, and the
// name of what it sits on (for a pad: the pad's). Written out here, so that no library has to bring them.
const CLSID kEnumeratorClass = { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
const IID kEnumeratorId = { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
const PROPERTYKEY kDeviceName = { { 0xA45C254E, 0xDF1C, 0x4EFD, { 0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0 } }, 14 };
const PROPERTYKEY kAdapterName = { { 0x026E516E, 0xB814, 0x414B, { 0x83, 0xCD, 0x85, 0x6D, 0x6F, 0xEF, 0x48, 0x22 } }, 2 };

// The interface Windows' own sound settings use to choose the default device. It is not in the SDK; this is
// the definition programs have used since Windows 7. Only SetDefaultEndpoint is called; the others are there
// to keep it in its place.
struct IPolicyConfig : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR deviceId, ERole role) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};
const CLSID kPolicyConfigClass = { 0x870AF99C, 0x171D, 0x4F9E, { 0xAF, 0x0D, 0xE6, 0x3D, 0xF4, 0x0C, 0x2B, 0xC9 } };
const IID kPolicyConfigId = { 0xF8679F50, 0x850A, 0x41CF, { 0x9C, 0x72, 0x43, 0x0F, 0x29, 0x02, 0x90, 0xC8 } };

// COM for as long as this lives; left alone when the thread has it set up already in its own way.
struct Com {
    HRESULT hr;
    Com() : hr(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}
    ~Com()
    {
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};

std::wstring TextOf(IMMDevice* device, const PROPERTYKEY& key)
{
    std::wstring out;
    IPropertyStore* store = nullptr;
    if (FAILED(device->OpenPropertyStore(STGM_READ, &store)) || !store) return out;
    PROPVARIANT value;
    PropVariantInit(&value);
    if (SUCCEEDED(store->GetValue(key, &value)) && value.vt == VT_LPWSTR && value.pwszVal) out = value.pwszVal;
    PropVariantClear(&value);
    store->Release();
    return out;
}

std::wstring IdOf(IMMDevice* device)
{
    std::wstring out;
    LPWSTR id = nullptr;
    if (SUCCEEDED(device->GetId(&id)) && id) {
        out = id;
        CoTaskMemFree(id);
    }
    return out;
}

} // namespace

bool SoundTaken::Same(const SoundTaken& o) const
{
    for (int f = 0; f < 2; f++) {
        if (taken[f] != o.taken[f] || pad[f] != o.pad[f] || others[f].size() != o.others[f].size()) return false;
        for (size_t i = 0; i < others[f].size(); i++)
            if (others[f][i].id != o.others[f][i].id || others[f][i].name != o.others[f][i].name) return false;
    }
    return true;
}

bool ReadSoundTaken(SoundTaken& out)
{
    out = SoundTaken();
    Com com;
    IMMDeviceEnumerator* all = nullptr;
    if (FAILED(CoCreateInstance(kEnumeratorClass, nullptr, CLSCTX_ALL, kEnumeratorId, (void**)&all)) || !all) return false;
    const EDataFlow flows[2] = { eRender, eCapture };
    for (int f = 0; f < 2; f++) {
        std::wstring chosen;
        IMMDevice* device = nullptr;
        if (SUCCEEDED(all->GetDefaultAudioEndpoint(flows[f], eConsole, &device)) && device) {
            chosen = IdOf(device);
            device->Release();
        }
        IMMDeviceCollection* list = nullptr;
        if (FAILED(all->EnumAudioEndpoints(flows[f], DEVICE_STATE_ACTIVE, &list)) || !list) continue;
        UINT count = 0;
        list->GetCount(&count);
        for (UINT i = 0; i < count; i++) {
            device = nullptr;
            if (FAILED(list->Item(i, &device)) || !device) continue;
            SoundDevice d;
            d.id = IdOf(device);
            d.name = TextOf(device, kDeviceName);
            // What a pad's sound devices sit on carries the pad's name: "DualSense Wireless Controller", and
            // plain "Wireless Controller" for the PS4 pad.
            const std::wstring on = TextOf(device, kAdapterName);
            const bool pad = on.find(L"Wireless Controller") != std::wstring::npos || on.find(L"DualSense") != std::wstring::npos;
            if (!pad) {
                out.others[f].push_back(d);
            } else if (d.id == chosen) {
                out.taken[f] = true;
                out.pad[f] = d.name;
            }
            device->Release();
        }
        list->Release();
    }
    all->Release();
    return true;
}

bool SetDefaultSound(const std::wstring& id, unsigned long& error)
{
    Com com;
    IPolicyConfig* config = nullptr;
    HRESULT hr = CoCreateInstance(kPolicyConfigClass, nullptr, CLSCTX_ALL, kPolicyConfigId, (void**)&config);
    if (SUCCEEDED(hr) && config) {
        // For what plays by itself, for media and for calls: the three things a device can be the default for.
        const ERole roles[3] = { eConsole, eMultimedia, eCommunications };
        for (const ERole role : roles) {
            hr = config->SetDefaultEndpoint(id.c_str(), role);
            if (FAILED(hr)) break;
        }
        config->Release();
    }
    error = (unsigned long)hr;
    return SUCCEEDED(hr);
}
