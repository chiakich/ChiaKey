//
// ChiaKeyCoreSmoke.cpp
//

#include <ChiaKeyCore/ChiaKeyCore.h>
#include <ChiaKeyCore/ChiaKeyCoreC.h>
#include <ChiaKeyCore/LexiconPackage.h>
#include <ChiaKeyCore/LexiconProbes.h>
#include <ChiaKeyCore/UserPhraseStore.h>

#include <sqlite3.h>
#include "LearningCacheTables.h"
#include "UserPhrasePrior.h"
#include "BigramStoreWriter.h"
#include "LexiconPackageInternal.h"
#include "BigramStoreFromLexicon.h"
#include "LexiconPackageFixture.h"
#include <sys/stat.h>

#if defined(_WIN32)
#include <io.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <thread>

namespace {

int Fail(const std::string& message) {
  std::cerr << "ChiaKeyCoreSmoke: " << message << std::endl;
  return 1;
}

int RunPhraseCompletionSmoke(const std::string& repoRoot,
                             const std::string& writableDir,
                             const std::string& lexiconDatabasePath) {
  ChiaKey::RuntimePaths paths;
  paths.loadedPath = paths.resourcePath = repoRoot + "/ChiaKey-Source";
  paths.writablePath = writableDir;
  paths.lexiconDatabasePath = lexiconDatabasePath;
  std::string error;
  auto engine = ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
  if (!engine) return Fail("completion engine: " + error);
  engine->runtime()->setPrimaryInputMethod(ChiaKey::Runtime::SmartMandarinIdentifier());
  const auto typePrefix = [&]() {
    engine->reset();
    // ㄖㄣˊ ㄍㄨㄥ (standard keyboard).
    for (char key : std::string("bp6ej/ ")) engine->handleAsciiKey(key);
  };
  const auto press = [&](int code, bool shift = false) {
    ChiaKey::KeyEvent key;
    key.keyCode = code;
    key.modifiers.shift = shift;
    return engine->handleKey(key);
  };
  engine->runtime()->setAssociatedPhrasesEnabled(false);
  typePrefix();
  if (engine->snapshot().candidateState.visible)
    return Fail("disabled associated phrases should disable completion");
  press(28); // Move between 人 and 工 with completion disabled.
  auto beforeShiftTab = engine->snapshot();
  if (press(9, true) ||
      engine->snapshot().wordSegments.size() != beforeShiftTab.wordSegments.size() ||
      engine->snapshot().composingText != beforeShiftTab.composingText ||
      engine->snapshot().cursorPosition != beforeShiftTab.cursorPosition ||
      engine->snapshot().beeped)
    return Fail("disabled completion let Shift+Tab change composition");
  engine->runtime()->setAssociatedPhrasesEnabled(true);
  typePrefix();
  auto state = engine->snapshot();
  if (state.composingText != "人工" || !state.candidateState.visible ||
      state.candidateState.candidates.size() != 3 ||
      state.candidateState.candidates.front() != "智慧" ||
      state.candidateState.highlightedIndex != 0 || !state.tooltip.empty())
    return Fail("expected 人工 with three completion candidates");
  const auto suffixes = state.candidateState.candidates;
  for (size_t tabCount = 1; tabCount <= 3; ++tabCount) {
    typePrefix();
    for (size_t i = 0; i < tabCount; ++i) press(9, true);
    const size_t selected = tabCount % suffixes.size();
    press(0x10001);  // Left Shift release, Shift modifier cleared.
    state = engine->snapshot();
    if (state.committedText != "人工" + suffixes[selected] ||
        !state.composingText.empty() || state.candidateState.visible || state.beeped)
      return Fail("Shift release did not commit the cycled completion");
    engine->acknowledgeCommit();
    press(0x10001);
    if (!engine->snapshot().committedText.empty())
      return Fail("repeated Shift release committed twice");
  }
  typePrefix();
  press(0x10001);
  if (!engine->snapshot().committedText.empty() ||
      !engine->snapshot().candidateState.visible)
    return Fail("Shift release without cycling should not select completion");
  typePrefix();
  press(9, true);
  press(27);
  press(0x10001);
  if (!engine->snapshot().committedText.empty())
    return Fail("Esc did not cancel Shift-release completion");
  typePrefix();
  press(9, true);
  engine->handleAsciiKey('s');
  press(0x10001);
  if (!engine->snapshot().committedText.empty())
    return Fail("continuing input did not cancel Shift-release completion");
  engine->reset();
  for (char key : std::string("su3cl3bp6ej/ ")) engine->handleAsciiKey(key);
  press(9, true);
  press(0x10002);  // Right Shift release follows the same path.
  if (engine->snapshot().committedText != "你好人工" + suffixes[1])
    return Fail("Shift release did not commit the entire composition");
  engine->acknowledgeCommit();
  for (size_t i = 0; i < 3; ++i) {
    typePrefix();
    for (size_t step = 0; step < i; ++step) press(9, true);
    state = engine->snapshot();
    if (state.candidateState.highlightedIndex != i || state.beeped)
      return Fail("Shift+Tab did not highlight completion");
    press(9);
    state = engine->snapshot();
    if (state.composingText != "人工" + suffixes[i] ||
        !state.committedText.empty() || state.beeped ||
        state.candidateState.visible || !state.readingText.empty())
      return Fail("Tab did not insert highlighted completion");
  }
  typePrefix();
  for (int i = 0; i < 3; ++i) press(9, true);
  if (engine->snapshot().candidateState.highlightedIndex != 0 ||
      engine->snapshot().beeped)
    return Fail("Shift+Tab did not wrap to first completion");
  typePrefix();
  if (!engine->selectCandidate(2) ||
      engine->snapshot().composingText != "人工" + suffixes[2])
    return Fail("absolute-index selection did not accept completion");
  typePrefix();
  press(9);
  press(8);
  state = engine->snapshot();
  // The normal language model may reselect 智 / 至 after deletion.
  if (state.composingText.find("人工") != 0 || state.cursorPosition != 3 ||
      state.beeped || !state.committedText.empty())
    return Fail("backspace did not remove a completed character");
  typePrefix();
  press(9);
  press(13);
  if (engine->snapshot().committedText != "人工智慧")
    return Fail("Enter did not commit completed phrase");
  engine->acknowledgeCommit();
  typePrefix();
  press(13);
  if (engine->snapshot().committedText != "人工")
    return Fail("Enter should commit original text without accepting completion");
  engine->acknowledgeCommit();
  typePrefix();
  press(29);
  state = engine->snapshot();
  if (state.composingText != "人工" || state.candidateState.visible)
    return Fail("Right should dismiss completion without accepting it");
  typePrefix();
  press(27);
  state = engine->snapshot();
  if (state.composingText != "人工" || state.candidateState.visible)
    return Fail("Esc should dismiss completion and preserve composition");
  press(28);
  press(29);
  if (engine->snapshot().candidateState.visible)
    return Fail("dismissed completion reappeared without a text change");
  typePrefix();
  press(28);
  state = engine->snapshot();
  if (state.candidateState.visible || state.cursorPosition != 1)
    return Fail("Left should hide completion and move cursor");
  beforeShiftTab = state;
  if (press(9, true) ||
      engine->snapshot().wordSegments.size() != beforeShiftTab.wordSegments.size() ||
      engine->snapshot().composingText != beforeShiftTab.composingText ||
      engine->snapshot().cursorPosition != beforeShiftTab.cursorPosition ||
      engine->snapshot().beeped)
    return Fail("Shift+Tab in the middle changed forced breaks");
  press(9);
  state = engine->snapshot();
  if (state.composingText != "人工" || state.wordSegments.size() != 2)
    return Fail("Tab in the middle should retain forced-break behavior");
  press(29);
  state = engine->snapshot();
  // The last character 工 may now have its own completions, but the
  // explicitly separated 人 / 工 must not complete as 人工智慧.
  for (const auto& candidate : state.candidateState.candidates) {
    if (candidate == "智慧")
      return Fail("completion crossed an explicit word break");
  }
  typePrefix();
  engine->handleAsciiKey('s');
  state = engine->snapshot();
  if (state.readingText.empty() ||
      (state.candidateState.visible &&
       state.candidateState.candidates == suffixes))
    return Fail("continuing phonetic input should replace the old completions");
  engine->handleAsciiKey('u');
  engine->handleAsciiKey('3');
  if (!engine->snapshot().readingText.empty() || engine->snapshot().beeped)
    return Fail("tone digit was consumed by completion candidate keys");
  typePrefix();
  press(31);  // Down opens ordinary candidates.
  state = engine->snapshot();
  if (!state.candidateState.visible || state.candidateState.candidates == suffixes)
    return Fail("completion interfered with ordinary candidates");
  size_t phraseIndex = state.candidateState.candidates.size();
  for (size_t i = 0; i < state.candidateState.candidates.size(); ++i)
    if (state.candidateState.candidates[i] == "人工") phraseIndex = i;
  if (phraseIndex == state.candidateState.candidates.size() ||
      !engine->selectCandidate(phraseIndex))
    return Fail("cannot reselect 人工 in ordinary candidate panel");
  state = engine->snapshot();
  if (!state.candidateState.visible || state.candidateState.candidates != suffixes)
    return Fail("ordinary selection did not restore completion candidates");
  press(9, true);
  press(9);
  if (engine->snapshot().composingText != "人工" + suffixes[1])
    return Fail("restored completion panel lost its owning context");
  engine->reset();
  if (engine->snapshot().candidateState.visible)
    return Fail("reset left a stale completion");
  for (char key : std::string("bp6")) engine->handleAsciiKey(key);
  press(13);
  if (engine->snapshot().committedText != "人" ||
      engine->snapshot().candidateState.visible)
    return Fail("Smart Mandarin should replace legacy post-commit associated phrases");
  engine->acknowledgeCommit();
  typePrefix();
  engine->reset();
  for (char key : std::string("ej/ s")) engine->handleAsciiKey(key); // 工ㄋ
  state = engine->snapshot();
  if (state.composingText != "工" || state.readingText != "ㄋ" ||
      !state.candidateState.visible || state.candidateState.candidates.front() != "功能")
    return Fail("工ㄋ did not suggest the homophone phrase 功能");
  press(9);
  state = engine->snapshot();
  if (state.composingText != "功能" || !state.readingText.empty())
    return Fail("homophone completion did not replace 工 and consume ㄋ");
  // Complete a word using a confirmed character and a partial next reading.
  engine->reset();
  for (char key : std::string("u03n")) engine->handleAsciiKey(key); // 演ㄙ
  state = engine->snapshot();
  if (state.composingText != "演" || state.readingText != "ㄙ" ||
      !state.candidateState.visible)
    return Fail("partial next reading did not display completions");
  size_t algorithmIndex = state.candidateState.candidates.size();
  for (size_t i = 0; i < state.candidateState.candidates.size(); ++i)
    if (state.candidateState.candidates[i] == "演算法") algorithmIndex = i;
  if (algorithmIndex == state.candidateState.candidates.size())
    return Fail("演ㄙ did not suggest 演算法");
  engine->selectCandidate(algorithmIndex);
  state = engine->snapshot();
  if (state.composingText != "演算法" || !state.readingText.empty() ||
      !state.committedText.empty())
    return Fail("partial completion did not consume reading into editable phrase");
  press(13);
  if (engine->snapshot().committedText != "演算法")
    return Fail("partial completion did not commit correctly");
  engine->reset();
  for (char key : std::string("u03n")) engine->handleAsciiKey(key);
  press(27);
  if (engine->snapshot().readingText != "ㄙ" || engine->snapshot().candidateState.visible)
    return Fail("canceling partial completion disturbed the reading");
  engine->handleAsciiKey('j'); // ㄙㄨ changes the completion query after Esc.
  if (!engine->snapshot().candidateState.visible)
    return Fail("changed partial reading did not restore completions");
  engine->handleAsciiKey('0'); // 演ㄙㄨㄢ narrows to 算.
  state = engine->snapshot();
  if (!state.candidateState.visible || state.candidateState.candidates.front() != "演算法")
    return Fail("a more specific reading did not narrow completions");
  press(9);
  if (engine->snapshot().composingText != "演算法" || !engine->snapshot().readingText.empty())
    return Fail("Tab did not consume the partial reading");
  engine->reset();
  for (char key : std::string("u03n")) engine->handleAsciiKey(key);
  press(9, true);
  const auto selectedPhrase = engine->snapshot().candidateState.candidates[
      engine->snapshot().candidateState.highlightedIndex];
  press(0x10001);
  if (engine->snapshot().committedText != selectedPhrase ||
      !engine->snapshot().readingText.empty() || !engine->snapshot().composingText.empty())
    return Fail("Shift release did not commit the partial-reading completion");

  // A horizontal candidate list shares the panel with the suggestions.
  ChiaKey::EngineConfig config = engine->runtime()->config();
  config.horizontalCandidatePanel = true;
  engine->runtime()->setConfig(config);
  typePrefix();
  state = engine->snapshot();
  if (!state.candidateState.visible || !state.candidateState.horizontal ||
      !state.candidateState.phraseCompletion || state.candidateState.candidates != suffixes)
    return Fail("horizontal lists should leave completion suggestions unchanged");
  press(31);  // Down opens ordinary candidates in the same row panel.
  state = engine->snapshot();
  if (!state.candidateState.visible || !state.candidateState.horizontal ||
      state.candidateState.phraseCompletion || state.candidateState.candidates == suffixes ||
      state.candidateState.selectionKeys.empty() ||
      state.candidateState.selectionKeys.front() != "1")
    return Fail("Down should open a keyed horizontal list, not the suggestions");
  press(29);  // Right moves along the row.
  state = engine->snapshot();
  if (!state.candidateState.visible || state.candidateState.highlightedIndex != 1 ||
      state.candidateState.currentPage != 0)
    return Fail("Right should move the highlight in a horizontal list");
  phraseIndex = state.candidateState.candidates.size();
  for (size_t i = 0; i < state.candidateState.candidates.size(); ++i)
    if (state.candidateState.candidates[i] == "人工") phraseIndex = i;
  if (phraseIndex == state.candidateState.candidates.size() ||
      !engine->selectCandidate(phraseIndex))
    return Fail("cannot select 人工 in the horizontal list");
  state = engine->snapshot();
  if (!state.candidateState.visible || !state.candidateState.phraseCompletion ||
      state.candidateState.candidates != suffixes)
    return Fail("horizontal selection did not restore completion suggestions");
  press(9);
  if (engine->snapshot().composingText != "人工" + suffixes[0])
    return Fail("Tab after a horizontal selection did not insert the suggestion");
  typePrefix();
  ChiaKey::KeyEvent punctuationList;
  punctuationList.keyCode = '0';
  punctuationList.modifiers.ctrl = true;
  engine->handleKey(punctuationList);
  state = engine->snapshot();
  if (!state.candidateState.visible || state.candidateState.phraseCompletion ||
      state.candidateState.candidates == suffixes || state.candidateState.candidates.size() < 2)
    return Fail("Ctrl+0 should open the punctuation list, not the suggestions");
  const std::string punctuation = state.candidateState.candidates[1];
  if (!engine->selectCandidate(1) ||
      engine->snapshot().composingText != "人工" + punctuation)
    return Fail("selecting from the punctuation list should insert that punctuation");
  config.horizontalCandidatePanel = false;
  engine->runtime()->setConfig(config);

  engine->runtime()->setAssociatedPhrasesEnabled(false);
  typePrefix();
  if (engine->snapshot().candidateState.visible)
    return Fail("toggling off did not dismiss completion");
  return 0;
}

// Traditional Mandarin follows the lexicon's single_char_order; without the
// table it keeps the Mandarin-bpmf-cin order.
std::string CopyBigramStoreBeside(const std::string& lexicon,
                                  const std::string& directory);

int RunTraditionalOrderSmoke(const std::string& repoRoot,
                             const std::string& writableDir,
                             const std::string& lexiconDatabasePath) {
  const auto firstCandidate = [&](const std::string& lexicon,
                                  const std::string& writable,
                                  std::string* first) {
    ChiaKey::RuntimePaths paths;
    paths.loadedPath = paths.resourcePath = repoRoot + "/ChiaKey-Source";
    paths.writablePath = writable;
    paths.lexiconDatabasePath = lexicon;
    std::string error;
    auto engine = ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
    if (!engine) return Fail("traditional order engine: " + error);
    engine->runtime()->setPrimaryInputMethod(
        ChiaKey::Runtime::TraditionalMandarinIdentifier());
    engine->reset();
    // ㄧˋ (standard keyboard)
    for (char key : std::string("u4")) engine->handleAsciiKey(key);
    const auto state = engine->snapshot();
    engine->runtime()->setPrimaryInputMethod(
        ChiaKey::Runtime::SmartMandarinIdentifier());
    if (!state.candidateState.visible || state.candidateState.candidates.empty())
      return Fail("Traditional Mandarin showed no candidates for ㄧˋ");
    *first = state.candidateState.candidates.front();
    return 0;
  };

  std::string first;
  if (int result = firstCandidate(lexiconDatabasePath,
                                  writableDir + "/order-plain", &first))
    return result;
  if (first == "意")
    return Fail("意 already leads ㄧˋ, so the order check proves nothing");

  const std::string ordered =
      CopyBigramStoreBeside(lexiconDatabasePath, writableDir + "/order-package");
  {
    std::ifstream in(lexiconDatabasePath.c_str(), std::ios::binary);
    std::ofstream out(ordered.c_str(), std::ios::binary | std::ios::trunc);
    out << in.rdbuf();
  }
  sqlite3* db = nullptr;
  const bool made =
      sqlite3_open(ordered.c_str(), &db) == SQLITE_OK &&
      sqlite3_exec(db,
                   "CREATE TABLE single_char_order (qstring TEXT, current "
                   "TEXT, rank INTEGER, PRIMARY KEY(qstring, current));"
                   "INSERT INTO single_char_order VALUES('5_', '意', 0);",
                   nullptr, nullptr, nullptr) == SQLITE_OK;
  sqlite3_close(db);
  if (!made) return Fail("could not add single_char_order to a lexicon copy");

  if (int result = firstCandidate(ordered, writableDir + "/order-ranked", &first))
    return result;
  std::remove(ordered.c_str());
  if (first != "意")
    return Fail("Traditional Mandarin ignored single_char_order, first: " + first);

  // the Ext-B table is listed last, and only when the option asks for it
  const std::string extended =
      CopyBigramStoreBeside(lexiconDatabasePath, writableDir + "/extb-package");
  {
    std::ifstream in(lexiconDatabasePath.c_str(), std::ios::binary);
    std::ofstream out(extended.c_str(), std::ios::binary | std::ios::trunc);
    out << in.rdbuf();
  }
  const bool extendedMade =
      sqlite3_open(extended.c_str(), &db) == SQLITE_OK &&
      sqlite3_exec(db,
                   "CREATE TABLE \"ExtensionB-bpmf\" (key, value);"
                   "INSERT INTO \"ExtensionB-bpmf\" VALUES('5_', '\xf0\xa0\x80\x80');",
                   nullptr, nullptr, nullptr) == SQLITE_OK;
  sqlite3_close(db);
  if (!extendedMade) return Fail("could not add ExtensionB-bpmf to a lexicon copy");
  const auto extensionBCandidates = [&](const std::string& name, const std::string& keys,
                                        std::vector<std::string>* candidates) {
    const std::string writable = writableDir + "/" + name;
    std::filesystem::create_directories(writable + "/Preferences");
    std::ofstream(writable + "/Preferences/TraditionalMandarin.plist")
        << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\"><dict>"
        << keys << "</dict></plist>\n";
    ChiaKey::RuntimePaths paths;
    paths.loadedPath = paths.resourcePath = repoRoot + "/ChiaKey-Source";
    paths.writablePath = writable;
    paths.lexiconDatabasePath = extended;
    std::string error;
    auto engine = ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
    if (!engine) return Fail("Ext-B engine: " + error);
    engine->runtime()->setPrimaryInputMethod(
        ChiaKey::Runtime::TraditionalMandarinIdentifier());
    engine->reset();
    for (char key : std::string("u4")) engine->handleAsciiKey(key);
    *candidates = engine->snapshot().candidateState.candidates;
    engine->runtime()->setPrimaryInputMethod(
        ChiaKey::Runtime::SmartMandarinIdentifier());
    return 0;
  };
  const std::string extensionB = "\xf0\xa0\x80\x80";
  std::vector<std::string> candidates;
  if (int result = extensionBCandidates("extb-off", "", &candidates)) return result;
  if (std::find(candidates.begin(), candidates.end(), extensionB) != candidates.end())
    return Fail("Ext-B characters showed without the option");
  if (int result = extensionBCandidates(
          "extb-on", "<key>ShowExtensionBCharacters</key><string>true</string>", &candidates))
    return result;
  if (candidates.empty() || candidates.back() != extensionB)
    return Fail("the option did not list the Ext-B characters last");
  if (int result = extensionBCandidates(
          "extb-big5",
          "<key>ShowExtensionBCharacters</key><string>true</string>"
          "<key>UseCharactersSupportedByEncoding</key><string>BIG-5</string>",
          &candidates))
    return result;
#if defined(WIN32)
  // only Windows' core encoding service knows BIG-5; the Mac IME has its own
  if (std::find(candidates.begin(), candidates.end(), extensionB) != candidates.end())
    return Fail("Ext-B characters showed while only Big5 is allowed");
#endif
  std::remove(extended.c_str());
  return 0;
}

int RunAssociatedPhraseSpaceSmoke(const std::string& repoRoot,
                                  const std::string& writableDir,
                                  const std::string& lexiconDatabasePath) {
  ChiaKey::RuntimePaths paths;
  paths.loadedPath = paths.resourcePath = repoRoot + "/ChiaKey-Source";
  paths.writablePath = writableDir + "/phrase-space";
  paths.lexiconDatabasePath = lexiconDatabasePath;
  std::string error;
  auto engine = ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
  if (!engine) return Fail("phrase space engine: " + error);
  engine->runtime()->setPrimaryInputMethod(
      ChiaKey::Runtime::TraditionalMandarinIdentifier());
  engine->runtime()->setAssociatedPhrasesEnabled(true);

  // ㄖㄣˊ, first candidate, which brings up its associated phrases
  const auto showPhrases = [&]() {
    engine->reset();
    for (char key : std::string("bp6")) engine->handleAsciiKey(key);
    if (engine->snapshot().candidateState.visible) engine->handleAsciiKey('1');
    const bool shown = engine->snapshot().candidateState.visible;
    engine->acknowledgeCommit();
    return shown;
  };

  if (!showPhrases()) return Fail("expected associated phrases after ㄖㄣˊ");
  if (!engine->handleAsciiKey(' ') || !engine->snapshot().candidateState.visible)
    return Fail("Space should page through the phrases by default");

  // a click takes the phrase, on the page shown or a later one
  for (const size_t clicked : {size_t(1), size_t(10)}) {
    if (!showPhrases()) return Fail("expected associated phrases to click");
    const auto phrases = engine->snapshot().candidateState.candidates;
    if (phrases.size() <= clicked) return Fail("too few associated phrases to click");
    if (!engine->selectCandidate(clicked) ||
        engine->snapshot().committedText != phrases[clicked] ||
        engine->snapshot().candidateState.visible)
      return Fail("clicking " + phrases[clicked] + " gave [" +
                  engine->snapshot().committedText + "]");
    engine->acknowledgeCommit();
  }

  const std::string plist =
      paths.writablePath + "/Preferences/AssociatedPhrase.plist";
  {
    std::ofstream out(plist, std::ios::trunc);
    out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "<plist version=\"1.0\"><dict><key>SpaceInsertsSpace</key>"
           "<string>true</string></dict></plist>\n";
  }
  // Windows file times tick about every 15 ms, longer than this test takes
  std::filesystem::last_write_time(
      plist, std::filesystem::last_write_time(plist) + std::chrono::seconds(2));
  engine->runtime()->setConfig(engine->runtime()->config());
  if (!showPhrases()) return Fail("expected associated phrases after the change");
  ChiaKey::KeyEvent pageDown;
  pageDown.keyCode = 12;
  if (!engine->handleKey(pageDown) ||
      !engine->snapshot().candidateState.visible)
    return Fail("Page Down should still page through the phrases");
  const bool handled = engine->handleAsciiKey(' ');
  const auto state = engine->snapshot();
  if (state.candidateState.visible)
    return Fail("Space should close the phrases when it types a space");
  if (!handled || state.committedText != " ")
    return Fail("Space should commit one space, got: [" + state.committedText +
                "]");
  return 0;
}

int RunAssociatedUserPhraseSmoke(const std::string& repoRoot,
                                 const std::string& writableDir,
                                 const std::string& lexiconDatabasePath) {
  ChiaKey::RuntimePaths paths;
  paths.loadedPath = paths.resourcePath = repoRoot + "/ChiaKey-Source";
  paths.writablePath = writableDir + "/phrase-user";
  paths.lexiconDatabasePath = lexiconDatabasePath;
  std::string error;
  auto engine = ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
  if (!engine) return Fail("user phrase engine: " + error);

  // without the index every committed character scans all of the user's phrases
  const std::string userDatabase = paths.writablePath + "/SmartMandarinUserData.db";
  const auto onUserDatabase = [&](const char* sql) {
    sqlite3* database = nullptr;
    const bool ok = sqlite3_open(userDatabase.c_str(), &database) == SQLITE_OK &&
                    sqlite3_exec(database, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
    sqlite3_close(database);
    return ok;
  };
  // refused when there is no such index
  const char* const useIndex =
      "SELECT current FROM user_unigrams INDEXED BY user_unigrams_current_index "
      "WHERE current > 'a' AND current < 'b'";
  if (!onUserDatabase(useIndex))
    return Fail("a new learning database should index its phrases");
  engine.reset();
  if (!onUserDatabase("DROP INDEX user_unigrams_current_index") ||
      onUserDatabase(useIndex))
    return Fail("could not drop the phrase index");
  engine = ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
  if (!engine) return Fail("user phrase engine reopened: " + error);
  engine->runtime()->setPrimaryInputMethod(
      ChiaKey::Runtime::TraditionalMandarinIdentifier());
  engine->runtime()->setAssociatedPhrasesEnabled(true);
  if (!onUserDatabase(useIndex))
    return Fail("associated phrases should index an older learning database");

  // ㄖㄣˊ, first candidate; returns the associated phrases of what it typed
  std::string head;
  std::chrono::steady_clock::duration commitTime{};
  const auto phrases = [&]() {
    engine->reset();
    for (char key : std::string("bp6")) engine->handleAsciiKey(key);
    const auto start = std::chrono::steady_clock::now();
    if (engine->snapshot().candidateState.visible) engine->handleAsciiKey('1');
    commitTime = std::chrono::steady_clock::now() - start;
    const auto state = engine->snapshot();
    head = state.committedText;
    engine->acknowledgeCommit();
    return state.candidateState.visible ? state.candidateState.candidates
                                        : std::vector<std::string>();
  };

  const std::vector<std::string> bundled = phrases();
  if (head.empty() || bundled.size() < 2)
    return Fail("expected bundled associated phrases after ㄖㄣˊ");

  auto store = ChiaKey::UserPhraseStore::Open(paths.writablePath,
                                              lexiconDatabasePath, "", &error);
  if (!store) return Fail("user phrase store: " + error);
  ChiaKey::UserPhrase own, repeated, inner;
  if (!store->add(head + "宙無敵", "", &own) ||
      !store->add(head + bundled[1], "", &repeated) ||
      !store->add("宙" + head, "", &inner))
    return Fail("could not add phrases starting with " + head);

  std::vector<std::string> expected = {"宙無敵", bundled[1]};
  for (const std::string& phrase : bundled)
    if (phrase != bundled[1]) expected.push_back(phrase);
  if (phrases() != expected)
    return Fail("the user's phrases should come first, each listed once");

  const auto raise = [&](const char* by) {
    return onUserDatabase(("UPDATE user_unigrams SET probability = probability + " +
                           std::string(by) + " WHERE current = '" + head +
                           bundled[1] + "'").c_str());
  };
  if (!raise("1")) return Fail("could not make a user phrase more probable");
  std::vector<std::string> byProbability = expected;
  std::swap(byProbability[0], byProbability[1]);
  if (phrases() != byProbability)
    return Fail("the more probable of the user's phrases should come first");
  if (!raise("-1") || phrases() != expected)
    return Fail("equally probable phrases should keep the order they were added");
  ChiaKey::KeyModifiers shift;
  shift.shift = true;
  engine->handleAsciiKey('!', shift);
  if (engine->snapshot().committedText != "宙無敵")
    return Fail("Shift+1 should type the rest of the user's phrase, got: [" +
                engine->snapshot().committedText + "]");
  engine->acknowledgeCommit();

  // another program holding the learning database must not hold up the key that
  // brings up the phrases; the reading before it waits for its own query
  sqlite3* writer = nullptr;
  if (sqlite3_open(userDatabase.c_str(), &writer) != SQLITE_OK ||
      sqlite3_exec(writer, "BEGIN EXCLUSIVE", nullptr, nullptr, nullptr) != SQLITE_OK) {
    sqlite3_close(writer);
    return Fail("could not lock the learning database");
  }
  const std::vector<std::string> whileLocked = phrases();
  auto quickest = commitTime;
  // a busy machine can slow one try, not every one
  for (int i = 0; i < 4; ++i) {
    phrases();
    quickest = std::min(quickest, commitTime);
  }
  sqlite3_exec(writer, "ROLLBACK", nullptr, nullptr, nullptr);
  sqlite3_close(writer);
  // a WAL database, as the Mac app's, stays readable meanwhile
  if (whileLocked != bundled && whileLocked != expected)
    return Fail("a locked learning database should leave the bundled phrases");
  // even a short busy timeout takes about 350 ms on Windows; none, about 45
  if (quickest > std::chrono::milliseconds(200))
    return Fail("associated phrases waited for a locked learning database");
  if (phrases() != expected)
    return Fail("the user's phrases should be back once it is unlocked");

  if (!store->remove({own.rowid, repeated.rowid, inner.rowid}))
    return Fail("could not remove the phrases again");
  if (phrases() != bundled)
    return Fail("removed phrases should no longer be suggested");
  return 0;
}

int RunToneReplaceSmoke(const std::string& repoRoot,
                        const std::string& writableDir,
                        const std::string& lexiconDatabasePath) {
  ChiaKey::RuntimePaths paths;
  paths.loadedPath = paths.resourcePath = repoRoot + "/ChiaKey-Source";
  paths.writablePath = writableDir;
  paths.lexiconDatabasePath = lexiconDatabasePath;
  std::string error;
  auto engine = ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
  if (!engine) return Fail("tone replace engine: " + error);
  engine->runtime()->setPrimaryInputMethod(ChiaKey::Runtime::SmartMandarinIdentifier());
  engine->runtime()->setAssociatedPhrasesEnabled(false);

  const auto type = [&](const std::string& keys) {
    engine->reset();
    for (char key : keys) engine->handleAsciiKey(key);
    return engine->snapshot();
  };
  const std::string huo2 = type("cji6").composingText;
  const std::string huo3 = type("cji3").composingText;
  if (huo2.empty() || huo2 == huo3) return Fail("ㄏㄨㄛˊ and ㄏㄨㄛˇ should differ");

  ChiaKey::EngineState state = type("cji63");
  if (state.composingText != huo3 || !state.readingText.empty())
    return Fail("ˇ after ㄏㄨㄛˊ should re-tone it, got " + state.composingText);
  if (type("cji66").composingText != huo2)
    return Fail("the same tone again should change nothing");
  // the walker re-runs, so the word around the re-toned syllable can change
  if (type("su3cl34").composingText != type("su3cl4").composingText)
    return Fail("re-toning the last syllable of a word should match typing it");
  const auto press = [&](int code) {
    ChiaKey::KeyEvent key;
    key.keyCode = code;
    engine->handleKey(key);
  };
  // a Tab break before the re-toned syllable stays where it was: 天|氣
  if (type("wu0 fu4").wordSegments.size() != 1)
    return Fail("ㄊㄧㄢ ㄑㄧˋ should be one word");
  press(28);
  press(9);
  const ChiaKey::EngineState broken = engine->snapshot();
  if (broken.wordSegments.size() != 2) return Fail("Tab should split 天氣");
  type("wu0 fu6");
  press(28);
  press(9);
  press(4);
  engine->handleAsciiKey('4');
  state = engine->snapshot();
  if (state.composingText != broken.composingText ||
      state.wordSegments.size() != broken.wordSegments.size())
    return Fail("re-toning after a Tab break lost the break");

  type("cji6");
  ChiaKey::KeyModifiers shift;
  shift.shift = true;
  engine->handleAsciiKey('<', shift);
  engine->handleAsciiKey('3');
  if (engine->snapshot().composingText.compare(0, huo2.size(), huo2) != 0)
    return Fail("a tone key after punctuation must not reach past it");

  ChiaKey::EngineConfig config = engine->runtime()->config();
  config.toneKeyReplacesPreviousTone = false;
  engine->runtime()->setConfig(config);
  if (type("cji63").composingText.compare(0, huo2.size(), huo2) != 0)
    return Fail("with the option off a tone key should leave ㄏㄨㄛˊ alone");
  return 0;
}

// -1 when the tables cannot be read
int LearnedRowsWithText(const std::string& path, const std::string& text) {
  sqlite3* db = nullptr;
  sqlite3_stmt* query = nullptr;
  int rows = -1;
  if (sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK &&
      sqlite3_prepare_v2(db,
                         "SELECT (SELECT COUNT(*) FROM user_bigram_cache"
                         " WHERE previous = ?1 OR current = ?1) +"
                         " (SELECT COUNT(*) FROM user_candidate_override_cache"
                         " WHERE current = ?1) +"
                         " (SELECT COUNT(*) FROM user_context_override_cache"
                         " WHERE current = ?1)",
                         -1, &query, nullptr) == SQLITE_OK) {
    sqlite3_bind_text(query, 1, text.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(query) == SQLITE_ROW) rows = sqlite3_column_int(query, 0);
  }
  sqlite3_finalize(query);
  sqlite3_close(db);
  return rows;
}

int RunComponentCompositionSmoke(const std::string& repoRoot,
                                 const std::string& writableDir,
                                 const std::string& lexiconDatabasePath) {
  const std::string resources = writableDir + "/compose-resources";
  std::filesystem::create_directories(resources);
  const auto readingOf = [&](const std::string& character) {
    std::string reading;
    sqlite3* db = nullptr;
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_open_v2(lexiconDatabasePath.c_str(), &db, SQLITE_OPEN_READONLY,
                        nullptr) == SQLITE_OK &&
        sqlite3_prepare_v2(db,
                           "SELECT qstring FROM unigrams WHERE current = ? "
                           "ORDER BY probability DESC LIMIT 1",
                           -1, &statement, nullptr) == SQLITE_OK) {
      sqlite3_bind_text(statement, 1, character.c_str(), -1, SQLITE_TRANSIENT);
      if (sqlite3_step(statement) == SQLITE_ROW)
        reading = reinterpret_cast<const char*>(sqlite3_column_text(statement, 0));
    }
    sqlite3_finalize(statement);
    sqlite3_close(db);
    return reading;
  };
  const std::string wood = readingOf("木"), lin = readingOf("林"), sen = readingOf("森");
  if (wood.size() != 2 || lin.size() != 2 || sen.size() != 2)
    return Fail("the lexicon has no readings for 木 林 森");
  sqlite3* db = nullptr;
  const std::string table = resources + "/ComponentCompositions.db";
  std::remove(table.c_str());
  const auto row = [](const std::string& key, const std::string& value) {
    char* sql = sqlite3_mprintf("INSERT INTO compositions VALUES(%Q, %Q);",
                                key.c_str(), value.c_str());
    const std::string result = sql;
    sqlite3_free(sql);
    return result;
  };
  const std::string sql =
      "CREATE TABLE compositions (key TEXT PRIMARY KEY, value TEXT NOT NULL);" +
      row(wood + wood, lin + "林" + lin + "琳") + row(wood + wood + wood, sen + "森") +
      row(wood + lin, ";X𩼣") +
      "CREATE TABLE characters (key TEXT PRIMARY KEY, value TEXT NOT NULL);"
      "INSERT INTO characters VALUES('木木', '林');"
      "INSERT INTO characters VALUES('木木木', '森');"
      "CREATE TABLE readings (key TEXT PRIMARY KEY, value TEXT NOT NULL);" +
      std::string("INSERT INTO readings VALUES('林', '") + lin + "');" +
      "INSERT INTO readings VALUES('琳', '" + lin + wood + "');";
  const bool made = sqlite3_open(table.c_str(), &db) == SQLITE_OK &&
                    sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK;
  sqlite3_close(db);
  if (!made) return Fail("could not make a composition table");

  ChiaKey::RuntimePaths paths;
  paths.loadedPath = repoRoot + "/ChiaKey-Source";
  paths.resourcePath = resources;
  paths.writablePath = writableDir + "/compose";
  std::filesystem::create_directories(paths.writablePath);
  paths.lexiconDatabasePath = lexiconDatabasePath;
  std::string error;
  auto engine = ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
  if (!engine) return Fail("composition engine: " + error);
  engine->runtime()->setPrimaryInputMethod(ChiaKey::Runtime::SmartMandarinIdentifier());
  engine->runtime()->setAssociatedPhrasesEnabled(false);
  const auto type = [&](const std::string& keys) {
    engine->reset();
    for (char key : keys) engine->handleAsciiKey(key);
    return engine->snapshot().composingText;
  };
  const auto compose = [&]() {
    ChiaKey::KeyEvent key;
    key.keyCode = '/';
    key.receivedString = "/";
    key.modifiers.ctrl = true;
    return engine->handleKey(key);
  };
  typedef std::vector<std::string> Strings;
  const std::string plainLin = type("xup6");

  type("aj4aj4");
  const std::string parts = engine->snapshot().composingText;
  if (!compose() || engine->snapshot().candidateState.candidates != Strings({"林", "琳"}))
    return Fail("Ctrl+/ after ㄇㄨˋㄇㄨˋ should list 林 琳");
  if (engine->snapshot().candidateState.candidatePrompts != Strings({"ㄌㄧㄣˊ", "ㄌㄧㄣˊ / ㄇㄨˋ"}))
    return Fail("the list should carry the readings of 林 琳");
  ChiaKey::KeyEvent esc;
  esc.keyCode = 27;
  engine->handleKey(esc);
  if (engine->snapshot().composingText != parts || engine->snapshot().candidateState.visible)
    return Fail("Esc should leave the parts as they were");

  compose();
  ChiaKey::KeyEvent back;
  back.keyCode = 8;
  engine->handleKey(back);
  if (engine->snapshot().composingText.size() != 3 ||
      engine->snapshot().candidateState.visible)
    return Fail("Backspace on the list should drop the last part, left " +
                engine->snapshot().composingText);

  // text before the parts stays, and typing goes on after the new character
  const std::string you = type("su3");
  type("su3aj4aj4");
  compose();
  engine->handleAsciiKey('2');
  ChiaKey::EngineState state = engine->snapshot();
  if (state.composingText != you + "琳" || state.cursorPosition != 2 ||
      state.candidateState.visible)
    return Fail("picking 琳 gave " + state.composingText);
  engine->handleAsciiKey('s');
  engine->handleAsciiKey('u');
  engine->handleAsciiKey('3');
  if (engine->snapshot().composingText.compare(0, 6, you + "琳") != 0)
    return Fail("typing on lost 琳: " + engine->snapshot().composingText);
  if (type("xup6") != plainLin) return Fail("picking 琳 was learned for ㄌㄧㄣˊ");

  type("aj4aj4aj4");
  compose();
  if (engine->snapshot().candidateState.candidates != Strings({"森", "林", "琳"}))
    return Fail("three parts should list 森 before the last two parts");
  // the table has no reading for 森
  const Strings prompts = engine->snapshot().candidateState.candidatePrompts;
  if (prompts.size() != 3 || !prompts[0].empty() || prompts[1].empty() || prompts[2].empty())
    return Fail("a character without a reading hid the readings after it");
  engine->handleAsciiKey('1');
  if (engine->snapshot().composingText != "森")
    return Fail("picking 森 gave " + engine->snapshot().composingText);

  // an Extension B character the lexicon itself has no word for
  type("aj4xup6");
  if (!compose() || engine->snapshot().candidateState.candidates != Strings({"𩼣"}))
    return Fail("the list should offer an Extension B character");
  engine->handleAsciiKey('1');
  engine->handleAsciiKey('s');
  engine->handleAsciiKey('u');
  engine->handleAsciiKey('3');
  if (engine->snapshot().composingText.compare(0, 4, "𩼣") != 0)
    return Fail("typing on lost 𩼣: " + engine->snapshot().composingText);
  // picking it again from its own list must not teach it for the reading
  type("su3a.3");
  const std::string plainMou = engine->snapshot().composingText;
  type("su3aj4xup6");
  compose();
  engine->handleAsciiKey('1');
  ChiaKey::KeyEvent down;
  down.keyCode = 31;
  engine->handleKey(down);
  const Strings again = engine->snapshot().candidateState.candidates;
  const auto rare = std::find(again.begin(), again.end(), "𩼣");
  if (rare == again.end() || !engine->selectCandidate(rare - again.begin()) ||
      engine->snapshot().composingText != you + "𩼣")
    return Fail("the list at 𩼣 should offer it again");
  if (type("su3a.3") != plainMou) return Fail("picking 𩼣 again was learned");
  // deleting beside it, or a forced break, must not turn it into a homophone
  const auto sendKey = [&](int code) {
    ChiaKey::KeyEvent key;
    key.keyCode = code;
    engine->handleKey(key);
  };
  const int kBackspace = 8, kTab = 9, kLeft = 28;
  type("su3aj4xup6");
  compose();
  engine->handleAsciiKey('1');
  for (char key : std::string("su3")) engine->handleAsciiKey(key);
  sendKey(kBackspace);
  if (engine->snapshot().composingText != you + "𩼣")
    return Fail("deleting after 𩼣 left " + engine->snapshot().composingText);
  sendKey(kLeft);
  sendKey(kTab);
  if (engine->snapshot().composingText != you + "𩼣")
    return Fail("a break before 𩼣 left " + engine->snapshot().composingText);
  sendKey(kBackspace);
  if (engine->snapshot().composingText != "𩼣")
    return Fail("deleting before 𩼣 left " + engine->snapshot().composingText);
  // an ordinary pick right after it must not store it as the previous word
  type("aj4xup6");
  compose();
  engine->handleAsciiKey('1');
  for (char key : std::string("xup6")) engine->handleAsciiKey(key);
  sendKey(31);
  const Strings following = engine->snapshot().candidateState.candidates;
  const auto pickedLin = std::find(following.begin(), following.end(), "琳");
  if (pickedLin == following.end() ||
      !engine->selectCandidate(pickedLin - following.begin()) ||
      engine->snapshot().composingText != "𩼣琳")
    return Fail("picking 琳 after 𩼣 gave " + engine->snapshot().composingText);
  const auto pick = [&](const std::string& text) {
    sendKey(31);
    const Strings listed = engine->snapshot().candidateState.candidates;
    const auto at = std::find(listed.begin(), listed.end(), text);
    return at != listed.end() && engine->selectCandidate(at - listed.begin());
  };
  // a word picked over 𩼣 replaces it for good
  for (const bool byBreak : {false, true}) {
    type("xu3aj4xup6");
    compose();
    engine->handleAsciiKey('1');
    if (!pick("李某")) return Fail("李某 should be listed at 𩼣");
    for (char key : std::string("su3")) engine->handleAsciiKey(key);
    if (byBreak) sendKey(kLeft);
    sendKey(byBreak ? kTab : kBackspace);
    if (engine->snapshot().composingText != (byBreak ? "李某" + you : "李某"))
      return Fail("𩼣 came back over 李某: " + engine->snapshot().composingText);
  }
  // a homophone taken back for 𩼣 is not learned with what follows
  const std::string plainStart = type("a.3su3");
  type("aj4xup6");
  compose();
  engine->handleAsciiKey('1');
  if (!pick("牡") || !pick("𩼣")) return Fail("牡 and 𩼣 should both be listed");
  for (char key : std::string("su3")) engine->handleAsciiKey(key);
  if (type("a.3su3") != plainStart) return Fail("牡 was learned after being taken back");
  type("su3aj4xup6");
  compose();
  engine->handleAsciiKey('1');
  sendKey(kBackspace);
  if (engine->snapshot().composingText != you)
    return Fail("deleting 𩼣 left " + engine->snapshot().composingText);

  type("su3");
  if (!compose() || !engine->snapshot().beeped || engine->snapshot().composingText != you)
    return Fail("parts that build nothing should only beep");
  // what the parts replace must not change the words around them, picked or not
  const auto press = [&](int code) {
    ChiaKey::KeyEvent key;
    key.keyCode = code;
    engine->handleKey(key);
  };
  const int kHome = 1, kEnd = 4, kDown = 31;
  size_t picked = 0;
  for (const std::string before : {"rup g4", "rup g4su3", "g4g4", "ru04b06", "u06jp3"}) {
    for (size_t pick = 0; pick < 8; ++pick) {
      type(before);
      press(kDown);
      const Strings choices = engine->snapshot().candidateState.candidates;
      if (pick < choices.size()) {
        engine->selectCandidate(pick);
        ++picked;
      } else {
        press(27);
      }
      press(kEnd);
      for (char key : std::string("aj4aj4")) engine->handleAsciiKey(key);
      std::string shown = engine->snapshot().composingText;
      shown.resize(shown.size() - 6);
      if (!compose()) return Fail("no composition after " + before);
      engine->selectCandidate(0);
      if (engine->snapshot().composingText != shown + "林")
        return Fail("composing turned " + shown + " into " + engine->snapshot().composingText);
    }
  }
  if (picked < 20) return Fail("too few picks before the parts were tried");
  if (!engine->runtime()->saveLearning()) return Fail("cannot save the picks");
  const std::string userDatabase = paths.writablePath + "/SmartMandarinUserData.db";
  if (LearnedRowsWithText(userDatabase, "琳") < 1)
    return Fail("the pick after 𩼣 was not saved");
  if (LearnedRowsWithText(userDatabase, "𩼣") != 0)
    return Fail("𩼣 was stored as learned");
  // the parts are typed before a word that was picked
  type("rup g4");
  press(kDown);
  engine->selectCandidate(engine->snapshot().candidateState.candidates.size() > 1 ? 1 : 0);
  const std::string after = engine->snapshot().composingText;
  press(kHome);
  for (char key : std::string("aj4aj4")) engine->handleAsciiKey(key);
  if (!compose()) return Fail("no composition before a picked word");
  engine->selectCandidate(0);
  if (engine->snapshot().composingText != "林" + after)
    return Fail("composing before " + after + " gave " + engine->snapshot().composingText);

  type("aj");
  if (!compose() || engine->snapshot().readingText.empty())
    return Fail("Ctrl+/ inside a reading should be kept from the app and leave the reading");
  type("aj4aj4aj");
  if (!compose()) return Fail("Ctrl+/ inside a later reading should be kept from the app");
#if defined(__APPLE__)
  // elsewhere the loader never forwards the idle key, and the module eats any it gets
  engine->reset();
  if (compose()) return Fail("Ctrl+/ with nothing composed belongs to the app");
#endif
  return 0;
}

// Uses the table RunComponentCompositionSmoke left in place.
int RunTraditionalComponentsSmoke(const std::string& repoRoot,
                                  const std::string& resources,
                                  const std::string& writableDir,
                                  const std::string& lexiconDatabasePath) {
  for (const bool phrases : {false, true}) {
    ChiaKey::RuntimePaths paths;
    paths.loadedPath = repoRoot + "/ChiaKey-Source";
    paths.resourcePath = resources;
    paths.writablePath = writableDir + (phrases ? "/parts-phrases" : "/parts");
    std::filesystem::create_directories(paths.writablePath);
    paths.lexiconDatabasePath = lexiconDatabasePath;
    std::string error;
    auto engine = ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
    if (!engine) return Fail("parts engine: " + error);
    engine->runtime()->setPrimaryInputMethod(
        ChiaKey::Runtime::TraditionalMandarinIdentifier());
    engine->runtime()->setAssociatedPhrasesEnabled(phrases);
    typedef std::vector<std::string> Strings;
    const auto press = [&](int code, bool shift = false, bool ctrl = false) {
      ChiaKey::KeyEvent key;
      key.keyCode = code;
      if (code >= 32 && code < 127) key.receivedString = std::string(1, char(code));
      key.modifiers.shift = shift;
      key.modifiers.ctrl = ctrl;
      return engine->handleKey(key);
    };
    const auto pickWood = [&]() {
      for (char key : std::string("aj4")) engine->handleAsciiKey(key);
      const Strings listed = engine->snapshot().candidateState.candidates;
      const auto at = std::find(listed.begin(), listed.end(), "木");
      return at != listed.end() && engine->selectCandidate(at - listed.begin());
    };
    const auto lists = [&](const Strings& expected) {
      const auto panel = engine->snapshot().candidateState;
      return expected.empty() ? !panel.visible
                              : panel.visible && panel.candidates == expected;
    };
    const auto start = [&]() {
      engine->reset();
      engine->acknowledgeCommit();
      return press('/', false, true) && engine->isComposing();
    };
    const int kEsc = 27, kBackspace = 8, kReturn = 13;

    if (!start() || engine->snapshot().readingText != "/")
      return Fail("idle Ctrl+/ should open a visible run of parts");
    if (!pickWood() || !lists({}) || engine->snapshot().readingText != "/木" ||
        !engine->snapshot().committedText.empty())
      return Fail("one part should wait: " + engine->snapshot().readingText);
    if (!pickWood() || !lists({"林"})) return Fail("two parts should list 林");
    if (engine->snapshot().candidateState.candidatePrompts != Strings({"ㄌㄧㄣˊ"}))
      return Fail("the parts' list should carry the reading of 林");
    // the next part's key closes the list and still counts
    engine->handleAsciiKey('a');
    if (!lists({}) || engine->snapshot().readingText != "/木木ㄇ")
      return Fail("typing on gave " + engine->snapshot().readingText);
    // a lone consonant is no part, though the lexicon lists it
    engine->handleAsciiKey(' ');
    if (!engine->snapshot().beeped || engine->snapshot().readingText != "/木木")
      return Fail("a lone ㄇ became a part: " + engine->snapshot().readingText);
    if (!pickWood() || !lists({"森"})) return Fail("three parts should list 森");
    if (!press('!', true) || engine->snapshot().committedText != "森")
      return Fail("Shift+1 gave " + engine->snapshot().committedText);
    engine->acknowledgeCommit();
    if (!engine->snapshot().readingText.empty()) return Fail("the parts outlived the pick");

    // right after a pick, its associated phrases may still be on screen
    if (!press('/', false, true) || engine->snapshot().readingText != "/")
      return Fail("Ctrl+/ after a pick should open the parts");
    pickWood();
    pickWood();
    if (!press(kReturn) || engine->snapshot().committedText != "林")
      return Fail("Enter gave " + engine->snapshot().committedText);

    start();
    pickWood();
    pickWood();
    press('6');
    if (!lists({"林"})) return Fail("a tone key alone should leave the list");
    ChiaKey::KeyEvent numpad;
    numpad.keyCode = '1';
    numpad.receivedString = "1";
    numpad.modifiers.numLock = true;
    engine->handleKey(numpad);
    if (!lists({"林"})) return Fail("a numpad digit should leave the list");
    engine->reset();
    for (char key : std::string("aj4")) engine->handleAsciiKey(key);
    numpad.keyCode = '0';
    numpad.receivedString = "0";
    engine->handleKey(numpad);
    if (!engine->snapshot().candidateState.visible || !engine->snapshot().committedText.empty())
      return Fail("numpad 0 typed ㄢ over the candidate list");
    engine->reset();
    start();
    pickWood();
    pickWood();
    press(kBackspace);
    if (!lists({}) || engine->snapshot().readingText != "/木")
      return Fail("Backspace on the list should drop the last part");
    pickWood();
    press(kEsc);
    if (!lists({}) || engine->snapshot().readingText != "/木木")
      return Fail("Esc on the list should keep the parts");
    press('/', false, true);
    if (!lists({"林"})) return Fail("Ctrl+/ should bring the list back");
    press(kEsc);
    if (!press(kEsc) || engine->isComposing()) return Fail("Esc should leave the parts");

    // three parts that build nothing, then a fourth and no fifth
    start();
    for (int i = 0; i < 4; ++i) pickWood();
    if (!lists({}) || engine->snapshot().readingText != "/木木木木")
      return Fail("four parts gave " + engine->snapshot().readingText);
    if (!press('a') || !engine->snapshot().beeped ||
        engine->snapshot().readingText != "/木木木木")
      return Fail("a fifth part should only beep");
    for (int i = 0; i < 5; ++i)
      if (!press(kBackspace)) return Fail("Backspace reached the app from the parts");
    if (engine->isComposing()) return Fail("Backspace should leave the empty run");

    start();
    pickWood();
    engine->reset();
    if (engine->isComposing()) return Fail("a reset should drop the parts");
    if (!pickWood() || engine->snapshot().committedText != "木")
      return Fail("a pick after the reset should be committed as usual");

    engine->reset();
    engine->acknowledgeCommit();
    for (char key : std::string("aj4")) engine->handleAsciiKey(key);
    const Strings listed = engine->snapshot().candidateState.candidates;
    if (!engine->snapshot().candidateState.candidatePrompts.empty())
      return Fail("an ordinary list kept the readings of a composed one");
    if (!press('/', false, true) || !engine->snapshot().beeped || !lists(listed) ||
        !engine->snapshot().committedText.empty())
      return Fail("Ctrl+/ on an ordinary list should only beep");
  }
  return 0;
}

int RunBacktickPrefixSmoke(const std::string& repoRoot,
                           const std::string& writableDir,
                           const std::string& lexiconDatabasePath) {
  ChiaKey::RuntimePaths paths;
  paths.loadedPath = paths.resourcePath = repoRoot + "/ChiaKey-Source";
  paths.writablePath = writableDir;
  paths.lexiconDatabasePath = lexiconDatabasePath;
  std::string error;
  auto engine = ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
  if (!engine) return Fail("backtick engine: " + error);
  engine->runtime()->setPrimaryInputMethod(ChiaKey::Runtime::SmartMandarinIdentifier());
  engine->runtime()->setAssociatedPhrasesEnabled(false);

  ChiaKey::KeyModifiers shift;
  shift.shift = true;
  const auto press = [&](int code) {
    ChiaKey::KeyEvent key;
    key.keyCode = code;
    if (code == ' ') key.receivedString = " ";
    engine->handleKey(key);
    return engine->snapshot();
  };

  engine->reset();
  engine->handleAsciiKey('`');
  if (engine->snapshot().readingText == "`" || engine->snapshot().composingText.empty())
    return Fail("` should keep its old meaning while the option is off");

  ChiaKey::EngineConfig config = engine->runtime()->config();
  config.backtickPunctuationPrefix = true;
  engine->runtime()->setConfig(config);

  struct Case {
    char key;
    bool shifted;
    const char* expected;
  };
  // loaders send the shifted character; a German Shift+, gives ;
  const Case cases[] = {
      {';', false, "；"}, {':', true, "："}, {',', false, "，"}, {'.', false, "。"},
      {'?', true, "？"},  {'!', true, "！"}, {';', true, "；"},  {'/', true, "／"},
  };
  for (const Case& c : cases) {
    engine->reset();
    engine->handleAsciiKey('`');
    ChiaKey::EngineState state = engine->snapshot();
    if (state.readingText != "`" || !state.composingText.empty() ||
        !state.committedText.empty())
      return Fail("` should wait in the reading for the next key");
    engine->handleAsciiKey(c.key, c.shifted ? shift : ChiaKey::KeyModifiers());
    state = engine->snapshot();
    if (state.committedText != c.expected || !state.readingText.empty() ||
        !state.composingText.empty())
      return Fail(std::string("` then ") + c.key + " should commit " + c.expected +
                  ", got: " + state.committedText);
  }

  engine->reset();
  for (char key : std::string("su3")) engine->handleAsciiKey(key);
  const std::string composed = engine->snapshot().composingText;
  engine->handleAsciiKey('`');
  engine->handleAsciiKey(';');
  ChiaKey::EngineState state = engine->snapshot();
  if (state.composingText != composed + "；" || !state.committedText.empty())
    return Fail("` ; inside a composition should join it, got: " + state.composingText);

  engine->reset();
  engine->handleAsciiKey('`');
  engine->handleAsciiKey('`');
  state = engine->snapshot();
  if (state.composingText.empty() || state.readingText == "`")
    return Fail("` ` should type what a lone ` used to");

  engine->reset();
  engine->handleAsciiKey('`');
  state = press(' ');
  if (state.committedText != "`") return Fail("` space should type a half-width `");

  engine->reset();
  engine->handleAsciiKey('`');
  state = press(27);
  if (!state.readingText.empty() || !state.composingText.empty() ||
      !state.committedText.empty())
    return Fail("Esc should drop a pending `");

  engine->reset();
  engine->handleAsciiKey('`');
  engine->handleAsciiKey('j');
  state = engine->snapshot();
  if (!state.beeped || state.readingText != "ㄨ")
    return Fail("an unmapped key should beep and then type as usual");

  engine->reset();
  engine->handleAsciiKey('`');
  if (!engine->handleKey([] {
        ChiaKey::KeyEvent left;
        left.keyCode = 28;
        return left;
      }()) ||
      !engine->snapshot().readingText.empty())
    return Fail("Left on an empty buffer should drop the ` and stay with the engine");

  engine->runtime()->setAssociatedPhrasesEnabled(true);
  engine->reset();
  for (char key : std::string("bp6ej/ ")) engine->handleAsciiKey(key);
  if (!engine->snapshot().candidateState.phraseCompletion)
    return Fail("expected completion suggestions after 人工");
  engine->handleAsciiKey('`');
  state = engine->snapshot();
  if (state.readingText != "`" || state.candidateState.visible)
    return Fail("` should wait with the suggestions put away");
  engine->handleAsciiKey(';');
  state = engine->snapshot();
  if (state.composingText != "人工；" || !state.readingText.empty())
    return Fail("` ; after suggestions should join the composition, got: " +
                state.composingText);
  engine->runtime()->setAssociatedPhrasesEnabled(false);

  config.backtickPunctuationPrefix = false;
  engine->runtime()->setConfig(config);
  return 0;
}

// Traditional Mandarin types a key's first mark by default (Lexicon); Menu
// lists them, and the other styles type one width at once.
int RunTraditionalPunctuationWidthSmoke(const std::string& repoRoot,
                                        const std::string& writableDir,
                                        const std::string& lexiconDatabasePath) {
  struct Shown {
    bool panel = false;
    std::vector<std::string> candidates;
    std::string committed;
    // what Enter would give: the panel's first item, or what was typed
    std::string lead() const {
      return panel ? (candidates.empty() ? std::string() : candidates.front())
                   : committed;
    }
  };
  int runs = 0;
  const auto show = [&](const std::string& keys, const std::string& typed,
                        char key, bool shifted, bool ctrl, Shown* shown) {
    const std::string writable = writableDir + "/tw-width" + std::to_string(runs++);
    std::filesystem::create_directories(writable + "/Preferences");
    std::ofstream(writable + "/Preferences/TraditionalMandarin.plist")
        << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\"><dict>"
        << keys << "</dict></plist>\n";
    // the Mac app ships KeyKey's one-mark-a-key table beside the lexicon
    std::filesystem::create_directories(writable + "/Tables");
    std::filesystem::copy_file(repoRoot + "/ChiaKey-Source/DataTables/bpmf-punctuations.cin",
                               writable + "/Tables/bpmf-punctuations.cin");
    ChiaKey::RuntimePaths paths;
    paths.loadedPath = paths.resourcePath = repoRoot + "/ChiaKey-Source";
    paths.writablePath = writable;
    paths.lexiconDatabasePath = lexiconDatabasePath;
    std::string error;
    auto engine = ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
    if (!engine) return Fail("traditional width engine: " + error);
    engine->runtime()->setPrimaryInputMethod(
        ChiaKey::Runtime::TraditionalMandarinIdentifier());
    engine->reset();
    std::string committed;
    for (char c : typed) {
      engine->handleAsciiKey(c);
      committed += engine->snapshot().committedText;
    }
    ChiaKey::KeyModifiers modifiers;
    modifiers.shift = shifted;
    modifiers.ctrl = ctrl;
    engine->handleAsciiKey(key, modifiers);
    const ChiaKey::EngineState state = engine->snapshot();
    shown->panel = state.candidateState.visible;
    shown->candidates = state.candidateState.candidates;
    shown->committed = committed + state.committedText;
    engine->runtime()->setPrimaryInputMethod(
        ChiaKey::Runtime::SmartMandarinIdentifier());
    return 0;
  };
  const auto width = [](const char* value) {
    return std::string("<key>PunctuationWidth</key><string>") + value + "</string>";
  };

  struct Case {
    char key;
    bool shifted;
    const char* full;  // null: the lexicon's own lead
    const char* half;
  };
  // [ has no half-width 「, so HalfWidth types the key itself
  const Case cases[] = {
      {'<', true, "，", ","}, {'>', true, "。", "."}, {'?', true, "？", "?"},
      {'!', true, "！", "!"}, {'#', true, "＃", "#"}, {':', true, "：", ":"},
      {'[', false, nullptr, "["},
  };
  for (const Case& c : cases) {
    Shown absent, menu, unknown, lexicon, full, half, mixed;
    const std::string name(1, c.key);
    if (int r = show("", "", c.key, c.shifted, false, &absent)) return r;
    if (int r = show(width("Menu"), "", c.key, c.shifted, false, &menu)) return r;
    if (int r = show(width("Remembered"), "", c.key, c.shifted, false, &unknown)) return r;
    if (int r = show(width("Lexicon"), "", c.key, c.shifted, false, &lexicon)) return r;
    if (int r = show(width("FullWidth"), "", c.key, c.shifted, false, &full)) return r;
    if (int r = show(width("HalfWidth"), "", c.key, c.shifted, false, &half)) return r;
    if (int r = show(width("MixedWidth"), "", c.key, c.shifted, false, &mixed)) return r;
    if (menu.lead().empty()) return Fail("Traditional typed nothing for " + name);
    // both lexicons list more than one comma, which KeyKey's table does not
    if (c.key == '<' && (!menu.panel || menu.candidates.size() < 2))
      return Fail("the bundled punctuation table hid the lexicon's marks");
    // typing the first mark is the default, and what an unknown value falls back to
    for (const Shown* same : {&absent, &unknown})
      if (same->panel || same->committed != lexicon.committed)
        return Fail("Lexicon is not what " + name + " does by default");
    // the other styles type one mark at once
    for (const Shown* typed : {&lexicon, &full, &half, &mixed})
      if (typed->panel) return Fail("a typing style still listed " + name);
    if (lexicon.committed != menu.lead())
      return Fail("Lexicon " + name + " typed " + lexicon.committed);
    if (full.committed != (c.full ? std::string(c.full) : menu.lead()))
      return Fail("FullWidth " + name + " typed " + full.committed);
    if (half.committed != c.half)
      return Fail("HalfWidth " + name + " typed " + half.committed);
    if (mixed.committed != (c.key == '<' || c.key == '>' ? c.full : c.half))
      return Fail("MixedWidth " + name + " typed " + mixed.committed);
  }

  // punctuation typed while a character list is open goes through the same
  // style; Shift+< and Shift+> turn that list's pages instead
  Shown afterReading;
  if (int r = show(width("HalfWidth"), "u4", '!', true, false, &afterReading)) return r;
  if (afterReading.panel || afterReading.committed.size() < 2 ||
      afterReading.committed.back() != '!')
    return Fail("HalfWidth did not type ! after a character list");

  // Ctrl+0's symbol list is not a key's punctuation
  Shown list, halfList;
  if (int r = show("", "", '0', false, true, &list)) return r;
  if (int r = show(width("HalfWidth"), "", '0', false, true, &halfList)) return r;
  if (!list.panel || !halfList.panel || list.candidates != halfList.candidates)
    return Fail("the width option changed the Ctrl+0 symbol list");
  return 0;
}

int RunCangjiePunctuationSmoke(const std::string& repoRoot,
                               const std::string& writableDir,
                               const std::string& lexiconDatabasePath) {
  struct Style {
    const char* table;
    const char* comma;
    const char* question;
    const char* dollar;
    const char* at;
    const char* underscore;  // null: the full style lists several
    const char* bar;
    const char* backslash;
    const char* tilde;
  };
  const Style styles[] = {
      {"", "，", "？", "＄", "＠", nullptr, "｜", "＼", "～"},
      {"Punctuations-cj-halfwidth-symbols", "，", "？", "$", "@", "_", "|", "\\", "～"},
      {"Punctuations-cj-mixedwidth-cin", "，", "?", "$", "@", "_", "|", "\\", "~"},
      {"Punctuations-cj-halfwidth-cin", ",", "?", "$", "@", "_", "|", "\\", "~"},
  };
  int runs = 0;
  for (const Style& style : styles) {
    const std::string writable = writableDir + "/cj-width" + std::to_string(runs++);
    const std::string plist = writable + "/Preferences/Generic-cj-cin.plist";
    std::filesystem::create_directories(writable + "/Preferences");
    std::ofstream(plist)
        << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\"><dict>"
        << "<key>UseOverrideTable</key><string>" << style.table
        << "</string></dict></plist>\n";
    ChiaKey::RuntimePaths paths;
    paths.loadedPath = paths.resourcePath = repoRoot + "/ChiaKey-Source";
    paths.writablePath = writable;
    paths.lexiconDatabasePath = lexiconDatabasePath;
    std::string error;
    auto engine = ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
    if (!engine) return Fail("Cangjie punctuation engine: " + error);
    if (!engine->runtime()->setPrimaryInputMethod("Generic-cj-cin"))
      return Fail("cannot select Cangjie for its punctuation");
    const std::pair<char, const char*> keys[] = {
        {',', style.comma}, {'?', style.question}, {'$', style.dollar}, {'@', style.at},
        {'_', style.underscore}, {'|', style.bar},
        {'\\', style.backslash}, {'~', style.tilde}};
    for (const auto& key : keys) {
      if (!key.second) continue;
      engine->reset();
      ChiaKey::KeyModifiers modifiers;
      modifiers.shift = key.first != ',' && key.first != '\\';
      engine->handleAsciiKey(key.first, modifiers);
      const std::string typed = engine->snapshot().committedText;
      if (typed != key.second)
        return Fail(std::string("Cangjie style '") + style.table + "' " + key.first +
                    " typed " + typed + ", expected " + key.second);
    }
    for (char key : std::string("hapi ")) engine->handleAsciiKey(key);
    const ChiaKey::EngineState state = engine->snapshot();
    if (state.committedText != "的" &&
        (!state.candidateState.visible || state.candidateState.candidates.empty() ||
         state.candidateState.candidates[0] != "的"))
      return Fail("a punctuation style broke Cangjie characters");
    engine->runtime()->setPrimaryInputMethod(ChiaKey::Runtime::SmartMandarinIdentifier());
  }
  return 0;
}

int RunPunctuationWidthSmoke(const std::string& repoRoot,
                              const std::string& writableDir,
                              const std::string& lexiconDatabasePath) {
  ChiaKey::RuntimePaths paths;
  paths.loadedPath = paths.resourcePath = repoRoot + "/ChiaKey-Source";
  paths.writablePath = writableDir;
  paths.lexiconDatabasePath = lexiconDatabasePath;
  std::string error;
  auto engine = ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
  if (!engine) return Fail("punctuation width engine: " + error);
  engine->runtime()->setPrimaryInputMethod(ChiaKey::Runtime::SmartMandarinIdentifier());
  engine->runtime()->setAssociatedPhrasesEnabled(false);

  ChiaKey::KeyModifiers shift;
  shift.shift = true;
  // what the key put on screen, committed or still composing
  const auto type = [&](char key, bool shifted) {
    engine->reset();
    engine->handleAsciiKey(key, shifted ? shift : ChiaKey::KeyModifiers());
    const ChiaKey::EngineState state = engine->snapshot();
    return state.committedText + state.composingText;
  };
  const auto press = [&](int code) {
    ChiaKey::KeyEvent key;
    key.keyCode = code;
    engine->handleKey(key);
    return engine->snapshot();
  };
  const auto setWidth = [&](const char* width) {
    ChiaKey::EngineConfig config = engine->runtime()->config();
    config.punctuationWidth = width;
    engine->runtime()->setConfig(config);
  };
  const auto indexOf = [](const std::vector<std::string>& list,
                          const std::string& text) {
    for (size_t i = 0; i < list.size(); ++i)
      if (list[i] == text) return i;
    return list.size();
  };

  struct Case {
    char key;
    bool shifted;
    const char* full;
    const char* half;
  };
  // Shift+, means a comma and Shift+; a colon; [ has no half-width 「
  const Case cases[] = {
      {'~', true, "～", "~"}, {'<', true, "，", ","}, {'>', true, "。", "."},
      {':', true, "：", ":"}, {'!', true, "！", "!"},  {'#', true, "＃", "#"},
      {'(', true, "（", "("}, {'[', false, nullptr, "["},
  };
  std::vector<std::string> lexicon;
  for (const Case& c : cases) {
    lexicon.push_back(type(c.key, c.shifted));
    if (lexicon.back().empty()) return Fail(std::string("nothing typed for ") + c.key);
  }

  for (const char* width : {"FullWidth", "HalfWidth", "MixedWidth"}) {
    setWidth(width);
    const bool full = width[0] == 'F';
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      const Case& c = cases[i];
      const std::string expected =
          full || (width[0] == 'M' && (c.key == '<' || c.key == '>'))
              ? (c.full ? c.full : lexicon[i])
              : c.half;
      const std::string text = type(c.key, c.shifted);
      if (text != expected)
        return Fail(std::string(width) + " " + c.key + " typed " + text +
                    ", expected " + expected);
    }
  }

