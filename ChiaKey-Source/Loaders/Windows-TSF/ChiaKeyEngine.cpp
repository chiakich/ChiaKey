#include "ChiaKeyEngine.h"
#include "FrontendBehavior.h"

#include <AclAPI.h>
#include <ShlObj.h>
#include <sddl.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>

#include "Diagnostics.h"
#include "ChiaKeyCore/LexiconPackage.h"
#include "OVIMSmartMandarinSettings.h"
#include "OpenVanilla.h"
#include "PlainVanilla.h"
#include "Mandarin.h"
#include <sqlite3.h>

namespace ChiaKey::WindowsTsf {
namespace {

using OpenVanilla::OVKeyCode;
using OpenVanilla::OVKeyValueMap;
using OpenVanilla::OVPathHelper;
using OpenVanilla::PVPlistValue;
using OpenVanilla::PVPropertyList;

constexpr char kSmartMandarinPlist[] = "SmartMandarin.plist";
constexpr char kFrontendPlist[] = "Windows.plist";
// the phrase editor advances it on every commit (ChiaKeyUserPhraseCoordination.h)
constexpr char kUserPhrasesDirtyFlag[] = "SmartMandarinUserData.dirty";
constexpr char kUserDatabase[] = "SmartMandarinUserData.db";
// read by the settings app's background updater (UpdateService.V2TypedMarker)
constexpr char kV2TypedMarker[] = "LexiconV2Typed";
// in Preferences but not a module's: the rest are, user tables included
constexpr const wchar_t* kNonModulePlists[] = {
    L"SmartMandarin.plist", L"Windows.plist", L"Loader.plist", L"SymbolWindow.plist", L"StatusWindow.plist",
    L"SettingsWindow.plist",
};

bool BoolValue(OVKeyValueMap& map, const char* key, bool fallback) {
    return map.hasKey(key) ? map.isKeyTrue(key) : fallback;
}

std::string StringValue(OVKeyValueMap& map, const char* key, const std::string& fallback) {
    return map.hasKey(key) ? map.stringValueForKey(key) : fallback;
}

bool SameConfig(const ChiaKey::EngineConfig& a, const ChiaKey::EngineConfig& b) {
    return a.keyboardLayout == b.keyboardLayout &&
           a.candidateSelectionKeys == b.candidateSelectionKeys &&
           a.candidateCursorAtEndOfTargetBlock == b.candidateCursorAtEndOfTargetBlock &&
           a.showCandidateListWithSpace == b.showCandidateListWithSpace &&
           a.expandableCandidatePanel == b.expandableCandidatePanel &&
           a.horizontalCandidatePanel == b.horizontalCandidatePanel &&
           a.clearComposingTextWithEsc == b.clearComposingTextWithEsc &&
           a.shiftKeyAlwaysCommitUppercaseCharacters ==
               b.shiftKeyAlwaysCommitUppercaseCharacters &&
           a.backtickPunctuationPrefix == b.backtickPunctuationPrefix &&
           a.toneKeyReplacesPreviousTone == b.toneKeyReplacesPreviousTone &&
           a.punctuationWidth == b.punctuationWidth &&
           a.learningPaused == b.learningPaused &&
           a.composingTextBufferSize == b.composingTextBufferSize;
}

std::wstring Utf8ToWide(const std::string& text);

// A write time moves once per clock tick, about 15 ms, so a rewrite right after
// the engine's own can keep it; the size usually tells the two apart.
struct FileStamp {
    FILETIME time{};
    ULONGLONG size = 0;
};

FileStamp Stamp(const std::string& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    FileStamp stamp;
    if (!GetFileAttributesExW(Utf8ToWide(path).c_str(), GetFileExInfoStandard, &data)) {
        return stamp;
    }
    stamp.time = data.ftLastWriteTime;
    stamp.size = (static_cast<ULONGLONG>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    return stamp;
}

bool SameStamp(const FileStamp& a, const FileStamp& b) {
    return CompareFileTime(&a.time, &b.time) == 0 && a.size == b.size;
}

// one value for every module plist, so an edit, a new table's plist or a removal all show
ULONGLONG ModulePlistsStamp(const std::string& preferencesPath) {
    ULONGLONG stamp = 14695981039346656037ull;
    const auto mix = [&stamp](ULONGLONG value) {
        stamp = (stamp ^ value) * 1099511628211ull;
    };
    WIN32_FIND_DATAW found{};
    HANDLE search = FindFirstFileW((Utf8ToWide(preferencesPath) + L"\\*.plist").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return stamp;
    do {
        const bool skipped = std::any_of(
            std::begin(kNonModulePlists), std::end(kNonModulePlists),
            [&found](const wchar_t* name) { return _wcsicmp(name, found.cFileName) == 0; });
        if (skipped) continue;
        for (const wchar_t* character = found.cFileName; *character; ++character) mix(*character);
        mix((static_cast<ULONGLONG>(found.ftLastWriteTime.dwHighDateTime) << 32) |
            found.ftLastWriteTime.dwLowDateTime);
        mix((static_cast<ULONGLONG>(found.nFileSizeHigh) << 32) | found.nFileSizeLow);
    } while (FindNextFileW(search, &found));
    FindClose(search);
    return stamp;
}

std::wstring Utf8ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) return {};
    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        result.data(), length);
    return result;
}

std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0,
                                           nullptr, nullptr);
    if (length <= 0) return {};
    std::string result(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                        result.data(), length, nullptr, nullptr);
    return result;
}

// The core counts code points; TSF ranges count UTF-16 units.
std::vector<std::wstring> SplitCodePoints(const std::string& utf8) {
    const std::wstring wide = Utf8ToWide(utf8);
    std::vector<std::wstring> result;
    for (size_t index = 0; index < wide.size();) {
        const size_t units = IS_HIGH_SURROGATE(wide[index]) && index + 1 < wide.size() &&
                                     IS_LOW_SURROGATE(wide[index + 1])
                                 ? 2
                                 : 1;
        result.emplace_back(wide, index, units);
        index += units;
    }
    return result;
}

std::wstring ModuleDirectory() {
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&ModuleDirectory), &module)) {
        return {};
    }
    std::wstring path(32768, L'\0');
    const DWORD length =
        GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) return {};
    path.resize(length);
    const size_t separator = path.find_last_of(L"\\/");
    return separator == std::wstring::npos ? std::wstring() : path.substr(0, separator);
}

std::wstring RoamingFolder() {
    PWSTR path = nullptr;
    std::wstring result;
    // an AppContainer fails the default lookup, which verifies the folder it cannot see
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_DONT_VERIFY, nullptr,
                                       &path))) {
        result = path;
    }
    CoTaskMemFree(path);
    if (result.empty()) {
        wchar_t buffer[MAX_PATH + 1]{};
        const DWORD length = GetEnvironmentVariableW(L"APPDATA", buffer, MAX_PATH + 1);
        if (length && length <= MAX_PATH) result.assign(buffer, length);
    }
    return result;
}

bool IsAppContainer() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    DWORD isAppContainer = 0;
    DWORD returned = 0;
    const BOOL queried = GetTokenInformation(token, TokenIsAppContainer, &isAppContainer,
                                             sizeof(isAppContainer), &returned);
    CloseHandle(token);
    return queried && isAppContainer;
}

// Store apps and Start/Search run in an AppContainer
void GrantAppContainerAccess(const std::wstring& directory) {
    PSID packages = nullptr;
    if (!ConvertStringSidToSidW(L"S-1-15-2-1", &packages)) return;
    PACL current = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetNamedSecurityInfoW(directory.c_str(), SE_FILE_OBJECT,
                              DACL_SECURITY_INFORMATION, nullptr, nullptr, &current,
                              nullptr, &descriptor) == ERROR_SUCCESS) {
        EXPLICIT_ACCESSW access{};
        access.grfAccessPermissions = FILE_GENERIC_READ | FILE_GENERIC_WRITE |
                                      FILE_GENERIC_EXECUTE | DELETE;
        access.grfAccessMode = GRANT_ACCESS;
        access.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
        access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        access.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
        access.Trustee.ptstrName = static_cast<LPWSTR>(packages);
        PACL updated = nullptr;
        if (SetEntriesInAclW(1, &access, current, &updated) == ERROR_SUCCESS) {
            SetNamedSecurityInfoW(const_cast<LPWSTR>(directory.c_str()), SE_FILE_OBJECT,
                                  DACL_SECURITY_INFORMATION, nullptr, nullptr, updated,
                                  nullptr);
            LocalFree(updated);
        }
        LocalFree(descriptor);
    }
    LocalFree(packages);
}

