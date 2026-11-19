// COM entry points and TSF registration (regsvr32 / regsvr32 /u,
// elevated).

#include <msctf.h>
#include <windows.h>

#include <new>
#include <string>
#include <vector>

#include "../Common/CrtReports.h"
#include "../Common/EtwLogSink.h"
#include "../Common/Log.h"
#include "../Common/VersionStamp.h"
#include "Guids.h"
#include "Resource.h"
#include "TextService.h"

LONG g_moduleRefCount = 0;
HMODULE g_module = nullptr;

namespace {

using MacishType::Windows::LogHex;
using MacishType::Windows::TextService;
using MacishType::Windows::VersionFull;

constexpr LANGID c_ProfileLangId = 0x0404; // zh-TW
constexpr wchar_t c_ProfileDescription[] = L"MacishType";
// A negative icon index selects a resource id rather than an ordinal.
constexpr ULONG c_ProfileIconIndex = static_cast<ULONG>(-IDI_PROFILE);

class ClassFactory : public IClassFactory {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void **object) override {
        if (object == nullptr) {
            return E_INVALIDARG;
        }
        if (IsEqualIID(riid, IID_IUnknown) ||
            IsEqualIID(riid, IID_IClassFactory)) {
            *object = static_cast<IClassFactory *>(this);
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    // Static lifetime; module lifetime is g_moduleRefCount's.
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }

    STDMETHODIMP CreateInstance(IUnknown *outer, REFIID riid,
                                void **object) override {
        if (object == nullptr) {
            return E_INVALIDARG;
        }
        *object = nullptr;
        if (outer != nullptr) {
            return CLASS_E_NOAGGREGATION;
        }
        auto *service = new (std::nothrow) TextService();
        if (service == nullptr) {
            return E_OUTOFMEMORY;
        }
        HRESULT hr = service->QueryInterface(riid, object);
        service->Release();
        return hr;
    }

    STDMETHODIMP LockServer(BOOL lock) override {
        if (lock) {
            InterlockedIncrement(&g_moduleRefCount);
        } else {
            InterlockedDecrement(&g_moduleRefCount);
        }
        return S_OK;
    }
};

ClassFactory g_classFactory;

std::wstring modulePath() {
    wchar_t path[MAX_PATH] = L"";
    GetModuleFileNameW(g_module, path, MAX_PATH);
    return path;
}

std::wstring guidString(REFGUID guid) {
    wchar_t text[64] = L"";
    StringFromGUID2(guid, text, 64);
    return text;
}

HRESULT registerComServer() {
    std::wstring keyPath =
        L"SOFTWARE\\Classes\\CLSID\\" + guidString(c_TipClsid);
    HKEY classKey = nullptr;
    LSTATUS status =
        RegCreateKeyExW(HKEY_LOCAL_MACHINE, keyPath.c_str(), 0, nullptr, 0,
                        KEY_WRITE, nullptr, &classKey, nullptr);
    if (status != ERROR_SUCCESS) {
        return HRESULT_FROM_WIN32(status);
    }
    RegSetValueExW(classKey, nullptr, 0, REG_SZ,
                   reinterpret_cast<const BYTE *>(c_ProfileDescription),
                   sizeof(c_ProfileDescription));
    HKEY serverKey = nullptr;
    status = RegCreateKeyExW(classKey, L"InprocServer32", 0, nullptr, 0,
                             KEY_WRITE, nullptr, &serverKey, nullptr);
    if (status == ERROR_SUCCESS) {
        std::wstring path = modulePath();
        RegSetValueExW(serverKey, nullptr, 0, REG_SZ,
                       reinterpret_cast<const BYTE *>(path.c_str()),
                       static_cast<DWORD>((path.size() + 1) *
                                          sizeof(wchar_t)));
        constexpr wchar_t c_Model[] = L"Apartment";
        RegSetValueExW(serverKey, L"ThreadingModel", 0, REG_SZ,
                       reinterpret_cast<const BYTE *>(c_Model), sizeof(c_Model));
        RegCloseKey(serverKey);
    }
    RegCloseKey(classKey);
    return status == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(status);
}

void unregisterComServer() {
    std::wstring keyPath =
        L"SOFTWARE\\Classes\\CLSID\\" + guidString(c_TipClsid);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, keyPath.c_str());
}

// The COM server is registered once per registry view, but the language
// profile is a single node both views share, and RegisterProfile stamps it
// with the calling module's path. The 32-bit copy on a 64-bit system would
// therefore only overwrite the native copy's values with its own; it leaves
// the profile alone and registers just the COM server. Every other case
// registers, a 32-bit system included, where this is the only copy there
// is -- a redundant write costs less than no profile at all. The test is on
// the process because a 32-bit DLL can only be loaded by the 32-bit
// regsvr32, which is the one running under WOW64.
bool isWowCopy() {
    USHORT process = IMAGE_FILE_MACHINE_UNKNOWN;
    USHORT native = IMAGE_FILE_MACHINE_UNKNOWN;
    if (!IsWow64Process2(GetCurrentProcess(), &process, &native)) {
        return false;
    }
    return process == IMAGE_FILE_MACHINE_I386 &&
           native != IMAGE_FILE_MACHINE_I386;
}