  setWidth("FullWidth");
  type('~', true);
  std::vector<std::string> list = press(31).candidateState.candidates;
  if (indexOf(list, "~") == list.size())
    return Fail("full width ~ should still offer the half-width one");

  // a pinned width has to survive the blocks typed after it and a pick next to it
  setWidth("HalfWidth");
  engine->reset();
  for (char key : std::string("su3")) engine->handleAsciiKey(key);
  engine->handleAsciiKey('<', shift);
  for (char key : std::string("su3")) engine->handleAsciiKey(key);
  std::string composed = engine->snapshot().composingText;
  if (composed.find(",") == std::string::npos)
    return Fail("a half-width comma inside a sentence was lost: " + composed);
  list = press(31).candidateState.candidates;
  if (list.size() < 2 || !engine->selectCandidate(1))
    return Fail("cannot pick a candidate after the comma");
  if (engine->snapshot().composingText.find(",") == std::string::npos)
    return Fail("a pick after the comma changed its width: " +
                engine->snapshot().composingText);
  const ChiaKey::EngineState committed = press(13);
  if (committed.committedText.find(",") == std::string::npos ||
      committed.committedText.find("，") != std::string::npos)
    return Fail("the committed sentence lost the half-width comma: " +
                committed.committedText);

  // a width the lexicon does not list must not undo the pick before it
  engine->reset();
  for (char key : std::string("su3")) engine->handleAsciiKey(key);
  list = press(31).candidateState.candidates;
  if (list.size() < 4 || !engine->selectCandidate(3))
    return Fail("cannot pick the fourth candidate of su3");
  const std::string picked = engine->snapshot().composingText;
  engine->handleAsciiKey(':', shift);
  if (engine->snapshot().composingText != picked + ":")
    return Fail("a half-width colon undid the pick before it: " + picked +
                " became " + engine->snapshot().composingText);