bool HasLowIntegrityLabel(const std::wstring& directory) {
    PACL sacl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetNamedSecurityInfoW(directory.c_str(), SE_FILE_OBJECT, LABEL_SECURITY_INFORMATION,
                              nullptr, nullptr, nullptr, &sacl,
                              &descriptor) != ERROR_SUCCESS) {
        return false;
    }
    bool low = false;
    for (DWORD index = 0; sacl && index < sacl->AceCount; ++index) {
        ACE_HEADER* header = nullptr;
        if (GetAce(sacl, index, reinterpret_cast<void**>(&header)) &&
            header->AceType == SYSTEM_MANDATORY_LABEL_ACE_TYPE) {
            auto* label = reinterpret_cast<SYSTEM_MANDATORY_LABEL_ACE*>(header);
            low = *GetSidSubAuthority(&label->SidStart, 0) <= SECURITY_MANDATORY_LOW_RID;
        }
    }
    LocalFree(descriptor);
    return low;
}

// AppContainers run at low integrity; to them an unlabeled (medium) file is read-only
void SetLowIntegrityLabel(const std::wstring& directory) {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"S:(ML;OICI;NW;;;LW)", SDDL_REVISION_1, &descriptor, nullptr)) {
        return;
    }
    BOOL present = FALSE;
    BOOL defaulted = FALSE;
    PACL sacl = nullptr;
    if (GetSecurityDescriptorSacl(descriptor, &present, &sacl, &defaulted) && present) {
        SetNamedSecurityInfoW(const_cast<LPWSTR>(directory.c_str()), SE_FILE_OBJECT,
                              LABEL_SECURITY_INFORMATION, nullptr, nullptr, nullptr, sacl);
    }
    LocalFree(descriptor);
}

// the label doubles as the marker, so a configured directory is not rewritten per process
void ShareWithAppContainers(const std::wstring& directory) {
    if (HasLowIntegrityLabel(directory)) return;
    GrantAppContainerAccess(directory);
    SetLowIntegrityLabel(directory);
}

// always the user's roaming folder: an AppContainer reads it but cannot write
std::string LexiconPackageRoot() {
    const std::wstring roaming = RoamingFolder();
    return roaming.empty() ? std::string() : WideToUtf8(roaming + L"\\ChiaKeyUpdates\\LexiconV2");
}

std::string LexiconPackageState() {
    const std::string root = LexiconPackageRoot();
    return root.empty() ? std::string()
                        : ChiaKey::LexiconV2::CurrentPackageState(root, ChiaKey::LexiconV2::SupportedFormats());
}

// the installed version the loader switches apps to (its own view: the x86 DLL for a 32-bit app)
std::wstring PublishedBackendDirectory() {
    wchar_t path[MAX_PATH * 4]{};
    DWORD size = sizeof(path);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"Software\\ChiaKey\\Tsf", L"BackendPathV1",
                     RRF_RT_REG_SZ, nullptr, path, &size) != ERROR_SUCCESS) return {};
    const std::wstring backend(path);
    const size_t separator = backend.find_last_of(L"\\/");
    return separator == std::wstring::npos ? std::wstring() : backend.substr(0, separator);
}

ChiaKey::RuntimePaths DefaultPaths(const std::wstring& writableRoot, bool shareWithAppContainers) {
    const std::wstring moduleDirectory = ModuleDirectory();
    ChiaKey::RuntimePaths paths;
    paths.loadedPath = WideToUtf8(moduleDirectory);
    const std::wstring published = PublishedBackendDirectory();
    const std::wstring compositions = BundledFilePath(moduleDirectory, published, L"ComponentCompositions.db");
    paths.resourcePath = WideToUtf8(compositions.substr(0, compositions.find_last_of(L"\\/")));
    paths.lexiconDatabasePath = WideToUtf8(BundledLexiconPath(moduleDirectory, published));
    paths.lexiconPackageRoot = LexiconPackageRoot();
    if (!writableRoot.empty()) {
        const std::wstring writable = writableRoot + L"\\ChiaKey";
        CreateDirectoryW(writable.c_str(), nullptr);
        if (shareWithAppContainers) ShareWithAppContainers(writable);
        paths.writablePath = WideToUtf8(writable);
    }
    return paths;
}

// How long an app's runtime outlives its last session. Switching back within
// this (Win+Space and back, a dialog's thread closing as another opens) keeps
// the warm runtime; after it, the ~16 MB of lexicon pages go and the next
// activation pays ~60 ms to open a new one.
constexpr DWORD kRuntimeReleaseDelayMilliseconds = 30000;
// while learning cannot be saved (the phrase editor holds its lock for up to 30 minutes)
constexpr DWORD kRuntimeReleaseRetryMaxMilliseconds = 10 * 60 * 1000;

// Learning is written this long after the last key, and at the latest at the
// first key past the longer delay when typing never pauses. An app may end
// without deactivating the text service, so nothing can wait for that.
constexpr DWORD kLearningSaveIdleMilliseconds = 1000;
constexpr DWORD kLearningSaveMaxMilliseconds = 5000;

// where a runtime keeps its learning
struct LearningStore {
    std::weak_ptr<ChiaKey::Runtime> runtime;
    std::string database;
};

struct RuntimeHolder {
    std::mutex mutex;
    std::shared_ptr<ChiaKey::Runtime> runtime;
    std::string preferencesPath;
    std::string writablePath;
    FileStamp smartStamp;
    ULONGLONG moduleStamp = 0;
    std::string userPhrasesDirtyFlag;
    FileStamp userPhrasesStamp;
    FileStamp frontendStamp;
    FrontendSettings frontend;
    ULONGLONG nextRefresh = 0;
    // an AppContainer running on its temp folder until the shared one is usable
    bool privateFallback = false;
    ULONGLONG nextSharedRetry = 0;
    std::string lexiconPackageState;
    // read before the runtime opens its lexicon: a switch in between then shows up as a change
    std::string pendingPackageState;
    // the last reason traced: a runtime reopens often, with the same one each time
    std::string tracedPackageFailure;
    std::string lexiconDatabasePath;
    bool explicitPaths = false;
    // what InitializeRuntime() was given, to open the runtime again after it was let go
    ChiaKey::RuntimePaths explicitRuntimePaths;
    // EngineSessions alive in this process; the last one to end lets the runtime go
    int liveSessions = 0;
    // armed by the last session's end, disarmed by the next session's start
    PTP_TIMER releaseTimer = nullptr;
    ULONGLONG releaseDue = 0;  // 0: no release pending
    DWORD releaseDelay = kRuntimeReleaseDelayMilliseconds;
    DWORD releaseRetry = 0;  // grows while learning cannot be saved
    unsigned runtimesOpened = 0;
    PTP_TIMER learningTimer = nullptr;
    // Every runtime still alive: usually one, but a session in the middle of a
    // composition keeps the one it started on after a package switch.
    std::vector<LearningStore> learning;
    bool learningPending = false;  // keys came since the last save
    unsigned learningKeys = 0;     // tells a finished save whether more keys came meanwhile
    ULONGLONG learningSince = 0;   // the first key since the last try, 0: none
    DWORD learningRetry = 0;       // grows while a save cannot be written
    DWORD learningIdle = kLearningSaveIdleMilliseconds;
    DWORD learningMax = kLearningSaveMaxMilliseconds;
    std::atomic<unsigned> learningChecks{0};  // for tests
};

// leaked on purpose: no teardown under the loader lock; each Engine saves its own learning
RuntimeHolder& Holder() {
    static RuntimeHolder* holder = new RuntimeHolder();
    return *holder;
}

// the leaked runtime keeps SQLite handles open, so COM must never unload the DLL under it
void PinModule() {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&PinModule), &module);
}

constexpr ULONGLONG kRefreshIntervalMilliseconds = 1000;
constexpr ULONGLONG kSharedRetryIntervalMilliseconds = 60000;

std::string PreferencesPath(const std::string& writablePath) {
    return OVPathHelper::PathCat(writablePath, "Preferences");
}

// Create() writes its config back over the module plist, so it gets the saved one
std::shared_ptr<ChiaKey::Runtime> CreateRuntime(const ChiaKey::RuntimePaths& paths,
                                                std::string* error) {
    Holder().pendingPackageState = LexiconPackageState();
    auto runtime = ChiaKey::Runtime::Create(
        paths, ReadEngineConfig(PreferencesPath(paths.writablePath)),
        error);
    if (runtime) {
        Holder().lexiconDatabasePath = paths.lexiconDatabasePath;
        const std::string failure = runtime->lexiconPackageFailure();
        if (!failure.empty() && failure != Holder().tracedPackageFailure)
            Trace("using the bundled lexicon: %s", failure.c_str());
        Holder().tracedPackageFailure = failure;
    }
    return runtime;
}

