#include <algorithm>
#include <fstream>
#include <iostream>
#include <string>

#include "ChiaKeyEngine.h"
#include "OutputFilter.h"
#include "FrontendBehavior.h"
#include "PunctuationKeyboard.h"
#include "SharedState.h"
#include "NotificationWindow.h"
#include <thread>
#include <OVFileHelper.h>
#include <sqlite3.h>
#include <filesystem>
#include "LexiconPackageFixture.h"

using namespace ChiaKey::WindowsTsf;

namespace {

int failures = 0;

void Check(bool condition, const char* what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << std::endl;
        ++failures;
    }
}

KeyEvent Key(UINT virtualKey, bool shift = false, bool control = false) {
    KeyEvent event;
    event.virtualKey = virtualKey;
    event.shift = shift;
    event.control = control;
    return event;
}

bool Type(EngineSession& session, const char* keys) {
    for (const char* key = keys; *key; ++key) {
        const char upper = (*key >= 'a' && *key <= 'z') ? static_cast<char>(*key - 32) : *key;
        if (!session.handleKey(Key(static_cast<UINT>(upper))).handled) return false;
    }
    return true;
}

void TestLayout() {
    // U+20000 takes two UTF-16 units; ranges must not split it
    ChiaKey::EngineState state;
    state.composingText = "\xF0\xA0\x80\x80好";
    state.readingText = "ㄅ";
    state.cursorPosition = 1;
    EngineResult result = MakeResult(state);
    Check(result.compositionText == L"\U00020000ㄅ好", "reading goes in at the cursor");
    Check(result.compositionCursor == 3, "cursor counts UTF-16 units past the reading");
    Check(result.focusedSegment.start == 2 && result.focusedSegment.length == 1,
          "the reading is the focused segment while it is being typed");

    state.readingText.clear();
    state.cursorPosition = 2;
    state.wordSegments = {{0, 1}, {1, 1}};
    result = MakeResult(state);
    Check(result.focusedSegment.start == 2 && result.focusedSegment.length == 1,
          "the word before the cursor is focused");

    state.cursorPosition = 1;
    result = MakeResult(state);
    Check(result.focusedSegment.start == 0 && result.focusedSegment.length == 2,
          "a surrogate-pair word is focused whole");

    state.highlight = {0, 2};
    result = MakeResult(state);
    Check(result.focusedSegment.start == 0 && result.focusedSegment.length == 3,
          "a mark-mode highlight wins over word segments");

    state = {};
    state.candidateState.visible = true;
    state.candidateState.candidates = {"a", "b", "c", "d", "e"};
    state.candidateState.candidatesPerPage = 3;
    state.candidateState.currentPage = 1;
    state.candidateState.pageCount = 2;
    state.candidateState.selectionKeys = {"1", "2"};
    state.candidateState.highlightedIndex = 1;
    state.candidateState.highlightedCandidateIndex = 4;
    result = MakeResult(state);
    Check(result.allCandidates == std::vector<std::wstring>({L"a", L"b", L"c", L"d", L"e"}) &&
              result.selectedCandidate == 4,
          "UILess hosts receive the entire list and global selection");
    Check(result.candidates.size() == 2 && result.candidates[0].text == L"d" &&
              result.candidates[1].selectionKey == L"2" && result.highlightedCandidate == 1,
          "candidates are taken from the current page");
    Check(result.candidatePage == 2 && result.candidatePageCount == 2 &&
              result.candidatesPerPage == 3,
          "the page indicator is 1-based and the page keeps its full height");
}

void TestOutputConversion() {
    EngineResult direct;
    Check(ApplyFullWidthFallback(L' ', direct) && direct.handled && direct.committedText == L"　",
          "unhandled idle space becomes U+3000 in full-width mode");
    direct = {};
    Check(ApplyFullWidthFallback(L'A', direct) && direct.committedText == L"Ａ",
          "unhandled ASCII has a full-width fallback");
    std::wstring ascii;
    for (wchar_t character = L' '; character <= L'~'; ++character) ascii += character;
    Check(ToFullWidth(ascii) ==
                    L"　！＂＃＄％＆＇（）＊＋，－．／０１２３４５６７８９：；＜＝＞？"
                    L"＠ＡＢＣＤＥＦＧＨＩＪＫＬＭＮＯＰＱＲＳＴＵＶＷＸＹＺ［＼］＾＿"
                    L"｀ａｂｃｄｅｆｇｈｉｊｋｌｍｎｏｐｑｒｓｔｕｖｗｘｙｚ｛｜｝～",
          "full width covers printable ASCII");
    direct = {};
    Check(!ApplyFullWidthFallback(L'\t', direct) && !ApplyFullWidthFallback(L'\r', direct) &&
              !direct.handled && direct.committedText.empty(),
          "editing keys cannot become direct full-width text");
    direct.compositionText = L"你好";
    Check(!ApplyFullWidthFallback(L' ', direct) && direct.compositionText == L"你好" &&
              direct.committedText.empty(),
          "fallback preserves a live composition");
    direct = {};
    direct.handled = true;
    direct.committedText = L"你好";
    Check(!ApplyFullWidthFallback(L' ', direct) && direct.committedText == L"你好",
          "fallback preserves engine selection and commits");
    const std::wstring traditional = L"千秋輸入法，臺灣測試繁體龍門";
    Check(FilterCommittedText(traditional, true) == L"千秋输入法，台湾测试繁体龙门",
          "simplified output uses the Mac converter");
    Check(FilterCommittedText(traditional, false) == traditional,
          "traditional output preserves the original text");
    Check(FilterCommittedText(L"ABC 123 ㄅ，。😀\U00020000測試", true) ==
              L"ABC 123 ㄅ，。😀\U00020000测试",
          "conversion preserves Latin, punctuation, Bopomofo, emoji and supplementary Han");
    Check(FilterCommittedText(L"", true).empty(), "empty output remains empty");
    Check(FilterCommittedText(L"汉语输入", true) == L"汉语输入",
          "already simplified text remains simplified");
    Check(FilterCommittedText(L"頭髮著作原著混合著", true) == L"头发著作原著混合着",
          "simplified output converts phrases, not just characters");
    const std::wstring loneSurrogates = std::wstring(L"臺") + L'\xD800' + L"灣" + L'\xDC00';
    Check(FilterCommittedText(loneSurrogates, true) ==
              std::wstring(L"台") + L'\xD800' + L"湾" + L'\xDC00',
          "conversion keeps lone surrogates in place");
    ChiaKey::EngineState state;
    state.composingText = "繁體";
    state.committedText = "繁體";
    state.candidateState.visible = true;
    state.candidateState.candidates = {"繁體"};
    state.candidateState.selectionKeys = {"1"};
    state.candidateState.candidatesPerPage = 1;
    state.candidateState.pageCount = 1;
    const EngineResult result = MakeResult(state);
    Check(result.compositionText == L"繁體" && !result.candidates.empty() &&
              result.candidates[0].text == L"繁體" &&
              FilterCommittedText(result.committedText, true) == L"繁体",
          "conversion leaves composition and candidates traditional");
}

void TestKeys() {
    KeyEvent shiftedComma = Key(VK_OEM_COMMA, true);
    ChiaKey::KeyEvent core = MakeCoreKey(shiftedComma);
    Check(core.keyCode == '<' && core.modifiers.shift, "keyCode carries the shifted character");

    Check(!MakeCoreKey(Key('7')).modifiers.numLock, "a main-row digit is not a numpad key");
    const ChiaKey::KeyEvent eight = MakeCoreKey(Key(VK_NUMPAD8));
    Check(eight.modifiers.numLock && eight.receivedString == "8", "a numpad digit types itself");
    KeyEvent divide = Key(VK_DIVIDE);
    divide.text = L"/";
    Check(MakeCoreKey(divide).modifiers.numLock, "a numpad operator is not a Bopomofo key");

    Check(IsInputMethodControlKey(Key(VK_OEM_COMMA, false, true)), "Ctrl+, is a punctuation chord");
    Check(!IsInputMethodControlKey(Key('C', false, true)), "Ctrl+C stays with the host");
    Check(IsComposeByComponentsKey(Key(VK_OEM_2, false, true)) &&
              !IsComposeByComponentsKey(Key(VK_OEM_2, true, true)) &&
              !IsComposeByComponentsKey(Key(VK_OEM_2)),
          "only Ctrl+/ composes by components");
    KeyEvent controlAlt = Key('A', false, true);
    controlAlt.alt = true;
    Check(IsInputMethodControlKey(controlAlt), "Ctrl+Alt+A is a punctuation chord");
}

void TestNumpad() {
    for (const char* method : {"SmartMandarin", "TraditionalMandarin", "Generic-cj-cin"}) {
        Check(SelectInputMethod(method), "the numpad test selects its input method");
        std::unique_ptr<EngineSession> session = EngineSession::Create();
        Check(session && session->ready(), "the numpad session is ready");
        if (!session || !session->ready()) continue;
        for (UINT key = VK_NUMPAD0; key <= VK_DIVIDE; ++key) {
            KeyEvent event = Key(key);
            event.text = L"7";
            Check(!session->wantsKey(event), "an idle numpad key goes straight to the host");
        }
        Check(session->wantsKey(Key('A')), "main keys still type");
        session->handleKey(Key('A'));
        Check(session->hasComposition() && session->wantsKey(Key(VK_NUMPAD7)),
              "a numpad key stays with a composition");
        KeyEvent eight = Key(VK_NUMPAD8);
        eight.text = L"8";
        const std::wstring typed = session->handleKey(eight).compositionText;
        Check(typed.find(L'ㄚ') == std::wstring::npos, "a numpad digit is not a Bopomofo key");
        if (std::string(method) == "SmartMandarin") continue;
        session->reset();
        const EngineResult unclaimed = session->handleKey(eight);
        Check(unclaimed.handled && unclaimed.committedText == L"8",
              "a claimed numpad digit is typed when no module takes it");
    }
    SelectInputMethod("SmartMandarin");
    std::unique_ptr<EngineSession> session = EngineSession::Create();
    Check(session && Type(*session, "aj4"), "a syllable is typed");
    if (session)
        Check(session->handleKey(Key(VK_NUMPAD7)).compositionText.find(L'7') != std::wstring::npos,
              "a numpad digit joins the sentence");
}