HRESULT registerProfile() {
    ITfInputProcessorProfileMgr *profileMgr = nullptr;
    HRESULT hr = CoCreateInstance(
        CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
        IID_ITfInputProcessorProfileMgr,
        reinterpret_cast<void **>(&profileMgr));
    if (FAILED(hr)) {
        return hr;
    }
    std::wstring iconPath = modulePath();
    // Not enabled by default: that would put the profile in the input
    // switcher of every user of the language, though not in their keyboard
    // list in Settings, so they could not remove it there either. Adding it
    // to a user's list enables it for that user.
    hr = profileMgr->RegisterProfile(
        c_TipClsid, c_ProfileLangId, c_ProfileGuid, c_ProfileDescription,
        static_cast<ULONG>(wcslen(c_ProfileDescription)), iconPath.c_str(),
        static_cast<ULONG>(iconPath.size()), c_ProfileIconIndex, nullptr, 0,
        FALSE, 0);
    profileMgr->Release();
    return hr;
}

void unregisterProfile() {
    ITfInputProcessorProfileMgr *profileMgr = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr,
                                   CLSCTX_INPROC_SERVER,
                                   IID_ITfInputProcessorProfileMgr,
                                   reinterpret_cast<void **>(&profileMgr)))) {
        profileMgr->UnregisterProfile(c_TipClsid, c_ProfileLangId, c_ProfileGuid,
                                      0);
        profileMgr->Release();
    }
}

const GUID *c_Categories[] = {
    &GUID_TFCAT_TIP_KEYBOARD,
    &GUID_TFCAT_TIPCAP_IMMERSIVESUPPORT,
    &GUID_TFCAT_TIPCAP_SYSTRAYSUPPORT,
    &GUID_TFCAT_TIPCAP_UIELEMENTENABLED,
    &GUID_TFCAT_TIPCAP_INPUTMODECOMPARTMENT,
    &GUID_TFCAT_DISPLAYATTRIBUTEPROVIDER,
};

// What the registry holds for the text service rather than c_Categories:
// a category an earlier build declared and this one does not stays
// registered otherwise, and TSF goes on treating it as declared.
std::vector<GUID> registeredCategories(ITfCategoryMgr *categoryMgr) {
    std::vector<GUID> categories;
    IEnumGUID *registered = nullptr;
    if (FAILED(categoryMgr->EnumCategoriesInItem(c_TipClsid, &registered)) ||
        registered == nullptr) {
        for (const GUID *category : c_Categories) {
            categories.push_back(*category);
        }
        return categories;
    }
    GUID category;
    ULONG fetched = 0;
    while (registered->Next(1, &category, &fetched) == S_OK && fetched == 1) {
        categories.push_back(category);
    }
    registered->Release();
    return categories;
}

HRESULT registerCategories(bool doRegister) {
    ITfCategoryMgr *categoryMgr = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_TF_CategoryMgr, nullptr,
                                  CLSCTX_INPROC_SERVER, IID_ITfCategoryMgr,
                                  reinterpret_cast<void **>(&categoryMgr));
    if (FAILED(hr)) {
        return hr;
    }
    if (doRegister) {
        for (const GUID *category : c_Categories) {
            hr = categoryMgr->RegisterCategory(c_TipClsid, *category,
                                               c_TipClsid);
            if (FAILED(hr)) {
                break;
            }
        }
    } else {
        for (const GUID &category : registeredCategories(categoryMgr)) {
            categoryMgr->UnregisterCategory(c_TipClsid, category, c_TipClsid);
        }
    }
    categoryMgr->Release();
    return hr;
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = instance;
        DisableThreadLibraryCalls(instance);
        // Only a pointer write; the ETW provider itself registers on the
        // first logging call, because EventRegister must not run under the
        // loader lock.
        MacishType::Windows::InstallEtwLogSink();
        MacishType::Windows::RouteCrtReportsToLog();
    } else if (reason == DLL_PROCESS_DETACH && reserved == nullptr) {
        // A real unload rather than process exit; see EtwLogSink.h for why
        // that distinction matters. EventUnregister, unlike EventRegister,
        // is safe here, and DisableThreadLibraryCalls does not suppress
        // this notification.
        MacishType::Windows::ShutdownEtwLogSink();
    }
    return TRUE;
}

STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, void **object) {
    if (object == nullptr) {
        return E_INVALIDARG;
    }
    if (!IsEqualCLSID(rclsid, c_TipClsid)) {
        *object = nullptr;
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    return g_classFactory.QueryInterface(riid, object);
}

STDAPI DllCanUnloadNow() { return g_moduleRefCount == 0 ? S_OK : S_FALSE; }

STDAPI DllUnregisterServer();

STDAPI DllRegisterServer() {
    const bool wowCopy = isWowCopy();
    HRESULT hr = registerComServer();
    if (SUCCEEDED(hr) && !wowCopy) {
        hr = registerProfile();
    }
    if (SUCCEEDED(hr)) {
        hr = registerCategories(true);
    }
    if (FAILED(hr)) {
        MACISHTYPE_ERROR() << "DllRegisterServer failed hr=" << LogHex(hr);
        DllUnregisterServer();
    } else {
        MACISHTYPE_NOTICE() << "DllRegisterServer done " << VersionFull()
                            << (wowCopy ? " (profile left to the native copy)"
                                        : "");
    }
    return hr;
}

STDAPI DllUnregisterServer() {
    registerCategories(false);
    // The shared profile is the native copy's in both directions.
    if (!isWowCopy()) {
        unregisterProfile();
    }
    unregisterComServer();
    MACISHTYPE_NOTICE() << "DllUnregisterServer done";
    return S_OK;
}