// only real differences: setConfig rewrites the plist and would wake every other process
void RefreshSettingsLocked(RuntimeHolder& holder, bool force) {
    if (!holder.runtime || holder.preferencesPath.empty()) return;
    holder.nextRefresh = GetTickCount64() + kRefreshIntervalMilliseconds;
    const std::string smartPath = OVPathHelper::PathCat(holder.preferencesPath, kSmartMandarinPlist);
    const std::string frontendPath = OVPathHelper::PathCat(holder.preferencesPath, kFrontendPlist);

    const ULONGLONG moduleStamp = ModulePlistsStamp(holder.preferencesPath);
    // a fresh runtime has just read them all
    const bool moduleChanged = !force && moduleStamp != holder.moduleStamp;
    const bool smartChanged = !force && !SameStamp(Stamp(smartPath), holder.smartStamp);
    if (force || moduleChanged || smartChanged) {
        const ChiaKey::EngineConfig current = holder.runtime->config();
        bool readable = true;
        const ChiaKey::EngineConfig wanted = ReadEngineConfig(holder.preferencesPath, &readable);
        // an unreadable plist would reset every setting and write the defaults back; retry next tick
        if (readable) {
            // setConfig also resyncs the modules, which picks up keys EngineConfig does not carry,
            // and rewrites a plist only when its values differ
            if (moduleChanged || smartChanged || !SameConfig(current, wanted)) {
                holder.runtime->setConfig(wanted);
            }
            holder.smartStamp = Stamp(smartPath);
            holder.moduleStamp = moduleStamp;
        }
    } else {
        holder.moduleStamp = moduleStamp;
    }

    const FileStamp phrasesStamp = Stamp(holder.userPhrasesDirtyFlag);
    if (!force && !SameStamp(phrasesStamp, holder.userPhrasesStamp)) {
        holder.runtime->reloadUserPhrases();
    }
    holder.userPhrasesStamp = phrasesStamp;

    const FileStamp frontendStamp = Stamp(frontendPath);
    if (force || !SameStamp(frontendStamp, holder.frontendStamp)) {
        holder.frontend = ReadFrontendSettings(holder.preferencesPath);
        if (holder.runtime->associatedPhrasesEnabled() != holder.frontend.associatedPhrases) {
            holder.runtime->setAssociatedPhrasesEnabled(holder.frontend.associatedPhrases);
        }
        if (holder.runtime->reverseLookupMethod() != holder.frontend.reverseLookupMethod)
            holder.runtime->setReverseLookupMethod(holder.frontend.reverseLookupMethod);
        ChiaKey::EngineConfig config = holder.runtime->config();
        if (config.expandableCandidatePanel != holder.frontend.expandableCandidatePanel ||
            config.horizontalCandidatePanel != holder.frontend.horizontalCandidatePanel) {
            config.expandableCandidatePanel = holder.frontend.expandableCandidatePanel;
            config.horizontalCandidatePanel = holder.frontend.horizontalCandidatePanel;
            holder.runtime->setConfig(config);
        }
        holder.frontendStamp = frontendStamp;
    }
}

void AdoptLocked(RuntimeHolder& holder, std::shared_ptr<ChiaKey::Runtime> runtime,
                 const std::string& writablePath, bool privateFallback) {
    holder.runtime = std::move(runtime);
    if (!holder.runtime) return;
    PinModule();
    ++holder.runtimesOpened;
    holder.learning.erase(std::remove_if(holder.learning.begin(), holder.learning.end(),
                                         [](const LearningStore& store) { return store.runtime.expired(); }),
                          holder.learning.end());
    holder.learning.push_back({holder.runtime, OVPathHelper::PathCat(writablePath, kUserDatabase)});
    holder.preferencesPath = PreferencesPath(writablePath);
    holder.writablePath = writablePath;
    holder.userPhrasesDirtyFlag = OVPathHelper::PathCat(writablePath, kUserPhrasesDirtyFlag);
    holder.privateFallback = privateFallback;
    holder.lexiconPackageState = holder.pendingPackageState;
    holder.nextSharedRetry = GetTickCount64() + kSharedRetryIntervalMilliseconds;
    RefreshSettingsLocked(holder, true);
}

// a cheap check before the full Runtime::Create, which opens the lexicon
bool SharedDirectoryIsWritable(const std::wstring& roaming) {
    if (roaming.empty()) return false;
    const std::wstring probe = roaming + L"\\ChiaKey\\.chiakey-appcontainer-probe";
    HANDLE file = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    CloseHandle(file);
    return true;
}

// once a desktop app has shared the directory, later engines move onto it
void RetrySharedRuntimeLocked(RuntimeHolder& holder) {
    if (!holder.privateFallback || GetTickCount64() < holder.nextSharedRetry) return;
    holder.nextSharedRetry = GetTickCount64() + kSharedRetryIntervalMilliseconds;
    const std::wstring roaming = RoamingFolder();
    if (!SharedDirectoryIsWritable(roaming)) return;
    std::string error;
    ChiaKey::RuntimePaths paths = DefaultPaths(roaming, false);
    if (auto runtime = CreateRuntime(paths, &error)) {
        AdoptLocked(holder, std::move(runtime), paths.writablePath, false);
    } else {
        Trace("Runtime::Create (AppContainer, shared retry) failed: %s", error.c_str());
    }
}

std::shared_ptr<ChiaKey::Runtime> CreateDefaultRuntime(std::string* writablePath,
                                                       bool* privateFallback) {
    std::string error;
    *privateFallback = false;
    const std::wstring roaming = RoamingFolder();
    if (!IsAppContainer()) {
        ChiaKey::RuntimePaths paths = DefaultPaths(roaming, true);
        if (auto runtime = CreateRuntime(paths, &error)) {
            *writablePath = paths.writablePath;
            return runtime;
        }
        // whether the installed package opened, to tell a refused package from a missing one
        Trace("Runtime::Create failed (package %s): %s",
              ChiaKey::LexiconV2::ActivePackage::Open(paths.lexiconPackageRoot,
                                                      ChiaKey::LexiconV2::SupportedFormats())
                  ? "opens" : "unusable",
              error.c_str());
        return nullptr;
    }

    // until a desktop app has created the shared directory, a private one keeps typing working
    std::string sharedError = "no roaming folder";
    if (!roaming.empty()) {
        ChiaKey::RuntimePaths paths = DefaultPaths(roaming, false);
        if (auto runtime = CreateRuntime(paths, &error)) {
            *writablePath = paths.writablePath;
            return runtime;
        }
        sharedError = WideToUtf8(roaming) + ": " + error;
        Trace("Runtime::Create (AppContainer, shared) failed: %s", sharedError.c_str());
    }
    wchar_t temp[MAX_PATH + 1]{};
    const DWORD length = GetTempPathW(static_cast<DWORD>(std::size(temp)), temp);
    if (!length || length > MAX_PATH) return nullptr;
    std::wstring privateRoot(temp, length);
    if (!privateRoot.empty() && privateRoot.back() == L'\\') privateRoot.pop_back();
    ChiaKey::RuntimePaths paths = DefaultPaths(privateRoot, false);
    if (auto runtime = CreateRuntime(paths, &error)) {
        *writablePath = paths.writablePath;
        *privateFallback = true;
        // debug output does not reach a listener from an AppContainer, so leave the reason here
        const std::wstring note = privateRoot + L"\\ChiaKey\\fallback.txt";
        HANDLE file = CreateFileW(note.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(file, sharedError.data(), static_cast<DWORD>(sharedError.size()), &written,
                      nullptr);
            CloseHandle(file);
        }
        return runtime;
    }
    Trace("Runtime::Create (AppContainer, private) failed: %s", error.c_str());
    return nullptr;
}

// throttled callers are on the key path; the rest refresh on every call
std::shared_ptr<ChiaKey::Runtime> SharedRuntime(bool throttled = false) {
    RuntimeHolder& holder = Holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    // a failed attempt is retried on the next activation, e.g. after install;
    // so is one let go when its last session ended
    if (!holder.runtime && holder.explicitPaths) {
        std::string error;
        AdoptLocked(holder, CreateRuntime(holder.explicitRuntimePaths, &error),
                    holder.explicitRuntimePaths.writablePath, false);
        if (!holder.runtime) Trace("Runtime::Create (explicit paths) failed: %s", error.c_str());
    } else if (!holder.runtime) {
        std::string writablePath;
        bool privateFallback = false;
        auto runtime = CreateDefaultRuntime(&writablePath, &privateFallback);
        AdoptLocked(holder, std::move(runtime), writablePath, privateFallback);
    } else if (!throttled || GetTickCount64() >= holder.nextRefresh) {
        RetrySharedRuntimeLocked(holder);
        // a V2 package installed or replaced since this runtime opened its lexicon
        const bool packageChanged = !holder.explicitPaths && LexiconPackageState() != holder.lexiconPackageState;
        if (packageChanged) {
            std::string writablePath;
            bool privateFallback = false;
            if (auto runtime = CreateDefaultRuntime(&writablePath, &privateFallback)) {
                AdoptLocked(holder, std::move(runtime), writablePath, privateFallback);
            }
        }
        RefreshSettingsLocked(holder, false);
    }
    return holder.runtime;
}

int SpecialKeyCode(UINT virtualKey) {
    switch (virtualKey) {
        case VK_BACK: return OVKeyCode::Backspace;
        case VK_DELETE: return OVKeyCode::Delete;
        case VK_UP: return OVKeyCode::Up;
        case VK_DOWN: return OVKeyCode::Down;
        case VK_LEFT: return OVKeyCode::Left;
        case VK_RIGHT: return OVKeyCode::Right;
        case VK_HOME: return OVKeyCode::Home;
        case VK_END: return OVKeyCode::End;
        case VK_PRIOR: return OVKeyCode::PageUp;
        case VK_NEXT: return OVKeyCode::PageDown;
        case VK_TAB: return OVKeyCode::Tab;
        case VK_ESCAPE: return OVKeyCode::Esc;
        case VK_SPACE: return OVKeyCode::Space;
        case VK_RETURN: return OVKeyCode::Return;
        default: return 0;
    }
}