  setWidth("Bogus");
  if (type('~', true) != lexicon[0]) return Fail("an unknown width should keep the lexicon's");

  setWidth("Remembered");
  const std::string tilde = lexicon[0];
  if (type('~', true) != tilde) return Fail("nothing learned yet should type the lexicon's ~");
  const std::string other = tilde == "~" ? "～" : "~";
  list = press(31).candidateState.candidates;
  size_t index = indexOf(list, other);
  if (index == list.size() || !engine->selectCandidate(index))
    return Fail("cannot pick the other width of ~");
  std::string text;
  if ((text = type('~', true)) != other)
    return Fail("~ should remember the width picked last, typed: " + text);
  if (type('<', true) != lexicon[1]) return Fail("a pick on ~ must not change Shift+,");

  // remembered across a settings reload and a restart
  setWidth("Remembered");
  if (type('~', true) != other) return Fail("a settings reload forgot the width of ~");
  engine->reset();
  if (!engine->runtime()->saveLearning()) return Fail("cannot save the width of ~");
  engine.reset();
  ChiaKey::EngineConfig remembered;
  remembered.punctuationWidth = "Remembered";
  engine = ChiaKey::Engine::Create(paths, remembered, &error);
  if (!engine) return Fail("punctuation width engine: " + error);
  engine->runtime()->setPrimaryInputMethod(ChiaKey::Runtime::SmartMandarinIdentifier());
  engine->runtime()->setAssociatedPhrasesEnabled(false);
  if ((text = type('~', true)) != other)
    return Fail("a restart forgot the width of ~, typed: " + text);