// a table where 木木 makes 林, keyed by this lexicon's own readings
bool WriteCompositionTable(const std::string& lexicon, const std::string& directory) {
    const auto readingOf = [&lexicon](const char* character) {
        std::string reading;
        sqlite3* database = nullptr;
        sqlite3_stmt* statement = nullptr;
        if (sqlite3_open_v2(lexicon.c_str(), &database, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK &&
            sqlite3_prepare_v2(database, "SELECT qstring FROM unigrams WHERE current = ? "
                               "ORDER BY probability DESC LIMIT 1", -1, &statement, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(statement, 1, character, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(statement) == SQLITE_ROW)
                reading = reinterpret_cast<const char*>(sqlite3_column_text(statement, 0));
        }
        sqlite3_finalize(statement);
        sqlite3_close(database);
        return reading;
    };
    const std::string wood = readingOf("木"), forest = readingOf("林");
    if (wood.size() != 2 || forest.size() != 2) return false;
    const std::string path = directory + "/ComponentCompositions.db";
    DeleteFileW(OpenVanilla::OVUTF16::FromUTF8(path).c_str());
    char* sql = sqlite3_mprintf("CREATE TABLE compositions (key TEXT PRIMARY KEY, value TEXT NOT NULL);"
                                "INSERT INTO compositions VALUES(%Q, %Q);"
                                "CREATE TABLE characters (key TEXT PRIMARY KEY, value TEXT NOT NULL);"
                                "INSERT INTO characters VALUES('木木', '林');"
                                "CREATE TABLE readings (key TEXT PRIMARY KEY, value TEXT NOT NULL);"
                                "INSERT INTO readings VALUES('林', %Q);",
                                (wood + wood).c_str(), (forest + "林").c_str(), forest.c_str());
    sqlite3* database = nullptr;
    const bool made = sqlite3_open(path.c_str(), &database) == SQLITE_OK &&
                      sqlite3_exec(database, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
    sqlite3_free(sql);
    sqlite3_close(database);
    return made;
}

void TestComposeByComponents() {
    const KeyEvent compose = Key(VK_OEM_2, false, true);
    std::unique_ptr<EngineSession> session = EngineSession::Create();
    Check(session && session->ready(), "the compose session is ready");
    if (!session || !session->ready()) return;
    Check(!session->wantsKey(compose), "idle Ctrl+/ stays with the host");
    Check(Type(*session, "aj4aj4"), "two parts are typed");
    Check(session->wantsKey(compose), "Ctrl+/ is taken while composing");
    const EngineResult list = session->handleKey(compose);
    Check(list.handled && list.candidatesVisible && !list.candidates.empty() &&
              list.candidates[0].text == L"林",
          "Ctrl+/ offers the character the parts make");
    Check(!list.candidates.empty() && list.candidates[0].prompt == L"ㄌㄧㄣˊ",
          "the composed character carries its reading");
    KeyEvent pick;
    pick.candidateIndex = 0;
    Check(session->handleKey(pick).compositionText == L"林", "the pick replaces the parts");
    session->reset();
    Type(*session, "aj");
    Check(session->handleKey(compose).handled, "Ctrl+/ inside a reading does not reach the host");
    session->reset();

    if (!SelectInputMethod("TraditionalMandarin")) {
        Check(false, "Traditional Mandarin can be selected");
        return;
    }
    session = EngineSession::Create();
    Check(session && session->wantsKey(compose), "Traditional Mandarin takes Ctrl+/ while idle");
    if (session) {
        session->handleKey(compose);
        Check(session->wantsKey(Key(VK_ESCAPE)) && session->wantsKey(Key(VK_BACK)),
              "an open run of parts keeps Esc and Backspace from the host");
        const auto pickWood = [&session]() {
            Type(*session, "aj");
            const EngineResult list = session->handleKey(Key('4'));
            for (size_t i = 0; i < list.candidates.size(); ++i) {
                if (list.candidates[i].text != L"木") continue;
                KeyEvent choice;
                choice.candidateIndex = i;
                return session->handleKey(choice);
            }
            return EngineResult();
        };
        pickWood();
        const EngineResult built = pickWood();
        Check(built.candidatesVisible && built.candidates.size() == 1 &&
                  built.candidates[0].text == L"林",
              "the second part lists what the parts build");
        Check(session->handleKey(pick).committedText == L"林", "a click commits the character");
        session->reset();
    }
    SelectInputMethod("SmartMandarin");
}

void TestFileTimestamps(const char* writable) {
    const std::string path = std::string(writable) + "/timestamp-test.txt";
    std::ofstream(path) << "timestamp fixture";
    const std::wstring wide = OpenVanilla::OVUTF16::FromUTF8(path);
    HANDLE file = CreateFileW(wide.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(file != INVALID_HANDLE_VALUE, "timestamp fixture can be opened");
    if (file == INVALID_HANDLE_VALUE) return;
    const ULONGLONG epoch = 116444736000000000ULL;
    for (const ULONGLONG ticks : {epoch + 1700000000ULL * 10000000ULL + 1234567ULL,
                                  epoch, epoch - 1}) {
        ULARGE_INTEGER value;
        value.QuadPart = ticks;
        FILETIME time = {value.LowPart, value.HighPart};
        Check(SetFileTime(file, nullptr, nullptr, &time) != 0, "fixture write time can be set");
        const auto timestamp = OpenVanilla::OVPathHelper::TimestampForPath(path);
        const ULONGLONG unixTicks = ticks > epoch ? ticks - epoch : 0;
        Check(timestamp.timestamp() == static_cast<time_t>(unixTicks / 10000000ULL) &&
                  timestamp.subtimestamp() == static_cast<time_t>(unixTicks % 10000000ULL),
              "FILETIME uses Unix seconds and retains fractional ticks, clamping before epoch");
    }
    CloseHandle(file);
    DeleteFileW(wide.c_str());
}

void TestSession() {
    std::unique_ptr<EngineSession> session = EngineSession::Create();
    Check(session && session->ready(), "session is ready");
    if (!session || !session->ready()) return;

    Check(!session->wantsKey(Key(VK_SPACE)), "idle space stays with the host");
    Check(!session->wantsKey(Key(VK_TAB)), "idle Tab stays with the host");
    for (const auto& editing : std::vector<std::pair<UINT, std::wstring>>{
             {VK_TAB, L"\t"}, {VK_RETURN, L"\r"}, {VK_BACK, L"\b"}, {VK_ESCAPE, L"\x1b"}}) {
        KeyEvent event = Key(editing.first);
        event.text = editing.second;
        Check(!session->wantsKey(event), "idle editing text from ToUnicodeEx stays with the host");
        Check(MakeCoreKey(event).receivedString.empty(), "editing keys retain their core identity");
    }
    Check(!session->wantsKey(Key('2', false, true)), "Ctrl+2 without a composition stays with the host");
    Check(session->wantsKey(Key(VK_OEM_COMMA, false, true)),
          "Ctrl+, types punctuation without a composition");
    Check(!session->wantsKey(Key('0', false, true)), "Ctrl+0 without a composition stays with the host");
    Check(!session->wantsKey(Key('1', false, true)), "Ctrl+1 without a composition stays with the host");
    Check(Type(*session, "su"), "pre-space reading keys are handled");
    Check(session->wantsKey(Key(VK_SPACE)), "space while reading goes to the engine");
    EngineResult reading = session->handleKey(Key(VK_SPACE));
    Check(reading.handled && reading.committedText.empty() && !reading.compositionText.empty(),
          "space finishes a reading without inserting host whitespace");
    session->reset();
    // Caps Lock latched: ToUnicodeEx reports uppercase text, and the engine sees no latch
    const FrontendSettings capsDefaults;
    for (const char key : std::string("SU3CL3")) {
        KeyEvent event = Key(static_cast<UINT>(key));
        event.text.assign(1, static_cast<wchar_t>(key));
        event.capsLock = CapsLockForKeys(true, capsDefaults);
        session->handleKey(event);
    }
    Check(session->handleKey(Key(VK_RIGHT)).compositionText == L"你好",
          "Caps Lock on types Chinese, as in Microsoft Bopomofo");
    session->reset();
    Check(Type(*session, "su3cl3"), "你好 keys are handled");
    EngineResult result = session->handleKey(Key(VK_RIGHT));
    Check(result.compositionText == L"你好", "composes 你好");
    Check(result.compositionCursor == 2, "cursor at the end");
    Check(result.focusedSegment.length > 0, "a word is focused");
    Check(session->wantsKey(Key('2', false, true)), "Ctrl+2 in a composition goes to the engine");
    Check(!session->wantsKey(Key('C', false, true)), "Ctrl+C in a composition stays with the host");
    Check(session->wantsKey(Key(VK_OEM_COMMA, false, true)), "Ctrl+, in a composition goes to the engine");

    result = session->handleKey(Key(VK_SPACE));
    Check(result.candidatesVisible && !result.candidates.empty() &&
              result.candidates[0].selectionKey == L"1",
          "space opens candidates with selection keys");
    result = session->handleKey(Key(VK_ESCAPE));
    Check(!result.candidatesVisible, "Esc closes the candidate list");

    result = session->handleKey(Key(VK_RETURN));
    Check(result.committedText == L"你好", "Return commits 你好");
    Check(!session->hasComposition(), "nothing left after the commit");
    Check(!session->wantsKey(Key(VK_SPACE)), "space after a commit stays with the host");

    Check(Type(*session, "su3cl3"), "pre-Tab 你好 keys are handled");
    result = session->handleKey(Key(VK_LEFT));
    Check(result.compositionCursor == 1, "cursor moves between 你 and 好");
    Check(result.focusedSegment.length == 2, "你好 starts as one word");
    KeyEvent tab = Key(VK_TAB);
    tab.text = L"\t";  // ToUnicodeEx output from a real Windows Tab key
    Check(session->wantsKey(tab), "Tab in a composition goes to the engine");
    result = session->handleKey(tab);
    Check(result.handled && !result.beep && result.committedText.empty() &&
              result.compositionText == L"你好" && result.compositionCursor == 1 &&
              result.focusedSegment.length == 1,
          "Tab splits the word at the cursor without committing or inserting a tab");
    result = session->handleKey(tab);
    Check(result.handled && !result.beep && result.committedText.empty() &&
              result.compositionText == L"你好" && result.focusedSegment.length == 2,
          "a second Tab restores the word path");
    session->reset();

    result = session->handleKey(Key(VK_OEM_COMMA, true));
    Check(result.compositionText == L"，", "Shift+, composes a full-width comma");
    session->reset();

    KeyEvent controlAltSemicolon = Key(VK_OEM_1, false, true);
    controlAltSemicolon.alt = true;
    Check(session->wantsKey(controlAltSemicolon), "Ctrl+Alt+; goes to the engine");
    result = session->handleKey(controlAltSemicolon);
    Check(result.handled && (result.compositionText + result.committedText) == L"；",
          "Ctrl+Alt+; types a full-width semicolon");
    session->reset();
    Check(!session->hasComposition(), "reset drops the composition");
}

void WritePlist(const std::string& path, const std::string& body) {
    std::ofstream out(path, std::ios::trunc);
    out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\">\n<dict>\n"
        << body << "</dict>\n</plist>\n";
}

std::string Entry(const char* key, const char* value) {
    return std::string("\t<key>") + key + "</key>\n\t<string>" + value + "</string>\n";
}

// Picks a different candidate for 你好, then types it again: the pick sticks
// only when learning is on. Picks 你好 back so later tests see it.
bool PickSticks(const std::string& preferences, const std::string& plistEntries) {
    WritePlist(preferences + "\\SmartMandarin.plist", plistEntries);
    std::unique_ptr<EngineSession> session = EngineSession::Create();
    Type(*session, "su3cl3");
    const EngineResult list = session->handleKey(Key(VK_DOWN));
    // the first candidate that is not 你好, whatever the lexicon's order
    size_t other = 0;
    while (other < list.candidates.size() && list.candidates[other].text == L"你好") ++other;
    bool sticks = false;
    std::wstring picked;
    if (list.candidatesVisible && other < list.candidates.size()) {
        KeyEvent pick;
        pick.candidateIndex = other;
        picked = session->handleKey(pick).compositionText;
        session->handleKey(Key(VK_RETURN));
        Type(*session, "su3cl3");
        sticks = session->handleKey(Key(VK_RIGHT)).compositionText == picked;
    } else {
        Check(false, "a candidate list to pick from");
    }
    session->reset();

    // undo with learning on, whatever the test set
    WritePlist(preferences + "\\SmartMandarin.plist", Entry("KeyboardLayout", "Standard"));
    session = EngineSession::Create();
    Type(*session, "su3cl3");
    const EngineResult again = session->handleKey(Key(VK_DOWN));
    for (size_t i = 0; i < again.candidates.size(); ++i) {
        if (again.candidates[i].text != L"你好") continue;
        KeyEvent back;
        back.candidateIndex = i;
        session->handleKey(back);
        break;
    }
    session->handleKey(Key(VK_RETURN));
    session->reset();
    return sticks && picked != L"你好";
}

void TestLearningPauseFollowsPlist(const std::string& preferences) {
    Check(!PickSticks(preferences, Entry("KeyboardLayout", "Standard") +
                                       Entry("LearningPaused", "true")),
          "a paused runtime does not learn a pick");
    Check(PickSticks(preferences, Entry("KeyboardLayout", "Standard")),
          "dropping the key from the plist resumes learning without a restart");
}

void TestSettings(const std::string& writableDir) {
    const std::string preferences = writableDir + "\\Preferences";
    WritePlist(preferences + "\\Windows.plist",
               Entry("HighlightColor", "Green") +
                   Entry("ToggleInputMethodWithControlBackslash", "false") +
                   Entry("ShiftTogglesTemporaryEnglish", "false") +
                   Entry("EnablesCapsLockAsAlphanumericModeToggle", "true") +
                   Entry("ShiftSpaceTogglesFullWidth", "false") +
                   Entry("InitialInputMode", "English") +
                   Entry("ChineseConverterToggleKey", "k") +
                   Entry("RepeatLastCommitTextKey", "r") +
                   Entry("SoundFilename", "C:/Windows/Media/notify.wav") +
                   Entry("ShouldUseNotifyWindow", "false") +
                   Entry("KeyboardFormShouldFollowCursor", "true") +
                   Entry("UiLanguage", "en") + Entry("CandidateFontSize", "16") +
                   "\t<key>ModulesSuppressedFromUI</key>\n\t<array>\n\t\t<string>Generic-simplex-cin"
                   "</string>\n\t\t<string>TraditionalMandarin</string>\n\t</array>\n");
    // the settings app writes the whole module plist, as the core does
    WritePlist(preferences + "\\SmartMandarin.plist",
               Entry("KeyboardLayout", "ETen") + Entry("CandidateSelectionKeys", "") +
                   Entry("ShowCandidateListWithSpace", "true"));

    std::unique_ptr<EngineSession> session = EngineSession::Create();
    const FrontendSettings frontend = CurrentFrontendSettings();
    Check(frontend.highlightColor == "Green", "a changed Windows.plist is reread");
    Check(frontend.uiLanguage == "en" && ReadEngineConfig(preferences).locale == "en",
          "new runtimes use the selected UI locale, including module notifications");
    Check(!frontend.toggleWithControlBackslash, "boolean settings are read");
    Check(frontend.textColor == "White", "missing keys keep their defaults");
    Check(frontend.candidateFontSize == 16, "the candidate font size is read");
    Check(!frontend.shiftTogglesEnglish, "the Shift tap toggle can be turned off");
    Check(!frontend.shiftSpaceTogglesFullWidth, "the Shift+Space width toggle can be turned off");
    Check(frontend.initialInputMode == InitialInputMode::English, "the startup input mode is read");
    Check(ParseInitialInputMode("LastUsed") == InitialInputMode::LastUsed &&
              ParseInitialInputMode("") == InitialInputMode::Chinese &&
              ParseInitialInputMode("english") == InitialInputMode::Chinese,
          "unknown startup modes fall back to Chinese, as before the setting existed");
    Check(frontend.capsLockTogglesEnglish && frontend.chineseConverterToggleKey == "k" &&
              frontend.repeatLastCommitTextKey == "r" && !frontend.showNotifications && frontend.keyboardFollowsCursor &&
              frontend.soundFilename == "C:/Windows/Media/notify.wav",
          "legacy general and sound settings load from the same plist");
    Check(!frontend.simplifiedOutput, "simplified output defaults off");
    Check(frontend.suppressedInputMethods.size() == 2 &&
              frontend.suppressedInputMethods[0] == "Generic-simplex-cin",
          "the input methods hidden from the menu are read as an array");
    Check(SetSimplifiedOutput(true) && CurrentFrontendSettings().simplifiedOutput &&
              ReadFrontendSettings(preferences).simplifiedOutput,
          "menu toggle enables simplified output and saves it");
    Check(CurrentFrontendSettings().highlightColor == "Green" &&
              CurrentFrontendSettings().suppressedInputMethods.size() == 2,
          "output toggle preserves other frontend preferences");
    Check(SetSimplifiedOutput(false) && !ReadFrontendSettings(preferences).simplifiedOutput,
          "menu toggle restores traditional output and saves it");
    Check(!frontend.horizontalCandidatePanel && !ReadEngineConfig(preferences).horizontalCandidatePanel,
          "candidate lists stay vertical by default");
    // a folder of its own, so later tests keep the vertical list
    const std::string horizontal = writableDir + "\\HorizontalPreferences";
    CreateDirectoryA(horizontal.c_str(), nullptr);
    WritePlist(horizontal + "\\Windows.plist", Entry("OneDimensionalCandidatePanelStyle", "Horizontal"));
    Check(ReadFrontendSettings(horizontal).horizontalCandidatePanel &&
              ReadEngineConfig(horizontal).horizontalCandidatePanel,
          "the Mac loader's horizontal panel style is read");

    Type(*session, "su3cl3");
    Check(session->handleKey(Key(VK_RIGHT)).compositionText != L"你好",
          "a changed SmartMandarin.plist applies the keyboard layout");
    session->reset();

    WritePlist(preferences + "\\SmartMandarin.plist", Entry("KeyboardLayout", "Standard"));
    session = EngineSession::Create();
    Type(*session, "su3cl3");
    Check(session->handleKey(Key(VK_RIGHT)).compositionText == L"你好",
          "switching the layout back applies too");
    session->reset();

    // a restored backup keeps its old timestamp, older than what the engine last wrote
    WritePlist(preferences + "\\SmartMandarin.plist", Entry("KeyboardLayout", "ETen"));
    session = EngineSession::Create();
    WritePlist(preferences + "\\SmartMandarin.plist", Entry("KeyboardLayout", "Standard"));
    {
        HANDLE file = CreateFileA((preferences + "\\SmartMandarin.plist").c_str(),
                                  FILE_WRITE_ATTRIBUTES, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        FILETIME old{};
        SYSTEMTIME year2020{2020, 1, 3, 1, 0, 0, 0, 0};
        SystemTimeToFileTime(&year2020, &old);
        SetFileTime(file, nullptr, nullptr, &old);
        CloseHandle(file);
    }
    session = EngineSession::Create();
    Type(*session, "su3cl3");
    Check(session->handleKey(Key(VK_RIGHT)).compositionText == L"你好",
          "a plist restored with an older timestamp still applies");
    session->reset();

    const ChiaKey::EngineConfig config = ReadEngineConfig(preferences);
    Check(config.keyboardLayout == "Standard" && config.showCandidateListWithSpace,
          "a missing key falls back to the default");
    Check(!config.backtickPunctuationPrefix, "the ` punctuation prefix defaults off");
    Check(!config.learningPaused, "learning is on by default");
    Check(config.punctuationWidth == "Lexicon", "punctuation keeps the lexicon's width by default");
    Check(config.toneKeyReplacesPreviousTone, "a lone tone key re-tones by default");

    WritePlist(preferences + "\\SmartMandarin.plist",
               Entry("KeyboardLayout", "Standard") + Entry("BacktickPunctuationPrefix", "true") +
                   Entry("LearningPaused", "true") + Entry("PunctuationWidth", "HalfWidth") +
                   Entry("ToneKeyReplacesPreviousTone", "false"));
    Check(ReadEngineConfig(preferences).punctuationWidth == "HalfWidth",
          "the punctuation width is read");
    Check(!ReadEngineConfig(preferences).toneKeyReplacesPreviousTone,
          "the tone key option is read");
    Check(ReadEngineConfig(preferences).backtickPunctuationPrefix,
          "the ` punctuation prefix is read");
    Check(ReadEngineConfig(preferences).learningPaused, "the learning pause is read");
    session = EngineSession::Create();
    EngineResult backtick = session->handleKey(Key(VK_OEM_3));
    Check(backtick.handled && backtick.committedText.empty(), "` waits for the next key");
    Check(session->hasComposition() && session->wantsKey(Key(VK_ESCAPE)),
          "a pending ` keeps Esc and space with the engine");
    backtick = session->handleKey(Key(VK_OEM_1, true));
    Check(backtick.committedText == L"：", "` then Shift+; types a full-width colon");
    Check(session->handleKey(Key(VK_OEM_3)).handled &&
              session->handleKey(Key(VK_OEM_PERIOD)).committedText == L"。",
          "` then . types a full-width period");
    Check(session->handleKey(Key(VK_OEM_COMMA, true)).compositionText == L",",
          "half-width punctuation types Shift+, as a plain comma");
    session->reset();

    // the running runtime has the prefix on; dropping the key must turn it off
    WritePlist(preferences + "\\SmartMandarin.plist", Entry("KeyboardLayout", "Standard"));
    session = EngineSession::Create();
    Check(session != nullptr, "a session to retype ` in");
    session->handleKey(Key(VK_OEM_3));
    Check(session->handleKey(Key(VK_OEM_1, true)).committedText != L"：",
          "a plist without the key turns the ` prefix back off without a restart");
    session->reset();
    const ChiaKey::EngineConfig defaults;
    const ChiaKey::EngineConfig missing = ReadEngineConfig(writableDir + "\\no-such-folder");
    Check(missing.keyboardLayout == defaults.keyboardLayout &&
              missing.candidateSelectionKeys == defaults.candidateSelectionKeys &&
              missing.candidateCursorAtEndOfTargetBlock ==
                  defaults.candidateCursorAtEndOfTargetBlock &&
              missing.showCandidateListWithSpace == defaults.showCandidateListWithSpace &&
              missing.clearComposingTextWithEsc == defaults.clearComposingTextWithEsc &&
              missing.shiftKeyAlwaysCommitUppercaseCharacters ==
                  defaults.shiftKeyAlwaysCommitUppercaseCharacters &&
              missing.backtickPunctuationPrefix == defaults.backtickPunctuationPrefix &&
              missing.punctuationWidth == defaults.punctuationWidth &&
              missing.toneKeyReplacesPreviousTone == defaults.toneKeyReplacesPreviousTone &&
              !missing.learningPaused &&
              missing.composingTextBufferSize == defaults.composingTextBufferSize,
          "a missing plist reads every engine setting as its default");
    TestLearningPauseFollowsPlist(preferences);
    WritePlist(preferences + "\\SmartMandarin.plist", Entry("KeyboardLayout", "Standard"));
}

void TestGenericInputMethods() {
    Check(SelectInputMethod("Generic-cj-cin"), "Cangjie can be selected");
    std::unique_ptr<EngineSession> session = EngineSession::Create();
    Type(*session, "hapi");
    EngineResult result = session->handleKey(Key(VK_SPACE));
    if (result.committedText != L"的") {
        Check(result.candidatesVisible && !result.candidates.empty() && result.candidates[0].text == L"的",
              "Cangjie hapi offers 的");
        result = session->handleKey(Key('1'));
    }
    Check(result.committedText == L"的" || result.compositionText == L"的",
          "Cangjie hapi gives 的");
    session.reset();

    const auto methods = InputMethods();
    const bool userTable = std::any_of(methods.begin(), methods.end(), [](const auto& method) {
        return method.first == "Generic-test-cin" && method.second == L"測試";
    });
    Check(userTable, "a .cin under Tables/Generic is listed with its %cname");
    Check(SelectInputMethod("Generic-test-cin"), "the user table can be selected");
    session = EngineSession::Create();
    Type(*session, "ab");
    result = session->handleKey(Key(VK_SPACE));
    Check(result.committedText == L"測" || result.compositionText == L"測" ||
              (result.candidatesVisible && !result.candidates.empty() && result.candidates[0].text == L"測"),
          "the user table composes from its own chardef");
    session.reset();

    Check(SelectInputMethod("SmartMandarin"), "Smart Mandarin can be selected back");

    // what the touch keyboard layout follows
    Check(TypesStandardBopomofo("SmartMandarin"), "Smart Mandarin types the standard keyboard");
    Check(!TypesStandardBopomofo("Generic-cj-cin"), "a table is not a Bopomofo keyboard");
    const std::string traditional = CurrentWritablePath() + "\\Preferences\\TraditionalMandarin.plist";
    const std::string saved = traditional + ".saved";
    const bool hadTraditional = CopyFileA(traditional.c_str(), saved.c_str(), FALSE) != 0;
    WritePlist(traditional, Entry("KeyboardLayout", "ETen"));
    Check(!TypesStandardBopomofo("TraditionalMandarin"), "Traditional Mandarin follows its own keyboard");
    WritePlist(traditional, Entry("KeyboardLayout", "standard"));
    Check(TypesStandardBopomofo("TraditionalMandarin"), "keyboard names are matched the way the modules match them");
    WritePlist(traditional, Entry("KeyboardLayout", "IBM"));
    Check(TypesStandardBopomofo("TraditionalMandarin"), "an unknown keyboard types the standard one");
    if (hadTraditional) MoveFileExA(saved.c_str(), traditional.c_str(), MOVEFILE_REPLACE_EXISTING);
    else DeleteFileA(traditional.c_str());
}

void WriteUserTable(const std::string& writableDir) {
    CreateDirectoryA((writableDir + "\\Tables").c_str(), nullptr);
    CreateDirectoryA((writableDir + "\\Tables\\Generic").c_str(), nullptr);
    std::ofstream out(writableDir + "\\Tables\\Generic\\test.cin", std::ios::binary);
    out << "%gen_inp\n%ename TestTable\n%cname 測試\n%selkey 123456789\n"
           "%keyname begin\na 甲\nb 乙\n%keyname end\n"
           "%chardef begin\nab 測\n%chardef end\n";
}

}  // namespace

void TestHistoryHost() {
    const std::wstring scope = L".Test.Host." + std::to_wstring(GetCurrentProcessId());
    wchar_t executable[MAX_PATH]{};
    GetModuleFileNameW(nullptr, executable, MAX_PATH);
    const std::wstring module(executable);
    const auto separator = module.find_last_of(L"\\/");
    const auto host = module.substr(0, separator) + L"\\ChiaKeyStateHost.exe";
    Check(!EnsureHistoryHost(host + L".missing", scope, 20), "missing history helper fails without replacing memory");
    {
        SharedCommitHistory writer(scope);
        writer.record(L"原宿主已關閉😀");
        Check(EnsureHistoryHost(host, scope, 10000), "real session host signals readiness");
        Check(EnsureHistoryHost(host, scope, 1000), "second launch reuses the existing session host");
    }
    // There are now no TIP instances holding the mapping; only the real helper remains.
    {
        SharedCommitHistory later(scope);
        Check(later.replay(false) == L"原宿主已關閉😀", "later typing host retains text after all original hosts exit");
        later.record(L"後來的宿主");
    }
    {
        SharedCommitHistory third(scope);
        Check(third.replay(false) == L"後來的宿主", "session host preserves a second mapping lifetime");
    }
    Check(StopHistoryHost(scope), "history helper accepts a session-scoped stop signal");
    // Wait for the helper to release its mapping, without leaving a fixture resident.
    bool gone = false;
    for (int attempt = 0; attempt < 200; ++attempt) {
        SharedCommitHistory afterStop(scope);
        if (afterStop.replay(false).empty()) { gone = true; break; }
        Sleep(10);
    }
    Check(gone, "stopped helper releases session history rather than persisting plaintext");
}

void TestSharedState(const std::string& writable) {
    const std::wstring scope = L".Test." + std::to_wstring(GetCurrentProcessId());
    SharedCommitHistory first(scope), second(scope);
    first.setStatusOwner(reinterpret_cast<HWND>(1234));
    Check(second.statusOwner() == reinterpret_cast<HWND>(1234), "active status ownership is shared between hosts");
    first.record(L"你好😀");
    Check(second.replay(false) == L"你好😀" && second.replay(true).empty(),
          "different TIP instances share actual output but refuse mid-composition replay");
    wchar_t executable[MAX_PATH]{};
    GetModuleFileNameW(nullptr, executable, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(executable) + L"\" --history-child " + scope;
    STARTUPINFOW startup{sizeof(startup)}; PROCESS_INFORMATION process{};
    if (CreateProcessW(executable, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                       nullptr, nullptr, &startup, &process)) {
        const DWORD wait = WaitForSingleObject(process.hProcess, 10000);
        DWORD code = 99; GetExitCodeProcess(process.hProcess, &code);
        Check(wait == WAIT_OBJECT_0 && code == 0 && first.replay(false) == L"另一個程序",
              "another process can update the session history");
        CloseHandle(process.hThread); CloseHandle(process.hProcess);
    } else Check(false, "launch session history child");
    const std::wstring huge(65537, L'甲');
    first.record(huge);
    Check(first.replay(false) == huge && second.replay(false).empty(),
          "oversized history cannot replay a truncated or stale commit in another instance");
    first.record(L"短文");
    Check(second.replay(false) == L"短文", "a later normal commit restores shared history");
    const std::string path = writable + "\\word-count-test";
    CreateDirectoryA(path.c_str(), nullptr);
    Check(ClearWordCounts(path), "clear independent word-count fixture");
    Check(CommittedCodePoints(L"你好😀\U00020000") == 4, "counts Unicode scalars, not UTF-16 units");
    Check(AddWordCount(path, L"旧", 94) && AddWordCount(path, L"你好", 100) &&
          AddWordCount(path, L"😀", 101), "persist counts by local calendar day");
    WordCounts counts;
    Check(ReadWordCounts(path + "-missing", 101, &counts) && counts.total == 0 &&
          !OpenVanilla::OVPathHelper::PathExists(path + "-missing"),
          "new profiles read zero counters without creating a database or directory");
    Check(ReadWordCounts(path, 101, &counts) && counts.today == 1 && counts.week == 3 && counts.total == 4,
          "rolling seven-day count excludes older days without dropping the total");
    Check(ReadWordCounts(path, 102, &counts) && counts.today == 0 && counts.week == 3 && counts.total == 4,
          "reading after midnight rolls today's count forward");
    bool a = false, b = false;
    std::thread writerA([&] { a = AddWordCount(path, L"甲乙", 102); });
    std::thread writerB([&] { b = AddWordCount(path, L"丙丁", 102); });
    writerA.join(); writerB.join();
    Check(a && b && ReadWordCounts(path, 102, &counts) && counts.today == 4 && counts.total == 8,
          "simultaneous hosts update counters transactionally");
    sqlite3* blocked = nullptr;
    Check(sqlite3_open((path + "/WindowsWordCount.db").c_str(), &blocked) == SQLITE_OK &&
          sqlite3_exec(blocked, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) == SQLITE_OK,
          "hold a writer transaction for the contention fixture");
    Check(ReadWordCounts(path, 102, &counts) && counts.total == 8,
          "reading counters does not require a write lock");
    bool waited = false;
    std::thread delayedWriter([&] { waited = AddWordCount(path, L"甲", 102); });
    Sleep(300);
    sqlite3_exec(blocked, "ROLLBACK", nullptr, nullptr, nullptr);
    sqlite3_close(blocked);
    delayedWriter.join();
    Check(waited && ReadWordCounts(path, 102, &counts) && counts.total == 9,
          "background and settings writers tolerate a lock longer than 50 ms");
    Check(ClearWordCounts(path) && ReadWordCounts(path, 102, &counts) && counts.total == 0 && counts.week == 0,
          "clear removes all persisted counts");
    Check(NotificationOpacity(999) == 255 && NotificationOpacity(1000) == 204 &&
          NotificationOpacity(1150) == 51 && NotificationOpacity(1200) == 0,
          "notification holds one second and fades by 20 percent every 50 ms");
    Check(NotificationAnimationOpacity(0) == 128 && NotificationAnimationOpacity(50) == 255 &&
          NotificationAnimationOpacity(1099) == 255 && NotificationAnimationOpacity(1100) == 204 &&
          NotificationAnimationOpacity(1300) == 0 && NotificationSlide(0) == -10 &&
          NotificationSlide(90) == -1 && NotificationSlide(100) == 0,
          "legacy notification slides in for 100 ms, holds, then fades");
    const auto firstNotice = NotificationRectangle({-1920, -100, 0, 1000}, 180, 95, 10, LONG_MIN);
    const auto nextNotice = NotificationRectangle({-1920, -100, 0, 1000}, 180, 95, 10, firstNotice.bottom);
    Check(firstNotice.left == -190 && firstNotice.top == -90 && nextNotice.top == 15,
          "notification stack starts at monitor top right and preserves negative coordinates");
    const auto wrappedNotice = NotificationRectangle({0, 0, 200, 150}, 180, 95, 10, 105);
    const auto tinyNotice = NotificationRectangle({0, 0, 80, 60}, 180, 95, 10, LONG_MIN);
    Check(wrappedNotice.top == 10 && tinyNotice.left == 0 && tinyNotice.top == 0 &&
          tinyNotice.right == 80 && tinyNotice.bottom == 60,
          "notification stack wraps and clamps to small work areas");
    Check(UiText(L"中文模式", "en") == L"Switch to Chinese mode." &&
          UiText(L"半形英數模式", "zh-CN") == L"半形英数模式",
          "mode notifications use the selected UI language");
    StatusWindowState state{true, -1000, 700};
    WriteStatusWindowState(state);
    const auto restored = ReadStatusWindowState();
    Check(OpenVanilla::OVPathHelper::PathExists(writable + "/Preferences/StatusWindow.plist") &&
          CurrentWritablePath() == writable,
          "status position and counters use the explicitly initialized test runtime");
    Check(restored.hasPosition && restored.left == -1000 && restored.top == 700,
          "floating bar position preserves negative monitor coordinates");
    Check(SetFrontendBool("ShouldShowStatusBar", false) && !CurrentFrontendSettings().showStatusBar &&
          SetFrontendBool("ShouldShowStatusBar", true) && CurrentFrontendSettings().showStatusBar,
          "floating bar can be completely disabled independently of mini or tray mode");
    Check(SetFrontendBool("ShouldUseMiniMode", true) && CurrentFrontendSettings().miniStatusBar &&
          SetFrontendBool("ShouldUseMiniMode", false) && !CurrentFrontendSettings().miniStatusBar,
          "mini mode shares the original preference key");
}

void TestPunctuationKeyboard() {
    KeyEvent open = Key(VK_OEM_COMMA, false, true); open.alt = true;
    Check(ShortcutFor(open, FrontendSettings{}) == FrontendShortcut::PunctuationKeyboard,
          "Ctrl+Alt+, opens the punctuation keyboard rather than a candidate list");
    open.shift = true;
    Check(ShortcutFor(open, FrontendSettings{}) == FrontendShortcut::None,
          "modified comma is not the keyboard command");
    Check(std::size(kPunctuationKeys) == 46 && PunctuationSymbol('1') == L'┌' &&
          PunctuationSymbol('Q') == L'├' && PunctuationSymbol('A') == L'└' &&
          PunctuationSymbol('Z') == L'─' && PunctuationSymbol(VK_OEM_PERIOD) == 0x2027 &&
          PunctuationSymbol(VK_OEM_COMMA) == 0xff0c && PunctuationSymbol(VK_OEM_5) == 0x300d,
          "keyboard keeps the historical four-row symbol map");
    Check(!PunctuationSymbol(VK_TAB) && !PunctuationSymbol(VK_RETURN) &&
          !PunctuationSymbol(VK_SPACE) && !PunctuationSymbol(VK_ESCAPE),
          "unmapped editing keys cannot insert host control characters");
    Check(PunctuationModifier(VK_SHIFT) && PunctuationModifier(VK_RCONTROL) &&
          !PunctuationModifier('A'), "releasing shortcut modifiers does not choose a symbol");
    KeyEvent direct; direct.directText = true; direct.text = L"，";
    Check(MakeCoreKey(direct).modifiers.directText && MakeCoreKey(direct).receivedString == "，",
          "keyboard symbol uses the original DirectText core path");
    SelectInputMethod("SmartMandarin");
    auto session = EngineSession::Create();
    Check(Type(*session, "su3cl3"), "compose nihao before keyboard symbol");
    const auto result = session->handleKey(direct);
    Check(result.handled && result.committedText.empty() && result.compositionText == L"你好，",
          "a physical keyboard symbol stays in the original sentence composition");
    session->reset();
}

void TestLegacyFrontendBehavior() {
    FrontendSettings settings;
    KeyEvent chord = Key(VK_OEM_5, false, true);
    Check(ShortcutFor(chord, settings) == FrontendShortcut::NextInputMethod,
          "legacy Ctrl+backslash cycles input methods, not language mode");
    settings.toggleWithControlBackslash = false;
    Check(ShortcutFor(chord, settings) == FrontendShortcut::None,
          "disabled cycling shortcut belongs to host");
    chord = Key('S', false, true); chord.alt = true;
    Check(ShortcutFor(chord, settings) == FrontendShortcut::ToggleSimplified,
          "legacy Ctrl+Alt+S toggles Chinese output conversion");
    chord.virtualKey = 'G';
    Check(ShortcutFor(chord, settings) == FrontendShortcut::RepeatCommit,
          "legacy Ctrl+Alt+G repeats last commit");
    settings.repeatLastCommitTextKey = "r";
    Check(ShortcutFor(chord, settings) == FrontendShortcut::None,
          "changing repeat shortcut releases the old chord");
    chord.virtualKey = 'R';
    Check(ShortcutFor(chord, settings) == FrontendShortcut::RepeatCommit,
          "custom repeat letter is recognized by virtual key identity");
    chord.shift = true;
    Check(ShortcutFor(chord, settings) == FrontendShortcut::None, "shifted host chord is not intercepted");
    chord.shift = false; settings.repeatLastCommitTextKey.clear();
    Check(ShortcutFor(chord, settings) == FrontendShortcut::None, "empty repeat letter disables shortcut");
    chord.virtualKey = 'S'; chord.alt = false;
    Check(ShortcutFor(chord, settings) == FrontendShortcut::None, "Ctrl+S remains Save in the host");

    const std::vector<std::pair<std::string, std::wstring>> methods = {
        {"SmartMandarin", L"好打注音"}, {"TraditionalMandarin", L"傳統注音"},
        {"Generic-cj-cin", L"倉頡"}, {"Generic-simplex-cin", L"簡易"}};
    settings.suppressedInputMethods = {"TraditionalMandarin"};
    Check(NextInputMethod("SmartMandarin", methods, settings) == "Generic-cj-cin",
          "cycling skips suppressed methods");
    Check(NextInputMethod("Generic-simplex-cin", methods, settings) == "SmartMandarin",
          "cycling wraps around in menu order");
    Check(NextInputMethod("removed", methods, settings) == "SmartMandarin",
          "missing selected method recovers to first visible method");
    settings.suppressedInputMethods = {"TraditionalMandarin", "SmartMandarin", "Generic-cj-cin", "Generic-simplex-cin"};
    Check(NextInputMethod("SmartMandarin", methods, settings) == "SmartMandarin" &&
          NextInputMethod("SmartMandarin", {}, settings) == "SmartMandarin",
          "empty and fully hidden menus preserve the current method");

    Check(!ShiftHeld(true, false, true), "stale Shift after a seen release does not type English");
    Check(ShiftHeld(true, false, false), "queued Shift+letter keeps Shift after the key is released");
    Check(ShiftHeld(true, true, true), "Shift held down still counts");
    Check(!ShiftHeld(false, true, false), "the thread state decides when it shows Shift up");

    KeyEvent latin = Key('A'); latin.capsLock = true; latin.text = L"A";
    Check(!CapsLockAlphanumeric(latin, settings), "Caps Lock mode is opt in");
    Check(!CapsLockForKeys(true, settings), "Caps Lock does not reach the engine by default");
    settings.capsLockTogglesEnglish = true;
    Check(CapsLockForKeys(true, settings) && !CapsLockForKeys(false, settings),
          "Caps Lock reaches the keys when it switches to English");
    Check(CapsLockAlphanumeric(latin, settings) && AlphanumericCharacter(latin, settings) == L'a',
          "Caps Lock English mode removes uppercase latch");
    latin.shift = true; latin.text = L"a";
    Check(AlphanumericCharacter(latin, settings) == L'A', "Shift still produces uppercase in Caps Lock English mode");
    latin.text = L" ";
    Check(AlphanumericCharacter(latin, settings) == L' ', "Caps Lock preserves halfwidth space");
    latin.text = L"\t";
    Check(AlphanumericCharacter(latin, settings) == 0, "Caps Lock does not insert an editing key as text");
    latin.text = L"A"; latin.control = true;
    Check(AlphanumericCharacter(latin, settings) == 0, "Caps Lock preserves host Ctrl shortcuts");

    const COLORREF fallback = RGB(140, 91, 156);
    Check(CustomColor("Color -15584170", fallback) == RGB(0x12, 0x34, 0x56),
          "legacy signed ARGB custom color keeps RGB channel order");
    for (const char* bad : {"Color ", "Color nope", "Color 2147483648", "Color -2147483649", "Color 42junk", "Color +42"})
        Check(CustomColor(bad, fallback) == fallback, "malformed custom color retains default");

    CommitHistory history;
    Check(history.replay(false).empty(), "no history produces no text");
    history.record(L"你好"); history.record(L"");
    Check(history.replay(false) == L"你好" && history.replay(true).empty(),
          "repeat preserves last nonempty commit and refuses a live composition");
    history.record(L"台湾");
    Check(history.replay(false) == L"台湾", "repeat retains actual converted output");
    ChiaKey::EngineState notification;
    notification.notifications = {"saved"};
    Check(MakeResult(notification, true).notification == L"saved" &&
          MakeResult(notification, false).notification.empty() && MakeResult(notification, true).message.empty(), "notification window can be disabled");
    notification.tooltip = "reading hint";
    Check(MakeResult(notification, false).message == L"reading hint",
          "disabling notifications retains candidate and reverse-lookup hints");
}

void TestReverseLookup(const ChiaKey::RuntimePaths& initialPaths) {
    auto paths = initialPaths;
    paths.writablePath += "\\reverse-lookup";
    CreateDirectoryA(paths.writablePath.c_str(), nullptr);
    std::string error;
    auto runtime = ChiaKey::Runtime::Create(paths, ChiaKey::EngineConfig(), &error);
    Check(runtime != nullptr, "reverse lookup runtime loads official lexicon");
    if (!runtime) { std::cerr << error << std::endl; return; }
    const auto methods = runtime->reverseLookupMethods();
    for (const char* method : {"ReverseLookup-Generic-cj-cin", "ReverseLookup-Mandarin-bpmf-cin",
                             "ReverseLookup-Mandarin-bpmf-cin-HanyuPinyin"}) {
        Check(std::any_of(methods.begin(), methods.end(), [method](const auto& item) {
            return item.first == method;
        }), "legacy reverse lookup choice is backed by an initialized module");
    }
    runtime->setAssociatedPhrasesEnabled(true);
    Check(runtime->setReverseLookupMethod("ReverseLookup-Mandarin-bpmf-cin"), "Bopomofo lookup can be enabled");
    Check(!runtime->setReverseLookupMethod("ReverseLookup-nonexistent") &&
          runtime->reverseLookupMethod() == "ReverseLookup-Mandarin-bpmf-cin",
          "unknown lookup does not destroy the selected filter");
    auto engine = runtime->createEngine(&error);
    Check(engine != nullptr, "lookup engine can be created");
    if (!engine) return;
    for (char character : std::string("su3cl3")) engine->handleAsciiKey(character);
    engine->handleKey(MakeCoreKey(Key(VK_RETURN)));
    auto state = engine->snapshot();
    Check(state.committedText == "你好" && state.tooltip.find("ㄋ") != std::string::npos,
          "committed Chinese text reports Bopomofo without changing output");
    engine->acknowledgeCommit();
    Check(runtime->setReverseLookupMethod("ReverseLookup-Mandarin-bpmf-cin-HanyuPinyin"), "Pinyin lookup replaces Bopomofo");
    for (char character : std::string("su3cl3")) engine->handleAsciiKey(character);
    engine->handleKey(MakeCoreKey(Key(VK_RETURN)));
    state = engine->snapshot();
    Check(state.committedText == "你好" && state.tooltip.find("ni") != std::string::npos,
          "Pinyin lookup reports Latin readings without changing output");
    Check(runtime->setReverseLookupMethod("") && runtime->reverseLookupMethod().empty() &&
          runtime->associatedPhrasesEnabled(), "disabling lookup preserves unrelated associated-phrase filter");
}

void TestSymbols() {
    const std::vector<SymbolPage> pages = SymbolPages();
    Check(!pages.empty() && pages.front().buttons && !pages.front().entries.empty(),
          "the symbol table starts with a page of buttons");
    Check(!pages.empty() && pages.front().entries.front().tooltip.find(L"U+") != std::wstring::npos,
          "a symbol button's tooltip shows its code point");
    Check(std::any_of(pages.begin(), pages.end(), [](const SymbolPage& page) { return !page.buttons; }),
          "the symbol table has a page of canned messages");

    SymbolWindowState state;
    state.visible = true;
    state.page = L"顏文字";
    state.hasPosition = true;
    state.left = -1200;
    state.bottom = 900;
    WriteSymbolWindowState(state);
    const SymbolWindowState read = ReadSymbolWindowState();
    Check(read.visible && read.page == state.page && read.hasPosition && read.left == -1200 &&
              read.bottom == 900,
          "the symbol window's state survives a round trip");
}

void TestPhraseCompletion() {
    Check(SelectInputMethod("SmartMandarin"), "completion uses Smart Mandarin");
    const auto frontendPath = CurrentWritablePath() + "\\Preferences\\Windows.plist";
    WritePlist(frontendPath, Entry("EnableAssociatedPhrases", "true"));
    auto session = EngineSession::Create();
    Check(session && session->ready(), "completion session is ready");
    if (!session || !session->ready()) return;
    const auto prefix = [&]() {
        session->reset();
        for (const char key : std::string("bp6ej/ ")) {
            UINT vk = key == '/' ? VK_OEM_2 : key == ' ' ? VK_SPACE :
                key >= 'a' && key <= 'z' ? key - 'a' + 'A' : key;
            session->handleKey(Key(vk));
        }
    };
    prefix();
    auto result = session->handleKey(Key(VK_TAB, true));
    Check(result.horizontalCandidates && result.candidatesVisible && result.candidates.size() == 3 &&
          result.allCandidates.size() == 3 && result.selectedCandidate == 1 &&
          result.candidates[0].selectionKey.empty() && result.phraseCompletion,
          "horizontal completion exports all candidates without digit shortcuts");
    if (result.allCandidates.size() != 3) return;
    const auto suffixes = result.allCandidates;
    KeyEvent release = Key(VK_LSHIFT);
    release.keyUp = true;
    Check(session->wantsShiftRelease() && session->wantsKey(release), "Shift cycling arms the release");
    result = session->handleKey(release);
    Check(result.handled && result.committedText == L"人工" + suffixes[1] &&
          result.compositionText.empty() && !result.candidatesVisible && !session->wantsShiftRelease(),
          "Shift release commits the full completed phrase once");
    Check(!session->handleKey(release).handled, "duplicate Shift release passes to host");
    prefix();
    session->handleKey(Key(VK_TAB, true));
    auto invalidRelease = release;
    invalidRelease.virtualKey = 'A';
    Check(!session->wantsKey(invalidRelease) && !session->handleKey(invalidRelease).handled,
          "only Shift release may accept a cycled completion");
    for (int modifier = 0; modifier < 3; ++modifier) {
        prefix();
        session->handleKey(Key(VK_TAB, true));
        invalidRelease = release;
        invalidRelease.control = modifier == 0;
        invalidRelease.alt = modifier == 1;
        invalidRelease.capsLock = modifier == 2;
        Check(session->handleKey(invalidRelease).committedText.empty() && !session->wantsShiftRelease(),
              "modified release cancels the gesture without committing");
    }
    prefix();
    result = session->handleKey(Key(VK_TAB));
    Check(result.compositionText == L"人工" + suffixes[0] && result.committedText.empty(),
          "Tab inserts editable completion without committing");
    for (size_t index = 0; index < 3; ++index) {
        prefix();
        KeyEvent click;
        click.candidateIndex = index;
        result = session->handleKey(click);
        Check(result.handled && result.compositionText == L"人工" + suffixes[index] && result.committedText.empty(),
              "mouse absolute index inserts the selected completion");
    }
    prefix();
    for (int i = 0; i < 3; ++i) result = session->handleKey(Key(VK_TAB, true));
    Check(result.selectedCandidate == 0, "Shift Tab wraps through the three suggestions");
    release.virtualKey = VK_RSHIFT;
    Check(session->handleKey(release).committedText == L"人工" + suffixes[0], "right Shift release accepts completion");
    for (UINT cancel : std::vector<UINT>{VK_ESCAPE, VK_RIGHT, 'S', VK_DOWN}) {
        prefix();
        session->handleKey(Key(VK_TAB, true));
        result = session->handleKey(Key(cancel));
        Check(!session->wantsShiftRelease() && session->handleKey(release).committedText.empty(),
              "editing and normal selection cancel pending release");
        if (cancel == VK_DOWN)
            Check(!result.horizontalCandidates && !result.phraseCompletion,
                  "normal selection returns to vertical layout");
    }
    session->reset();
    Check(!session->wantsShiftRelease(), "reset disarms release");
    Type(*session, "u03n");
    result = session->handleKey(Key(VK_TAB, true));
    Check(result.horizontalCandidates && result.candidatesVisible && result.compositionText == L"演ㄙ",
          "partial next reading shows full phrase completions");
    if (result.selectedCandidate < result.allCandidates.size()) {
        const auto selected = result.allCandidates[result.selectedCandidate];
        result = session->handleKey(release);
        Check(result.committedText == selected && result.compositionText.empty(),
              "partial reading Shift release commits the full selected phrase");
    }
    session->reset();
    for (UINT vk : std::vector<UINT>{'E', 'J', VK_OEM_2, VK_SPACE, 'S'})
        session->handleKey(Key(vk));
    result = session->handleKey(Key(VK_TAB));
    Check(result.compositionText == L"功能" && result.committedText.empty(),
          "partial homophone completion replaces the automatic prefix and consumes reading");
    session->reset();
    WritePlist(frontendPath, Entry("EnableAssociatedPhrases", "false"));
    session = EngineSession::Create();
    prefix();
    result = session->handleKey(Key(VK_RIGHT));
    Check(!result.candidatesVisible, "disabled completion leaves normal composition");
}

bool RuntimeGoneWithin(DWORD milliseconds) {
    const ULONGLONG until = GetTickCount64() + milliseconds;
    while (RuntimeLoaded()) {
        if (GetTickCount64() > until) return false;
        Sleep(10);
    }
    return true;
}

// What the learning tables hold on disk, read as another app would. Empty while
// they cannot be read.
std::string LearnedOnDisk(const std::string& writable) {
    sqlite3* database = nullptr;
    std::string rows;
    if (sqlite3_open_v2((writable + "\\SmartMandarinUserData.db").c_str(), &database, SQLITE_OPEN_READONLY, nullptr) ==
        SQLITE_OK) {
        sqlite3_busy_timeout(database, 2000);
        for (const char* query :
             {"SELECT qstring, current FROM user_candidate_override_cache ORDER BY 1",
              "SELECT qstring, current FROM user_context_override_cache ORDER BY 1",
              "SELECT store || qstring, selection_count FROM user_learning_stats ORDER BY 1"}) {
            sqlite3_stmt* statement = nullptr;
            if (sqlite3_prepare_v2(database, query, -1, &statement, nullptr) != SQLITE_OK) continue;
            while (sqlite3_step(statement) == SQLITE_ROW) {
                for (int column = 0; column < 2; ++column) {
                    const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(statement, column));
                    rows += text ? text : "";
                    rows += '\t';
                }
                rows += '\n';
            }
            sqlite3_finalize(statement);
        }
    }
    if (database) sqlite3_close(database);
    return rows;
}

// Types 你好 and picks the second candidate, which is learned; left uncommitted.
std::wstring PickSecond(EngineSession& session) {
    Type(session, "su3cl3");
    const EngineResult list = session.handleKey(Key(VK_DOWN));
    Check(list.candidatesVisible && list.candidates.size() > 1, "a candidate list to pick from");
    KeyEvent pick;
    pick.candidateIndex = 1;
    return session.handleKey(pick).compositionText;
}

// How many picks the tables count. Other apps' writes in these tests leave it
// alone, so a rise is this app's learning reaching the disk. -1: unreadable.
int PicksOnDisk(const std::string& writable) {
    sqlite3* database = nullptr;
    sqlite3_stmt* statement = nullptr;
    int picks = -1;
    if (sqlite3_open_v2((writable + "\\SmartMandarinUserData.db").c_str(), &database, SQLITE_OPEN_READONLY, nullptr) ==
        SQLITE_OK) {
        sqlite3_busy_timeout(database, 2000);
        if (sqlite3_prepare_v2(database, "SELECT SUM(selection_count) FROM user_learning_stats", -1, &statement,
                               nullptr) == SQLITE_OK &&
            sqlite3_step(statement) == SQLITE_ROW)
            picks = sqlite3_column_int(statement, 0);
        sqlite3_finalize(statement);
    }
    if (database) sqlite3_close(database);
    return picks;
}

bool PicksRiseWithin(const std::string& writable, int before, DWORD milliseconds) {
    const ULONGLONG until = GetTickCount64() + milliseconds;
    while (PicksOnDisk(writable) <= before) {
        if (GetTickCount64() > until) return false;
        Sleep(10);
    }
    return true;
}

bool LearningChecksReach(unsigned count, DWORD milliseconds) {
    const ULONGLONG until = GetTickCount64() + milliseconds;
    while (LearningChecksForTests() < count) {
        if (GetTickCount64() > until) return false;
        Sleep(1);
    }
    return true;
}

// The shortest of five tries to save while another app holds the write lock.
// The runtime's own wait for it is 200 ms, with the mutex held that keys need;
// a busy machine can slow a try down, but not all five.
ULONGLONG QuickestLockedTry(EngineSession& session) {
    ULONGLONG quickest = ~0ull;
    for (int i = 0; i < 5; ++i) {
        const unsigned checks = LearningChecksForTests();
        const ULONGLONG start = GetTickCount64();
        session.saveLearningSoon();
        Check(LearningChecksReach(checks + 1, 20000), "a try to save finishes");
        quickest = std::min(quickest, GetTickCount64() - start);
    }
    return quickest;
}

// An app can end without deactivating the text service, so what it learned has
// to reach the disk while its session is still open. kNever keeps the timer
// out of the way until saveLearningSoon(), however slow the machine is.
void TestLearningSavedWhileActive(const std::string& writable) {
    constexpr unsigned kNever = 10 * 60 * 1000;
    const std::string smart = writable + "\\Preferences\\SmartMandarin.plist";
    const std::string running = Entry("KeyboardLayout", "Standard") + Entry("LearningPaused", "false");
    WritePlist(smart, running);
    SetLearningSaveDelaysForTests(200, kNever);
    std::unique_ptr<EngineSession> session = EngineSession::Create();
    if (!session || !session->ready()) {
        Check(false, "a session to learn in");
        return;
    }

    int picks = PicksOnDisk(writable);
    const std::wstring picked = PickSecond(*session);
    Check(PicksRiseWithin(writable, picks, 20000), "a pick is saved while its session is open");
    Check(session->hasComposition() && session->handleKey(Key(VK_END)).compositionText == picked,
          "a save in the middle of a composition leaves it alone");
    Check(session->handleKey(Key(VK_RETURN)).committedText == picked, "and it still commits");

    // typing that learns nothing is looked at once, writes nothing, and the timer rests
    SetLearningSaveDelaysForTests(kNever, kNever);
    std::string before = LearnedOnDisk(writable);
    Type(*session, "su3");
    session->handleKey(Key(VK_RETURN));
    SetLearningSaveDelaysForTests(100, kNever);
    unsigned checks = LearningChecksForTests();
    session->saveLearningSoon();
    Check(LearningChecksReach(checks + 1, 20000), "typing is looked at for learning");
    Check(LearnedOnDisk(writable) == before, "typing that learns nothing writes nothing");
    Sleep(1000);
    Check(LearningChecksForTests() == checks + 1, "nothing wakes up while there is nothing to save");

    // typing that never pauses long enough for the idle save
    SetLearningSaveDelaysForTests(kNever, 500);
    picks = PicksOnDisk(writable);
    PickSecond(*session);
    session->handleKey(Key(VK_RETURN));
    bool saved = false;
    for (int i = 0; i < 400 && !saved; ++i) {
        Type(*session, "su3");
        session->handleKey(Key(VK_RETURN));
        Sleep(50);
        saved = PicksOnDisk(writable) > picks;
    }
    Check(saved, "typing without a pause does not put the save off for good");

    // leaving for another app does not wait for the idle delay
    SetLearningSaveDelaysForTests(kNever, kNever);
    picks = PicksOnDisk(writable);
    PickSecond(*session);
    session->handleKey(Key(VK_RETURN));
    session->saveLearningSoon();
    Check(PicksRiseWithin(writable, picks, 20000), "losing the focus saves at once");

    // another app holds the write lock: keys go on, and a later try saves
    SetLearningSaveDelaysForTests(kNever, kNever);
    sqlite3* other = nullptr;
    sqlite3_open((writable + "\\SmartMandarinUserData.db").c_str(), &other);
    sqlite3_busy_timeout(other, 20000);
    before = LearnedOnDisk(writable);
    picks = PicksOnDisk(writable);
    PickSecond(*session);
    Check(sqlite3_exec(other, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) == SQLITE_OK, "another app locks the database");
    Check(QuickestLockedTry(*session) < 150, "keys do not wait for a lock another app holds");
    SetLearningSaveDelaysForTests(100, kNever);
    checks = LearningChecksForTests();
    session->saveLearningSoon();
    Check(LearningChecksReach(checks + 3, 20000), "a save that finds the database locked is tried again");
    Check(LearnedOnDisk(writable) == before, "nothing is written meanwhile");
    // rows the other app learned, which this one has never read
    Check(sqlite3_exec(other,
                       "INSERT OR REPLACE INTO user_candidate_override_cache VALUES ('other-app', 'x');"
                       "COMMIT",
                       nullptr, nullptr, nullptr) == SQLITE_OK, "the other app writes its own");
    Check(PicksRiseWithin(writable, picks, 20000), "once it is free the learning is saved without another key");
    Check(LearnedOnDisk(writable).find("other-app\tx") != std::string::npos, "what the other app learned stays");
    sqlite3_exec(other, "DELETE FROM user_candidate_override_cache WHERE qstring = 'other-app'", nullptr, nullptr, nullptr);
    session->handleKey(Key(VK_RETURN));

    // a composition stays on its runtime when a new lexicon package opens another:
    // what it learns from then on is still saved, with no wait for a lock either
    SetLearningSaveDelaysForTests(kNever, kNever);
    picks = PicksOnDisk(writable);
    PickSecond(*session);
    session->saveLearningSoon();
    Check(PicksRiseWithin(writable, picks, 20000), "a pick is saved before the lexicon changes");
    SetLearningSaveDelaysForTests(kNever, kNever);
    const unsigned opened = RuntimesOpened();
    Check(SwitchRuntimeForTests() && RuntimesOpened() == opened + 1, "a second runtime opens");
    before = LearnedOnDisk(writable);
    Check(session->handleKey(Key(VK_DOWN)).candidatesVisible, "the composition goes on");
    KeyEvent pick;
    pick.candidateIndex = 0;
    session->handleKey(pick);
    Check(sqlite3_exec(other, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) == SQLITE_OK, "another app locks it again");
    Check(QuickestLockedTry(*session) < 150, "keys on the earlier runtime do not wait for the lock");
    sqlite3_exec(other, "ROLLBACK", nullptr, nullptr, nullptr);
    sqlite3_close(other);
    checks = LearningChecksForTests();
    session->saveLearningSoon();
    Check(LearningChecksReach(checks + 1, 20000) && LearnedOnDisk(writable) != before, "and what it learned is saved");
    session->handleKey(Key(VK_RETURN));

    // the phrase editor's lock puts it off, then it is made up for
    SetLearningSaveDelaysForTests(kNever, kNever);
    const std::string lock = writable + "\\SmartMandarinUserData.editing";
    CloseHandle(CreateFileA(lock.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr));
    before = LearnedOnDisk(writable);
    picks = PicksOnDisk(writable);
    PickSecond(*session);
    session->handleKey(Key(VK_RETURN));
    SetLearningSaveDelaysForTests(100, kNever);
    checks = LearningChecksForTests();
    session->saveLearningSoon();
    Check(LearningChecksReach(checks + 2, 20000), "a save the phrase editor puts off is tried again");
    Check(LearnedOnDisk(writable) == before, "nothing is written while the phrase editor is open");
    DeleteFileA(lock.c_str());
    Check(PicksRiseWithin(writable, picks, 20000), "the save is made up for once it closes");

    // paused learning writes nothing
    WritePlist(smart, Entry("KeyboardLayout", "Standard") + Entry("LearningPaused", "true"));
    session.reset();
    SetLearningSaveDelaysForTests(kNever, kNever);
    session = EngineSession::Create();
    before = LearnedOnDisk(writable);
    PickSecond(*session);
    session->handleKey(Key(VK_RETURN));
    checks = LearningChecksForTests();
    session->saveLearningSoon();
    Check(LearningChecksReach(checks + 1, 20000), "typing with learning paused is looked at");
    Check(LearnedOnDisk(writable) == before, "paused learning writes nothing");
    session.reset();
    Check(LearnedOnDisk(writable) == before, "nor when the session ends");

    WritePlist(smart, running);
    RefreshSettings();
    SetLearningSaveDelaysForTests(1000, 5000);
}

// An app's runtime and its lexicon caches go a while after its last session
// ends, unless a session comes back first or learning is still waiting for a save.
void TestRuntimeLetGo(const std::string& writable) {
    // TestSettings paused learning, and a plist without the key keeps that;
    // the picks below must learn
    WritePlist(writable + "\\Preferences\\SmartMandarin.plist",
               Entry("KeyboardLayout", "Standard") + Entry("LearningPaused", "false"));
    constexpr DWORD delay = 300;
    // a delay no slow machine outlasts while the runtime must be seen to stay
    SetRuntimeReleaseDelayForTests(60000);
    std::unique_ptr<EngineSession> first = EngineSession::Create();
    std::unique_ptr<EngineSession> second = EngineSession::Create();
    const unsigned opened = RuntimesOpened();
    Check(RuntimeLoaded(), "a session holds the runtime");
    first.reset();
    Check(RuntimeLoaded(), "the runtime stays while another session lives");
    second.reset();
    Check(RuntimeLoaded(), "the runtime outlives the last session for a while");

    // back within the delay: the pending release is called off, caches still warm
    first = EngineSession::Create();
    Check(RuntimesOpened() == opened, "a session started within the delay reuses the runtime");

    // a release falling due while a session lives must not take the runtime
    SetRuntimeReleaseDelayForTests(1000);
    first.reset();
    first = EngineSession::Create();
    Sleep(2000);
    Check(RuntimeLoaded() && RuntimesOpened() == opened,
          "a release overtaken by a new session is called off");
    SetRuntimeReleaseDelayForTests(delay);
    first.reset();
    Check(RuntimeGoneWithin(20000), "the runtime goes once the delay passes with no session");

    std::unique_ptr<EngineSession> session = EngineSession::Create();
    Check(session && session->ready() && RuntimeLoaded(), "the next session opens a runtime again");
    if (!session || !session->ready()) return;
    Type(*session, "su3cl3");
    Check(session->handleKey(Key(VK_RIGHT)).compositionText == L"你好", "and types with it");
    session->reset();

    // the phrase editor's lock puts every learning save off
    const std::string lock = writable + "\\SmartMandarinUserData.editing";
    CloseHandle(CreateFileA(lock.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr));
    Type(*session, "su3cl3");
    const EngineResult list = session->handleKey(Key(VK_DOWN));
    Check(list.candidatesVisible && list.candidates.size() > 1, "a candidate list to pick from");
    KeyEvent pick;
    pick.candidateIndex = 1;
    session->handleKey(pick);
    session->handleKey(Key(VK_RETURN));
    session.reset();
    Sleep(delay * 3);
    Check(RuntimeLoaded(), "a runtime holding learning no save could write is kept");

    // no session needed: a later try saves it, then lets the runtime go
    DeleteFileA(lock.c_str());
    Check(RuntimeGoneWithin(20000), "once that learning is saved the runtime goes");
}

// a session that started while its runtime could not open types once it can: within a second,
// or at once when something else opens the runtime
void TestSessionReopens(const std::string& lexicon, bool openedElsewhere) {
    Check(RuntimeGoneWithin(20000), "no runtime is open before the lexicon is held shut");
    // the runtime leaves the holder just before it closes the lexicon
    HANDLE held = INVALID_HANDLE_VALUE;
    for (const ULONGLONG until = GetTickCount64() + 5000;; Sleep(20)) {
        held = CreateFileA(lexicon.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (held != INVALID_HANDLE_VALUE || GetLastError() != ERROR_SHARING_VIOLATION ||
            GetTickCount64() >= until) break;
    }
    Check(held != INVALID_HANDLE_VALUE, "the lexicon can be held shut");
    if (held == INVALID_HANDLE_VALUE) return;
    std::unique_ptr<EngineSession> session = EngineSession::Create();
    const bool startedWithout = session && !session->ready();
    const bool stillWithout = session && !session->reopen();
    CloseHandle(held);
    Check(startedWithout, "a session started while the runtime cannot open has no engine");
    Check(stillWithout, "and gets none while the lexicon stays shut");
    if (!session) return;
    Check(!session->reopen(), "a second try within the second is not made");
    if (openedElsewhere) {
        RefreshSettings(true);  // as every key does before it asks for an engine
        Check(RuntimeLoaded(), "a key opens the runtime by reading the settings");
    } else {
        Sleep(1100);
    }
    Check(session->reopen() && session->ready(), openedElsewhere
              ? "that same key gets an engine"
              : "once the lexicon opens the same session gets an engine");
    if (!session->ready()) return;
    Type(*session, "su3cl3");
    // the test before taught this reading another phrase, so any Han composition will do
    const std::wstring typed = session->handleKey(Key(VK_RIGHT)).compositionText;
    Check(!typed.empty() && typed.find_first_of(L"su3cl") == std::wstring::npos &&
              typed.front() >= 0x4E00 && typed.front() <= 0x9FFF,
          "and the reopened engine types Chinese");
    session->reset();
    session.reset();
    Check(RuntimeGoneWithin(20000), "the reopened runtime is let go like any other");
}

void TestBundledLexiconFallback(const std::string& writable) {
    namespace fs = std::filesystem;
    const fs::path root = fs::u8path(writable) / "bundled-fallback";
    fs::remove_all(root);
    const fs::path old = root / "2.0.0-old";
    const fs::path installed = root / "2.0.0-new";
    fs::create_directories(old / "x86");
    fs::create_directories(installed / "x86");
    fs::create_directories(installed / "LexiconV2");
    std::ofstream(installed / "LexiconV2" / "lexicon.db") << "placeholder";
    const std::wstring installedLexicon = (installed / "LexiconV2" / "lexicon.db").wstring();
    Check(BundledLexiconPath((old / "x86").wstring(), (installed / "x86").wstring()) == installedLexicon,
          "a 32-bit build whose folder is gone uses the installed version's lexicon");
    Check(BundledLexiconPath(old.wstring(), installed.wstring()) == installedLexicon,
          "a 64-bit build whose folder is gone uses the installed version's lexicon");
    std::ofstream(installed / "ComponentCompositions.db") << "placeholder";
    Check(BundledFilePath((installed / "x86").wstring(), L"", L"ComponentCompositions.db") ==
              (installed / "ComponentCompositions.db").wstring(),
          "the 32-bit build shares the 64-bit build's composition table");
    fs::create_directories(old / "LexiconV2");
    std::ofstream(old / "LexiconV2" / "lexicon.db") << "placeholder";
    Check(BundledLexiconPath((old / "x86").wstring(), (installed / "x86").wstring()) ==
              (old / "LexiconV2" / "lexicon.db").wstring(),
          "a build keeps its own lexicon while it is there");
    fs::remove_all(installed / "LexiconV2");
    fs::remove_all(old / "LexiconV2");
    Check(BundledLexiconPath(old.wstring(), installed.wstring()) == (old / "LexiconV2" / "lexicon.db").wstring(),
          "with no lexicon anywhere the missing one is named, as before");
    Check(BundledLexiconPath(old.wstring(), L"") == (old / "LexiconV2" / "lexicon.db").wstring(),
          "nothing published leaves the build's own path");
    fs::remove_all(root);
}

int main(int argc, char* argv[]) {
    if (argc == 3 && std::string(argv[1]) == "--history-child") {
        const std::string scope(argv[2]);
        SharedCommitHistory history(std::wstring(scope.begin(), scope.end()));
        if (history.replay(false) != L"你好😀") return 1;
        history.record(L"另一個程序"); return 0;
    }
    if (argc < 4) {
        std::cerr << "usage: chiakey_tsf_engine_test <source-dir> <writable-dir> <lexicon>"
                  << std::endl;
        return 2;
    }
    ChiaKey::RuntimePaths paths;
    paths.loadedPath = argv[1];
    paths.resourcePath = std::string(argv[2]) + "/resources";
    paths.writablePath = argv[2];
    CreateDirectoryA(argv[2], nullptr);
    // the runtime only loads V2 packages; a V1 source lexicon becomes the bundled one
    const std::filesystem::path source = std::filesystem::u8path(argv[3]);
    std::string package = source.parent_path().u8string();
    if (!std::filesystem::exists(source.parent_path() / "bigrams.ckb"))
        package = LexiconPackageFixture::MakeFromV1(argv[3], std::string(argv[2]) + "/bundled-package");
    if (package.empty()) {
        std::cerr << "cannot make the bundled package" << std::endl;
        return 1;
    }
    paths.lexiconDatabasePath = package + "/lexicon.db";
    CreateDirectoryA(paths.resourcePath.c_str(), nullptr);
    if (!WriteCompositionTable(argv[3], paths.resourcePath)) {
        std::cerr << "cannot make the composition table" << std::endl;
        return 1;
    }
    // user tables are only scanned when the runtime starts
    WriteUserTable(argv[2]);
    std::string error;
    if (!InitializeRuntime(paths, &error)) {
        std::cerr << "runtime: " << error << std::endl;
        return 1;
    }
    // the tests before TestRuntimeLetGo expect the runtime InitializeRuntime opened
    SetRuntimeReleaseDelayForTests(60 * 60 * 1000);

    const auto methods = InputMethods();
    Check(methods.size() >= 4 && methods[0].first == "SmartMandarin" &&
              methods[1].second == L"傳統注音" && methods[2].first == "Generic-cj-cin" &&
              methods[3].second == L"簡易",
          "the input methods are listed in the mac menu's order and names");
    TestSharedState(argv[2]);
    TestHistoryHost();
    Check(UiText(L"傳統注音", "en") == L"Traditional Phonetic" &&
          UiText(L"詞彙編輯器…", "zh-CN") == L"词汇编辑器…", "native menu labels follow the selected UI language");
    TestLayout();
    TestOutputConversion();
    TestLegacyFrontendBehavior();
    TestPunctuationKeyboard();
    TestKeys();
    TestFileTimestamps(argv[2]);
    TestSession();
    TestComposeByComponents();
    TestSettings(argv[2]);
    TestGenericInputMethods();
    TestNumpad();
    TestSymbols();
    TestReverseLookup(paths);
    TestPhraseCompletion();
    TestRuntimeLetGo(argv[2]);
    TestSessionReopens(paths.lexiconDatabasePath, false);
    TestSessionReopens(paths.lexiconDatabasePath, true);
    TestLearningSavedWhileActive(argv[2]);
    TestBundledLexiconFallback(argv[2]);
    if (failures) return 1;
    std::cout << "chiakey_tsf_engine_test: OK" << std::endl;
    return 0;
}