// The NumLock latch can be out of date after a switch, but Windows sends these only for the numpad.
bool IsNumpadKey(UINT key) {
    return key >= VK_NUMPAD0 && key <= VK_DIVIDE;
}

// Bopomofo is positional; ToUnicodeEx reports localized characters under a Chinese TIP
char PrintableAsciiFromVirtualKey(const KeyEvent& event) {
    if (event.virtualKey >= 'A' && event.virtualKey <= 'Z') {
        const bool upper = event.shift != event.capsLock;
        return static_cast<char>((upper ? 'A' : 'a') + event.virtualKey - 'A');
    }
    if (event.virtualKey >= '0' && event.virtualKey <= '9') {
        static constexpr char shiftedDigits[] = ")!@#$%^&*(";
        return event.shift ? shiftedDigits[event.virtualKey - '0']
                           : static_cast<char>(event.virtualKey);
    }
    if (event.virtualKey >= VK_NUMPAD0 && event.virtualKey <= VK_NUMPAD9) {
        return static_cast<char>('0' + event.virtualKey - VK_NUMPAD0);
    }
    switch (event.virtualKey) {
        case VK_SPACE: return ' ';
        case VK_OEM_1: return event.shift ? ':' : ';';
        case VK_OEM_PLUS: return event.shift ? '+' : '=';
        case VK_OEM_COMMA: return event.shift ? '<' : ',';
        case VK_OEM_MINUS: return event.shift ? '_' : '-';
        case VK_OEM_PERIOD: return event.shift ? '>' : '.';
        case VK_OEM_2: return event.shift ? '?' : '/';
        case VK_OEM_3: return event.shift ? '~' : '`';
        case VK_OEM_4: return event.shift ? '{' : '[';
        case VK_OEM_5: return event.shift ? '|' : '\\';
        case VK_OEM_6: return event.shift ? '}' : ']';
        case VK_OEM_7: return event.shift ? '"' : '\'';
        default: return 0;
    }
}

bool IsNavigationOrEditingKey(UINT key) {
    return SpecialKeyCode(key) != 0;
}

bool IsPunctuationListKey(const KeyEvent& event) {
    return event.control && !event.alt && !event.shift &&
           (event.virtualKey == '0' || event.virtualKey == '1');
}

bool IsQuickUserPhraseKey(const KeyEvent& event) {
    return event.control && !event.alt && !event.shift && event.virtualKey >= '1' &&
           event.virtualKey <= '9';
}

}  // namespace

std::wstring BundledFilePath(const std::wstring& moduleDirectory,
                             const std::wstring& publishedDirectory, const std::wstring& name) {
    // the installer puts the 32-bit DLL in a subfolder and ships shared files once
    auto inFolderOrParent = [&name](const std::wstring& directory) {
        std::wstring file = directory + L"\\" + name;
        if (GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES) return file;
        const size_t separator = directory.find_last_of(L"\\/");
        if (separator == std::wstring::npos) return std::wstring();
        file = directory.substr(0, separator) + L"\\" + name;
        return GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES ? file : std::wstring();
    };
    std::wstring file = inFolderOrParent(moduleDirectory);
    // An app still running an earlier version after an upgrade removed that version's folder
    // (it switches to the new one only when idle) types with the installed version's files.
    if (file.empty() && !publishedDirectory.empty()) file = inFolderOrParent(publishedDirectory);
    return file.empty() ? moduleDirectory + L"\\" + name : file;
}

std::wstring BundledLexiconPath(const std::wstring& moduleDirectory,
                                const std::wstring& publishedDirectory) {
    return BundledFilePath(moduleDirectory, publishedDirectory, L"LexiconV2\\lexicon.db");
}

bool IsComposeByComponentsKey(const KeyEvent& event) {
    return event.control && !event.alt && !event.shift && PrintableAsciiFromVirtualKey(event) == '/';
}

bool IsInputMethodControlKey(const KeyEvent& event) {
    if (!event.control) return false;

    const char character = PrintableAsciiFromVirtualKey(event);
    if (event.alt) {
        // _ctrl_opt_a through _ctrl_opt_z, plus these five
        if (event.virtualKey >= 'A' && event.virtualKey <= 'Z') return true;
        switch (character) {
            case ';': case '\'': case ',': case '.': case '/':
                return true;
            default:
                return false;
        }
    }

    switch (character) {
        case ',': case '.': case '<': case '>': case '?':
        case ';': case ':': case '\'': case '"': case '[': case ']':
        // Ctrl+0 and Ctrl+1 open _punctuation_list
        case '0': case '1':
            return true;
        default:
            return false;
    }
}

ChiaKey::KeyEvent MakeCoreKey(const KeyEvent& event) {
    ChiaKey::KeyEvent key;
    if (event.keyUp) {
        key.keyCode = event.virtualKey == VK_RSHIFT ? OVKeyCode::RightShift : OVKeyCode::LeftShift;
        key.modifiers.ctrl = event.control;
        key.modifiers.alt = event.alt;
        key.modifiers.capsLock = event.capsLock;
        return key;
    }
    key.modifiers.directText = event.directText;
    if (event.directText) { key.receivedString = WideToUtf8(event.text); return key; }
    key.modifiers.alt = event.alt;
    key.modifiers.ctrl = event.control;
    key.modifiers.shift = event.shift;
    key.modifiers.capsLock = event.capsLock;
    // the module rejects main-keyboard Bopomofo keys that carry NumLock
    key.modifiers.numLock = IsNumpadKey(event.virtualKey);
    key.keyCode = SpecialKeyCode(event.virtualKey);
    // ToUnicodeEx can return text for Tab/Return. Editing keys must keep their
    // identity rather than being replaced by the keyboard layout's output.
    if (key.keyCode && event.virtualKey != VK_SPACE) return key;

    if (event.control && event.virtualKey >= 'A' && event.virtualKey <= 'Z') {
        key.keyCode = 'a' + static_cast<int>(event.virtualKey - 'A');
        key.receivedString.assign(1, static_cast<char>(key.keyCode));
    } else if (const char character = PrintableAsciiFromVirtualKey(event)) {
        key.keyCode = static_cast<unsigned char>(character);
        key.receivedString.assign(1, character);
    } else if (event.text.size() == 1 && event.text.front() >= 32 &&
               event.text.front() < 127) {
        key.keyCode = static_cast<int>(event.text.front());
        key.receivedString.assign(1, static_cast<char>(key.keyCode));
    } else if (!event.text.empty()) {
        key.receivedString = WideToUtf8(event.text);
    }
    return key;
}

EngineResult MakeResult(const ChiaKey::EngineState& state, bool showNotifications) {
    EngineResult result;
    result.beep = state.beeped;
    result.committedText = Utf8ToWide(state.committedText);

    const std::vector<std::wstring> composing = SplitCodePoints(state.composingText);
    const std::vector<std::wstring> reading = SplitCodePoints(state.readingText);
    const size_t cursor = std::min(state.cursorPosition, composing.size());

    // The reading is shown at the cursor, as PVCombinedUTF16TextBuffer does.
    std::vector<std::wstring> display(composing.begin(), composing.begin() + cursor);
    display.insert(display.end(), reading.begin(), reading.end());
    display.insert(display.end(), composing.begin() + cursor, composing.end());
    std::vector<LONG> offsets{0};
    for (const std::wstring& codePoint : display) {
        result.compositionText += codePoint;
        offsets.push_back(static_cast<LONG>(result.compositionText.size()));
    }
    result.compositionCursor = offsets[cursor + reading.size()];

    // composing positions at or after the cursor sit behind the reading
    const auto displayIndex = [&](size_t position, bool isEnd) {
        const bool shifted = isEnd ? position > cursor : position >= cursor;
        return std::min(position + (shifted ? reading.size() : 0), display.size());
    };
    size_t from = 0;
    size_t to = 0;
    if (!reading.empty()) {
        from = cursor;
        to = cursor + reading.size();
    } else if (state.highlight.length) {
        from = displayIndex(state.highlight.location, false);
        to = displayIndex(state.highlight.location + state.highlight.length, true);
    } else if (!composing.empty()) {
        const size_t target = cursor ? cursor - 1 : 0;
        for (const ChiaKey::TextRange& segment : state.wordSegments) {
            if (target >= segment.location && target < segment.location + segment.length) {
                from = displayIndex(segment.location, false);
                to = displayIndex(segment.location + segment.length, true);
                break;
            }
        }
    }
    if (to > from) {
        result.focusedSegment.start = offsets[from];
        result.focusedSegment.length = offsets[to] - offsets[from];
    }

    const ChiaKey::CandidateState& panel = state.candidateState;
    result.horizontalCandidates = panel.horizontal;
    result.phraseCompletion = panel.phraseCompletion;
    if (panel.visible && !panel.selectionKeys.empty()) {
        for (const auto& candidate : panel.candidates)
            result.allCandidates.push_back(Utf8ToWide(candidate));
        result.selectedCandidate = panel.highlightedCandidateIndex;
        const size_t first = panel.currentPage * panel.candidatesPerPage;
        for (size_t index = 0; index < panel.selectionKeys.size() &&
                               first + index < panel.candidates.size();
             ++index) {
            result.candidates.push_back({Utf8ToWide(panel.selectionKeys[index]),
                                         Utf8ToWide(panel.candidates[first + index]),
                                         first + index < panel.candidatePrompts.size()
                                             ? Utf8ToWide(panel.candidatePrompts[first + index])
                                             : std::wstring()});
        }
        result.candidatesVisible = !result.candidates.empty();
        result.highlightedCandidate = panel.highlightedIndex;
        result.candidatesPerPage = std::max(panel.candidatesPerPage, result.candidates.size());
        result.candidatePage = panel.currentPage + 1;
        result.candidatePageCount = std::max<size_t>(panel.pageCount, 1);
        result.candidatesExpanded = panel.expanded && panel.expandedPageCount > 0;
        result.expandedFirstPage = panel.expandedFirstPage;
        result.expandedPageCount = panel.expandedPageCount;
    }

    result.message = Utf8ToWide(state.tooltip);
    if (showNotifications && !state.notifications.empty()) {
        result.notification = Utf8ToWide(state.notifications.back());
    }
    return result;
}