  list = press(31).candidateState.candidates;
  index = indexOf(list, tilde);
  if (index == list.size() || !engine->selectCandidate(index))
    return Fail("cannot pick the lexicon's ~ back");
  if ((text = type('~', true)) != tilde)
    return Fail("picking the lexicon's width should forget the other, typed: " + text);

  setWidth("Lexicon");
  engine->reset();
  return 0;
}

int RunCandidateExpansionSmoke(const std::string& repoRoot,
                               const std::string& writableDir,
                               const std::string& lexiconDatabasePath) {
  ChiaKey::RuntimePaths paths;
  paths.loadedPath = paths.resourcePath = repoRoot + "/ChiaKey-Source";
  paths.writablePath = writableDir;
  paths.lexiconDatabasePath = lexiconDatabasePath;
  std::string error;
  auto engine = ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
  if (!engine) return Fail("expansion engine: " + error);
  engine->runtime()->setPrimaryInputMethod(ChiaKey::Runtime::SmartMandarinIdentifier());
  engine->runtime()->setAssociatedPhrasesEnabled(false);
  const auto press = [&](int code) {
    ChiaKey::KeyEvent key;
    key.keyCode = code;
    return engine->handleKey(key);
  };
  const auto openCandidates = [&]() {
    engine->reset();
    // ㄕˋ has several pages of candidates
    for (char key : std::string("g4")) engine->handleAsciiKey(key);
    press(31);
    return engine->snapshot().candidateState;
  };

  ChiaKey::CandidateState panel = openCandidates();
  if (!panel.visible || panel.horizontal || panel.pageCount < 3 || panel.expanded)
    return Fail("expected a collapsed vertical list of several pages");
  const std::size_t perPage = panel.candidatesPerPage;

  press(29);  // Right expands in place; the open page stays the first column.
  panel = engine->snapshot().candidateState;
  if (!panel.expanded || panel.currentPage != 0 || panel.highlightedIndex != 0 ||
      panel.expandedFirstPage != 0 ||
      panel.expandedPageCount != std::min<std::size_t>(panel.pageCount, 6))
    return Fail("Right did not expand the list in place");

  press(31);  // Down moves within the column,
  press(29);  // Right keeps the row on the next column.
  panel = engine->snapshot().candidateState;
  if (!panel.expanded || panel.currentPage != 1 || panel.highlightedIndex != 1 ||
      panel.highlightedCandidateIndex != perPage + 1)
    return Fail("expanded arrows did not move across the grid");

  press(30);
  press(30);  // Up from the top row wraps to the previous column's end.
  panel = engine->snapshot().candidateState;
  if (panel.currentPage != 0 || panel.highlightedIndex != perPage - 1)
    return Fail("Up did not wrap to the previous column");

  for (std::size_t i = 0; i < 7 && i + 1 < panel.pageCount; ++i) press(29);
  panel = engine->snapshot().candidateState;
  if (panel.pageCount > 7 &&
      (panel.currentPage != 7 || panel.expandedFirstPage != 2))
    return Fail("expanded columns did not scroll with the current page");

  // Left scrolls back past the visible columns and collapses only at the
  // column the list was expanded from.
  while (engine->snapshot().candidateState.currentPage > 0) {
    press(28);
    if (!engine->snapshot().candidateState.expanded)
      return Fail("Left collapsed before reaching the first column");
  }
  if (engine->snapshot().candidateState.expandedFirstPage != 0)
    return Fail("Left did not scroll back to the first column");
  press(28);
  panel = engine->snapshot().candidateState;
  if (!panel.visible || panel.expanded || panel.currentPage != 0)
    return Fail("Left from the first column should only collapse");

  press(29);
  press(27);  // Esc closes the whole list, expanded or not.
  if (engine->snapshot().candidateState.visible)
    return Fail("Esc should close the expanded list");

  panel = openCandidates();
  press(29);
  press(29);
  panel = engine->snapshot().candidateState;
  const std::string expected = panel.candidates[perPage];
  engine->handleAsciiKey(panel.selectionKeys.front()[0]);
  ChiaKey::EngineState state = engine->snapshot();
  if (state.candidateState.visible || state.composingText != expected)
    return Fail("selection keys should pick from the current column");

  panel = openCandidates();
  press(28);  // Left wraps to the last page and keeps the list collapsed,
  press(29);  // so Right turns pages until the list is back on page one,
  panel = engine->snapshot().candidateState;
  if (panel.expanded || panel.currentPage != 0)
    return Fail("Right should page after Left instead of expanding");
  press(29);  // where it expands again.
  if (!engine->snapshot().candidateState.expanded)
    return Fail("Right on page one should expand after paging back");
  engine->reset();

  openCandidates();
  press(28);                                            // suspend expansion,
  press(29);                                            // page back to page one,
  for (std::size_t i = 0; i < perPage; ++i) press(31);  // Down onto page two;
  press(29);  // reaching page one ended the suspension, so Right expands.
  panel = engine->snapshot().candidateState;
  if (!panel.expanded || panel.currentPage != 1)
    return Fail("Right should expand once page one was reached by any key");
  engine->reset();

  openCandidates();
  for (std::size_t i = 0; i < perPage; ++i) press(31);  // Down onto page two,
  press(29);                                            // expand there,
  panel = engine->snapshot().candidateState;
  if (!panel.expanded || panel.currentPage != 1)
    return Fail("Right should expand from page two after Down");
  press(28);  // and collapse again;
  press(29);  // Right pages instead of expanding until back on page one.
  panel = engine->snapshot().candidateState;
  if (panel.expanded || panel.currentPage != 2)
    return Fail("Right should page after collapsing away from page one");
  engine->reset();

  ChiaKey::EngineConfig config = engine->runtime()->config();
  config.expandableCandidatePanel = false;
  engine->runtime()->setConfig(config);
  openCandidates();
  press(29);
  panel = engine->snapshot().candidateState;
  if (panel.expanded || panel.currentPage != 1)
    return Fail("disabled expansion should leave Right as next page");
  engine->reset();

  config.expandableCandidatePanel = true;
  config.horizontalCandidatePanel = true;
  engine->runtime()->setConfig(config);
  panel = openCandidates();
  if (!panel.visible || !panel.horizontal || panel.phraseCompletion || panel.pageCount < 3)
    return Fail("the horizontal setting should open the list in a row");
  press(29);  // Right moves the highlight instead of expanding,
  panel = engine->snapshot().candidateState;
  if (panel.expanded || panel.currentPage != 0 || panel.highlightedIndex != 1)
    return Fail("Right should move along a horizontal list");
  press(31);  // and Down turns the page.
  panel = engine->snapshot().candidateState;
  if (!panel.horizontal || panel.currentPage != 1)
    return Fail("Down should turn the page of a horizontal list");
  engine->reset();
  return 0;
}

int RunCppSmoke(const std::string& repoRoot, const std::string& writableDir,
                const std::string& lexiconDatabasePath) {
  ChiaKey::EnginePaths paths;
  paths.loadedPath = repoRoot + "/ChiaKey-Source";
  paths.resourcePath = repoRoot + "/ChiaKey-Source";
  paths.writablePath = writableDir;
  paths.lexiconDatabasePath = lexiconDatabasePath;

  ChiaKey::EngineConfig config;
  std::string errorMessage;
  std::unique_ptr<ChiaKey::Engine> engine =
      ChiaKey::Engine::Create(paths, config, &errorMessage);
  if (!engine) {
    return Fail("failed to create C++ engine: " + errorMessage);
  }

  const char keys[] = {'s', 'u', '3', 'c', 'l', '3'};
  for (char key : keys) {
    if (!engine->handleAsciiKey(key)) {
      return Fail(std::string("C++ engine did not handle key: ") + key);
    }
  }

  ChiaKey::EngineState state = engine->snapshot();
  if (state.composingText != "你好") {
    return Fail("expected C++ composing text 你好, got: " + state.composingText);
  }

  ChiaKey::KeyEvent quickAddKey;
  quickAddKey.keyCode = '2';
  quickAddKey.modifiers.ctrl = true;
  if (!engine->handleKey(quickAddKey)) {
    return Fail("C++ engine did not handle ctrl+2 quick user phrase key");
  }

  state = engine->snapshot();
  if (state.composingText != "你好") {
    return Fail("expected C++ composing text to remain 你好 after ctrl+2, got: " +
                state.composingText);
  }
  if (state.candidateState.visible) {
    return Fail("ctrl+2 quick user phrase key unexpectedly opened candidates");
  }

  ChiaKey::KeyEvent returnKey;
  returnKey.keyCode = 13;
  if (!engine->handleKey(returnKey)) {
    return Fail("C++ engine did not handle return key");
  }

  state = engine->snapshot();
  if (state.committedText != "你好") {
    return Fail("expected C++ committed text 你好, got: " + state.committedText);
  }

  engine->acknowledgeCommit();
  state = engine->snapshot();
  if (!state.committedText.empty()) {
    return Fail("C++ committed text was not cleared by acknowledgeCommit");
  }

  engine->reset();
  for (char key : keys) {
    if (!engine->handleAsciiKey(key)) {
      return Fail(std::string("C++ engine did not handle pre-tab key: ") +
                  key);
    }
  }

  ChiaKey::KeyEvent leftKey;
  leftKey.keyCode = 28;
  if (!engine->handleKey(leftKey)) {
    return Fail("C++ engine did not handle left key before tab break");
  }

  ChiaKey::KeyEvent tabKey;
  tabKey.keyCode = 9;
  if (!engine->handleKey(tabKey)) {
    return Fail("C++ engine did not handle tab break key");
  }

  state = engine->snapshot();
  if (!state.committedText.empty()) {
    return Fail("expected C++ tab break not to commit text, got: " +
                state.committedText);
  }
  if (state.composingText != "你好") {
    return Fail("expected C++ tab break to keep composing 你好, got: " +
                state.composingText);
  }
  if (state.wordSegments.size() != 2 || state.wordSegments[0].length != 1 ||
      state.wordSegments[1].location != 1 ||
      state.wordSegments[1].length != 1) {
    return Fail("expected C++ tab break to force word segments at cursor");
  }

  if (!engine->handleKey(tabKey)) {
    return Fail("C++ engine did not handle tab break reversal");
  }
  state = engine->snapshot();
  if (state.composingText != "你好" || !state.committedText.empty() ||
      state.cursorPosition != 1 || state.wordSegments.size() != 1 ||
      state.wordSegments[0].length != 2) {
    return Fail("expected a second C++ tab to restore the joined word at the cursor");
  }

  engine->reset();
  if (!engine->handleAsciiKey('1')) {
    return Fail("C++ engine did not handle standalone ㄅ key");
  }
  if (!engine->handleAsciiKey(' ')) {
    return Fail("C++ engine did not handle space after standalone ㄅ");
  }

  state = engine->snapshot();
  if (!state.committedText.empty()) {
    return Fail("expected C++ standalone ㄅ space to stay composing, got commit: " +
                state.committedText);
  }
  if (state.composingText != "ㄅ") {
    return Fail("expected C++ standalone ㄅ space to compose ㄅ, got: " +
                state.composingText);
  }
  if (!state.readingText.empty()) {
    return Fail("expected C++ standalone ㄅ space to clear reading buffer");
  }
  if (state.beeped) {
    return Fail("C++ standalone ㄅ space unexpectedly beeped");
  }

  if (!engine->handleKey(returnKey)) {
    return Fail("C++ engine did not handle return after standalone ㄅ");
  }
  state = engine->snapshot();
  if (state.committedText != "ㄅ") {
    return Fail("expected C++ standalone ㄅ return to commit ㄅ, got: " +
                state.committedText);
  }
  if (state.committedTextSegments.size() != 1 ||
      state.committedTextSegments[0] != "ㄅ") {
    return Fail("expected C++ standalone ㄅ to commit as a text segment");
  }

  engine->acknowledgeCommit();
  engine->reset();
  if (!engine->handleAsciiKey('5')) {
    return Fail("C++ engine did not handle standalone ㄓ key");
  }
  if (!engine->handleAsciiKey(' ')) {
    return Fail("C++ engine did not handle space after standalone ㄓ");
  }

  state = engine->snapshot();
  if (!state.committedText.empty()) {
    return Fail("C++ standalone ㄓ space unexpectedly committed: " +
                state.committedText);
  }
  if (state.composingText.empty() || state.composingText == "ㄓ") {
    return Fail("expected C++ standalone ㄓ space to compose a non-raw candidate");
  }

  // 冒 + ㄏㄢˋ: the lexicon's bigram promotes 汗, which sits far down the
  // reading's own unigram order, so a flag here proves the whole path --
  // per-node previous resolution, the score gate, and list alignment.
  engine->reset();
  if (engine->isComposing()) return Fail("expected isComposing() to be false after reset");
  const char contextKeys[] = {'a', 'l', '4', 'c', '0', '4'};
  for (char key : contextKeys) {
    if (!engine->handleAsciiKey(key)) {
      return Fail(std::string("C++ engine did not handle context key: ") + key);
    }
  }

  if (!engine->isComposing()) return Fail("expected isComposing() while 冒汗 is composed");
  state = engine->snapshot();
  if (state.composingText != "冒汗") {
    return Fail("expected C++ context reading to compose 冒汗, got: " +
                state.composingText);
  }

  if (!engine->handleAsciiKey(' ')) {
    return Fail("C++ engine did not handle space to open candidates");
  }

  state = engine->snapshot();
  if (!state.candidateState.visible) {
    return Fail("expected space to open the candidate list");
  }
  if (state.candidateState.contextPicks.size() !=
      state.candidateState.candidates.size()) {
    return Fail("expected contextPicks to align with the candidate list");
  }
  {
    const ChiaKey::CandidateState& panel = state.candidateState;
    const std::size_t onPage =
        std::min(panel.candidatesPerPage,
                 panel.candidates.size() - panel.currentPage * panel.candidatesPerPage);
    if (panel.selectionKeys.size() != onPage || panel.selectionKeys.empty() ||
        panel.selectionKeys[0] != "1") {
      return Fail("expected one selection key per candidate on the page, from 1");
    }
  }

  std::size_t flagged = 0;
  std::string flaggedText;
  for (std::size_t index = 0; index < state.candidateState.contextPicks.size();
       ++index) {
    if (state.candidateState.contextPicks[index]) {
      ++flagged;
      flaggedText = state.candidateState.candidates[index];
    }
  }
  if (flagged != 1 || flaggedText != "汗") {
    std::ostringstream stream;
    stream << "expected exactly 汗 flagged as a context pick, got " << flagged
           << " flagged (" << flaggedText << ")";
    return Fail(stream.str());
  }

  engine->reset();
  state = engine->snapshot();
  if (!state.candidateState.contextPicks.empty()) {
    return Fail("expected reset to drop the context picks");
  }

  // Shift+, resolves through _punctuation_<layout>_<key>, a different lookup
  // from composition, and one a wrong keyboard-layout name breaks silently.
  // keyCode carries the shifted character: the engine reads bopomofo off the
  // key code, so ',' here would compose ㄝ no matter what the modifiers say.
  engine->reset();
  ChiaKey::KeyEvent shiftedComma;
  shiftedComma.keyCode = '<';
  shiftedComma.receivedString = "<";
  shiftedComma.modifiers.shift = true;
  if (!engine->handleKey(shiftedComma)) {
    return Fail("C++ engine did not handle shift+comma");
  }

  state = engine->snapshot();
  if (state.beeped) {
    return Fail("shift+comma beeped, so no punctuation entry matched");
  }
  if (state.composingText != "，") {
    return Fail("expected shift+comma to compose ，, got: " +
                state.composingText);
  }

  if (!engine->handleKey(returnKey)) {
    return Fail("C++ engine did not handle return after shift+comma");
  }
  state = engine->snapshot();
  if (state.committedText != "，") {
    return Fail("expected shift+comma to commit ，, got: " +
                state.committedText);
  }
  engine->acknowledgeCommit();

  return 0;
}

