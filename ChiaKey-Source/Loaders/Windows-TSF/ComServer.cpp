#include <Windows.h>
#include <msctf.h>

#include <iterator>
#include <new>
#include <string>

#include "Guids.h"
#include "ModuleState.h"
#include "TextService.h"
#include "ReloadableTextService.h"

using namespace ChiaKey::WindowsTsf;

HMODULE ChiaKey::WindowsTsf::g_module = nullptr;
std::atomic<long> ChiaKey::WindowsTsf::g_objectCount{0};
std::atomic<long> ChiaKey::WindowsTsf::g_serverLocks{0};

namespace {

std::wstring ModulePath() {
    wchar_t path[32768]{};
    const DWORD length =
        GetModuleFileNameW(g_module, path, static_cast<DWORD>(std::size(path)));
    return length && length < std::size(path) ? std::wstring(path, length) : std::wstring();
}

// On ARM64 Windows ChiaKeyTsf.dll is an ARM64X forwarder to ChiaKeyTsfArm64.dll and
// ChiaKeyTsfX64.dll, so that native and emulated x64 applications, which share one COM
// registration, each load their own build. This is that build's file name when this module
// is one of the two, and empty otherwise.
std::wstring ForwardedName(const std::wstring& path) {
    const size_t separator = path.find_last_of(L'\\');
    const std::wstring name = separator == std::wstring::npos ? path : path.substr(separator + 1);
    return _wcsicmp(name.c_str(), L"ChiaKeyTsfArm64.dll") && _wcsicmp(name.c_str(), L"ChiaKeyTsfX64.dll")
        ? std::wstring() : name;
}

bool FileExists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// The path COM and BackendPathV1 name for this module: the forwarder beside a forwarded
// build (registering through the forwarder runs this in one of the two), else the module.
std::wstring ComServerPath() {
    const std::wstring modulePath = ModulePath();
    if (ForwardedName(modulePath).empty()) return modulePath;
    const std::wstring forwarder =
        modulePath.substr(0, modulePath.find_last_of(L'\\') + 1) + L"ChiaKeyTsf.dll";
    return FileExists(forwarder) ? forwarder : modulePath;
}

HRESULT CreateLocalService(ITfTextInputProcessorEx** service, std::wstring* revision) {
    // compared with BackendPathV1, so the forwarder's path when that is how it was reached
    if (revision) *revision = ComServerPath();
    // Window classes and outstanding TSF objects can outlive an activation.
    // Keep their code mapped; upgrades release sessions, not executable pages.
    HMODULE pinned = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(g_module), &pinned))
        return HRESULT_FROM_WIN32(GetLastError());
    return TextService::CreateInstance(nullptr, IID_ITfTextInputProcessorEx,
                                       reinterpret_cast<void**>(service));
}

std::wstring PublishedBackendPath() {
    wchar_t path[32768]{};
    DWORD bytes = sizeof(path);
    // Use the machine registration and the caller's native registry view:
    // x86 applications must load the x86 backend, including on x64 Windows.
    // The installer publishes this only after ALL version files are copied.
    // COM registration alone can point at an incompletely installed version.
    const LSTATUS read = RegGetValueW(HKEY_LOCAL_MACHINE, L"Software\\ChiaKey\\Tsf",
                                      L"BackendPathV1",
                                      RRF_RT_REG_SZ, nullptr, path, &bytes);
    if (read != ERROR_SUCCESS) return {};
    if (wcslen(path) < 3 || path[1] != L':' || path[2] != L'\\') return {};
    return path;
}