ChiaKey::EngineConfig ReadEngineConfig(const std::string& preferencesPath, bool* readable) {
    namespace Settings = OpenVanilla::SmartMandarinSettings;
    ChiaKey::EngineConfig config;
    if (readable) *readable = true;
    const auto frontend = ReadFrontendSettings(preferencesPath);
    config.locale = frontend.uiLanguage == "en" ? "en" : frontend.uiLanguage == "zh-CN" ? "zh_CN" : "zh_TW";
    config.expandableCandidatePanel = frontend.expandableCandidatePanel;
    config.horizontalCandidatePanel = frontend.horizontalCandidatePanel;
    const std::string path = OVPathHelper::PathCat(preferencesPath, kSmartMandarinPlist);
    if (!OVPathHelper::PathExists(path)) return config;
    // the map points into the plist's own dictionary, so the plist has to outlive it
    PVPropertyList plist(path);
    // a plist being replaced or held open by another writer reads as empty
    if (plist.rootDictionary()->dictionaryKeys().empty()) {
        if (readable) *readable = false;
        return config;
    }
    OVKeyValueMap map = plist.rootDictionary()->keyValueMap();
    config.keyboardLayout = StringValue(map, Settings::kKeyboardLayoutKey, config.keyboardLayout);
    config.candidateSelectionKeys =
        StringValue(map, Settings::kCandidateSelectionKeysKey, config.candidateSelectionKeys);
    config.candidateCursorAtEndOfTargetBlock = BoolValue(
        map, Settings::kCandidateCursorAtEndOfTargetBlockKey, config.candidateCursorAtEndOfTargetBlock);
    config.showCandidateListWithSpace =
        BoolValue(map, Settings::kShowCandidateListWithSpaceKey, config.showCandidateListWithSpace);
    config.clearComposingTextWithEsc =
        BoolValue(map, Settings::kClearComposingTextWithEscKey, config.clearComposingTextWithEsc);
    config.shiftKeyAlwaysCommitUppercaseCharacters =
        BoolValue(map, Settings::kShiftKeyAlwaysCommitUppercaseCharactersKey,
                  config.shiftKeyAlwaysCommitUppercaseCharacters);
    config.backtickPunctuationPrefix =
        BoolValue(map, Settings::kBacktickPunctuationPrefixKey, config.backtickPunctuationPrefix);
    config.toneKeyReplacesPreviousTone =
        BoolValue(map, Settings::kToneKeyReplacesPreviousToneKey, config.toneKeyReplacesPreviousTone);
    config.punctuationWidth = StringValue(map, Settings::kPunctuationWidthKey, config.punctuationWidth);
    config.learningPaused = BoolValue(map, Settings::kLearningPausedKey, config.learningPaused);
    if (map.hasKey(Settings::kComposingTextBufferSizeKey)) {
        const int size = map.intValueForKey(Settings::kComposingTextBufferSizeKey);
        if (size > 0) config.composingTextBufferSize = static_cast<size_t>(size);
    }
    return config;
}

InitialInputMode ParseInitialInputMode(const std::string& value) {
    if (value == "English") return InitialInputMode::English;
    if (value == "LastUsed") return InitialInputMode::LastUsed;
    return InitialInputMode::Chinese;
}

FrontendSettings ReadFrontendSettings(const std::string& preferencesPath) {
    FrontendSettings settings;
    const std::string path = OVPathHelper::PathCat(preferencesPath, kFrontendPlist);
    if (!OVPathHelper::PathExists(path)) return settings;
    PVPropertyList plist(path);
    OVKeyValueMap map = plist.rootDictionary()->keyValueMap();
    settings.highlightColor = StringValue(map, "HighlightColor", settings.highlightColor);
    settings.backgroundColor = StringValue(map, "BackgroundColor", settings.backgroundColor);
    settings.textColor = StringValue(map, "TextColor", settings.textColor);
    settings.backgroundPattern = BoolValue(map, "BackgroundPattern", settings.backgroundPattern);
    settings.playSoundOnTypingError =
        BoolValue(map, "ShouldPlaySoundOnTypingError", settings.playSoundOnTypingError);
    settings.toggleWithControlBackslash = BoolValue(
        map, "ToggleInputMethodWithControlBackslash", settings.toggleWithControlBackslash);
    settings.shiftTogglesEnglish =
        BoolValue(map, "ShiftTogglesTemporaryEnglish", settings.shiftTogglesEnglish);
    settings.capsLockTogglesEnglish = BoolValue(
        map, "EnablesCapsLockAsAlphanumericModeToggle", settings.capsLockTogglesEnglish);
    settings.shiftSpaceTogglesFullWidth =
        BoolValue(map, "ShiftSpaceTogglesFullWidth", settings.shiftSpaceTogglesFullWidth);
    settings.initialInputMode = ParseInitialInputMode(StringValue(map, "InitialInputMode", ""));
    settings.chineseConverterToggleKey =
        StringValue(map, "ChineseConverterToggleKey", settings.chineseConverterToggleKey);
    settings.repeatLastCommitTextKey =
        StringValue(map, "RepeatLastCommitTextKey", settings.repeatLastCommitTextKey);
    settings.soundFilename = StringValue(map, "SoundFilename", settings.soundFilename);
    settings.showNotifications = BoolValue(map, "ShouldUseNotifyWindow", settings.showNotifications);
    settings.keyboardFollowsCursor = BoolValue(map, "KeyboardFormShouldFollowCursor", settings.keyboardFollowsCursor);
    settings.showStatusBar = BoolValue(map, "ShouldShowStatusBar", true);
    settings.transparentStatusBar = BoolValue(map, "ShouldUseTransparentStatusBar", false);
    settings.statusBarInTray = BoolValue(map, "ShouldUseSystemTray", false);
    settings.miniStatusBar = BoolValue(map, "ShouldUseMiniMode", false);
    settings.wordCountEnabled = BoolValue(map, "WordCountEnabled", false);
    settings.uiLanguage = StringValue(map, "UiLanguage", "zh-TW");
    if (settings.uiLanguage != "en" && settings.uiLanguage != "zh-CN") settings.uiLanguage = "zh-TW";
    settings.reverseLookupMethod = StringValue(map, "ReverseLookupMethod", "");
    settings.associatedPhrases =
        BoolValue(map, "EnableAssociatedPhrases", settings.associatedPhrases);
    settings.simplifiedOutput = BoolValue(map, "SimplifiedOutput", settings.simplifiedOutput);
    settings.expandableCandidatePanel =
        BoolValue(map, "ExpandableCandidatePanel", settings.expandableCandidatePanel);
    settings.horizontalCandidatePanel =
        _stricmp(StringValue(map, "OneDimensionalCandidatePanelStyle", "").c_str(), "horizontal") == 0;
    if (map.hasKey("CandidateFontSize")) {
        const int size = map.intValueForKey("CandidateFontSize");
        if (size >= 8 && size <= 48) settings.candidateFontSize = size;
    }
    if (PVPlistValue* hidden = plist.rootDictionary()->valueForKey("ModulesSuppressedFromUI")) {
        for (size_t index = 0; index < hidden->arraySize(); ++index) {
            PVPlistValue* identifier = hidden->arrayElementAtIndex(index);
            if (identifier && identifier->type() == PVPlistValue::String) {
                settings.suppressedInputMethods.push_back(identifier->stringValue());
            }
        }
    }
    return settings;
}

void RefreshSettings(bool throttled) { SharedRuntime(throttled); }

std::string CurrentWritablePath() {
    RuntimeHolder& holder = Holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    return holder.writablePath;
}