int RunCSmoke(const std::string& repoRoot, const std::string& writableDir,
              const std::string& lexiconDatabasePath) {
  const std::string sourceDir = repoRoot + "/ChiaKey-Source";

  CKC_EnginePaths paths = {};
  paths.loaded_path = sourceDir.c_str();
  paths.resource_path = sourceDir.c_str();
  paths.writable_path = writableDir.c_str();
  paths.lexicon_database_path = lexiconDatabasePath.c_str();

  char* errorMessage = nullptr;
  CKC_EngineConfig config = CKC_EngineConfigDefault();
  CKC_Engine* engine = CKC_EngineCreate(&paths, &config, &errorMessage);
  if (!engine) {
    std::string message =
        errorMessage ? errorMessage : "unknown C bridge creation error";
    CKC_StringDestroy(errorMessage);
    return Fail("failed to create C bridge engine: " + message);
  }

  const char keys[] = {'s', 'u', '3', 'c', 'l', '3'};
  CKC_KeyModifiers modifiers = CKC_KeyModifiersNone();
  for (char key : keys) {
    if (!CKC_EngineHandleAsciiKey(engine, key, modifiers)) {
      CKC_EngineDestroy(engine);
      return Fail(std::string("C bridge engine did not handle key: ") + key);
    }
  }

  CKC_EngineSnapshot snapshot = CKC_EngineCopySnapshot(engine);
  std::string composingText = snapshot.composing_text ? snapshot.composing_text : "";
  CKC_EngineSnapshotDestroy(&snapshot);
  if (composingText != "你好") {
    CKC_EngineDestroy(engine);
    return Fail("expected C bridge composing text 你好, got: " + composingText);
  }

  CKC_KeyEvent quickAddKey = {};
  quickAddKey.key_code = '2';
  quickAddKey.modifiers.ctrl = 1;
  if (!CKC_EngineHandleKey(engine, &quickAddKey)) {
    CKC_EngineDestroy(engine);
    return Fail("C bridge engine did not handle ctrl+2 quick user phrase key");
  }

  snapshot = CKC_EngineCopySnapshot(engine);
  composingText = snapshot.composing_text ? snapshot.composing_text : "";
  int candidateVisible = snapshot.candidate_state.visible;
  CKC_EngineSnapshotDestroy(&snapshot);
  if (composingText != "你好") {
    CKC_EngineDestroy(engine);
    return Fail(
        "expected C bridge composing text to remain 你好 after ctrl+2, got: " +
        composingText);
  }
  if (candidateVisible) {
    CKC_EngineDestroy(engine);
    return Fail(
        "ctrl+2 quick user phrase key unexpectedly opened C bridge candidates");
  }

  CKC_KeyEvent returnKey = {};
  returnKey.key_code = 13;
  if (!CKC_EngineHandleKey(engine, &returnKey)) {
    CKC_EngineDestroy(engine);
    return Fail("C bridge engine did not handle return key");
  }

  snapshot = CKC_EngineCopySnapshot(engine);
  std::string committedText = snapshot.committed_text ? snapshot.committed_text : "";
  CKC_EngineSnapshotDestroy(&snapshot);
  if (committedText != "你好") {
    CKC_EngineDestroy(engine);
    return Fail("expected C bridge committed text 你好, got: " + committedText);
  }

  CKC_EngineAcknowledgeCommit(engine);
  snapshot = CKC_EngineCopySnapshot(engine);
  committedText = snapshot.committed_text ? snapshot.committed_text : "";
  CKC_EngineSnapshotDestroy(&snapshot);
  if (!committedText.empty()) {
    CKC_EngineDestroy(engine);
    return Fail("C bridge committed text was not cleared by acknowledgeCommit");
  }

  CKC_EngineReset(engine);
  for (char key : keys) {
    if (!CKC_EngineHandleAsciiKey(engine, key, modifiers)) {
      CKC_EngineDestroy(engine);
      return Fail(std::string("C bridge engine did not handle pre-tab key: ") +
                  key);
    }
  }

  CKC_KeyEvent leftKey = {};
  leftKey.key_code = 28;
  if (!CKC_EngineHandleKey(engine, &leftKey)) {
    CKC_EngineDestroy(engine);
    return Fail("C bridge engine did not handle left key before tab break");
  }

  CKC_KeyEvent tabKey = {};
  tabKey.key_code = 9;
  if (!CKC_EngineHandleKey(engine, &tabKey)) {
    CKC_EngineDestroy(engine);
    return Fail("C bridge engine did not handle tab break key");
  }

  snapshot = CKC_EngineCopySnapshot(engine);
  committedText = snapshot.committed_text ? snapshot.committed_text : "";
  composingText = snapshot.composing_text ? snapshot.composing_text : "";
  const bool tabForcedWordSegments =
      snapshot.word_segment_count == 2 &&
      snapshot.word_segments[0].length == 1 &&
      snapshot.word_segments[1].location == 1 &&
      snapshot.word_segments[1].length == 1;
  CKC_EngineSnapshotDestroy(&snapshot);
  if (!committedText.empty()) {
    CKC_EngineDestroy(engine);
    return Fail("expected C bridge tab break not to commit text, got: " +
                committedText);
  }
  if (composingText != "你好") {
    CKC_EngineDestroy(engine);
    return Fail("expected C bridge tab break to keep composing 你好, got: " +
                composingText);
  }
  if (!tabForcedWordSegments) {
    CKC_EngineDestroy(engine);
    return Fail("expected C bridge tab break to force word segments at cursor");
  }

  CKC_EngineReset(engine);
  if (!CKC_EngineHandleAsciiKey(engine, '1', modifiers)) {
    CKC_EngineDestroy(engine);
    return Fail("C bridge engine did not handle standalone ㄅ key");
  }
  if (!CKC_EngineHandleAsciiKey(engine, ' ', modifiers)) {
    CKC_EngineDestroy(engine);
    return Fail("C bridge engine did not handle space after standalone ㄅ");
  }

  snapshot = CKC_EngineCopySnapshot(engine);
  committedText = snapshot.committed_text ? snapshot.committed_text : "";
  composingText = snapshot.composing_text ? snapshot.composing_text : "";
  std::string readingText = snapshot.reading_text ? snapshot.reading_text : "";
  int beeped = snapshot.beeped;
  CKC_EngineSnapshotDestroy(&snapshot);
  if (!committedText.empty()) {
    CKC_EngineDestroy(engine);
    return Fail("expected C bridge standalone ㄅ space to stay composing, got commit: " +
                committedText);
  }
  if (composingText != "ㄅ") {
    CKC_EngineDestroy(engine);
    return Fail("expected C bridge standalone ㄅ space to compose ㄅ, got: " +
                composingText);
  }
  if (!readingText.empty()) {
    CKC_EngineDestroy(engine);
    return Fail("expected C bridge standalone ㄅ space to clear reading buffer");
  }
  if (beeped) {
    CKC_EngineDestroy(engine);
    return Fail("C bridge standalone ㄅ space unexpectedly beeped");
  }

  if (!CKC_EngineHandleKey(engine, &returnKey)) {
    CKC_EngineDestroy(engine);
    return Fail("C bridge engine did not handle return after standalone ㄅ");
  }
  snapshot = CKC_EngineCopySnapshot(engine);
  committedText = snapshot.committed_text ? snapshot.committed_text : "";
  const bool bopomofoCommittedAsTextSegment =
      snapshot.committed_text_segment_count == 1 &&
      snapshot.committed_text_segments[0] &&
      std::string(snapshot.committed_text_segments[0]) == "ㄅ";
  CKC_EngineSnapshotDestroy(&snapshot);
  if (committedText != "ㄅ") {
    CKC_EngineDestroy(engine);
    return Fail("expected C bridge standalone ㄅ return to commit ㄅ, got: " +
                committedText);
  }
  if (!bopomofoCommittedAsTextSegment) {
    CKC_EngineDestroy(engine);
    return Fail("expected C bridge standalone ㄅ to commit as a text segment");
  }

  CKC_EngineAcknowledgeCommit(engine);
  CKC_EngineReset(engine);
  for (char key : {'g', '4'}) {
    if (!CKC_EngineHandleAsciiKey(engine, key, modifiers)) {
      CKC_EngineDestroy(engine);
      return Fail(std::string("C bridge engine did not handle key: ") + key);
    }
  }
  CKC_KeyEvent downKey = {};
  downKey.key_code = 31;
  CKC_KeyEvent rightKey = {};
  rightKey.key_code = 29;
  if (!CKC_EngineHandleKey(engine, &downKey) ||
      !CKC_EngineHandleKey(engine, &rightKey)) {
    CKC_EngineDestroy(engine);
    return Fail("C bridge engine did not handle candidate expansion keys");
  }
  snapshot = CKC_EngineCopySnapshot(engine);
  const CKC_CandidateState expansion = snapshot.candidate_state;
  CKC_EngineSnapshotDestroy(&snapshot);
  if (!expansion.visible || !expansion.expanded ||
      expansion.expanded_first_page != 0 || expansion.expanded_page_count < 2) {
    CKC_EngineDestroy(engine);
    return Fail("expected C bridge Right arrow to expand the candidate list");
  }

  CKC_EngineAcknowledgeCommit(engine);
  CKC_EngineReset(engine);
  if (!CKC_EngineHandleAsciiKey(engine, '5', modifiers)) {
    CKC_EngineDestroy(engine);
    return Fail("C bridge engine did not handle standalone ㄓ key");
  }
  if (!CKC_EngineHandleAsciiKey(engine, ' ', modifiers)) {
    CKC_EngineDestroy(engine);
    return Fail("C bridge engine did not handle space after standalone ㄓ");
  }

  snapshot = CKC_EngineCopySnapshot(engine);
  committedText = snapshot.committed_text ? snapshot.committed_text : "";
  composingText = snapshot.composing_text ? snapshot.composing_text : "";
  readingText = snapshot.reading_text ? snapshot.reading_text : "";
  CKC_EngineSnapshotDestroy(&snapshot);

  // mirrors the C++ 冒汗 case, so the C ABI's context_picks copy is covered
  CKC_EngineReset(engine);
  const char contextKeys[] = {'a', 'l', '4', 'c', '0', '4', ' '};
  for (char key : contextKeys) {
    if (!CKC_EngineHandleAsciiKey(engine, key, modifiers)) {
      CKC_EngineDestroy(engine);
      return Fail(std::string("C bridge did not handle context key: ") + key);
    }
  }

  snapshot = CKC_EngineCopySnapshot(engine);
  std::size_t bridgeFlagged = 0;
  std::string bridgeFlaggedText;
  if (snapshot.candidate_state.context_picks) {
    for (std::size_t index = 0;
         index < snapshot.candidate_state.candidate_count; ++index) {
      if (snapshot.candidate_state.context_picks[index]) {
        ++bridgeFlagged;
        bridgeFlaggedText = snapshot.candidate_state.candidates[index];
      }
    }
  }
  CKC_EngineSnapshotDestroy(&snapshot);
  if (bridgeFlagged != 1 || bridgeFlaggedText != "汗") {
    CKC_EngineDestroy(engine);
    return Fail("expected the C bridge to flag 汗 as the only context pick");
  }

  CKC_EngineDestroy(engine);
  if (!committedText.empty()) {
    return Fail("C bridge standalone ㄓ space unexpectedly committed: " +
                committedText);
  }
  if (composingText.empty() || composingText == "ㄓ") {
    return Fail(
        "expected C bridge standalone ㄓ space to compose a non-raw candidate");
  }

  return 0;
}


void SetFileReadOnly(const std::string& path, bool readOnly) {
#if defined(_WIN32)
  _chmod(path.c_str(), readOnly ? _S_IREAD : (_S_IREAD | _S_IWRITE));
#else
  chmod(path.c_str(), readOnly ? 0444 : 0644);
#endif
}

// Left read-only, the copy would survive to the next run: Windows refuses to
// delete a read-only file, so the fixture could not clear the directory.
struct WritableAgain {
  std::string path;
  ~WritableAgain() { SetFileReadOnly(path, false); }
};

int TableRows(const std::string& database, const char* table) {
  sqlite3* handle = nullptr;
  if (sqlite3_open_v2(database.c_str(), &handle, SQLITE_OPEN_READONLY, nullptr) !=
      SQLITE_OK) {
    sqlite3_close(handle);
    return -1;
  }
  int count = -1;
  sqlite3_stmt* statement = nullptr;
  const std::string query = std::string("SELECT COUNT(*) FROM ") + table;
  if (sqlite3_prepare_v2(handle, query.c_str(), -1, &statement, nullptr) ==
          SQLITE_OK &&
      sqlite3_step(statement) == SQLITE_ROW) {
    count = sqlite3_column_int(statement, 0);
  }
  sqlite3_finalize(statement);
  sqlite3_close(handle);
  return count;
}

int UserUnigramRows(const std::string& database, const std::string& phrase) {
  sqlite3* handle = nullptr;
  if (sqlite3_open_v2(database.c_str(), &handle, SQLITE_OPEN_READONLY, nullptr) !=
      SQLITE_OK) {
    sqlite3_close(handle);
    return -1;
  }
  int count = -1;
  sqlite3_stmt* statement = nullptr;
  if (sqlite3_prepare_v2(handle,
                         "SELECT COUNT(*) FROM user_unigrams WHERE current = ?",
                         -1, &statement, nullptr) == SQLITE_OK) {
    sqlite3_bind_text(statement, 1, phrase.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(statement) == SQLITE_ROW) {
      count = sqlite3_column_int(statement, 0);
    }
  }
  sqlite3_finalize(statement);
  sqlite3_close(handle);
  return count;
}

double UserUnigramProbability(const std::string& database, const std::string& phrase) {
  sqlite3* handle = nullptr;
  double probability = 1.0;
  if (sqlite3_open_v2(database.c_str(), &handle, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK) {
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(handle, "SELECT probability FROM user_unigrams WHERE current = ?", -1,
                           &statement, nullptr) == SQLITE_OK) {
      sqlite3_bind_text(statement, 1, phrase.c_str(), -1, SQLITE_TRANSIENT);
      if (sqlite3_step(statement) == SQLITE_ROW) probability = sqlite3_column_double(statement, 0);
    }
    sqlite3_finalize(statement);
  }
  sqlite3_close(handle);
  return probability;
}

// The lexicon.db path in a fresh directory that already holds the paired
// bigrams.ckb, for a test that copies the lexicon there to change it.
std::string CopyBigramStoreBeside(const std::string& lexicon,
                                  const std::string& directory) {
  namespace fs = std::filesystem;
  std::error_code ignored;
  fs::remove_all(directory, ignored);
  fs::create_directories(directory);
  fs::copy_file(fs::path(lexicon).parent_path() / "bigrams.ckb",
                fs::path(directory) / "bigrams.ckb");
  return directory + "/lexicon.db";
}

