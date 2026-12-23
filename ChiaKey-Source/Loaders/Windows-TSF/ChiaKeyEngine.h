#pragma once

#include <Windows.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <ChiaKeyCore/ChiaKeyCore.h>

namespace ChiaKey::WindowsTsf {

struct EngineCandidate {
    std::wstring selectionKey;
    std::wstring text;
    // shown above the list while this one is highlighted
    std::wstring prompt;
};

// UTF-16 offsets into EngineResult::compositionText.
struct CompositionSegment {
    LONG start = 0;
    LONG length = 0;
};

struct EngineResult {
    bool handled = false;
    bool beep = false;
    std::wstring committedText;
    std::wstring compositionText;
    LONG compositionCursor = 0;
    // drawn solid; the rest of the composition is dotted
    CompositionSegment focusedSegment;
    bool candidatesVisible = false;
    bool horizontalCandidates = false;
    // drawn as suggestions above the text, not as a selection list
    bool phraseCompletion = false;
    size_t highlightedCandidate = 0;
    std::vector<EngineCandidate> candidates;
    // The host renders the complete list in UILess mode, not just our current page.
    std::vector<std::wstring> allCandidates;
    size_t selectedCandidate = 0;
    size_t candidatesPerPage = 0;
    // 1-based, as the page indicator shows it
    size_t candidatePage = 0;
    size_t candidatePageCount = 0;
    // pages [expandedFirstPage, +expandedPageCount) of allCandidates show as columns
    bool candidatesExpanded = false;
    size_t expandedFirstPage = 0;
    size_t expandedPageCount = 0;
    std::wstring message;
    std::wstring notification;
};

struct KeyEvent {
    UINT virtualKey = 0;
    std::wstring text;
    bool shift = false;
    bool control = false;
    bool alt = false;
    bool capsLock = false;
    bool numLock = false;
    bool directText = false;
    bool keyUp = false;
    // Internal mouse selection, dispatched inside the same TSF edit session.
    size_t candidateIndex = static_cast<size_t>(-1);
    unsigned candidateGeneration = 0;
};

// only chords in bpmf-punctuations.cin; other shortcuts belong to the host
bool IsInputMethodControlKey(const KeyEvent& event);
// Ctrl+/ builds a character from the parts typed before the cursor
bool IsComposeByComponentsKey(const KeyEvent& event);
ChiaKey::KeyEvent MakeCoreKey(const KeyEvent& event);
EngineResult MakeResult(const ChiaKey::EngineState& state, bool showNotifications = true);

// InitialInputMode in Windows.plist: Chinese, English or LastUsed
enum class InitialInputMode { Chinese, English, LastUsed };
InitialInputMode ParseInitialInputMode(const std::string& value);

// Preferences/Windows.plist, with the original KeyKey key names
struct FrontendSettings {
    std::string highlightColor = "Purple";  // Purple, Green, Yellow, Red
    std::string backgroundColor = "Black";  // Black, White
    std::string textColor = "White";        // White, Black
    bool backgroundPattern = false;
    bool playSoundOnTypingError = true;
    bool toggleWithControlBackslash = true;
    bool shiftTogglesEnglish = true;
    bool capsLockTogglesEnglish = false;
    InitialInputMode initialInputMode = InitialInputMode::Chinese;
    bool shiftSpaceTogglesFullWidth = true;
    std::string chineseConverterToggleKey = "s";
    std::string repeatLastCommitTextKey = "g";
    std::string soundFilename = "Default";
    bool showNotifications = true;
    bool keyboardFollowsCursor = false;
    bool showStatusBar = true;
    bool transparentStatusBar = false;
    bool statusBarInTray = false;
    bool miniStatusBar = false;
    bool wordCountEnabled = false;
    std::string uiLanguage = "zh-TW";
    std::string reverseLookupMethod;
    bool associatedPhrases = false;
    bool simplifiedOutput = false;
    // Right arrow expands a vertical candidate list into columns of pages
    bool expandableCandidatePanel = true;
    // OneDimensionalCandidatePanelStyle, as the Mac loader names it
    bool horizontalCandidatePanel = false;
    int candidateFontSize = 12;  // points
    // input method identifiers left out of the menus
    std::vector<std::string> suppressedInputMethods;
};

FrontendSettings CurrentFrontendSettings();
// whether SmartMandarin or TraditionalMandarin types the standard Bopomofo keyboard; false
// for any other input method
bool TypesStandardBopomofo(const std::string& method);
bool SetSimplifiedOutput(bool enabled);
bool SetFrontendBool(const std::string& key, bool enabled);
struct StatusWindowState { bool hasPosition = false; LONG left = 0; LONG top = 0; };
StatusWindowState ReadStatusWindowState();
void WriteStatusWindowState(const StatusWindowState& state);
// rereads the plists if they changed; applying them can rebuild contexts
void RefreshSettings(bool throttled = false);
std::string CurrentWritablePath();
// a missing key takes the default; readable is false while the plist cannot be read
ChiaKey::EngineConfig ReadEngineConfig(const std::string& preferencesPath,
                                       bool* readable = nullptr);
FrontendSettings ReadFrontendSettings(const std::string& preferencesPath);
std::wstring SettingsAppPath();
// a file shipped with this version, or with the installed one when this version's folder is
// gone; publishedDirectory is the folder of the backend the loader publishes
std::wstring BundledFilePath(const std::wstring& moduleDirectory,
                             const std::wstring& publishedDirectory, const std::wstring& name);
std::wstring BundledLexiconPath(const std::wstring& moduleDirectory,
                                const std::wstring& publishedDirectory);

struct SymbolEntry {
    std::wstring text;
    std::wstring label;
    std::wstring tooltip;
};

struct SymbolPage {
    std::wstring name;
    bool buttons = false;
    std::vector<SymbolEntry> entries;
};

std::vector<SymbolPage> SymbolPages();
std::wstring UserCannedMessagesPath();

// Preferences/SymbolWindow.plist, so the window follows the user from app to app
struct SymbolWindowState {
    bool visible = false;
    std::wstring page;
    bool hasPosition = false;
    // the bottom stays put when a page of another height is picked
    LONG left = 0;
    LONG bottom = 0;
};

SymbolWindowState ReadSymbolWindowState();
void WriteSymbolWindowState(const SymbolWindowState& state);

// a desktop app's: the shared %APPDATA%\ChiaKey and the lexicon next to the DLL
ChiaKey::RuntimePaths DesktopRuntimePaths();
std::string DesktopWritablePath();

// for tests; must run before the first session
bool InitializeRuntime(const ChiaKey::RuntimePaths& paths, std::string* errorMessage);
// for tests: whether the process holds a runtime right now
bool RuntimeLoaded();
// for tests: how long a runtime outlives its last session (30 s otherwise)
void SetRuntimeReleaseDelayForTests(unsigned milliseconds);
// runtimes this process has opened so far
unsigned RuntimesOpened();
// for tests: how soon learning is saved after a key, and at the latest while typing (1 s and 5 s
// otherwise). Waits out a save already running and calls off the next, until a key or saveLearningSoon().
void SetLearningSaveDelaysForTests(unsigned idleMilliseconds, unsigned maxMilliseconds);
// for tests: times the save timer has looked for learning and finished, saved or not
unsigned LearningChecksForTests();
// for tests: opens a new runtime while sessions are alive, as a new lexicon package does
bool SwitchRuntimeForTests();

std::string CurrentInputMethod();
bool SelectInputMethod(const std::string& identifier);
std::vector<std::pair<std::string, std::wstring>> InputMethods();

class EngineSession final {
public:
    static std::unique_ptr<EngineSession> Create();

    EngineSession(const EngineSession&) = delete;
    EngineSession& operator=(const EngineSession&) = delete;
    // the last session in the process lets the shared runtime go (SessionEnded)
    ~EngineSession();

    bool ready() const noexcept { return engine_ != nullptr; }
    // A session whose runtime could not open when it started (its folder briefly locked, say)
    // has no engine, and every key goes to the app as English while the icon still shows
    // Chinese. Tries again, at most once a second; whether the session has an engine now.
    bool reopen();
    bool hasComposition() const;
    bool wantsKey(const KeyEvent& event) const;
    bool wantsShiftRelease() const;
    EngineResult handleKey(const KeyEvent& event);
    void reset();
    // the user left for another app, which may be the last this one hears: what was
    // learned is saved now, in the background
    void saveLearningSoon();

private:
    explicit EngineSession(std::unique_ptr<ChiaKey::Engine> engine)
        : engine_(std::move(engine)) {}
    std::unique_ptr<ChiaKey::Engine> engine_;
    unsigned long long nextReopen_ = 0;
    unsigned runtimesOpenedAtReopen_ = 0;
};

}  // namespace ChiaKey::WindowsTsf