FrontendSettings CurrentFrontendSettings() {
    RuntimeHolder& holder = Holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    return holder.frontend;
}

bool TypesStandardBopomofo(const std::string& method) {
    if (method != "SmartMandarin" && method != "TraditionalMandarin") return false;
    std::string name;
    std::string path;
    {
        RuntimeHolder& holder = Holder();
        std::lock_guard<std::mutex> lock(holder.mutex);
        if (method == "SmartMandarin")
            name = holder.runtime ? holder.runtime->config().keyboardLayout : ChiaKey::EngineConfig().keyboardLayout;
        // Traditional Mandarin keeps its own keyboard, which EngineConfig does not carry
        else if (!holder.preferencesPath.empty())
            path = OVPathHelper::PathCat(holder.preferencesPath, "TraditionalMandarin.plist");
    }
    if (!path.empty() && OVPathHelper::PathExists(path)) {
        PVPropertyList plist(path);
        OVKeyValueMap map = plist.rootDictionary()->keyValueMap();
        name = StringValue(map, "KeyboardLayout", name);
    }
    // the modules type the standard keyboard for a name they do not know, as for an empty one
    using Formosa::Mandarin::BopomofoKeyboardLayout;
    const BopomofoKeyboardLayout* layout = BopomofoKeyboardLayout::LayoutForName(name);
    return !layout || layout == BopomofoKeyboardLayout::StandardLayout();
}

bool SetSimplifiedOutput(bool enabled) { return SetFrontendBool("SimplifiedOutput", enabled); }

bool SetFrontendBool(const std::string& key, bool enabled) {
    SharedRuntime();
    RuntimeHolder& holder = Holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    if (holder.preferencesPath.empty()) return false;
    PVPropertyList plist(OVPathHelper::PathCat(holder.preferencesPath, kFrontendPlist));
    OVKeyValueMap map = plist.rootDictionary()->keyValueMap();
    map.setKeyBoolValue(key, enabled);
    plist.write();
    holder.frontend = ReadFrontendSettings(holder.preferencesPath);
    holder.frontendStamp = Stamp(OVPathHelper::PathCat(holder.preferencesPath, kFrontendPlist));
    return BoolValue(map, key.c_str(), !enabled) == enabled;
}

std::wstring SettingsAppPath() {
    const std::wstring directory = ModuleDirectory();
    std::wstring settings = directory + L"\\ChiaKeySettings.exe";
    // A 32-bit application on x64 Windows loads the DLL in the x86 subfolder;
    // the desktop settings/updater lives alongside the main 64-bit DLL.
    if (GetFileAttributesW(settings.c_str()) == INVALID_FILE_ATTRIBUTES) {
        const size_t separator = directory.find_last_of(L"\\/");
        if (separator != std::wstring::npos)
            settings = directory.substr(0, separator) + L"\\ChiaKeySettings.exe";
    }
    return settings;
}

std::string DesktopWritablePath() {
    // Counters do not need the lexicon, modules or input engine.
    return DefaultPaths(RoamingFolder(), true).writablePath;
}

ChiaKey::RuntimePaths DesktopRuntimePaths() {
    SharedRuntime();
    RuntimeHolder& holder = Holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    auto paths = DefaultPaths(RoamingFolder(), true);
    if (!holder.lexiconDatabasePath.empty()) paths.lexiconDatabasePath = holder.lexiconDatabasePath;
    return paths;
}

bool InitializeRuntime(const ChiaKey::RuntimePaths& paths, std::string* errorMessage) {
    RuntimeHolder& holder = Holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    if (holder.runtime) return true;
    holder.explicitPaths = true;
    holder.explicitRuntimePaths = paths;
    AdoptLocked(holder, CreateRuntime(paths, errorMessage), paths.writablePath, false);
    return holder.runtime != nullptr;
}

bool RuntimeLoaded() {
    RuntimeHolder& holder = Holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    return holder.runtime != nullptr;
}

void SetRuntimeReleaseDelayForTests(unsigned milliseconds) {
    RuntimeHolder& holder = Holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    holder.releaseDelay = milliseconds;
}

void SetLearningSaveDelaysForTests(unsigned idleMilliseconds, unsigned maxMilliseconds) {
    RuntimeHolder& holder = Holder();
    PTP_TIMER timer = nullptr;
    {
        std::lock_guard<std::mutex> lock(holder.mutex);
        timer = holder.learningTimer;
    }
    if (timer) {
        SetThreadpoolTimer(timer, nullptr, 0, 0);
        WaitForThreadpoolTimerCallbacks(timer, TRUE);
        SetThreadpoolTimer(timer, nullptr, 0, 0);  // the one waited for may have armed it again
    }
    std::lock_guard<std::mutex> lock(holder.mutex);
    holder.learningIdle = idleMilliseconds;
    holder.learningMax = maxMilliseconds;
    holder.learningSince = 0;
    holder.learningRetry = 0;
}

unsigned LearningChecksForTests() {
    return Holder().learningChecks;
}

bool SwitchRuntimeForTests() {
    RuntimeHolder& holder = Holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    std::string error;
    auto runtime = CreateRuntime(holder.explicitRuntimePaths, &error);
    if (!runtime) return false;
    AdoptLocked(holder, std::move(runtime), holder.explicitRuntimePaths.writablePath, false);
    return true;
}

unsigned RuntimesOpened() {
    RuntimeHolder& holder = Holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    return holder.runtimesOpened;
}

namespace {

constexpr char kSymbolWindowPlist[] = "SymbolWindow.plist";

// the name, the code points, then the description, as the mac symbol window shows them
std::wstring SymbolTooltip(const ChiaKey::SymbolItem& item) {
    std::wstring codePoints;
    for (const std::wstring& codePoint : SplitCodePoints(item.text)) {
        unsigned value = codePoint[0];
        if (codePoint.size() == 2) {
            value = 0x10000 + ((value - 0xD800) << 10) + (codePoint[1] - 0xDC00u);
        }
        wchar_t buffer[16]{};
        swprintf_s(buffer, L"%sU+%04X", codePoints.empty() ? L"" : L" ", value);
        codePoints += buffer;
    }
    std::wstring tooltip = Utf8ToWide(item.name);
    if (!tooltip.empty()) tooltip += L"\n";
    tooltip += codePoints;
    if (!item.description.empty()) tooltip += L"\n" + Utf8ToWide(item.description);
    return tooltip;
}

std::string SymbolWindowPlistPath() {
    RuntimeHolder& holder = Holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    return holder.preferencesPath.empty()
               ? std::string()
               : OVPathHelper::PathCat(holder.preferencesPath, kSymbolWindowPlist);
}

}  // namespace

std::vector<SymbolPage> SymbolPages() {
    std::vector<SymbolPage> pages;
    const auto runtime = SharedRuntime();
    if (!runtime) return pages;
    for (const ChiaKey::SymbolCategory& category : runtime->symbolCategories()) {
        SymbolPage page;
        page.name = Utf8ToWide(category.name);
        page.buttons = category.buttons;
        for (const ChiaKey::SymbolItem& item : category.items) {
            SymbolEntry entry;
            entry.text = Utf8ToWide(item.text);
            // edit controls only break a line on CR LF
            for (size_t at = entry.text.find(L'\n'); at != std::wstring::npos;
                 at = entry.text.find(L'\n', at + 2)) {
                entry.text.insert(at, 1, L'\r');
            }
            entry.label = Utf8ToWide(item.label);
            if (category.buttons) entry.tooltip = SymbolTooltip(item);
            page.entries.push_back(std::move(entry));
        }
        pages.push_back(std::move(page));
    }
    return pages;
}

std::wstring UserCannedMessagesPath() {
    const auto runtime = SharedRuntime();
    return runtime ? Utf8ToWide(runtime->userCannedMessagesPath()) : std::wstring();
}

SymbolWindowState ReadSymbolWindowState() {
    SymbolWindowState state;
    const std::string path = SymbolWindowPlistPath();
    if (path.empty() || !OVPathHelper::PathExists(path)) return state;
    PVPropertyList plist(path);
    OVKeyValueMap map = plist.rootDictionary()->keyValueMap();
    state.visible = BoolValue(map, "Visible", false);
    state.page = Utf8ToWide(StringValue(map, "Page", std::string()));
    state.hasPosition = map.hasKey("Left") && map.hasKey("Bottom");
    if (state.hasPosition) {
        state.left = map.intValueForKey("Left");
        state.bottom = map.intValueForKey("Bottom");
    }
    return state;
}

void WriteSymbolWindowState(const SymbolWindowState& state) {
    const std::string path = SymbolWindowPlistPath();
    if (path.empty()) return;
    PVPropertyList plist(path);
    OVKeyValueMap map = plist.rootDictionary()->keyValueMap();
    map.setKeyBoolValue("Visible", state.visible);
    map.setKeyStringValue("Page", WideToUtf8(state.page));
    if (state.hasPosition) {
        map.setKeyIntValue("Left", state.left);
        map.setKeyIntValue("Bottom", state.bottom);
    }
    plist.write();
}