double LexiconUserPhrasePrior(const std::string& lexicon) {
  sqlite3* handle = nullptr;
  double prior = Senshu::kFallbackUserPhrasePrior;
  if (sqlite3_open_v2(lexicon.c_str(), &handle, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK)
    prior = Senshu::UserPhrasePriorProbability(handle, "unigrams");
  sqlite3_close(handle);
  return prior;
}

bool TypeKeys(ChiaKey::Engine* engine, const char* keys) {
  for (const char* key = keys; *key; ++key) {
    if (!engine->handleAsciiKey(*key)) return false;
  }
  return true;
}

int RunRuntimeSmoke(const std::string& repoRoot, const std::string& writableDir,
                    const std::string& lexiconDatabasePath) {
  ChiaKey::RuntimePaths paths;
  paths.loadedPath = repoRoot + "/ChiaKey-Source";
  paths.resourcePath = repoRoot + "/ChiaKey-Source";
  paths.writablePath = writableDir;
  paths.lexiconDatabasePath = lexiconDatabasePath;

  std::string errorMessage;
  {
    // a path under a regular file can never become a directory
    const std::string blocker = writableDir + "/blocker";
    std::ofstream(blocker.c_str()).put('x');
    if (!std::ifstream(blocker.c_str()).good()) {
      // otherwise the path below is merely missing, and would be created
      return Fail("could not create the blocker file under " + writableDir);
    }
    ChiaKey::RuntimePaths badPaths = paths;
    badPaths.writablePath = blocker + "/writable";
    std::string badError;
    if (ChiaKey::Runtime::Create(badPaths, ChiaKey::EngineConfig(), &badError)) {
      return Fail("runtime was created with an unusable writablePath");
    }
    if (badError.find("writablePath") == std::string::npos) {
      return Fail("expected the unusable writablePath to be named, got: " +
                  badError);
    }
  }

  // Skipped on Windows: directory write access there is an ACL, which chmod
  // does not touch, and an elevated runner would defeat it anyway. The probe
  // this exercises is still compiled and run on Windows by every other case.
#if !defined(_WIN32)
  {
    // a directory the user cannot write to must be refused up front, not
    // discovered later when a preference write silently does nothing.
    // Preferences/ is created first: a merely missing subdirectory already
    // fails the existing check, so only a fully populated read-only tree
    // exercises the write probe.
    const std::string readOnlyDir = writableDir + "/read-only";
    const std::string readOnlyPreferences = readOnlyDir + "/Preferences";
    if (mkdir(readOnlyDir.c_str(), 0700) != 0 &&
        chmod(readOnlyDir.c_str(), 0700) != 0) {
      return Fail("could not create " + readOnlyDir);
    }
    if (mkdir(readOnlyPreferences.c_str(), 0700) != 0 &&
        chmod(readOnlyPreferences.c_str(), 0700) != 0) {
      return Fail("could not create " + readOnlyPreferences);
    }
    if (chmod(readOnlyPreferences.c_str(), 0500) != 0 ||
        chmod(readOnlyDir.c_str(), 0500) != 0) {
      return Fail("could not drop write permission on " + readOnlyDir);
    }

    ChiaKey::RuntimePaths badPaths = paths;
    badPaths.writablePath = readOnlyDir;
    std::string badError;
    const bool created =
        ChiaKey::Runtime::Create(badPaths, ChiaKey::EngineConfig(), &badError) !=
        nullptr;
    chmod(readOnlyDir.c_str(), 0700);
    chmod(readOnlyPreferences.c_str(), 0700);
    if (created) return Fail("runtime was created with a read-only writablePath");
    if (badError.find("writable") == std::string::npos) {
      return Fail("expected the read-only path to be reported as unwritable, got: " +
                  badError);
    }
  }
#endif

  {
    // sqlite3_open() would create this one, and Smart Mandarin would then fill
    // it with empty placeholder tables
    const std::string missingDatabase = writableDir + "/missing-lexicon.db";
    std::remove(missingDatabase.c_str());
    ChiaKey::RuntimePaths badPaths = paths;
    badPaths.lexiconDatabasePath = missingDatabase;
    std::string badError;
    if (ChiaKey::Runtime::Create(badPaths, ChiaKey::EngineConfig(), &badError)) {
      return Fail("runtime was created with a lexicon database that does not exist");
    }
    if (badError.find("does not exist") == std::string::npos) {
      return Fail("expected the missing lexicon to be named, got: " + badError);
    }
    if (std::ifstream(missingDatabase.c_str()).good()) {
      return Fail("a missing lexicon database was created on disk");
    }
  }

  {
    // an empty file is a valid, table-less SQLite database
    const std::string emptyDatabase = writableDir + "/empty-lexicon.db";
    std::ofstream(emptyDatabase.c_str(), std::ios::trunc).close();
    if (!std::ifstream(emptyDatabase.c_str()).good()) {
      return Fail("could not create " + emptyDatabase);
    }
    ChiaKey::RuntimePaths badPaths = paths;
    badPaths.lexiconDatabasePath = emptyDatabase;
    std::string badError;
    if (ChiaKey::Runtime::Create(badPaths, ChiaKey::EngineConfig(), &badError)) {
      return Fail("runtime was created with an empty lexicon database");
    }
    // Only that it was named: whether SQLite opens a zero-length file
    // read-only or refuses it outright differs between versions, and the two
    // paths word the rejection differently.
    if (badError.find(emptyDatabase) == std::string::npos) {
      return Fail("expected the empty lexicon to be named, got: " + badError);
    }
    // a rejected lexicon has to be left exactly as it was found
    std::ifstream probe(emptyDatabase.c_str(), std::ios::binary | std::ios::ate);
    if (!probe.good() || probe.tellg() != std::streampos(0)) {
      return Fail("a rejected lexicon database was written to");
    }
  }

  {
    // A real database missing one required table, which pins the message the
    // empty-file case above cannot: that one is rejected before any query.
    const std::string partialDatabase = writableDir + "/partial-lexicon.db";
    std::remove(partialDatabase.c_str());
    sqlite3* handle = nullptr;
    if (sqlite3_open(partialDatabase.c_str(), &handle) != SQLITE_OK) {
      sqlite3_close(handle);
      return Fail("could not create " + partialDatabase);
    }
    const int created = sqlite3_exec(
        handle, "CREATE TABLE cooked_information (key, value)", nullptr,
        nullptr, nullptr);
    sqlite3_close(handle);
    if (created != SQLITE_OK) {
      return Fail("could not populate " + partialDatabase);
    }

    ChiaKey::RuntimePaths badPaths = paths;
    badPaths.lexiconDatabasePath = partialDatabase;
    std::string badError;
    if (ChiaKey::Runtime::Create(badPaths, ChiaKey::EngineConfig(), &badError)) {
      return Fail("runtime was created with an incomplete lexicon database");
    }
    if (badError.find("prepopulated_service_data") == std::string::npos) {
      return Fail("expected the missing lexicon table to be named, got: " +
                  badError);
    }
  }

  {
    // The installed package is the first choice; when it is not used and no
    // bundled lexicon is left, the message has to say why the package was not.
    const std::string brokenRoot = writableDir + "/broken-package-root";
    std::filesystem::create_directories(std::filesystem::u8path(brokenRoot + "/f2"));
    std::ofstream(brokenRoot + "/f2/current.json", std::ios::trunc) << "not json";
    ChiaKey::RuntimePaths badPaths = paths;
    badPaths.lexiconDatabasePath.clear();
    badPaths.lexiconPackageRoot = brokenRoot;
    std::string badError;
    if (ChiaKey::Runtime::Create(badPaths, ChiaKey::EngineConfig(), &badError)) {
      return Fail("runtime was created with no usable lexicon");
    }
    if (badError.find("f2/current.json cannot be read") == std::string::npos) {
      return Fail("expected why the package was not used, got: " + badError);
    }
    badPaths.lexiconDatabasePath = writableDir + "/missing-lexicon.db";
    if (ChiaKey::Runtime::Create(badPaths, ChiaKey::EngineConfig(), &badError)) {
      return Fail("runtime was created with a missing bundled lexicon");
    }
    if (badError.find("package not used: f2/current.json cannot be read") ==
        std::string::npos) {
      return Fail("expected why the package was not used, got: " + badError);
    }
  }

  std::shared_ptr<ChiaKey::Runtime> runtime =
      ChiaKey::Runtime::Create(paths, ChiaKey::EngineConfig(), &errorMessage);
  if (!runtime) return Fail("failed to create runtime: " + errorMessage);

  if (runtime->primaryInputMethod() != ChiaKey::Runtime::SmartMandarinIdentifier()) {
    return Fail("expected Smart Mandarin as the primary input method, got: " +
                runtime->primaryInputMethod());
  }

  bool sawSmart = false;
  bool sawTraditional = false;
  for (const auto& entry : runtime->inputMethods()) {
    if (entry.first == ChiaKey::Runtime::SmartMandarinIdentifier()) sawSmart = true;
    if (entry.first == ChiaKey::Runtime::TraditionalMandarinIdentifier()) {
      sawTraditional = true;
    }
    if (entry.second.empty()) return Fail("input method without a name: " + entry.first);
  }
  if (!sawSmart || !sawTraditional) {
    return Fail("runtime did not list both Mandarin input methods");
  }

  {
    std::vector<ChiaKey::SymbolCategory> symbols = runtime->symbolCategories();
    if (symbols.empty() || !symbols.front().buttons || symbols.front().items.empty() ||
        symbols.front().name.empty()) {
      return Fail("the lexicon's symbol table is missing or does not start with a button grid");
    }
    const bool hasMessages =
        std::any_of(symbols.begin(), symbols.end(),
                    [](const ChiaKey::SymbolCategory& category) { return !category.buttons; });
    if (!hasMessages) return Fail("the symbol table has no canned message list");

    const std::string userText = runtime->userCannedMessagesPath();
    if (!std::ifstream(userText.c_str()).good()) {
      return Fail("userCannedMessagesPath did not create " + userText);
    }
    // the file starts with an example line, which counts as a message
    std::ofstream(userText.c_str(), std::ios::app) << "chiakey symbol smoke\r\n";
    symbols = runtime->symbolCategories();
    std::remove(userText.c_str());
    const std::vector<ChiaKey::SymbolItem>& own = symbols.back().items;
    if (symbols.back().buttons || own.size() != 2 || own.back().text != "chiakey symbol smoke") {
      return Fail("UserCannedMessages.txt did not become the last symbol category");
    }
  }

  {
    std::unique_ptr<ChiaKey::UserPhraseStore> store =
        ChiaKey::UserPhraseStore::Open(writableDir, lexiconDatabasePath, "", &errorMessage);
    if (!store) return Fail("failed to open the user phrase store: " + errorMessage);
    store->beginEditingSession();
    const std::string lockPath = writableDir + "/SmartMandarinUserData.editing";
    if (!std::ifstream(lockPath.c_str()).good()) {
      return Fail("an editing session did not create the lock file");
    }

    // an empty reading derives each character's most likely one; removed right
    // away so the later 你好 compositions stay unaffected by the user phrase
    ChiaKey::UserPhrase derived;
    if (!store->add("你好", "", &derived) || derived.reading != "ㄋㄧˇ,ㄏㄠˇ") {
      return Fail("expected 你好 to read ㄋㄧˇ,ㄏㄠˇ, got " + derived.reading);
    }
    store->remove({derived.rowid});
    ChiaKey::UserPhrase edited;
    if (!store->add("行", "ㄒㄧㄥˊ", &edited) ||
        !store->setPhraseAndReading(edited.rowid, "重行", "ㄔㄨㄥˊ,ㄏㄤˊ")) {
      return Fail("could not edit a phrase together with its selected readings");
    }
    if (store->setPhraseAndReading(edited.rowid, "三字詞", "ㄙㄢ") ||
        store->setPhraseAndReading(-1, "重行", "ㄓㄨㄥˋ,ㄒㄧㄥˊ") ||
        store->setPhrase(-1, "你好")) {
      return Fail("phrase editing accepted a missing row or a reading mismatch");
    }
    const auto editedRows = store->phrases("重行", ChiaKey::UserPhraseOrder::Insertion, true, 0, 1);
    if (editedRows.size() != 1 || editedRows.front().reading != "ㄔㄨㄥˊ,ㄏㄤˊ" ||
        store->contains("三字詞")) {
      return Fail("failed phrase editing changed the phrase or its selected reading");
    }
    store->remove({edited.rowid});
    ChiaKey::UserPhrase added;
    if (!store->add("測詞", "ㄘㄜˋ,ㄘˊ", &added) || added.rowid <= 0 ||
        added.reading != "ㄘㄜˋ,ㄘˊ") {
      return Fail("could not add a phrase with its own reading");
    }
    // the editor writes what the engine writes: on a V2 lexicon, the stored
    // marker the engine reads at its own prior
    if (UserUnigramProbability(writableDir + "/SmartMandarinUserData.db", "測詞") !=
        LexiconUserPhrasePrior(lexiconDatabasePath)) {
      return Fail("an added phrase did not get the engine's prior");
    }
    if (store->add("三字詞", "ㄙㄢ", nullptr)) {
      return Fail("a reading shorter than the phrase was accepted");
    }
    if (store->setReading(added.rowid, "ㄘㄜˋ") ||
        store->setReading(added.rowid, "ㄘㄜˋ,ㄘˊ,ㄙㄢ") ||
        store->setReading(-1, "ㄘㄜˋ,ㄘˊ")) {
      return Fail("setReading accepted a missing row or a syllable count mismatch");
    }
    if (store->phrases("測詞", ChiaKey::UserPhraseOrder::Insertion, true, 0, 1)
            .front().reading != "ㄘㄜˋ,ㄘˊ" ||
        !store->setReading(added.rowid, "ㄘㄜˋ,ㄘˊ")) {
      return Fail("setReading did not preserve or accept a matching reading");
    }
    // ㄘ and ㄉㄨ encode as A0 and a0, which SQLite LIKE treats as equal.
    ChiaKey::UserPhrase upper, lower;
    if (!store->add("甲", "ㄘ", &upper) || !store->add("乙", "ㄉㄨ", &lower) ||
        store->count("ㄘ") != 1 || store->count("ㄉㄨ") != 1 ||
        store->phrases("ㄘ", ChiaKey::UserPhraseOrder::Insertion, true, 0, 10).size() != 1) {
      return Fail("reading prefix search confused ASCII cases in syllable codes");
    }
    store->remove({upper.rowid, lower.rowid});
    if (store->count("測") != 1 || store->count("ㄘㄜˋ") != 1 ||
        store->phrases("", ChiaKey::UserPhraseOrder::Insertion, false, 0, 1).front().phrase !=
            "測詞") {
      return Fail("the added phrase is not found by text or by reading");
    }

    // while the session holds the lock the engine writes nothing, but it reads
    store->endEditingSession();
    if (std::ifstream(lockPath.c_str()).good()) {
      return Fail("ending the only editing session left the lock file behind");
    }
    runtime->reloadUserPhrases();
    {
      std::unique_ptr<ChiaKey::Engine> engine = runtime->createEngine();
      TypeKeys(engine.get(), "hk4h6");
      const ChiaKey::EngineState state = engine->snapshot();
      if (state.composingText != "測詞") {
        return Fail("the engine did not offer a phrase added by the editor, got " +
                    state.composingText);
      }
    }

    const std::string exported = writableDir + "/phrases-export.txt";
    if (!store->exportTo(exported)) return Fail("exporting the user phrases failed");
    if (!store->remove({added.rowid}) || store->contains("測詞")) {
      return Fail("removing the phrase by rowid failed");
    }
    bool learningRestored = false;
    if (!store->importFrom(exported, &learningRestored) || !store->contains("測詞") ||
        !learningRestored) {
      return Fail("importing the export did not bring the phrase and learning back");
    }
    if (!store->importFrom(exported) || store->count("測詞") != 1) {
      return Fail("importing the same file twice duplicated the phrase");
    }
    store->remove({store->phrases("測詞", ChiaKey::UserPhraseOrder::Insertion, true, 0, 1)
                       .front()
                       .rowid});
    std::remove(exported.c_str());
    runtime->reloadUserPhrases();
  }

#if defined(_WIN32)
  {
    // Windows is where the core brings its own Big5 check; elsewhere BIG-5 is ignored
    const auto outsideBig5 = [](const std::vector<std::string>& candidates) {
      std::size_t count = 0;
      for (const std::string& candidate : candidates) {
        wchar_t wide[16] = {};
        const int length =
            MultiByteToWideChar(CP_UTF8, 0, candidate.c_str(), -1, wide, 16) - 1;
        char narrow[32];
        BOOL usedDefault = FALSE;
        if (length > 0 && (WideCharToMultiByte(950, WC_NO_BEST_FIT_CHARS, wide, length,
                                               narrow, sizeof(narrow), nullptr,
                                               &usedDefault) <= 0 ||
                           usedDefault)) {
          ++count;
        }
      }
      return count;
    };
    const auto candidatesOfYi = [&]() {
      std::unique_ptr<ChiaKey::Engine> engine = runtime->createEngine();
      TypeKeys(engine.get(), "u ");
      engine->handleAsciiKey(' ');
      return engine->snapshot().candidateState.candidates;
    };

    const std::vector<std::string> all = candidatesOfYi();
    if (all.empty() || !outsideBig5(all)) {
      return Fail("expected ㄧ to offer candidates outside Big5 before filtering");
    }
    const std::string plistPath = writableDir + "/Preferences/SmartMandarin.plist";
    std::ifstream original(plistPath.c_str());
    std::stringstream content;
    content << original.rdbuf();
    original.close();
    // the module has already saved the key as "", and a second copy would lose to it
    std::string filtered = content.str();
    const std::size_t key = filtered.find("<key>UseCharactersSupportedByEncoding</key>");
    const std::size_t value = filtered.find("<string>", key);
    const std::size_t end = filtered.find("</string>", value);
    if (key == std::string::npos || value == std::string::npos || end == std::string::npos) {
      return Fail("Smart Mandarin did not save UseCharactersSupportedByEncoding");
    }
    filtered.replace(value + 8, end - value - 8, "BIG-5");
    std::ofstream(plistPath.c_str(), std::ios::trunc) << filtered;
    runtime->setConfig(runtime->config());
    const std::vector<std::string> big5 = candidatesOfYi();
    std::ofstream(plistPath.c_str(), std::ios::trunc) << content.str();
    runtime->setConfig(runtime->config());
    if (big5.empty() || outsideBig5(big5) || big5.size() >= all.size()) {
      return Fail("UseCharactersSupportedByEncoding BIG-5 did not filter the candidates");
    }
  }
#endif

  {
    // a wrong OVIMGENERIC_IDENTIFIER_PREFIX compiles cleanly and finds neither table
    bool sawCangjie = false;
    bool sawSimplex = false;
    for (const auto& entry : runtime->inputMethods()) {
      if (entry.first == "Generic-cj-cin") sawCangjie = true;
      if (entry.first == "Generic-simplex-cin") sawSimplex = true;
    }
    if (!sawCangjie || !sawSimplex) {
      return Fail("runtime did not list Cangjie and Simplex");
    }
    if (!runtime->setPrimaryInputMethod("Generic-cj-cin")) {
      return Fail("could not select Cangjie as the primary input method");
    }
    std::unique_ptr<ChiaKey::Engine> cangjie = runtime->createEngine(&errorMessage);
    if (!cangjie) return Fail("failed to create a Cangjie engine: " + errorMessage);
    if (!TypeKeys(cangjie.get(), "hapi ")) return Fail("Cangjie rejected hapi");
    ChiaKey::EngineState state = cangjie->snapshot();
    // committed at once or offered first, depending on how many characters share the code
    if (state.committedText != "的") {
      if (!state.candidateState.visible || state.candidateState.candidates.empty() ||
          state.candidateState.candidates[0] != "的") {
        return Fail("expected Cangjie hapi to give 的, got: " + state.committedText +
                    state.composingText);
      }
      cangjie->selectCandidate(0);
      state = cangjie->snapshot();
      if (state.committedText != "的" && state.composingText != "的") {
        return Fail("selecting Cangjie's first candidate did not give 的");
      }
    }
    cangjie.reset();
    if (!runtime->setPrimaryInputMethod(ChiaKey::Runtime::SmartMandarinIdentifier())) {
      return Fail("could not switch back to Smart Mandarin after Cangjie");
    }
  }

  {
    // A learned phrase has to reach disk. The lexicon connection once opened
    // read-only, and the learning database attached to it inherited that, so
    // every write failed while the IME still reported the phrase as added.
    // Its own runtime and directory: a learned phrase outranks the lexicon, so
    // sharing either would change what every later 你好 case composes.
    ChiaKey::RuntimePaths learningPaths = paths;
    learningPaths.writablePath = writableDir + "/learning";
    std::shared_ptr<ChiaKey::Runtime> learningRuntime = ChiaKey::Runtime::Create(
        learningPaths, ChiaKey::EngineConfig(), &errorMessage);
    if (!learningRuntime) {
      return Fail("failed to create the learning runtime: " + errorMessage);
    }
    std::unique_ptr<ChiaKey::Engine> learner =
        learningRuntime->createEngine(&errorMessage);
    if (!learner) return Fail("failed to create a learning engine: " + errorMessage);
    const std::string userDatabase =
        learningPaths.writablePath + "/SmartMandarinUserData.db";

    std::size_t landed = 0;
    for (std::size_t pick = 1; pick < 12; ++pick) {
      learner->reset();
      if (!TypeKeys(learner.get(), "su3cl3 ")) return Fail("learner rejected 你好");
      ChiaKey::EngineState state = learner->snapshot();
      if (!state.candidateState.visible ||
          pick >= state.candidateState.candidates.size()) {
        break;
      }
      // a single character, so ctrl+2 covers exactly the two composed ones
      if (state.candidateState.candidates[pick].size() != 3) continue;
      if (!learner->selectCandidate(pick)) continue;
      const std::string phrase = learner->snapshot().composingText;

      ChiaKey::KeyEvent quickAdd;
      quickAdd.keyCode = '2';
      quickAdd.receivedString = "2";
      quickAdd.modifiers.ctrl = true;
      learner->handleKey(quickAdd);

      const bool reportedAdded =
          learner->snapshot().tooltip.find("加入新詞") != std::string::npos;
      const int onDisk = UserUnigramRows(userDatabase, phrase);
      if (reportedAdded && onDisk < 1) {
        return Fail("reported " + phrase + " as added, but it is not on disk");
      }
      if (onDisk > 0) ++landed;
    }
    if (!landed) return Fail("no learned phrase reached the user database");
  }

  // two contexts on one runtime stay independent
  std::unique_ptr<ChiaKey::Engine> first = runtime->createEngine(&errorMessage);
  std::unique_ptr<ChiaKey::Engine> second = runtime->createEngine(&errorMessage);
  if (!first || !second) return Fail("failed to create engines: " + errorMessage);

  if (!TypeKeys(first.get(), "su3cl3")) return Fail("first engine rejected 你好");
  if (!TypeKeys(second.get(), "1")) return Fail("second engine rejected ㄅ");

  if (first->snapshot().composingText != "你好") {
    return Fail("first engine lost its composition to the second engine");
  }
  if (second->snapshot().readingText.empty() ||
      !second->snapshot().composingText.empty()) {
    return Fail("second engine did not keep its own reading state");
  }

  first->reset();
  if (!TypeKeys(first.get(), "al4c04 ")) return Fail("first engine rejected 冒汗 + space");
  ChiaKey::EngineState state = first->snapshot();
  if (!state.candidateState.visible || state.candidateState.candidates.size() < 2) {
    return Fail("expected at least two candidates for 汗");
  }
  // the list leads with whole-phrase candidates such as 冒汗, so pick a
  // single character that actually changes the composition
  std::size_t pick = state.candidateState.candidates.size();
  for (std::size_t index = 0; index < state.candidateState.candidates.size(); ++index) {
    const std::string& candidate = state.candidateState.candidates[index];
    if (candidate.size() == 3 && candidate != "汗") {
      pick = index;
      break;
    }
  }
  if (pick == state.candidateState.candidates.size()) {
    return Fail("no single-character alternative to 汗 in the candidate list");
  }
  // the walker may re-pick the preceding character around the fixed node
  // (冒汗 -> 茂和), so only the selected position is asserted
  const std::string chosen = state.candidateState.candidates[pick];
  if (!first->selectCandidate(pick)) return Fail("selectCandidate refused a valid index");
  state = first->snapshot();
  if (state.candidateState.visible) return Fail("candidate list stayed open after selection");
  if (state.composingText.size() != 6 ||
      state.composingText.compare(3, 3, chosen) != 0) {
    return Fail("expected selectCandidate to end the composition with " + chosen +
                ", got: " + state.composingText);
  }
  if (first->selectCandidate(0)) return Fail("selectCandidate accepted an index with no list open");
  if (!first->snapshot().beeped) return Fail("invalid selectCandidate did not beep");

  // config round-trips through the preference plist and reloads live
  ChiaKey::EngineConfig config = runtime->config();
  config.keyboardLayout = "ETen";
  runtime->setConfig(config);
  if (runtime->config().keyboardLayout != "ETen") return Fail("setConfig did not store the layout");
  first->reset();
  if (!TypeKeys(first.get(), "su3cl3")) return Fail("engine rejected keys under ETen layout");
  if (first->snapshot().composingText == "你好") {
    return Fail("ETen layout was not applied to the live module");
  }
  config.keyboardLayout = "Standard";
  runtime->setConfig(config);
  first->reset();
  if (!TypeKeys(first.get(), "su3cl3") || first->snapshot().composingText != "你好") {
    return Fail("Standard layout was not restored on the live module");
  }

  // the toggle bumps the loader generation, which drops every composition
  runtime->setAssociatedPhrasesEnabled(true);
  if (!runtime->associatedPhrasesEnabled()) return Fail("associated phrases did not enable");
  if (!TypeKeys(first.get(), "su3cl3")) return Fail("engine rejected keys with associated phrases on");
  if (first->snapshot().composingText != "你好") {
    return Fail("expected a fresh 你好 composition after the filter toggle");
  }
  ChiaKey::KeyEvent returnKey;
  returnKey.keyCode = 13;
  if (!first->handleKey(returnKey)) return Fail("return was not handled with associated phrases on");
  if (first->snapshot().committedText != "你好") {
    return Fail("expected 你好 committed with associated phrases on, got: " +
                first->snapshot().committedText);
  }
  first->acknowledgeCommit();
  runtime->setAssociatedPhrasesEnabled(false);
  if (runtime->associatedPhrasesEnabled()) return Fail("associated phrases did not disable");

  {
    // A preference app rewriting the module plist between activate and
    // deactivate must win: deactivate saves the module config, and it used to
    // write the values the module still had in memory over the fresh file.
    const std::string modulePlist = writableDir + "/Preferences/" +
                                    ChiaKey::Runtime::SmartMandarinIdentifier() +
                                    ".plist";
    std::unique_ptr<ChiaKey::Engine> third = runtime->createEngine(&errorMessage);
    if (!third) return Fail("failed to create the third engine: " + errorMessage);

    std::ifstream in(modulePlist.c_str());
    std::stringstream buffer;
    buffer << in.rdbuf();
    in.close();
    std::string plist = buffer.str();
    const std::string key = "<key>CandidateCursorAtEndOfTargetBlock</key>";
    const std::size_t keyAt = plist.find(key);
    const std::size_t valueAt =
        keyAt == std::string::npos ? keyAt : plist.find("<string>false</string>", keyAt);
    if (valueAt == std::string::npos) {
      return Fail("expected CandidateCursorAtEndOfTargetBlock=false in " + modulePlist);
    }
    plist.replace(valueAt, std::string("<string>false</string>").size(),
                  "<string>true</string>");
    std::ofstream(modulePlist.c_str(), std::ios::trunc) << plist;

    third.reset();  // deactivate -> saveSandwichConfig

    std::ifstream after(modulePlist.c_str());
    std::stringstream afterBuffer;
    afterBuffer << after.rdbuf();
    const std::string saved = afterBuffer.str();
    const std::size_t savedKeyAt = saved.find(key);
    if (savedKeyAt == std::string::npos ||
        saved.find("<string>true</string>", savedKeyAt) == std::string::npos ||
        saved.find("<string>true</string>", savedKeyAt) >
            saved.find("<key>", savedKeyAt + key.size())) {
      return Fail("deactivate overwrote a preference edited on disk");
    }
    // the runtime now believes the cursor setting changed; put it back for the
    // rest of the run
    runtime->setConfig(runtime->config());
  }

  // engines keep the runtime alive after the host drops its own reference
  runtime.reset();
  second->reset();
  if (!TypeKeys(second.get(), "su3cl3") || second->snapshot().composingText != "你好") {
    return Fail("engine stopped working after the host released the runtime");
  }
  if (second->runtime()->primaryInputMethod() !=
      ChiaKey::Runtime::SmartMandarinIdentifier()) {
    return Fail("engine->runtime() lost the primary input method");
  }

  // the engines are the last owners; drop them before reusing writablePath
  first.reset();
  second.reset();

  // the primary input method is stored under writablePath and outlives the
  // Runtime; the config is the host's to keep and does not
  {
    std::shared_ptr<ChiaKey::Runtime> rebuilt =
        ChiaKey::Runtime::Create(paths, ChiaKey::EngineConfig(), &errorMessage);
    if (!rebuilt) return Fail("failed to rebuild the runtime: " + errorMessage);

    ChiaKey::EngineConfig changed = rebuilt->config();
    changed.keyboardLayout = "ETen";
    rebuilt->setConfig(changed);

    if (!rebuilt->setPrimaryInputMethod(
            ChiaKey::Runtime::TraditionalMandarinIdentifier())) {
      return Fail("could not select Traditional Mandarin as the primary input method");
    }
  }

  {
    std::shared_ptr<ChiaKey::Runtime> reopened =
        ChiaKey::Runtime::Create(paths, ChiaKey::EngineConfig(), &errorMessage);
    if (!reopened) {
      return Fail("Create failed with Traditional Mandarin as the stored "
                  "primary input method: " + errorMessage);
    }
    if (reopened->primaryInputMethod() !=
        ChiaKey::Runtime::TraditionalMandarinIdentifier()) {
      return Fail("the primary input method did not survive a Runtime rebuild, got: " +
                  reopened->primaryInputMethod());
    }
    if (reopened->config().keyboardLayout != ChiaKey::EngineConfig().keyboardLayout) {
      return Fail("Create did not reapply the config the host passed in, got: " +
                  reopened->config().keyboardLayout);
    }
    // later smoke runs share this writable path and expect the default
    if (!reopened->setPrimaryInputMethod(
            ChiaKey::Runtime::SmartMandarinIdentifier())) {
      return Fail("could not restore Smart Mandarin as the primary input method");
    }
  }

  return 0;
}

// Learning must survive the context ending straight away. That is every app
// closing under Windows, where saves used to be throttled to one per 3.5s and
// so dropped whatever came since. The lexicon copy is read-only on disk, as
// under Program Files: the bundled SQLite refuses BEGIN IMMEDIATE on a
// connection whose main database is read-only, even for an attached one.
int RunTeardownLearningSmoke(const std::string& repoRoot,
                             const std::string& writableDir,
                             const std::string& lexiconDatabasePath) {
  const std::string lexiconCopy =
      CopyBigramStoreBeside(lexiconDatabasePath, writableDir + "/readonly-package");
  const std::string learningDir = writableDir + "/teardown";
  std::string errorMessage;

  ChiaKey::RuntimePaths paths;
  paths.loadedPath = repoRoot + "/ChiaKey-Source";
  paths.resourcePath = repoRoot + "/ChiaKey-Source";
  {
    std::ifstream in(lexiconDatabasePath.c_str(), std::ios::binary);
    std::ofstream out(lexiconCopy.c_str(), std::ios::binary | std::ios::trunc);
    out << in.rdbuf();
    if (!in.good() && !in.eof()) return Fail("could not read " + lexiconDatabasePath);
    if (!out.good()) return Fail("could not copy the lexicon to " + lexiconCopy);
  }
  SetFileReadOnly(lexiconCopy, true);
  WritableAgain restore{lexiconCopy};

  paths.writablePath = learningDir;
  paths.lexiconDatabasePath = lexiconCopy;
  std::shared_ptr<ChiaKey::Runtime> runtime =
      ChiaKey::Runtime::Create(paths, ChiaKey::EngineConfig(), &errorMessage);
  if (!runtime) {
    return Fail("runtime refused a read-only lexicon: " + errorMessage);
  }

  {
    std::unique_ptr<ChiaKey::Engine> engine = runtime->createEngine(&errorMessage);
    if (!engine) return Fail("failed to create engine: " + errorMessage);
    // Committing the default conversion teaches nothing; choosing does.
    if (!TypeKeys(engine.get(), "su3cl3 ")) return Fail("engine rejected 你好");
    ChiaKey::EngineState state = engine->snapshot();
    std::size_t pick = 0;
    for (std::size_t index = 1; index < state.candidateState.candidates.size();
         ++index) {
      if (state.candidateState.candidates[index].size() == 3) {
        pick = index;
        break;
      }
    }
    if (!pick) return Fail("no single-character candidate to learn from");
    if (!engine->selectCandidate(pick)) return Fail("selectCandidate refused");
    ChiaKey::KeyEvent returnKey;
    returnKey.keyCode = 13;
    if (!engine->handleKey(returnKey)) return Fail("return was not handled");
  }

  // The runtime is still alive, so only the context's own save could have
  // written this, not the module teardown.
  const int learned =
      TableRows(learningDir + "/SmartMandarinUserData.db", "user_bigram_cache");
  if (learned < 1) {
    std::ostringstream stream;
    stream << "learning from a context that ended at once was not saved ("
           << learned << " bigram rows)";
    return Fail(stream.str());
  }
  return 0;
}

std::vector<std::string> CodePoints(const std::string& text) {
  std::vector<std::string> points;
  for (char byte : text) {
    if ((byte & 0xC0) != 0x80) points.push_back(std::string());
    if (!points.empty()) points.back() += byte;
  }
  return points;
}

// Every app has a Runtime of its own over the same Loader.plist. One that
// changes its part must not write back what it remembers of the rest.
int RunSharedLoaderConfigSmoke(const std::string& repoRoot,
                               const std::string& writableDir,
                               const std::string& lexiconDatabasePath) {
  const std::string smart = ChiaKey::Runtime::SmartMandarinIdentifier();
  const std::string traditional = ChiaKey::Runtime::TraditionalMandarinIdentifier();
  ChiaKey::RuntimePaths paths;
  paths.loadedPath = paths.resourcePath = repoRoot + "/ChiaKey-Source";
  paths.writablePath = writableDir + "/shared-loader";
  paths.lexiconDatabasePath = lexiconDatabasePath;
  std::string error;
  const auto open = [&]() {
    return ChiaKey::Runtime::Create(paths, ChiaKey::EngineConfig(), &error);
  };
  // a change is noticed by the file's time, which may tick only every 16 ms
  const auto tick = []() {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  };
  const auto setUp = open();
  if (!setUp) return Fail("shared loader runtime: " + error);
  setUp->setPrimaryInputMethod(smart);
  setUp->setAssociatedPhrasesEnabled(false);
  setUp->setReverseLookupMethod("");
  tick();

  const auto here = open();
  const auto there = open();
  if (!here || !there) return Fail("shared loader runtimes: " + error);
  // only Windows builds have any
  const auto lookups = there->reverseLookupMethods();
#if defined(_WIN32)
  if (lookups.empty()) return Fail("no reverse lookup method to test with");
#endif
  const std::string lookup = lookups.empty() ? "" : lookups.front().first;
  // a new Engine is what makes a Runtime read the file again
  const auto focus = [&]() { return here->createEngine() != nullptr; };

  here->setPrimaryInputMethod(traditional);
  tick();
  there->setAssociatedPhrasesEnabled(true);
  if (!focus() || here->primaryInputMethod() != traditional)
    return Fail("associated phrases turned on elsewhere undid the input method");
  tick();
  here->setPrimaryInputMethod(smart);
  tick();
  if (!there->setReverseLookupMethod(lookup))
    return Fail("the reverse lookup method was refused");
  if (!focus() || here->primaryInputMethod() != smart)
    return Fail("reverse lookup set elsewhere undid the input method");
  tick();
  there->setAssociatedPhrasesEnabled(false);
  tick();
  here->setPrimaryInputMethod(traditional);
  const auto later = open();
  if (!later) return Fail("shared loader reopened: " + error);
  if (later->primaryInputMethod() != traditional ||
      later->associatedPhrasesEnabled() ||
      later->reverseLookupMethod() != lookup)
    return Fail("switching the input method undid what was set elsewhere");
  return 0;
}

int RunComposingEditSmoke(const std::string& repoRoot,
                          const std::string& writableDir,
                          const std::string& lexiconDatabasePath) {
  ChiaKey::RuntimePaths paths;
  paths.loadedPath = repoRoot + "/ChiaKey-Source";
  paths.resourcePath = repoRoot + "/ChiaKey-Source";
  paths.writablePath = writableDir + "/composing-edit";
  paths.lexiconDatabasePath = lexiconDatabasePath;
  std::string errorMessage;
  std::unique_ptr<ChiaKey::Engine> engine =
      ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &errorMessage);
  if (!engine) return Fail("failed to create engine: " + errorMessage);

  ChiaKey::KeyEvent left, backspace;
  left.keyCode = 28;
  backspace.keyCode = 8;
  if (!TypeKeys(engine.get(), "ai4au/6fu6aul4"))
    return Fail("engine rejected a four-syllable word");
  engine->handleKey(left);
  engine->handleKey(backspace);
  if (CodePoints(engine->snapshot().composingText).size() != 3)
    return Fail("deleting inside a four-character word left: " +
                engine->snapshot().composingText);
  engine->reset();

  // Marking, then typing until the full buffer commits its head: the mark must
  // not outlive the text it pointed at.
  ChiaKey::KeyEvent mark = left;
  mark.modifiers.shift = true;
  for (int i = 0; i < 20; ++i)
    if (!TypeKeys(engine.get(), i % 2 ? "y94" : "ji3"))
      return Fail("engine rejected a syllable");
  engine->handleKey(mark);
  if (!TypeKeys(engine.get(), "xu3")) return Fail("engine rejected a syllable");
  engine->handleKey(mark);
  const ChiaKey::EngineState state = engine->snapshot();
  const std::vector<std::string> composed = CodePoints(state.composingText);
  const std::string& tip = state.tooltip;
  const std::string::size_type colon = tip.find("\xef\xbc\x9a");
  if (colon == std::string::npos || state.cursorPosition >= composed.size() ||
      tip.compare(colon + 3, tip.find("\xef\xbc\x8c") - colon - 3,
                  composed[state.cursorPosition]) != 0)
    return Fail("the mark does not match the text on screen: " + tip);
  return 0;
}