HRESULT CreateLatestService(ITfTextInputProcessorEx** service, std::wstring* revision) {
    *service = nullptr;
    const auto path = PublishedBackendPath();
    if (path.empty()) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    // A forwarder reaches its target by name, and a module of that name (this version's,
    // pinned) is already loaded here, so loading the new forwarder would give the old code.
    // Load the new version's own build by its full path instead.
    std::wstring target = path;
    const std::wstring forwarded = ForwardedName(ModulePath());
    if (!forwarded.empty()) {
        const std::wstring sibling = path.substr(0, path.find_last_of(L'\\') + 1) + forwarded;
        if (FileExists(sibling)) target = sibling;
    }
    // A removed volume / interrupted update must not display a loader error
    // dialog inside the typing application's UI thread.
    DWORD previousMode = 0;
    const BOOL modeChanged = SetThreadErrorMode(GetThreadErrorMode() | SEM_FAILCRITICALERRORS,
                                                &previousMode);
    HMODULE module = LoadLibraryExW(target.c_str(), nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    const DWORD loadError = GetLastError();
    if (modeChanged) SetThreadErrorMode(previousMode, nullptr);
    if (!module) return HRESULT_FROM_WIN32(loadError);
    using Factory = HRESULT (WINAPI*)(ITfTextInputProcessorEx**);
    // Versioned entry point is the loader/backend ABI. Do not call the COM
    // factory here: it would create another loader recursively.
    const auto create = reinterpret_cast<Factory>(GetProcAddress(module, "ChiaKeyCreateTextServiceV1"));
    const HRESULT hr = create ? create(service) : HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    if (SUCCEEDED(hr) && revision) *revision = path;
    FreeLibrary(module); // successful factory pins its own module
    return hr;
}

class ClassFactory final : public IClassFactory {
public:
    ClassFactory() { ++g_objectCount; }

    STDMETHODIMP QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_INVALIDARG;
        *object = nullptr;
        if (iid == IID_IUnknown || iid == IID_IClassFactory) {
            *object = static_cast<IClassFactory*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
    STDMETHODIMP_(ULONG) Release() override {
        const ULONG remaining = --references_;
        if (!remaining) delete this;
        return remaining;
    }
    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID iid, void** object) override {
        return CreateReloadableTextService(outer, iid, object, CreateLatestService, CreateLocalService,
                                            PublishedBackendPath);
    }
    STDMETHODIMP LockServer(BOOL lock) override {
        lock ? ++g_serverLocks : --g_serverLocks;
        return S_OK;
    }

private:
    ~ClassFactory() { --g_objectCount; }
    std::atomic<ULONG> references_{1};
};

std::wstring GuidString(REFGUID guid) {
    wchar_t text[40]{};
    return StringFromGUID2(guid, text, static_cast<int>(std::size(text))) ? text : L"";
}

HRESULT SetRegistryString(HKEY root, const std::wstring& keyPath,
                          const wchar_t* valueName, const std::wstring& value) {
    HKEY key = nullptr;
    const LONG opened = RegCreateKeyExW(root, keyPath.c_str(), 0, nullptr, 0, KEY_WRITE,
                                        nullptr, &key, nullptr);
    if (opened != ERROR_SUCCESS) return HRESULT_FROM_WIN32(opened);
    const LONG written = RegSetValueExW(
        key, valueName, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
        static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return HRESULT_FROM_WIN32(written);
}

HRESULT RegisterComServer() {
    const std::wstring modulePath = ComServerPath();
    if (modulePath.empty()) return HRESULT_FROM_WIN32(GetLastError());

    const std::wstring classKey = L"CLSID\\" + GuidString(kTextServiceClsid);
    HRESULT result =
        SetRegistryString(HKEY_CLASSES_ROOT, classKey, nullptr, kTextServiceDescription);
    if (FAILED(result)) return result;
    result = SetRegistryString(HKEY_CLASSES_ROOT, classKey + L"\\InprocServer32", nullptr,
                               modulePath);
    if (FAILED(result)) return result;
    return SetRegistryString(HKEY_CLASSES_ROOT, classKey + L"\\InprocServer32",
                             L"ThreadingModel", kThreadingModel);
}

void UnregisterComServer() {
    const std::wstring classKey = L"CLSID\\" + GuidString(kTextServiceClsid);
    RegDeleteTreeW(HKEY_CLASSES_ROOT, classKey.c_str());
}

HRESULT RegisterProfile() {
    const std::wstring modulePath = ModulePath();
    if (modulePath.empty()) return HRESULT_FROM_WIN32(GetLastError());

    ITfInputProcessorProfileMgr* profiles = nullptr;
    HRESULT result = CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr,
                                      CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&profiles));
    if (FAILED(result)) return result;
    result = profiles->RegisterProfile(
        kTextServiceClsid, kTraditionalChineseLangId, kTraditionalChineseProfileGuid,
        kTextServiceDescription, static_cast<ULONG>(wcslen(kTextServiceDescription)),
        modulePath.c_str(), static_cast<ULONG>(modulePath.size()), 0, nullptr, 0, TRUE, 0);
    profiles->Release();
    return result;
}