StatusWindowState ReadStatusWindowState() {
    StatusWindowState state;
    RuntimeHolder& holder = Holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    if (holder.preferencesPath.empty()) return state;
    const auto path = OVPathHelper::PathCat(holder.preferencesPath, "StatusWindow.plist");
    if (!OVPathHelper::PathExists(path)) return state;
    PVPropertyList plist(path);
    auto map = plist.rootDictionary()->keyValueMap();
    state.hasPosition = map.hasKey("Left") && map.hasKey("Top");
    if (state.hasPosition) { state.left = map.intValueForKey("Left"); state.top = map.intValueForKey("Top"); }
    return state;
}
void WriteStatusWindowState(const StatusWindowState& state) {
    RuntimeHolder& holder = Holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    if (holder.preferencesPath.empty() || !state.hasPosition) return;
    PVPropertyList plist(OVPathHelper::PathCat(holder.preferencesPath, "StatusWindow.plist"));
    auto map = plist.rootDictionary()->keyValueMap();
    map.setKeyIntValue("Left", state.left); map.setKeyIntValue("Top", state.top);
    plist.write();
}

std::string CurrentInputMethod() {
    const auto runtime = SharedRuntime();
    return runtime ? runtime->primaryInputMethod() : std::string();
}

bool SelectInputMethod(const std::string& identifier) {
    const auto runtime = SharedRuntime();
    return runtime && runtime->setPrimaryInputMethod(identifier);
}

std::vector<std::pair<std::string, std::wstring>> InputMethods() {
    // the mac menu's names and order (CVApplicationController); the rest are user tables
    static const std::pair<const char*, const wchar_t*> kKnown[] = {
        {"SmartMandarin", L"好打注音"},
        {"TraditionalMandarin", L"傳統注音"},
        {"Generic-cj-cin", L"倉頡"},
        {"Generic-simplex-cin", L"簡易"},
    };
    std::vector<std::pair<std::string, std::wstring>> result;
    const auto runtime = SharedRuntime();
    if (!runtime) return result;
    const auto available = runtime->inputMethods();
    for (const auto& known : kKnown) {
        for (const auto& entry : available) {
            if (entry.first == known.first) result.emplace_back(entry.first, UiText(known.second));
        }
    }
    for (const auto& entry : available) {
        const bool listed = std::any_of(std::begin(kKnown), std::end(kKnown),
                                        [&](const auto& known) { return entry.first == known.first; });
        if (!listed) result.emplace_back(entry.first, Utf8ToWide(entry.second));
    }
    return result;
}

void SetTimerAfter(PTP_TIMER timer, DWORD delay) {
    ULARGE_INTEGER relative;
    relative.QuadPart = static_cast<ULONGLONG>(-static_cast<LONGLONG>(delay) * 10000);
    FILETIME due;
    due.dwLowDateTime = relative.LowPart;
    due.dwHighDateTime = relative.HighPart;
    SetThreadpoolTimer(timer, &due, 0, delay / 10);
}

void CALLBACK ReleaseTimerFired(PTP_CALLBACK_INSTANCE, PVOID, PTP_TIMER);

// Under the holder's lock. Thread-pool timer: no thread of ours, and the
// callback's code stays mapped because the DLL is pinned (PinModule). At
// process exit Windows ends the pool's threads before DLL_PROCESS_DETACH, and
// the leaked holder and timer are never torn down, so nothing runs then.
void ArmReleaseLocked(RuntimeHolder& holder, DWORD delay) {
    if (!holder.releaseTimer) {
        holder.releaseTimer = CreateThreadpoolTimer(ReleaseTimerFired, nullptr, nullptr);
        if (!holder.releaseTimer) {
            Trace("CreateThreadpoolTimer failed (%lu): runtime kept", GetLastError());
            return;
        }
    }
    holder.releaseDue = GetTickCount64() + delay;
    SetTimerAfter(holder.releaseTimer, delay);
}

void SessionStarted() {
    RuntimeHolder& holder = Holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    ++holder.liveSessions;
    // the app came back in time: keep the warm runtime
    holder.releaseDue = 0;
    if (holder.releaseTimer) SetThreadpoolTimer(holder.releaseTimer, nullptr, 0, 0);
}

// An app that switched to another input method, or closed its last text
// window, has no use for the runtime: its lexicon caches (16 MB of SQLite
// pages each, before any cap) would stay in the app until it exits. So the
// runtime goes once no session has used it for kRuntimeReleaseDelayMilliseconds,
// and the next activation opens a new one, as the first did.
void SessionEnded() {
    RuntimeHolder& holder = Holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    if (--holder.liveSessions > 0 || !holder.runtime) return;
    holder.releaseRetry = holder.releaseDelay;
    ArmReleaseLocked(holder, holder.releaseDelay);
}

// Under the holder's lock: a try that could not finish goes again after a
// pause that doubles up to kRuntimeReleaseRetryMaxMilliseconds.
void RetryReleaseLocked(RuntimeHolder& holder) {
    const ULONGLONG next = std::max<ULONGLONG>(1000, static_cast<ULONGLONG>(holder.releaseRetry) * 2);
    holder.releaseRetry = static_cast<DWORD>(std::min<ULONGLONG>(next, kRuntimeReleaseRetryMaxMilliseconds));
    ArmReleaseLocked(holder, holder.releaseRetry);
}

void ReleaseIfStillUnused(RuntimeHolder& holder) {
    // false once a session started, or one ended again and moved the deadline,
    // since this callback was queued
    const auto pending = [&holder] {
        return holder.releaseDue && holder.liveSessions == 0 && holder.runtime;
    };
    std::shared_ptr<ChiaKey::Runtime> runtime;
    {
        std::lock_guard<std::mutex> lock(holder.mutex);
        if (!pending()) return;
        // the timer fires late, never early, but GetTickCount64 runs coarser
        const ULONGLONG now = GetTickCount64();
        if (now + 100 < holder.releaseDue) {
            ArmReleaseLocked(holder, static_cast<DWORD>(holder.releaseDue - now));
            return;
        }
        runtime = holder.runtime;
    }
    // Ending a runtime whose learning is unsaved would lose that learning.
    // Outside the holder's lock: a session starting meanwhile waits only on the
    // runtime's own mutex, which orders this save against its engine, as a
    // save on the input thread would be.
    const bool saved = runtime->saveLearning();
    std::shared_ptr<ChiaKey::Runtime> released;
    {
        std::lock_guard<std::mutex> lock(holder.mutex);
        if (!pending() || holder.runtime != runtime || GetTickCount64() + 100 < holder.releaseDue) return;
        if (!saved) {
            RetryReleaseLocked(holder);
            Trace("Runtime kept: learning not yet saved; trying again in %lu ms", holder.releaseRetry);
            return;
        }
        holder.releaseDue = 0;
        released = std::move(holder.runtime);
    }
    // Outside the lock: ending it closes the databases, and a session starting
    // meanwhile builds its own runtime, as a package switch does.
    runtime.reset();
    released.reset();
}

void CALLBACK ReleaseTimerFired(PTP_CALLBACK_INSTANCE, PVOID, PTP_TIMER) {
    RuntimeHolder& holder = Holder();
    try {
        ReleaseIfStillUnused(holder);
    } catch (...) {
        // an exception leaving a thread-pool callback would end the app
        try {
            Trace("Runtime release failed; trying again later");
            std::lock_guard<std::mutex> lock(holder.mutex);
            if (holder.releaseDue && holder.liveSessions == 0 && holder.runtime) RetryReleaseLocked(holder);
        } catch (...) {
        }
    }
}