// Backspace on an open candidate list deletes the character the list is for.
int RunCandidateBackspaceSmoke(const std::string& repoRoot,
                               const std::string& writableDir,
                               const std::string& lexiconDatabasePath) {
  const int kBackspace = 8, kLeft = 28, kRight = 29, kDown = 31;
  for (const bool atEnd : {false, true}) {
    for (const bool horizontal : {false, true}) {
      const std::string style = std::string(atEnd ? "end" : "start") +
                                (horizontal ? " horizontal" : " vertical");
      ChiaKey::RuntimePaths paths;
      paths.loadedPath = repoRoot + "/ChiaKey-Source";
      paths.resourcePath = repoRoot + "/ChiaKey-Source";
      paths.writablePath = writableDir + "/candidate-backspace-" + style;
      paths.lexiconDatabasePath = lexiconDatabasePath;
      ChiaKey::EngineConfig config;
      config.candidateCursorAtEndOfTargetBlock = atEnd;
      config.horizontalCandidatePanel = horizontal;
      std::string errorMessage;
      std::unique_ptr<ChiaKey::Engine> engine =
          ChiaKey::Engine::Create(paths, config, &errorMessage);
      if (!engine) return Fail("failed to create engine: " + errorMessage);
      engine->runtime()->setAssociatedPhrasesEnabled(false);
      const auto press = [&](int code, bool ctrl = false) {
        ChiaKey::KeyEvent key;
        key.keyCode = code;
        key.modifiers.ctrl = ctrl;
        return engine->handleKey(key);
      };
      const auto type = [&](std::size_t cursor) {
        engine->reset();
        TypeKeys(engine.get(), "su3cl3aj4xup6");
        for (std::size_t i = 4; i > cursor; --i) press(kLeft);
      };

      for (std::size_t cursor = 0; cursor <= 4; ++cursor) {
        // the end of the buffer has no character after it, the start none before
        const std::size_t target = atEnd ? (cursor ? cursor - 1 : 0)
                                         : (cursor < 4 ? cursor : 3);
        type(target + 1);
        press(kBackspace);
        const ChiaKey::EngineState expected = engine->snapshot();

        type(cursor);
        press(kDown);
        if (!engine->snapshot().candidateState.visible)
          return Fail(style + ": no candidate list at " + std::to_string(cursor));
        const bool handled = press(kBackspace);
        const ChiaKey::EngineState state = engine->snapshot();
        if (!handled || state.beeped || state.candidateState.visible ||
            state.composingText != expected.composingText ||
            state.cursorPosition != expected.cursorPosition ||
            CodePoints(state.composingText).size() != 3)
          return Fail(style + ": Backspace on the list at " +
                      std::to_string(cursor) + " left " + state.composingText);
      }

      type(2);
      const std::string before = engine->snapshot().composingText;
      press(kDown);
      press(kBackspace, true);
      if (!engine->snapshot().candidateState.visible ||
          engine->snapshot().composingText != before)
        return Fail(style + ": Ctrl+Backspace should leave the list alone");
      // another page of the list is still for the same character
      if (!horizontal) press(kRight);
      press(kBackspace);
      if (engine->snapshot().candidateState.visible ||
          CodePoints(engine->snapshot().composingText).size() != 3)
        return Fail(style + ": Backspace on the expanded list left " +
                    engine->snapshot().composingText);

      // a symbol list opened inside the text is for the symbol, not its neighbour
      ChiaKey::KeyEvent symbols;
      symbols.keyCode = '0';
      symbols.receivedString = "0";
      symbols.modifiers.ctrl = true;
      engine->reset();
      engine->handleKey(symbols);
      const std::vector<std::string> listed =
          engine->snapshot().candidateState.candidates;
      if (listed.size() < 2) return Fail(style + ": Ctrl+0 listed no symbols");
      for (std::size_t cursor = 0; cursor <= 4; ++cursor) {
        type(cursor);
        const ChiaKey::EngineState plain = engine->snapshot();
        engine->handleKey(symbols);
        if (engine->snapshot().candidateState.candidates != listed)
          return Fail(style + ": Ctrl+0 at " + std::to_string(cursor) +
                      " listed something else");
        press(kBackspace);
        if (engine->snapshot().composingText != plain.composingText ||
            engine->snapshot().cursorPosition != plain.cursorPosition)
          return Fail(style + ": Backspace on the symbols at " +
                      std::to_string(cursor) + " left " +
                      engine->snapshot().composingText);
        engine->handleKey(symbols);
        engine->selectCandidate(1);
        std::vector<std::string> expected = CodePoints(plain.composingText);
        expected.insert(expected.begin() + cursor, listed[1]);
        if (CodePoints(engine->snapshot().composingText) != expected ||
            engine->snapshot().cursorPosition != cursor + 1)
          return Fail(style + ": picking a symbol at " + std::to_string(cursor) +
                      " gave " + engine->snapshot().composingText);
      }

      // a full buffer commits its head: the symbol itself when typed there
      for (std::size_t cursor : {0, 1, 7, 20}) {
        engine->reset();
        for (int i = 0; i < 10; ++i) TypeKeys(engine.get(), "su3cl3");
        for (std::size_t i = 20; i > cursor; --i) press(kLeft);
        const std::string plain = engine->snapshot().composingText;
        if (CodePoints(plain).size() != 20 ||
            engine->snapshot().cursorPosition != cursor)
          return Fail(style + ": the buffer should hold 20 characters");
        engine->handleKey(symbols);
        const ChiaKey::EngineState state = engine->snapshot();
        if (state.candidateState.visible != (cursor > 0) ||
            (cursor && state.candidateState.candidates != listed))
          return Fail(style + ": Ctrl+0 in a full buffer at " +
                      std::to_string(cursor) + " listed something else");
        if (!cursor) {
          if (state.composingText != plain)
            return Fail(style + ": Ctrl+0 before a full buffer left " +
                        state.composingText);
          continue;
        }
        press(kBackspace);
        const std::string kept = engine->snapshot().composingText;
        if (kept.empty() || plain.size() <= kept.size() ||
            plain.compare(plain.size() - kept.size(), kept.size(), kept) != 0)
          return Fail(style + ": Backspace on the symbols of a full buffer at " +
                      std::to_string(cursor) + " left " + kept);
      }

      // the committed head can hold more characters than blocks
      engine->reset();
      for (int i = 0; i < 9; ++i) TypeKeys(engine.get(), "su3cl3");
      TypeKeys(engine.get(), "su3");
      for (int i = 0; i < 19; ++i) press(kLeft);
      ChiaKey::KeyEvent pasted;
      pasted.keyCode = 0;
      pasted.receivedString = "ab";
      engine->handleKey(pasted);
      if (CodePoints(engine->snapshot().composingText).size() != 21)
        return Fail(style + ": two letters should share one block");
      engine->handleKey(symbols);
      if (engine->snapshot().candidateState.candidates != listed ||
          engine->snapshot().cursorPosition != 1)
        return Fail(style + ": Ctrl+0 after a two-letter head left the cursor at " +
                    std::to_string(engine->snapshot().cursorPosition));

      // a symbol typed before a block with a single candidate
      engine->reset();
      TypeKeys(engine.get(), "su3");
      ChiaKey::KeyEvent capital;
      capital.keyCode = 'A';
      capital.receivedString = "A";
      capital.modifiers.shift = true;
      engine->handleKey(capital);
      press(kLeft);
      engine->handleKey(symbols);
      if (engine->snapshot().candidateState.candidates != listed)
        return Fail(style + ": Ctrl+0 before a letter listed something else");

      engine->reset();
      TypeKeys(engine.get(), "su3");
      press(kDown);
      press(kBackspace);
      if (engine->isComposing() || press(kBackspace))
        return Fail(style + ": deleting the only character should end composing");
      if (!TypeKeys(engine.get(), "cl3") ||
          CodePoints(engine->snapshot().composingText).size() != 1)
        return Fail(style + ": typing after the deletion gave " +
                    engine->snapshot().composingText);
    }
  }
  return 0;
}

// The cursor, marks and breaks count blocks; the screen counts characters.
int RunBlockPositionSmoke(const std::string& repoRoot,
                          const std::string& writableDir,
                          const std::string& lexiconDatabasePath) {
  ChiaKey::RuntimePaths paths;
  paths.loadedPath = paths.resourcePath = repoRoot + "/ChiaKey-Source";
  paths.writablePath = writableDir + "/block-position";
  paths.lexiconDatabasePath = lexiconDatabasePath;
  std::string error;
  std::unique_ptr<ChiaKey::Engine> engine;
  const auto open = [&]() {
    engine = ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
    return engine != nullptr;
  };
  const auto press = [&](int code, bool shift = false) {
    ChiaKey::KeyEvent key;
    key.keyCode = code;
    key.modifiers.shift = shift;
    engine->handleKey(key);
  };
  const int kTab = 9, kEsc = 27, kLeft = 28, kRight = 29, kDown = 31;
  const auto cursor = [&]() { return engine->snapshot().cursorPosition; };
  if (!open()) return Fail("block position engine: " + error);

  // A Tab break must stay between its characters while the head is committed.
  for (int i = 0; i < 10; ++i) TypeKeys(engine.get(), "su3cl3");
  press(kLeft);
  press(kTab);
  press(kRight);
  TypeKeys(engine.get(), "su3cl3");
  const std::size_t length = CodePoints(engine->snapshot().composingText).size();
  if (length >= 22) return Fail("a full buffer should commit its head");
  const auto listsWord = [&]() {
    press(kDown);
    const auto listed = engine->snapshot().candidateState.candidates;
    press(kEsc);
    return std::find(listed.begin(), listed.end(), "你好") != listed.end();
  };
  while (cursor() > length - 4) press(kLeft);
  if (listsWord()) return Fail("committing the head dropped a Tab break");
  press(kRight);
  press(kRight);
  if (!listsWord())
    return Fail("committing the head moved a Tab break into another word");

  // a block of two characters
  engine->reset();
  TypeKeys(engine.get(), "su3cl3");
  ChiaKey::KeyEvent letters;
  letters.keyCode = 0;
  letters.receivedString = "ab";
  engine->handleKey(letters);
  if (cursor() != 4)
    return Fail("the cursor after two letters shows at " +
                std::to_string(cursor()));
  press(kLeft, true);
  if (cursor() != 2 || engine->snapshot().highlight.location != 2 ||
      engine->snapshot().highlight.length != 2)
    return Fail("marking two letters should cover both");
  press(kEsc);
  if (cursor() != 2) return Fail("leaving the mark moved the cursor");
  TypeKeys(engine.get(), "ji3");
  if (cursor() != 3) return Fail("typing before two letters lost the cursor");

  // a phrase marked after them
  engine->reset();
  TypeKeys(engine.get(), "su3w8 ");
  const std::string word = engine->snapshot().composingText;
  press(kLeft);
  press(kLeft);
  engine->handleKey(letters);
  if (engine->snapshot().composingText != "ab" + word)
    return Fail("expected two letters before " + word);
  press(kRight);
  press(kRight);
  press(kLeft, true);
  press(kLeft, true);
  if (engine->snapshot().tooltip.find("\xef\xbc\x9a" + word +
                                      "\xef\xbc\x8c") == std::string::npos)
    return Fail("the mark names other text: " + engine->snapshot().tooltip);
  press(13);
  if (UserUnigramRows(paths.writablePath + "/SmartMandarinUserData.db",
                       word) != 1)
    return Fail("marking " + word + " did not add it");

  // a character of two blocks
  engine.reset();
  auto store = ChiaKey::UserPhraseStore::Open(paths.writablePath,
                                              lexiconDatabasePath, "", &error);
  ChiaKey::UserPhrase phrase;
  if (!store || !store->add("你好", "", &phrase))
    return Fail("could not add a phrase: " + error);
  store.reset();
  sqlite3* database = nullptr;
  const bool changed =
      sqlite3_open((paths.writablePath + "/SmartMandarinUserData.db").c_str(),
                   &database) == SQLITE_OK &&
      sqlite3_exec(database,
                   "UPDATE user_unigrams SET current = '\xf0\x9f\x8c\xb2', "
                   "probability = 0 WHERE current = '你好'",
                   nullptr, nullptr, nullptr) == SQLITE_OK;
  sqlite3_close(database);
  if (!changed) return Fail("could not make the phrase an emoji");
  if (!open()) return Fail("emoji phrase engine: " + error);
  const std::string tree = "\xf0\x9f\x8c\xb2";
  for (int i = 0; i < 2; ++i) {
    TypeKeys(engine.get(), "su3cl3");
    press(kLeft);
    press(kLeft);
    press(kDown);
    const auto listed = engine->snapshot().candidateState.candidates;
    const auto found = std::find(listed.begin(), listed.end(), tree);
    if (found == listed.end()) return Fail("the emoji was not listed");
    engine->selectCandidate(found - listed.begin());
    press(kRight);
    press(kRight);
  }
  TypeKeys(engine.get(), "ji3");
  const ChiaKey::EngineState state = engine->snapshot();
  if (state.composingText.compare(0, tree.size() * 2, tree + tree) != 0)
    return Fail("expected two emoji, got: " + state.composingText);
  if (state.cursorPosition != 3)
    return Fail("the cursor after two emoji shows at " +
                std::to_string(state.cursorPosition));
  std::string segments;
  for (const auto& segment : state.wordSegments)
    segments += std::to_string(segment.location) + "+" +
                std::to_string(segment.length) + " ";
  if (segments != "0+1 1+1 2+1 ")
    return Fail("each word should be one character long: " + segments);
  for (const std::size_t expected : {2, 2, 1, 1, 0}) {
    press(kLeft);
    if (cursor() != expected)
      return Fail("moving over an emoji shows the cursor at " +
                  std::to_string(cursor()));
  }
  return 0;
}

// Another process saving its learning while this one starts must not leave
// this one without user phrases and learning.
int RunBusyLearningDatabaseSmoke(const std::string& repoRoot,
                                 const std::string& writableDir,
                                 const std::string& lexiconDatabasePath) {
  ChiaKey::RuntimePaths paths;
  paths.loadedPath = repoRoot + "/ChiaKey-Source";
  paths.resourcePath = repoRoot + "/ChiaKey-Source";
  paths.writablePath = writableDir + "/busy-learning";
  paths.lexiconDatabasePath = lexiconDatabasePath;
  std::string errorMessage;
  if (!ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &errorMessage))
    return Fail("failed to create engine: " + errorMessage);

  const std::string database = paths.writablePath + "/SmartMandarinUserData.db";
  sqlite3* writer = nullptr;
  if (sqlite3_open(database.c_str(), &writer) != SQLITE_OK ||
      sqlite3_exec(writer, "BEGIN EXCLUSIVE", nullptr, nullptr, nullptr) !=
          SQLITE_OK) {
    sqlite3_close(writer);
    return Fail("could not lock the learning database");
  }
  std::thread release([writer] {
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    sqlite3_exec(writer, "COMMIT", nullptr, nullptr, nullptr);
  });
  std::unique_ptr<ChiaKey::Engine> engine =
      ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &errorMessage);
  release.join();
  sqlite3_close(writer);
  if (!engine) return Fail("failed to create engine: " + errorMessage);

  if (!TypeKeys(engine.get(), "su3cl3 ")) return Fail("engine rejected a word");
  const ChiaKey::EngineState state = engine->snapshot();
  std::size_t pick = 0;
  for (std::size_t i = 1; i < state.candidateState.candidates.size() && !pick; ++i)
    if (state.candidateState.candidates[i].size() == 3) pick = i;
  if (!pick || !engine->selectCandidate(pick)) return Fail("cannot pick a candidate");
  ChiaKey::KeyEvent returnKey;
  returnKey.keyCode = 13;
  engine->handleKey(returnKey);
  engine.reset();
  if (TableRows(database, "user_bigram_cache") < 1)
    return Fail("starting while another process saves turned learning off");
  return 0;
}

int LearningRows(const std::string& database) {
  int total = 0;
  for (std::size_t i = 0; i < Senshu::kLearningCacheTableCount; ++i) {
    const int rows = TableRows(database, Senshu::kLearningCacheTables[i].name);
    if (rows < 0) return -1;
    total += rows;
  }
  return total;
}

// Every row of every learning table, so a rewrite of an existing row shows too.
std::string LearningDump(const std::string& database) {
  sqlite3* handle = nullptr;
  std::string dump;
  if (sqlite3_open_v2(database.c_str(), &handle, SQLITE_OPEN_READONLY, nullptr) ==
      SQLITE_OK) {
    for (std::size_t i = 0; i < Senshu::kLearningCacheTableCount; ++i) {
      const std::string query = std::string("SELECT * FROM ") +
                                Senshu::kLearningCacheTables[i].name +
                                " ORDER BY 1, 2";
      sqlite3_stmt* statement = nullptr;
      if (sqlite3_prepare_v2(handle, query.c_str(), -1, &statement, nullptr) !=
          SQLITE_OK)
        continue;
      while (sqlite3_step(statement) == SQLITE_ROW) {
        for (int column = 0; column < sqlite3_column_count(statement); ++column) {
          const unsigned char* text = sqlite3_column_text(statement, column);
          dump += text ? reinterpret_cast<const char*>(text) : "NULL";
          dump += '\t';
        }
        dump += '\n';
      }
      sqlite3_finalize(statement);
    }
  }
  sqlite3_close(handle);
  return dump;
}

// Picks 你 + a non-default single character for ㄏㄠˇ and commits it; returns
// the picked text, or empty on failure.
std::string PickAndCommit(ChiaKey::Engine* engine) {
  if (!TypeKeys(engine, "su3cl3 ")) return std::string();
  ChiaKey::EngineState state = engine->snapshot();
  std::size_t pick = 0;
  for (std::size_t index = 1; index < state.candidateState.candidates.size();
       ++index) {
    if (state.candidateState.candidates[index].size() == 3) {
      pick = index;
      break;
    }
  }
  if (!pick) return std::string();
  const std::string chosen = state.candidateState.candidates[pick];
  if (!engine->selectCandidate(pick)) return std::string();
  ChiaKey::KeyEvent returnKey;
  returnKey.keyCode = 13;
  if (!engine->handleKey(returnKey)) return std::string();
  return chosen;
}