void UnregisterProfile() {
    ITfInputProcessorProfileMgr* profiles = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr,
                                   CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&profiles)))) {
        profiles->UnregisterProfile(kTextServiceClsid, kTraditionalChineseLangId,
                                    kTraditionalChineseProfileGuid, 0);
        profiles->Release();
    }
    // the profile goes above; this takes the text service's own CTF\TIP key with it
    ITfInputProcessorProfiles* service = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr,
                                   CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&service)))) {
        service->Unregister(kTextServiceClsid);
        service->Release();
    }
}

// immersive support is what lets Start/Search and Store apps load the TIP; COM-less lets
// it run in applications that never initialize COM (the TIP itself calls no CoCreateInstance)
const GUID kCategories[] = {
    GUID_TFCAT_TIP_KEYBOARD,
    GUID_TFCAT_DISPLAYATTRIBUTEPROVIDER,
    GUID_TFCAT_TIPCAP_INPUTMODECOMPARTMENT,
    GUID_TFCAT_TIPCAP_SYSTRAYSUPPORT,
    GUID_TFCAT_TIPCAP_IMMERSIVESUPPORT,
    GUID_TFCAT_TIPCAP_UIELEMENTENABLED,
    GUID_TFCAT_TIPCAP_COMLESS,
};

HRESULT RegisterCategories() {
    ITfCategoryMgr* manager = nullptr;
    HRESULT result = CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&manager));
    if (FAILED(result)) return result;
    for (const GUID& category : kCategories) {
        result = manager->RegisterCategory(kTextServiceClsid, category, kTextServiceClsid);
        if (FAILED(result)) break;
    }
    manager->Release();
    return result;
}

void UnregisterCategories() {
    ITfCategoryMgr* manager = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&manager)))) {
        for (const GUID& category : kCategories) {
            manager->UnregisterCategory(kTextServiceClsid, category, kTextServiceClsid);
        }
        manager->Release();
    }
}

class ComScope final {
public:
    ComScope() : result_(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}
    ~ComScope() {
        if (SUCCEEDED(result_)) CoUninitialize();
    }
    HRESULT result() const { return result_ == RPC_E_CHANGED_MODE ? S_OK : result_; }

private:
    HRESULT result_;
};

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = module;
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}

extern "C" HRESULT __stdcall DllCanUnloadNow() {
    return g_objectCount.load() == 0 && g_serverLocks.load() == 0 ? S_OK : S_FALSE;
}

extern "C" HRESULT __stdcall ChiaKeyCreateTextServiceV1(ITfTextInputProcessorEx** service) {
    if (!service) return E_INVALIDARG;
    *service = nullptr;
    return CreateLocalService(service, nullptr);
}

extern "C" HRESULT __stdcall DllGetClassObject(REFCLSID clsid, REFIID iid, void** object) {
    if (!object) return E_INVALIDARG;
    *object = nullptr;
    if (clsid != kTextServiceClsid) return CLASS_E_CLASSNOTAVAILABLE;
    auto* factory = new (std::nothrow) ClassFactory();
    if (!factory) return E_OUTOFMEMORY;
    const HRESULT result = factory->QueryInterface(iid, object);
    factory->Release();
    return result;
}

extern "C" HRESULT __stdcall DllRegisterServer() {
    ComScope com;
    HRESULT result = com.result();
    if (FAILED(result)) return result;
    result = RegisterComServer();
    if (FAILED(result)) return result;
    result = RegisterProfile();
    if (FAILED(result)) {
        UnregisterComServer();
        return result;
    }
    result = RegisterCategories();
    if (FAILED(result)) {
        UnregisterProfile();
        UnregisterComServer();
    }
    return result;
}

extern "C" HRESULT __stdcall DllUnregisterServer() {
    ComScope com;
    if (FAILED(com.result())) return com.result();
    UnregisterCategories();
    UnregisterProfile();
    UnregisterComServer();
    return S_OK;
}