// Whether a save would get the write lock at once. The runtime's own connection
// waits 200 ms for it while holding the mutex every key needs; this one does not.
bool LearningDatabaseIsFree(const std::string& database) {
    sqlite3* connection = nullptr;
    bool free = true;
    // one that will not open is the save's to report
    if (sqlite3_open_v2(database.c_str(), &connection, SQLITE_OPEN_READWRITE, nullptr) == SQLITE_OK) {
        const int result = sqlite3_exec(connection, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr);
        free = result != SQLITE_BUSY && result != SQLITE_LOCKED;
        if (result == SQLITE_OK) sqlite3_exec(connection, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    if (connection) sqlite3_close(connection);
    return free;
}

void CALLBACK LearningTimerFired(PTP_CALLBACK_INSTANCE, PVOID, PTP_TIMER);

// Under the holder's lock; the same kind of timer as ArmReleaseLocked's.
void ArmLearningSaveLocked(RuntimeHolder& holder, DWORD delay) {
    if (!holder.learningTimer) {
        holder.learningTimer = CreateThreadpoolTimer(LearningTimerFired, nullptr, nullptr);
        if (!holder.learningTimer) {
            Trace("CreateThreadpoolTimer failed (%lu): learning waits for the session's end", GetLastError());
            return;
        }
    }
    SetTimerAfter(holder.learningTimer, delay);
}

// After every key, since a pick can also be learned from the key that follows
// it. Looking for unsaved learning walks all of it, so the timer does that.
void NoteLearningKey() {
    RuntimeHolder& holder = Holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    holder.learningPending = true;
    ++holder.learningKeys;
    const ULONGLONG now = GetTickCount64();
    if (!holder.learningSince) holder.learningSince = now;
    // past the limit it starts right after a key, with the gap to the next one to finish in
    ArmLearningSaveLocked(holder, now - holder.learningSince >= holder.learningMax ? 0 : holder.learningIdle);
}

void SaveLearning(RuntimeHolder& holder) {
    std::vector<LearningStore> learning;
    unsigned keys = 0;
    {
        std::lock_guard<std::mutex> lock(holder.mutex);
        learning = holder.learning;
        keys = holder.learningKeys;
        holder.learningSince = 0;
    }
    // Outside the holder's lock, as in ReleaseIfStillUnused: only the runtime's
    // own mutex orders this against the keys.
    bool saved = true;
    for (const LearningStore& store : learning) {
        const auto runtime = store.runtime.lock();
        if (!runtime || !runtime->hasUnsavedLearning()) continue;
        if (!LearningDatabaseIsFree(store.database) || !runtime->saveLearning()) saved = false;
    }
    std::lock_guard<std::mutex> lock(holder.mutex);
    if (saved) holder.learningRetry = 0;
    // a key since then has armed the timer again
    if (holder.learningKeys != keys) return;
    if (saved) {
        holder.learningPending = false;
        return;
    }
    holder.learningRetry = std::min<DWORD>(std::max<DWORD>(holder.learningIdle, holder.learningRetry * 2),
                                           kRuntimeReleaseRetryMaxMilliseconds);
    ArmLearningSaveLocked(holder, holder.learningRetry);
    Trace("Learning not yet saved; trying again in %lu ms", holder.learningRetry);
}

void CALLBACK LearningTimerFired(PTP_CALLBACK_INSTANCE, PVOID, PTP_TIMER) {
    // an exception leaving a thread-pool callback would end the app; the next
    // key, or the session's end, saves what this could not
    try {
        SaveLearning(Holder());
    } catch (...) {
    }
    ++Holder().learningChecks;
}

std::unique_ptr<EngineSession> EngineSession::Create() {
    SessionStarted();
    try {
        std::unique_ptr<ChiaKey::Engine> engine;
        if (const auto runtime = SharedRuntime()) {
            std::string error;
            engine = runtime->createEngine(&error);
            if (!engine) Trace("createEngine failed: %s", error.c_str());
        }
        return std::unique_ptr<EngineSession>(new EngineSession(std::move(engine)));
    } catch (...) {
        // a count left one too high would keep the runtime for good
        SessionEnded();
        throw;
    }
}

bool EngineSession::reopen() {
    if (engine_) return true;
    const ULONGLONG now = GetTickCount64();
    // a runtime opened elsewhere since the last try, e.g. by this very key, needs no wait
    if (now < nextReopen_ && RuntimesOpened() == runtimesOpenedAtReopen_) return false;
    nextReopen_ = now + 1000;
    try {
        // throttled: with no runtime this opens one, as an activation would
        if (const auto runtime = SharedRuntime(true)) {
            std::string error;
            engine_ = runtime->createEngine(&error);
            if (!engine_) Trace("createEngine (retry) failed: %s", error.c_str());
        }
    } catch (...) {
        Trace("createEngine (retry) threw");
    }
    runtimesOpenedAtReopen_ = RuntimesOpened();
    if (engine_) Trace("Engine opened after a failed start");
    return engine_ != nullptr;
}

EngineSession::~EngineSession() {
    // the engine saves its learning as it ends, before the runtime may go
    engine_.reset();
    SessionEnded();
}

bool EngineSession::hasComposition() const { return engine_ && engine_->isComposing(); }
bool EngineSession::wantsShiftRelease() const { return engine_ && engine_->wantsShiftRelease(); }

bool EngineSession::wantsKey(const KeyEvent& event) const {
    if (!engine_) return false;
    if (event.keyUp) return (event.virtualKey == VK_SHIFT || event.virtualKey == VK_LSHIFT ||
                             event.virtualKey == VK_RSHIFT) && wantsShiftRelease();
    const bool composing = hasComposition();
    // Idle editing keys belong to the host, even when ToUnicodeEx returned text.
    // TextService handles explicit full-width mode before asking wantsKey.
    if (!composing && IsNavigationOrEditingKey(event.virtualKey)) return false;
    // most modules decline an idle numpad key, and some hosts lose a key that was claimed first
    if (!composing && IsNumpadKey(event.virtualKey)) return false;
    // Ctrl+1..9 marks the last N composed characters as a user phrase
    if (IsQuickUserPhraseKey(event)) return composing;
    // apps use Ctrl+/ too (editors toggle comments), so only the modes that compose take it;
    // Traditional Mandarin starts with the key, so there it is taken while idle
    if (IsComposeByComponentsKey(event)) {
        const std::string method = engine_->runtime()->primaryInputMethod();
        return method == ChiaKey::Runtime::TraditionalMandarinIdentifier() ||
               (composing && method == ChiaKey::Runtime::SmartMandarinIdentifier());
    }
    // punctuation chords always type; Ctrl+0/1 is left to app zoom and tab keys when idle
    if (IsInputMethodControlKey(event)) return composing || !IsPunctuationListKey(event);
    if (event.control || event.alt) return false;
    if (composing && IsNavigationOrEditingKey(event.virtualKey)) return true;
    // declining here makes TSF skip OnKeyDown and hand the raw key to the app
    return PrintableAsciiFromVirtualKey(event) != 0 || !event.text.empty();
}

namespace {
bool HasHanIdeograph(const std::string& utf8) {
    for (size_t i = 0; i < utf8.size();) {
        const unsigned char lead = static_cast<unsigned char>(utf8[i]);
        const size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        if (i + length > utf8.size()) return false;
        uint32_t code = length == 1 ? lead : lead & (0xFF >> (length + 1));
        for (size_t k = 1; k < length; ++k) code = (code << 6) | (utf8[i + k] & 0x3F);
        if ((code >= 0x3400 && code <= 0x4DBF) || (code >= 0x4E00 && code <= 0x9FFF) ||
            (code >= 0xF900 && code <= 0xFAFF) || (code >= 0x20000 && code <= 0x323AF))
            return true;
        i += length;
    }
    return false;
}

// Smart Mandarin typed Han text, and every runtime is on a V2 package: the
// background updater may now delete what 1.x left in ChiaKeyUpdates\Lexicons.
void NoteV2Typed(const ChiaKey::Runtime& runtime, const std::string& committed) {
    static std::atomic<bool> noted{false};
    if (noted.load() || runtime.primaryInputMethod() != "SmartMandarin" || !HasHanIdeograph(committed)) return;
    std::string writable;
    {
        RuntimeHolder& holder = Holder();
        std::lock_guard<std::mutex> lock(holder.mutex);
        // a session can outlive the private runtime it typed on
        if (holder.privateFallback || holder.runtime.get() != &runtime) return;
        writable = holder.writablePath;
    }
    if (writable.empty()) return;
    const std::wstring marker = Utf8ToWide(OVPathHelper::PathCat(writable, kV2TypedMarker));
    HANDLE file = CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    CloseHandle(file);
    noted = true;
}
}  // namespace

EngineResult EngineSession::handleKey(const KeyEvent& event) {
    if (!engine_) return {};
    // applying settings can rebuild the context, so never mid-composition
    if (!hasComposition()) {
        const auto runtime = SharedRuntime(true);
        if (runtime && runtime != engine_->runtime()) {
            std::string error;
            if (auto fresh = runtime->createEngine(&error)) {
                engine_ = std::move(fresh);
            } else {
                Trace("createEngine on the new runtime failed: %s", error.c_str());
            }
        }
    }
    if (event.keyUp && !wantsKey(event)) return {};
    const bool handled = event.candidateIndex != static_cast<size_t>(-1)
        ? engine_->selectCandidate(event.candidateIndex) : engine_->handleKey(MakeCoreKey(event));
    EngineResult result = MakeResult(engine_->snapshot(), CurrentFrontendSettings().showNotifications);
    result.handled = handled;
    // an open associated-phrase list claims the key, then closes and leaves it to nobody
    if (!handled && IsNumpadKey(event.virtualKey) && !event.control && !event.alt &&
        !hasComposition() && result.committedText.empty()) {
        result.committedText = Utf8ToWide(MakeCoreKey(event).receivedString);
        result.handled = !result.committedText.empty();
        return result;
    }
    if (!result.committedText.empty()) {
        NoteV2Typed(*engine_->runtime(), engine_->snapshot().committedText);
        engine_->acknowledgeCommit();
    }
    NoteLearningKey();
    return result;
}

void EngineSession::reset() {
    if (engine_) engine_->reset();
}

void EngineSession::saveLearningSoon() {
    RuntimeHolder& holder = Holder();
    std::lock_guard<std::mutex> lock(holder.mutex);
    if (holder.learningPending) ArmLearningSaveLocked(holder, 0);
}

}  // namespace ChiaKey::WindowsTsf