int RunLearningPauseSmoke(const std::string& repoRoot,
                          const std::string& writableDir,
                          const std::string& lexiconDatabasePath) {
  const std::string learningDir = writableDir + "/learning-paused";
  const std::string database = learningDir + "/SmartMandarinUserData.db";
  std::string errorMessage;

  ChiaKey::RuntimePaths paths;
  paths.loadedPath = repoRoot + "/ChiaKey-Source";
  paths.resourcePath = repoRoot + "/ChiaKey-Source";
  paths.writablePath = learningDir;
  paths.lexiconDatabasePath = lexiconDatabasePath;
  ChiaKey::EngineConfig config;
  config.learningPaused = true;
  std::shared_ptr<ChiaKey::Runtime> runtime =
      ChiaKey::Runtime::Create(paths, config, &errorMessage);
  if (!runtime) return Fail("failed to create runtime: " + errorMessage);

  const int before = LearningRows(database);
  if (before < 0) return Fail("cannot read the learning tables");
  {
    std::unique_ptr<ChiaKey::Engine> engine = runtime->createEngine(&errorMessage);
    if (!engine) return Fail("failed to create engine: " + errorMessage);
    if (PickAndCommit(engine.get()).empty()) return Fail("paused pick failed");
  }
  const int paused = LearningRows(database);
  if (paused != before) {
    std::ostringstream stream;
    stream << "a pick while learning is paused wrote " << paused - before
           << " learning rows";
    return Fail(stream.str());
  }

  // Unpausing on the live runtime, as a preference change does, resumes
  // learning without a restart.
  config.learningPaused = false;
  runtime->setConfig(config);
  std::string learned;
  {
    std::unique_ptr<ChiaKey::Engine> engine = runtime->createEngine(&errorMessage);
    if (!engine) return Fail("failed to create engine: " + errorMessage);
    learned = PickAndCommit(engine.get());
    if (learned.empty()) return Fail("unpaused pick failed");
  }
  const int resumed = LearningRows(database);
  if (resumed <= paused) return Fail("unpausing did not resume learning");
  const std::string resumedDump = LearningDump(database);

  // Pausing again keeps what was learned applying, and writes nothing more.
  config.learningPaused = true;
  runtime->setConfig(config);
  {
    std::unique_ptr<ChiaKey::Engine> engine = runtime->createEngine(&errorMessage);
    if (!engine) return Fail("failed to create engine: " + errorMessage);
    if (!TypeKeys(engine.get(), "su3cl3"))
      return Fail("engine rejected 你好 while paused");
    const std::string composed = engine->snapshot().composingText;
    if (composed.find(learned) == std::string::npos)
      return Fail("learned pick " + learned + " no longer applies while paused (" +
                  composed + ")");
    // Any other pick would either learn anew or retract the override.
    if (!TypeKeys(engine.get(), " ")) return Fail("no candidate list");
    const std::vector<std::string> candidates =
        engine->snapshot().candidateState.candidates;
    std::size_t other = candidates.size();
    for (std::size_t index = 0; index < candidates.size(); ++index) {
      if (candidates[index] != learned && candidates[index].size() == 3) {
        other = index;
        break;
      }
    }
    if (other == candidates.size()) return Fail("no other candidate to pick");
    if (!engine->selectCandidate(other)) return Fail("selectCandidate refused");
    ChiaKey::KeyEvent returnKey;
    returnKey.keyCode = 13;
    if (!engine->handleKey(returnKey)) return Fail("return was not handled");
  }
  if (LearningDump(database) != resumedDump)
    return Fail("a pick after pausing again changed the learning tables");
  return 0;
}

int RunCRuntimeSmoke(const std::string& repoRoot, const std::string& writableDir,
                     const std::string& lexiconDatabasePath) {
  const std::string sourceDir = repoRoot + "/ChiaKey-Source";

  CKC_EnginePaths paths = {};
  paths.loaded_path = sourceDir.c_str();
  paths.resource_path = sourceDir.c_str();
  paths.writable_path = writableDir.c_str();
  paths.lexicon_database_path = lexiconDatabasePath.c_str();

  char* errorMessage = nullptr;
  CKC_EngineConfig config = CKC_EngineConfigDefault();
  config.backtick_punctuation_prefix = 1;
  CKC_Runtime* runtime = CKC_RuntimeCreate(&paths, &config, &errorMessage);
  if (!runtime) {
    std::string message = errorMessage ? errorMessage : "unknown C runtime error";
    CKC_StringDestroy(errorMessage);
    return Fail("failed to create C bridge runtime: " + message);
  }

  char** identifiers = nullptr;
  char** names = nullptr;
  const size_t count = CKC_RuntimeCopyInputMethods(runtime, &identifiers, &names);
  bool sawSmart = false;
  for (size_t index = 0; index < count; ++index) {
    if (std::string(identifiers[index]) == CKC_SmartMandarinIdentifier()) sawSmart = true;
  }
  CKC_StringArrayDestroy(identifiers, count);
  CKC_StringArrayDestroy(names, count);
  if (count < 2 || !sawSmart) {
    CKC_RuntimeDestroy(runtime);
    return Fail("C bridge runtime did not list the Mandarin input methods");
  }

  char* primary = CKC_RuntimeCopyPrimaryInputMethod(runtime);
  const bool primaryIsSmart =
      primary && std::string(primary) == CKC_SmartMandarinIdentifier();
  CKC_StringDestroy(primary);
  if (!primaryIsSmart) {
    CKC_RuntimeDestroy(runtime);
    return Fail("C bridge runtime primary input method is not Smart Mandarin");
  }

  CKC_Engine* engine = CKC_RuntimeCreateEngine(runtime, &errorMessage);
  if (!engine) {
    std::string message = errorMessage ? errorMessage : "unknown C engine error";
    CKC_StringDestroy(errorMessage);
    CKC_RuntimeDestroy(runtime);
    return Fail("failed to create C bridge engine from runtime: " + message);
  }

  // the runtime handle may go first; the engine keeps the runtime alive
  CKC_RuntimeDestroy(runtime);

  const char keys[] = {'s', 'u', '3', 'c', 'l', '3'};
  CKC_KeyModifiers modifiers = CKC_KeyModifiersNone();
  for (char key : keys) {
    if (!CKC_EngineHandleAsciiKey(engine, key, modifiers)) {
      CKC_EngineDestroy(engine);
      return Fail(std::string("C bridge runtime engine did not handle key: ") + key);
    }
  }

  CKC_EngineSnapshot snapshot = CKC_EngineCopySnapshot(engine);
  const std::string composingText = snapshot.composing_text ? snapshot.composing_text : "";
  CKC_EngineSnapshotDestroy(&snapshot);

  CKC_EngineReset(engine);
  CKC_EngineHandleAsciiKey(engine, '`', modifiers);
  CKC_EngineHandleAsciiKey(engine, ';', modifiers);
  snapshot = CKC_EngineCopySnapshot(engine);
  const std::string backtickText = snapshot.committed_text ? snapshot.committed_text : "";
  CKC_EngineSnapshotDestroy(&snapshot);
  CKC_EngineDestroy(engine);
  if (composingText != "你好") {
    return Fail("expected C bridge runtime engine to compose 你好, got: " + composingText);
  }
  if (backtickText != "；") {
    return Fail("C bridge config should enable the ` prefix, got: " + backtickText);
  }

  return 0;
}

}  // namespace

// One read: MSVC's stream copy of rdbuf() goes a character at a time, which
// made this most of the smoke's time on 100 MB lexicons.
std::string ReadBytes(const std::string& path) {
  std::ifstream in(path.c_str(), std::ios::binary | std::ios::ate);
  if (!in) return std::string();
  const std::streamoff size = in.tellg();
  if (size <= 0) return std::string();
  std::string bytes((std::size_t)size, '\0');
  in.seekg(0);
  in.read(&bytes[0], size);
  bytes.resize((std::size_t)in.gcount());
  return bytes;
}

bool WriteBytes(const std::string& path, const std::string& bytes) {
  std::ofstream out(path.c_str(), std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), (std::streamsize)bytes.size());
  return out.good();
}

std::string MakeDevPackage(const std::string& sourceLexicon,
                           const std::string& directory) {
  return LexiconPackageFixture::MakeFromV1(sourceLexicon, directory);
}

int RunLexiconPackageSmoke(const std::string& repoRoot,
                           const std::string& writableDir,
                           const std::string& lexiconDatabasePath,
                           const std::string& packageDirectory) {
  using namespace ChiaKey::LexiconV2;
  const std::string root = writableDir + "/LexiconV2";
  const char* const files[] = {"manifest.json", "lexicon.db", "bigrams.ckb"};
  // installed files are read-only, which Windows refuses to delete
  struct PackagesWritableAgain {
    std::string root;
    ~PackagesWritableAgain() {
      std::error_code ec;
      for (std::filesystem::recursive_directory_iterator it(root, ec), end;
           !ec && it != end; it.increment(ec))
        if (it->is_regular_file(ec)) SetFileReadOnly(it->path().u8string(), false);
    }
  } restorePackages{root};

  const std::string scratch = writableDir + "/probe-scratch";
  std::filesystem::create_directories(scratch);
  // The real probes: every install here loads the staged package with the
  // engine and types what the manifest asks for.
  std::unique_ptr<ProbeRunner> probes =
      CreateEngineProbeRunner(repoRoot + "/ChiaKey-Source", scratch);
  const auto installer = [&](std::string* error) {
    InstallerOptions options;
    options.root = root;
    options.probes = probes.get();
    return Installer::Acquire(options, error);
  };
  // Rewriting part of the manifest makes another package of the same files.
  const auto install = [&](const std::string& from, const std::string& to,
                           std::string* error) {
    std::unique_ptr<Installer> owner = installer(error);
    if (!owner) return InstallStatus::Failed;
    const std::string staging = owner->createStagingDirectory(2, error);
    if (staging.empty()) return InstallStatus::Failed;
    for (const char* name : files) {
      std::string bytes = ReadBytes(packageDirectory + "/" + name);
      const std::size_t at = bytes.find(from);
      if (std::string(name) == "manifest.json" && at != std::string::npos)
        bytes.replace(at, from.size(), to);
      if (!WriteBytes(staging + "/" + name, bytes)) return InstallStatus::Failed;
    }
    return owner->installDev(staging, error);
  };
  {
    std::string error;
    // a package the engine answers wrongly on never becomes current
    if (install("你好", "泥好", &error) != InstallStatus::Rejected ||
        error.find("composed") == std::string::npos)
      return Fail("a failing probe did not reject the package: " + error);
    if (ActivePackage::Open(root, SupportedFormats()))
      return Fail("a rejected package was activated");
    if (install("\"Standard\"", "\"Etn\"", &error) != InstallStatus::Rejected ||
        error.find("layout") == std::string::npos)
      return Fail("a misspelt probe layout did not reject the package: " + error);
    if (!std::filesystem::is_empty(scratch))
      return Fail("the probes left their scratch directory behind");
    if (install("", "", &error) != InstallStatus::Installed)
      return Fail("dev package was not installed: " + error);
  }

  std::string lexicon, store;
  {
    std::unique_ptr<ActivePackage> installed =
        ActivePackage::Open(root, SupportedFormats());
    if (!installed) return Fail("the installed package cannot be opened");
    lexicon = installed->pathForRole(kRoleLexiconDatabase);
    store = installed->pathForRole(kRoleBigramStore);
  }
  const std::string lexiconBefore = ReadBytes(lexicon);
  const int learnedBefore =
      TableRows(writableDir + "/SmartMandarinUserData.db", "user_bigram_cache");

  ChiaKey::RuntimePaths paths;
  paths.loadedPath = paths.resourcePath = repoRoot + "/ChiaKey-Source";
  paths.writablePath = writableDir;
  paths.lexiconDatabasePath = lexiconDatabasePath;
  paths.lexiconPackageRoot = root;

  {
    std::string error;
    auto engine = ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
    if (!engine) return Fail("engine on a lexicon package: " + error);
    if (!engine->runtime()->lexiconPackageFailure().empty())
      return Fail("a reason was given for a package in use");
    if (engine->runtime()->lexiconPackageName().empty() ||
        engine->runtime()->lexiconPackageVersion() != "dev")
      return Fail("an installed package was not the lexicon in use");
    if (CurrentPackageState(root, SupportedFormats()).find(
            engine->runtime()->lexiconPackageName()) == std::string::npos)
      return Fail("the package state does not name the package in use");
    engine->runtime()->setPrimaryInputMethod(
        ChiaKey::Runtime::SmartMandarinIdentifier());
    engine->reset();
    // ㄋㄧˇ ㄏㄠˇ, then pick a candidate so the learning path writes its
    // database, attached to the connection whose lexicon is read-only on disk
    for (char key : std::string("su3cl3")) engine->handleAsciiKey(key);
    if (engine->snapshot().composingText != "你好")
      return Fail("lexicon package composed: " +
                  engine->snapshot().composingText);
    if ((std::filesystem::status(lexicon).permissions() &
         std::filesystem::perms::owner_write) != std::filesystem::perms::none)
      return Fail("the installed lexicon.db is writable");
    engine->handleAsciiKey(' ');
    const ChiaKey::EngineState state = engine->snapshot();
    std::size_t pick = 0;
    for (std::size_t index = 1; index < state.candidateState.candidates.size();
         ++index)
      if (state.candidateState.candidates[index].size() == 3) {
        pick = index;
        break;
      }
    if (!pick || !engine->selectCandidate(pick))
      return Fail("no single-character candidate to learn from on a package");
    ChiaKey::KeyEvent enter;
    enter.keyCode = 13;
    engine->handleKey(enter);

    // Replaced while in use: the install's own cleanup has to leave the
    // files this engine holds, and the package state has to show the switch.
    // Probing beside a live engine is only sound here because both packages
    // hold the same lexicon, so the process-wide parameters do not move.
    const std::string stateBefore = CurrentPackageState(root, SupportedFormats());
    if (install("\"key_id\": \"dev\"", "\"key_id\": \"dev2\"", &error) !=
        InstallStatus::Installed)
      return Fail("second dev package was not installed: " + error);
    if (CurrentPackageState(root, SupportedFormats()) == stateBefore)
      return Fail("a new package did not change the package state");
    if (!std::ifstream(lexicon.c_str()).good() ||
        !std::ifstream(store.c_str()).good())
      return Fail("a package in use was removed by an install");
  }
  // saved as the engine's context ends
  if (TableRows(writableDir + "/SmartMandarinUserData.db", "user_bigram_cache") <=
      std::max(learnedBefore, 0))
    return Fail("learning on a read-only package lexicon was not saved");

  // released: now it may go
  {
    std::string error;
    std::unique_ptr<Installer> owner = installer(&error);
    if (!owner) return Fail("package installer: " + error);
    owner->cleanup();
    if (std::ifstream(lexicon.c_str()).good())
      return Fail("a replaced package was not cleaned up once released");
    std::unique_ptr<ActivePackage> current =
        ActivePackage::Open(root, SupportedFormats());
    if (!current) return Fail("the second package cannot be opened");
    lexicon = current->pathForRole(kRoleLexiconDatabase);
    store = current->pathForRole(kRoleBigramStore);
  }

  {
    std::string error;
    auto engine = ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
    if (!engine || engine->runtime()->lexiconPackageName().empty())
      return Fail("the second package was not loaded: " + error);
  }
  {
    // the package passes its checks, but no engine starts without a writablePath
    ChiaKey::RuntimePaths unwritable = paths;
    unwritable.lexiconDatabasePath.clear();
    unwritable.writablePath.clear();
    std::string error;
    if (ChiaKey::Runtime::Create(unwritable, ChiaKey::EngineConfig(), &error))
      return Fail("a runtime was created without a writablePath");
    if (error.find("did not start on it: writablePath is required") ==
        std::string::npos)
      return Fail("expected why no engine started on the package, got: " + error);
  }
  if (ReadBytes(lexicon) != lexiconBefore)
    return Fail("the engine wrote into the package's lexicon.db");
  if (std::ifstream((lexicon + "-journal").c_str()).good())
    return Fail("the engine left a journal in the package");

  // The phrase editor's store follows the engine onto the package, and writes
  // the placeholder a V1 engine rewrites rather than a V2 number. Its own
  // directory, so its phrase does not reach the engines here.
  const std::string editorDir = writableDir + "/editor";
  std::filesystem::create_directories(editorDir);
  const auto editorAdds = [&](const std::string& phrase) {
    std::unique_ptr<ChiaKey::UserPhraseStore> editor =
        ChiaKey::UserPhraseStore::Open(editorDir, lexiconDatabasePath, root);
    if (!editor || !editor->add(phrase, "ㄘㄜˋ,ㄘˊ")) return 0.0;
    return UserUnigramProbability(editorDir + "/SmartMandarinUserData.db",
                                  phrase);
  };
  if (editorAdds("測詞") != Senshu::kFallbackUserPhrasePrior)
    return Fail("the editor did not read the installed package");

  // a store from another build: same size, so only the pairing check sees it
  std::string foreign = ReadBytes(store);
  foreign[8] = (char)(foreign[8] ^ 0x5a);
  SetFileReadOnly(store, false);
  if (!WriteBytes(store, foreign)) return Fail("could not rewrite bigrams.ckb");
  {
    std::string error;
    auto runtime =
        ChiaKey::Runtime::Create(paths, ChiaKey::EngineConfig(), &error);
    if (!runtime) return Fail("no fallback from an unpaired package: " + error);
    if (!runtime->lexiconPackageName().empty())
      return Fail("a package with a foreign bigram store was loaded");
    const std::string why = runtime->lexiconPackageFailure();
    if (why.find("bigrams.ckb") == std::string::npos)
      return Fail("a fallback did not keep its reason, got: " + why);
    if (why.find(root) != std::string::npos)
      return Fail("the fallback reason names a path: " + why);
    auto engine = runtime->createEngine(&error);
    if (!engine) return Fail("no engine after falling back: " + error);
    runtime->setPrimaryInputMethod(ChiaKey::Runtime::SmartMandarinIdentifier());
    engine->reset();
    for (char key : std::string("su3cl3")) engine->handleAsciiKey(key);
    if (engine->snapshot().composingText != "你好")
      return Fail("fallback lexicon composed: " +
                  engine->snapshot().composingText);
  }
  {
    ChiaKey::RuntimePaths noBundled = paths;
    noBundled.lexiconDatabasePath.clear();
    std::string error;
    if (ChiaKey::Runtime::Create(noBundled, ChiaKey::EngineConfig(), &error))
      return Fail("a runtime was created on an unpaired package alone");
    if (error.find("package not used: package ") == std::string::npos ||
        error.find("bigrams.ckb") == std::string::npos)
      return Fail("expected why the unpaired package was not used, got: " + error);
  }
  if (editorAdds("策詞") != LexiconUserPhrasePrior(lexiconDatabasePath))
    return Fail("the editor did not fall back with the engine");
  if (ReadBytes(lexicon) != lexiconBefore)
    return Fail("the editor wrote into the package's lexicon.db");

  {
    // nothing installed is the normal state of a new install, not a failure
    ChiaKey::RuntimePaths empty = paths;
    empty.lexiconPackageRoot = writableDir + "/no-package-root";
    std::string error;
    auto runtime =
        ChiaKey::Runtime::Create(empty, ChiaKey::EngineConfig(), &error);
    if (!runtime || !runtime->lexiconPackageFailure().empty())
      return Fail("no installed package was reported as a failure: " + error);
  }

  // Staged mode has no fallback: a bad package must fail its probes, not pass
  // them on the V1 lexicon. The store is still the foreign one here.
  {
    ChiaKey::RuntimePaths staged = paths;
    staged.stagedPackageLexiconPath = lexicon;
    std::string error;
    if (ChiaKey::Runtime::Create(staged, ChiaKey::EngineConfig(), &error))
      return Fail("a staged package with a foreign store was loaded");
  }

  // A package's lexicon.db at the V1 path has no store beside it to pair with.
  {
    ChiaKey::RuntimePaths misplaced = paths;
    misplaced.lexiconPackageRoot.clear();
    misplaced.lexiconDatabasePath = lexicon;
    std::string error;
    if (ChiaKey::Runtime::Create(misplaced, ChiaKey::EngineConfig(), &error))
      return Fail("a V2 lexicon.db was accepted as a V1 lexicon");
  }
  return 0;
}

int main(int argc, char* argv[]) {
  if (argc < 4) {
    return Fail(
        "usage: ChiaKeyCoreSmoke <repo-root> <writable-dir> "
        "<lexicon-database-path>");
  }

  const std::string repoRoot = argv[1];
  const std::string writableDir = argv[2];
  const std::string sourceLexicon = argv[3];
  // The engine only loads V2 packages: a source lexicon becomes the bundled
  // package every run below falls back to.
  const std::string bundledPackage =
      std::filesystem::exists(std::filesystem::path(sourceLexicon).parent_path() /
                              "bigrams.ckb")
          ? std::filesystem::path(sourceLexicon).parent_path().string()
          : MakeDevPackage(sourceLexicon, writableDir + "/bundled-package");
  if (bundledPackage.empty()) return Fail("cannot make the bundled package");
  const std::string lexiconDatabasePath = bundledPackage + "/lexicon.db";

  if (sourceLexicon != lexiconDatabasePath) {
    ChiaKey::RuntimePaths v1;
    v1.resourcePath = repoRoot + "/ChiaKey-Source";
    v1.writablePath = writableDir;
    v1.lexiconDatabasePath = sourceLexicon;
    std::string refused;
    if (ChiaKey::Runtime::Create(v1, ChiaKey::EngineConfig(), &refused))
      return Fail("the runtime loaded a V1 lexicon");
  }

  if (int result = RunPhraseCompletionSmoke(repoRoot, writableDir, lexiconDatabasePath))
    return result;
  if (int result =
          RunTraditionalOrderSmoke(repoRoot, writableDir, lexiconDatabasePath))
    return result;
  if (int result = RunAssociatedPhraseSpaceSmoke(repoRoot, writableDir,
                                                 lexiconDatabasePath))
    return result;
  if (int result = RunAssociatedUserPhraseSmoke(repoRoot, writableDir,
                                                lexiconDatabasePath))
    return result;
  if (int result =
          RunCandidateExpansionSmoke(repoRoot, writableDir, lexiconDatabasePath))
    return result;
  if (int result = RunToneReplaceSmoke(repoRoot, writableDir, lexiconDatabasePath))
    return result;
  if (int result =
          RunComponentCompositionSmoke(repoRoot, writableDir, lexiconDatabasePath))
    return result;
  if (int result = RunTraditionalComponentsSmoke(
          repoRoot, writableDir + "/compose-resources", writableDir, lexiconDatabasePath))
    return result;
  if (int result = RunBacktickPrefixSmoke(repoRoot, writableDir, lexiconDatabasePath))
    return result;
  if (int result =
          RunPunctuationWidthSmoke(repoRoot, writableDir, lexiconDatabasePath))
    return result;
  if (int result = RunCangjiePunctuationSmoke(repoRoot, writableDir,
                                              lexiconDatabasePath))
    return result;
  if (int result = RunTraditionalPunctuationWidthSmoke(repoRoot, writableDir,
                                                       lexiconDatabasePath))
    return result;
  if (int result = RunCppSmoke(repoRoot, writableDir, lexiconDatabasePath))
    return result;
  if (int result = RunCSmoke(repoRoot, writableDir, lexiconDatabasePath))
    return result;
  if (int result = RunRuntimeSmoke(repoRoot, writableDir, lexiconDatabasePath))
    return result;
  if (int result = RunCRuntimeSmoke(repoRoot, writableDir, lexiconDatabasePath))
    return result;
  if (int result =
          RunTeardownLearningSmoke(repoRoot, writableDir, lexiconDatabasePath))
    return result;
  if (int result = RunSharedLoaderConfigSmoke(repoRoot, writableDir,
                                              lexiconDatabasePath))
    return result;
  if (int result =
          RunComposingEditSmoke(repoRoot, writableDir, lexiconDatabasePath))
    return result;
  if (int result = RunCandidateBackspaceSmoke(repoRoot, writableDir,
                                              lexiconDatabasePath))
    return result;
  if (int result =
          RunBlockPositionSmoke(repoRoot, writableDir, lexiconDatabasePath))
    return result;
  if (int result = RunBusyLearningDatabaseSmoke(repoRoot, writableDir,
                                                lexiconDatabasePath))
    return result;
  if (int result =
          RunLearningPauseSmoke(repoRoot, writableDir, lexiconDatabasePath))
    return result;

  // a dev package from Scripts/make-dev-lexicon-v2.sh, or one made here
  const std::string package =
      argc > 4 ? std::string(argv[4])
               : MakeDevPackage(sourceLexicon, writableDir + "/dev-package");
  if (package.empty()) return Fail("cannot make a dev V2 package");
  if (int result = RunLexiconPackageSmoke(repoRoot, writableDir,
                                          lexiconDatabasePath, package))
    return result;

  std::cout << "ChiaKeyCoreSmoke: OK" << std::endl;
  return 0;
}
