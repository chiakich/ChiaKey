//
// OVIMSmartMandarin.cpp
//
// Copyright (c) 2004-2010 The OpenVanilla Project (http://openvanilla.org)
// All rights reserved.
//
// Permission is hereby granted, free of charge, to any person
// obtaining a copy of this software and associated documentation
// files (the "Software"), to deal in the Software without
// restriction, including without limitation the rights to use,
// copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the
// Software is furnished to do so, subject to the following
// conditions:
//
// The above copyright notice and this permission notice shall be
// included in all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
// EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
// OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
// NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
// HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
// WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
// OTHER DEALINGS IN THE SOFTWARE.
//

#include "OVIMSmartMandarin.h"

#include "OVIMMandarinKeyUtils.h"
#include "OVIMMandarinConfig.h"
#include "OVIMSmartMandarinSettings.h"

//#ifdef OVIMSMARTMANDARIN_USE_SQLITE_CRYPTO
// using namespace std;
// pair<char*, size_t> ObtenirUserDonneCle();
// int sqlite3_rekey(sqlite3 *db, const void *pKey, int nKey);
//#endif

namespace OpenVanilla {
namespace Settings = SmartMandarinSettings;

static bool OVIMSmartMandarinShouldCommitShiftedLetter(const OVKey* key) {
  if (!key->isShiftPressed() || key->isCapsLockOn() ||
      key->isDirectTextKey() || key->isCtrlPressed() || key->isOptPressed() ||
      key->isAltPressed() || key->isCommandPressed()) {
    return false;
  }

  unsigned int keyCode = key->keyCode();
  return (keyCode >= 'a' && keyCode <= 'z') ||
         (keyCode >= 'A' && keyCode <= 'Z');
}

static bool OVIMSmartMandarinReadingShouldComposeAsPassthrough(
    const BopomofoReadingBuffer& reading) {
  BPMF syllable = reading.syllable();
  return syllable.hasConsonant() && !syllable.hasMiddleVowel() &&
         !syllable.hasVowel() && !syllable.hasToneMarker() &&
         !syllable.belongsToZCSRClass();
}

class OVIMSmartMandarinStringFilter : public StringFilter {
 public:
  OVIMSmartMandarinStringFilter(const string& encoding,
                                OVEncodingService* encodingService)
      : m_encoding(encoding), m_encodingService(encodingService) {}

  virtual bool shouldPass(const string& text) {
    if (!m_encodingService) return true;

    return m_encodingService->stringSupportedByEncoding(text, m_encoding);
  }

 protected:
  string m_encoding;
  OVEncodingService* m_encodingService;
};

OVIMSmartMandarinContext::OVIMSmartMandarinContext(OVIMSmartMandarin* module)
    : m_module(module),
      m_senshu(module->m_LM),
      m_cursor(0),
      m_BPMFReading(0),
      m_markMode(false),
      m_markCursor(true) {}

const BopomofoKeyboardLayout*
OVIMSmartMandarinContext::currentKeyboardLayout() {
  const BopomofoKeyboardLayout* layout =
      BopomofoKeyboardLayout::LayoutForName(m_module->m_cfgKeyboardLayout);

  if (!layout) layout = BopomofoKeyboardLayout::StandardLayout();

  return layout;
}

void OVIMSmartMandarinContext::startSession(OVLoaderService* loaderService) {
  m_BPMFReading.setKeyboardLayout(currentKeyboardLayout());
  m_BPMFReading.clear();
  m_senshu.clear();
  m_cursor = m_senshu.cursorLeftBound();
  m_markMode = false;
  m_markCursor = m_cursor;
  m_completions.clear();
  m_compositions.clear();
  m_completionShiftCyclePending = false;
  m_completionDismissedText.clear();
  m_backtickPending = false;
#if CHIAKEY_TYPING_LOGS
  m_typingRepairTracker.setLayout(currentKeyboardLayout());
  m_typingRepairTracker.interrupt();
  m_sentenceLogTracker.discarded();
#endif
}

void OVIMSmartMandarinContext::stopSession(OVLoaderService* loaderService) {
  OVBenchmark bench;
  bench.start();

#if CHIAKEY_TYPING_LOGS
  updateTypingRepairSink(loaderService);
  m_typingRepairTracker.interrupt();
  m_module->flushTypingRepairs(false);
  m_sentenceLogTracker.discarded();
  m_module->flushSentenceLog(false);
#endif

  //    loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "Saves user
  //    bigram/candidate override caches" << endl;
  // Forced: this is the last chance before the context goes, which on Windows
  // is every app closing. The 3.5s throttle would drop whatever was learned
  // since the previous save; the dirty check still skips a write when clean.
  if (m_module->m_LM->saveUserBigramCacheAndCandidateOverrideCache(true,
                                                                  true)) {
    // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "Cache written to disk"
    // << endl;
  }

  bench.stop();
  //    loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "Elapsed time: " <<
  //    bench.elapsedSeconds() << endl;
}

void OVIMSmartMandarinContext::clear(OVLoaderService* loaderService) {
  // OV's default implementation of clear is startSession + stopSession, which
  // in our case will be very slow, so the cut.

  m_BPMFReading.setKeyboardLayout(currentKeyboardLayout());
  m_BPMFReading.clear();
  m_senshu.clear();
  m_cursor = m_senshu.cursorLeftBound();
  m_markMode = false;
  m_markCursor = m_cursor;
  m_completions.clear();
  m_compositions.clear();
  m_completionShiftCyclePending = false;
  m_completionDismissedText.clear();
  m_backtickPending = false;
#if CHIAKEY_TYPING_LOGS
  m_typingRepairTracker.setLayout(currentKeyboardLayout());
  m_typingRepairTracker.interrupt();
  m_sentenceLogTracker.discarded();
#endif
}

#if CHIAKEY_TYPING_LOGS
void OVIMSmartMandarinContext::updateSentenceLogSink(
    OVLoaderService* loaderService) {
  const bool secure = loaderService->secureInputMode();
  if (m_module->m_cfgTypingSentenceLog && secure) m_sentenceLogTracker.taint();
  const bool track = m_module->m_cfgTypingSentenceLog && !secure;
  m_sentenceLogTracker.setSink(track ? &m_module->m_sentenceRecords : 0);
}

bool OVIMSmartMandarinContext::updateTypingRepairSink(
    OVLoaderService* loaderService) {
  const bool secure = loaderService->secureInputMode();
  if (m_module->m_cfgTypingRepairLog && secure)
    m_typingRepairTracker.taint();
  else if (m_BPMFReading.isEmpty())
    m_typingRepairTracker.clearTaint();
  const bool track = m_module->m_cfgTypingRepairLog && !secure;
  m_typingRepairTracker.setSink(track ? &m_module->m_typingRepairCounts : 0);
  return track;
}
#endif

void OVIMSmartMandarinContext::refreshPhraseCompletion(
    OVTextBuffer* composingText, OVCandidateService* candidateService,
    OVLoaderService* loaderService) {
  m_completions.clear();
  m_completionShiftCyclePending = false;
  if (!m_phraseCompletionEnabled || m_markMode ||
      m_cursor != m_senshu.cursorRightBound() ||
      composingText->isEmpty()) return;
  string text = m_senshu.composedString() + m_BPMFReading.composedString();
  if (text == m_completionDismissedText) return;
  m_completionDismissedText.clear();
  OVIMSmartMandarinStringFilter filter(
      m_module->m_cfgUseCharactersSupportedByEncoding,
      loaderService->encodingService());
  m_completions = m_senshu.phraseCompletions(&filter, m_BPMFReading.syllable());
  if (m_completions.empty()) return;
  OVOneDimensionalCandidatePanel* panel =
      candidateService->useHorizontalCandidatePanel();
  panel->reset();
  vector<string> suffixes;
  for (const PhraseCompletion& completion : m_completions)
    suffixes.push_back(m_BPMFReading.isEmpty() ? completion.suffix
                                               : completion.phrase.current);
  panel->candidateList()->setCandidates(suffixes);
  panel->setCandidatesPerPage(3);
  // No digit bindings: numbers must continue to act as phonetic tone keys.
  OVKeyVector empty;
  panel->setCandidateKeys(empty);
  panel->setNextPageKeys(empty);
  panel->setPreviousPageKeys(empty);
  panel->setNextCandidateKeys(empty);
  panel->setPreviousCandidateKeys(empty);
  panel->setChooseHighlightedCandidateKeys(
      OVKeyVector(1, loaderService->makeOVKey(OVKeyCode::Tab)));
  panel->setCancelKeys(OVKeyVector(1, loaderService->makeOVKey(OVKeyCode::Esc)));
  panel->setPrompt("TAB選取，shift+TAB切換");
  panel->show();
  panel->yieldToCandidateEventHandler();
  panel->updateDisplay();
}

void OVIMSmartMandarinContext::refreshComposingText(
    OVTextBuffer* composingText) {
  composingText->setText(m_senshu.composedString());
  composingText->setCursorPosition(m_cursor - m_senshu.cursorLeftBound());
  composingText->setWordSegments(m_senshu.wordSegments());
  composingText->updateDisplay();
}

bool OVIMSmartMandarinContext::addUserUnigram(
    size_t from, size_t to, OVTextBuffer* composingText,
    OVLoaderService* loaderService) {
  bool secureInputMode = loaderService->secureInputMode();
  pair<bool, string> result =
      secureInputMode ? pair<bool, string>(
                            false, m_senshu.currentlyMarkedUnigram(from, to))
                      : m_senshu.addUserUnigram(from, to);
  string& current = result.second;

  composingText->clear();

  if (secureInputMode) {
    if (loaderService->locale() == "zh_TW" ||
        loaderService->locale() == "zh-Hant")
      composingText->showToolTip(
          string("\xE5\xAE\x89\xE5\x85\xA8\xE8\xBC\xB8\xE5\x85\xA5"
                 "\xE6\xA8\xA1\xE5\xBC\x8F\xE4\xB8\x8D\xE6\x9C\x83"
                 "\xE5\xAD\xB8\xE7\xBF\x92\xE6\x96\xB0\xE8\xA9\x9E"));
    else if (loaderService->locale() == "zh_CN" ||
             loaderService->locale() == "zh-Hans")
      composingText->showToolTip(
          string("\xE5\xAE\x89\xE5\x85\xA8\xE8\xBE\x93\xE5\x85\xA5"
                 "\xE6\xA8\xA1\xE5\xBC\x8F\xE4\xB8\x8D\xE4\xBC\x9A"
                 "\xE5\xAD\xA6\xE4\xB9\xA0\xE6\x96\xB0\xE8\xAF\x8D"));
    else
      composingText->showToolTip(
          "Secure input mode does not learn new phrases.");
  } else if (result.first) {
    if (loaderService->locale() == "zh_TW" ||
        loaderService->locale() == "zh-Hant")
      composingText->showToolTip(
          string("\xE5\x8A\xA0\xE5\x85\xA5\xE6\x96\xB0\xE8\xA9\x9E\xEF"
                 "\xBC\x9A\xE3\x80\x8C") +
          current + string("\xE3\x80\x8D"));
    else if (loaderService->locale() == "zh_CN" ||
             loaderService->locale() == "zh-Hans")
      composingText->showToolTip(
          string("\xE5\x8A\xA0\xE5\x85\xA5\xE6\x96\xB0\xE8\xAF\x8D\xEF"
                 "\xBC\x9A\xE2\x80\x9C") +
          current + string("\xE2\x80\x9D"));
    else
      composingText->showToolTip(string("New phrase \"") + current +
                                 string("\" added."));
  } else {
    if (loaderService->locale() == "zh_TW" ||
        loaderService->locale() == "zh-Hant")
      composingText->showToolTip(
          string("\xE3\x80\x8C") + current +
          string("\xe3\x80\x8d\xe7\x84\xa1\xe6\xb3\x95\xe5\x8a\xa0\xe5"
                 "\x85\xa5\xef\xbc\x8c\xe8\xa9\xb2\xe8\xa9\x9e\xe5\xb7"
                 "\xb2\xe7\xb6\x93\xe5\xad\x98\xe5\x9c\xa8\xe6\x96\xbc"
                 "\xe8\xb3\x87\xe6\x96\x99\xe5\xba\xab\xe4\xb8\xad"));
    else if (loaderService->locale() == "zh_CN" ||
             loaderService->locale() == "zh-Hans")
      composingText->showToolTip(
          string("\xE2\x80\x9C") + current +
          string("\xE2\x80\x9D\xe6\x97\xa0\xe6\xb3\x95\xe5\x8a\xa0\xe5"
                 "\x85\xa5\xef\xbc\x8c\xe8\xaf\xa5\xe8\xa9\x9e\xe5\xb7"
                 "\xb2\xe7\xb6\x93\xe5\xad\x98\xe5\x9c\xa8\xe4\xba\x8e"
                 "\xe6\x95\xb0\xe6\x8d\xae\xe5\xba\x93\xe4\xb8\xad"));
    else
      composingText->showToolTip(
          string("Cannot add \"") + current +
          string("\". It may already exist in the database."));
  }

  refreshComposingText(composingText);
  return true;
}

// A tone key with nothing typed yet re-tones the syllable before the cursor,
// so a wrong tone needs no Backspace; false leaves the key to start a reading.
bool OVIMSmartMandarinContext::retonePreviousSyllable(
    char keyCode, StringFilter* filter, OVLoaderService* loaderService) {
  if (!m_module->m_cfgToneKeyReplacesPreviousTone || !m_BPMFReading.isEmpty() ||
      m_cursor <= m_senshu.cursorLeftBound())
    return false;

  BopomofoReadingBuffer probe(m_BPMFReading);
  probe.combineKey(keyCode);
  if (!probe.hasToneMarkerOnly()) return false;

  const string previous = m_senshu.queryBlockAt(m_cursor - 1);
  // readings are two-character blocks; punctuation and passthru are longer
  if (previous.size() != 2) return false;
  const BPMF syllable = BPMF::FromAbsoluteOrderString(previous);
  if (!syllable.hasConsonant() && !syllable.hasMiddleVowel() &&
      !syllable.hasVowel())
    return false;

  const BPMF retoned(
      (syllable.consonantComponent() | syllable.middleVowelComponent() |
       syllable.vowelComponent()) |
      probe.syllable().toneMarkerComponent());
  const string qstring = retoned.absoluteOrderString();
  if (retoned == syllable) return true;
  if (!m_module->m_LM->isInDictionary(qstring, true, filter)) {
    loaderService->beep();
    return true;
  }

  // removing the block drops the break before it; put it back
  const bool brokeBefore = m_senshu.hasForcedBreakAt(m_cursor - 1);
  m_senshu.deleteAt(m_cursor - 1, filter);
  if (!m_senshu.insertAt(m_cursor - 1, qstring, filter))
    m_senshu.insertAt(m_cursor - 1, previous, filter);
  if (brokeBefore) m_senshu.restoreForcedBreakAt(m_cursor - 1);
  // the tracker's last syllable is no longer on screen
  CHIAKEY_TYPING_LOG(m_typingRepairTracker.interrupt();)
  return true;
}

void OVIMSmartMandarinContext::showCandidatePanel(
    const vector<string>& candidates, OVCandidateService* candidateService,
    OVLoaderService* loaderService) {
  OVOneDimensionalCandidatePanel* panel =
      candidateService->useOneDimensionalCandidatePanel();
  OVCandidateList* candidateList = panel->candidateList();
  candidateList->setCandidates(candidates);
  OVKeyVector nextPageKeys = panel->defaultNextPageKeys();
  OVKeyVector previousPageKeys = panel->defaultPreviousPageKeys();
  nextPageKeys.push_back(
      loaderService->makeOVKey('>', false, false, false, true));
  previousPageKeys.push_back(
      loaderService->makeOVKey('<', false, false, false, true));
  panel->setNextPageKeys(nextPageKeys);
  panel->setPreviousPageKeys(previousPageKeys);

  if (m_module->m_cfgCandidateSelectionKeys.size()) {
    panel->setCandidateKeys(m_module->m_cfgCandidateSelectionKeys,
                            loaderService);
    panel->setCandidatesPerPage(
        m_module->m_cfgCandidateSelectionKeys.size());
  } else {
    const BopomofoKeyboardLayout* layout =
        BopomofoKeyboardLayout::LayoutForName(
            m_module->m_cfgKeyboardLayout);

    if (layout == BopomofoKeyboardLayout::HsuLayout()) {
      panel->setCandidateKeys("asdfzxcv", loaderService);
      panel->setCandidatesPerPage(8);
    } else if (layout == BopomofoKeyboardLayout::ETen26Layout()) {
      panel->setCandidateKeys("asdfjkl;", loaderService);
      panel->setCandidatesPerPage(8);
    } else {
      panel->setCandidateKeys("12345678", loaderService);
      panel->setCandidatesPerPage(8);
    }
  }

  panel->updateDisplay();
  panel->show();
  panel->yieldToCandidateEventHandler();
}

// Ctrl+/ turns the readings before the cursor into the characters they build.
bool OVIMSmartMandarinContext::handleComposeByComponentsKey(
    const OVKey* key, OVTextBuffer* composingText,
    OVCandidateService* candidateService, OVLoaderService* loaderService) {
  if (!OVIMMandarinIsComposeByComponentsKey(key) || m_markMode ||
      !m_BPMFReading.isEmpty() || composingText->isEmpty())
    return false;

  // open only for the lookup: on Windows an open file blocks the installer
  const unique_ptr<OVSQLiteConnection> db(
      m_module->m_compositionsPath.empty()
          ? 0
          : OVSQLiteConnection::OpenReadOnly(m_module->m_compositionsPath));
  set<string> seen;
  vector<string> candidates;
  vector<string> readings;
  // the longest run first: 木木木 means 森 before its last two mean 林
  for (size_t blocks = 4; blocks >= 2; --blocks) {
    if (m_cursor < m_senshu.cursorLeftBound() + blocks) continue;
    string query;
    for (size_t i = m_cursor - blocks; i < m_cursor; ++i) {
      const string block = m_senshu.queryBlockAt(i);
      // readings are two-character blocks; punctuation and passthru are longer
      if (block.size() != 2) {
        query.clear();
        break;
      }
      query += block;
    }
    if (query.empty()) continue;
    vector<ComponentComposition> found = m_module->compositionsForKey(db.get(), query);
    for (ComponentComposition& composition : found) {
      if (!OVIMMandarinCanShowComposition(
              loaderService->encodingService(),
              m_module->m_cfgUseCharactersSupportedByEncoding,
              composition.text) ||
          !seen.insert(composition.text).second)
        continue;
      composition.blocks = blocks;
      m_compositions.push_back(composition);
      candidates.push_back(composition.text);
      readings.push_back(
          OVIMMandarinReadingsOfCharacter(db.get(), composition.text));
    }
  }

  if (candidates.empty()) {
    loaderService->beep();
    return true;
  }
  showCandidatePanel(candidates, candidateService, loaderService);
  candidateService->useOneDimensionalCandidatePanel()->setCandidatePrompts(
      readings);
  return true;
}

bool OVIMSmartMandarinContext::handleQuickUserUnigramKey(
    const OVKey* key, OVTextBuffer* composingText,
    OVLoaderService* loaderService) {
  if (!key->isCtrlPressed() || key->isAltPressed() || key->isOptPressed() ||
      key->isCommandPressed() || key->isShiftPressed()) {
    return false;
  }

  string keyString = key->receivedString();
  if (keyString.size() != 1 && key->keyCode() >= '1' && key->keyCode() <= '9') {
    keyString = string(1, static_cast<char>(key->keyCode()));
  }

  if (keyString.size() != 1 || keyString[0] < '1' || keyString[0] > '9') {
    return false;
  }

  if (!m_BPMFReading.isEmpty() || composingText->isEmpty()) {
    return false;
  }

  const size_t phraseLength = keyString[0] - '0';
  if (m_cursor < m_senshu.cursorLeftBound() + phraseLength) {
    loaderService->beep();
    return true;
  }

  const size_t from = m_cursor - phraseLength;
  return addUserUnigram(from, m_cursor, composingText, loaderService);
}

bool OVIMSmartMandarinContext::handleKey(OVKey* key, OVTextBuffer* readingText,
                                         OVTextBuffer* composingText,
                                         OVCandidateService* candidateService,
                                         OVLoaderService* loaderService) {
  OVSQLiteReadBatch readBatch(m_module->m_LM ? m_module->m_LM->connection()
                                             : 0);
  OVIMSmartMandarinStringFilter filter(
      m_module->m_cfgUseCharactersSupportedByEncoding,
      loaderService->encodingService());

  composingText->clearToolTip();
  m_completions.clear();
  m_compositions.clear();
  m_completionShiftCyclePending = false;

  string backtickQuery;
  if (m_backtickPending) {
    unsigned int code = key->keyCode();
    if (code == OVKeyCode::LeftShift || code == OVKeyCode::RightShift) {
      return true;
    }

    m_backtickPending = false;
    readingText->clear();
    readingText->updateDisplay();

    if (code == OVKeyCode::Esc || code == OVKeyCode::Backspace) {
      return true;
    }

    string text;
    bool replayBacktick = code == '`' && !key->isShiftPressed() &&
                          !key->isCombinedFunctionKey();
    if (code == OVKeyCode::Space && !key->isCombinedFunctionKey()) {
      text = "`";
    } else if (!replayBacktick && !key->isDirectTextKey()) {
      text = OVIMMandarinBacktickPunctuationForKey(key);
    }

    if (text.size()) {
      backtickQuery = string("_passthru_") + text + " ";
    } else if (!replayBacktick) {
      // the key still does what it would have done; the beep marks the lost `
      loaderService->beep();
      // with nothing left to edit it would go to the app, though it was ours
      if (!key->receivedString().size() && composingText->isEmpty()) {
        return true;
      }
    }
  } else if (m_module->m_cfgBacktickPunctuationPrefix &&
             key->keyCode() == '`' && !key->isShiftPressed() &&
             !key->isCombinedFunctionKey() && !key->isCapsLockOn() &&
             !key->isDirectTextKey() && m_BPMFReading.isEmpty() &&
             !m_markMode && !m_BPMFReading.isValidKey('`')) {
    m_backtickPending = true;
    readingText->setText("`");
    readingText->updateDisplay();
    return true;
  }

  if (0) {
    loaderService->logger("OVIMSmartMandarinContext")
        << "key code: " << key->keyCode()
        << (key->isCtrlPressed() ? ", ctrl" : "")
        << (key->isAltPressed() ? ", alt" : "")
        << (key->isOptPressed() ? ", opt" : "")
        << (key->isCommandPressed() ? ", cmd" : "")
        << (key->isCombinedFunctionKey() ? ", combied" : "") << endl;
  }

  // if it's non-printable key and the composing text is empty, we return the
  // event
  if (!key->receivedString().size() && readingText->isEmpty() &&
      composingText->isEmpty()) {
    return false;
  }

  // flush cache key
  if ((key->receivedString() == "2") && key->isCtrlPressed() &&
      readingText->isEmpty() && composingText->isEmpty()) {
    m_module->m_cacheFlushKeyCounter++;

    if (m_module->m_cacheFlushKeyCounter > 10) {
      m_module->m_cacheFlushKeyCounter = 0;
      m_module->m_LM->flushCache();

      if (m_module->m_LM->flushUserCache()) {
        m_module->m_LM->saveUserBigramCacheAndCandidateOverrideCache(true, true);
        composingText->showToolTip("All caches flushed.");
      } else {
        // The user tables were left alone -- almost always because the Phrase
        // Editor holds its editing lock -- so saying otherwise would be a lie.
        composingText->showToolTip(
            "Query caches flushed; personal learning kept (in use elsewhere).");
      }
    }
    return false;
  } else {
    m_module->m_cacheFlushKeyCounter = 0;
  }

  if (handleQuickUserUnigramKey(key, composingText, loaderService)) {
    return true;
  }

  if (handleComposeByComponentsKey(key, composingText, candidateService,
                                   loaderService))
    return true;

  bool capsLockFilter = true;

#if defined(__APPLE__)
  capsLockFilter = !key->isCapsLockOn();
#endif

  bool ctrlOptX =
      capsLockFilter &&
      (key->isCtrlPressed() && (key->isOptPressed() || key->isAltPressed()) &&
       key->isPrintable());
  bool ctrl0or1 =
      capsLockFilter &&
      ((key->receivedString() == "0" || key->receivedString() == "1") &&
       key->isCtrlPressed());
  bool ctrlX = capsLockFilter &&
               (key->isCtrlPressed() && key->isPrintable() && !ctrl0or1);
  bool punctuationListLongJump = false;

  // if (ctrlOptX || ctrl0or1) {
  //  loaderService->logger("SmartMandarin") << "Typed CTRL-OPT-x or
  //  CTRL-0/CTRL-1" << endl;
  // }

  // filter out combined function keys
  if (key->isCombinedFunctionKey() && !(ctrlOptX || ctrl0or1 || ctrlX)) {
    if (readingText->isEmpty() && composingText->isEmpty())
      return false;
    else {
      loaderService->beep();
      return true;
    }
  }

  if ((!key->keyCode() || key->isDirectTextKey()) &&
      key->receivedString().size()) {
    if (readingText->isEmpty() && composingText->isEmpty()) {
      composingText->setText(key->receivedString());
      composingText->commitAsTextSegment();
      return true;
    } else {
      m_BPMFReading.clear();
      readingText->clear();
      readingText->updateDisplay();
    }
  }

  unsigned int keyCode = 0;
  bool translatedCandidateKey = false;

  bool readingOnly = false;
  bool shouldCompose = false;
  bool shouldCommitReadingIfNoCandidate = false;
  bool shouldCommit = false;
  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "cursor before: " <<
  // m_cursor << endl;

  const bool isReadingKey =
      backtickQuery.empty() &&
      m_BPMFReading.isValidKey(key->keyCode()) && !key->isCapsLockOn() &&
      !key->isNumLockOn() && !key->isDirectTextKey() &&
      !OVIMSmartMandarinShouldCommitShiftedLetter(key) &&
      !(ctrlOptX || ctrl0or1 || ctrlX);

#if CHIAKEY_TYPING_LOGS
  const bool trackTypingRepairs = updateTypingRepairSink(loaderService);
  updateSentenceLogSink(loaderService);
  // Keys that can still finish a repair; the rest end it.
  const bool composesReading =
      !m_BPMFReading.isEmpty() && (key->keyCode() == OVKeyCode::Space ||
                                   key->keyCode() == OVKeyCode::Return ||
                                   key->keyCode() == OVKeyCode::Down);
  if (!isReadingKey && !composesReading &&
      key->keyCode() != OVKeyCode::Backspace &&
      key->keyCode() != OVKeyCode::Esc)
    m_typingRepairTracker.interrupt();
#endif

  if (backtickQuery.size()) {
    bool composingBufferEmpty = composingText->isEmpty();
    if (m_senshu.insertAt(m_cursor, backtickQuery, &filter)) {
      m_cursor++;
      if (composingBufferEmpty) {
        m_senshu.update();
        shouldCommit = true;
      }
    } else {
      loaderService->beep();
    }
  } else if (isReadingKey && retonePreviousSyllable(key->keyCode(), &filter,
                                                    loaderService)) {
    m_markMode = false;
  } else if (isReadingKey) {
    // composing can commit the head of the buffer and leave the mark past its end
    m_markMode = false;
    CHIAKEY_TYPING_LOG(const BPMF readingBefore = m_BPMFReading.syllable();)
    m_BPMFReading.combineKey(key->keyCode());
    CHIAKEY_TYPING_LOG(m_typingRepairTracker.readingKey(
        key->keyCode(), readingBefore, m_BPMFReading.syllable());)
    if (m_BPMFReading.hasToneMarker())
      shouldCompose = true;
    else
      readingOnly = true;
  }

  // @pinyin
  // if (key->keyCode() >= 'a' && key->keyCode() <= 'z') {
  //     shouldCompose = true;
  // }
  // @pinyin
  else {
    // mark mode processing
    if (m_BPMFReading.isEmpty() && key->isShiftPressed() &&
        (key->keyCode() == OVKeyCode::Left ||
         key->keyCode() == OVKeyCode::Right ||
         key->keyCode() == OVKeyCode::Home ||
         key->keyCode() == OVKeyCode::End)) {
      // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "SHIFT MODE" << endl;

      if (!m_markMode) {
        m_markMode = true;
        m_markCursor = m_cursor;
      }

      if (key->keyCode() == OVKeyCode::Right)
        m_cursor++;
      else if (key->keyCode() == OVKeyCode::Left)
        m_cursor--;
      else if (key->keyCode() == OVKeyCode::Home)
        m_cursor = m_senshu.cursorLeftBound();
      else if (key->keyCode() == OVKeyCode::End)
        m_cursor = m_senshu.cursorRightBound();

      if (m_markCursor > m_cursor && m_markCursor - m_cursor > 6)
        m_cursor = m_markCursor - 6;
      if (m_markCursor < m_cursor && m_markCursor - m_cursor < -6)
        m_cursor = m_markCursor + 6;

      if (m_cursor < m_senshu.cursorLeftBound())
        m_cursor = m_senshu.cursorLeftBound();
      if (m_cursor > m_senshu.cursorRightBound())
        m_cursor = m_senshu.cursorRightBound();

      size_t from = m_markCursor;
      size_t to = m_cursor;

      if (from > to) swap(from, to);

      composingText->clear();
      composingText->setText(m_senshu.composedString());
      composingText->setCursorPosition(m_cursor - m_senshu.cursorLeftBound());

      if (!(to - from)) {
        m_markMode = false;
        loaderService->beep();
      } else {
        string current = m_senshu.currentlyMarkedUnigram(from, to);

        from -= m_senshu.cursorLeftBound();
        to -= m_senshu.cursorLeftBound();
        composingText->setHighlightMark(
            OVTextBuffer::RangePair(from, to - from));

        if (loaderService->locale() == "zh_TW" ||
            loaderService->locale() == "zh-Hant")
          composingText->showToolTip(
              string("\xe6\xad\xa3\xe5\x9c\xa8\xe9\x81\xb8\xe5\x8f\x96\xe5\xad"
                     "\x97\xe8\xa9\x9e\xe7\xb5\x84\xef\xbc\x9a") +
              current + string("\xef\xbc\x8c\xe8\xab\x8b\xe6\x8c\x89") +
              string("ENTER\xe9\x8d\xb5\xe5\x8a\xa0\xe5\x85\xa5\xe8\xb3\x87\xe6"
                     "\x96\x99\xe5\xba\xab"));
        else if (loaderService->locale() == "zh_CN" ||
                 loaderService->locale() == "zh-Hans")
          composingText->showToolTip(
              string("\xe6\xad\xa3\xe5\x9c\xa8\xe9\x80\x89\xe5\x8f\x96\xe5\xad"
                     "\x97\xe8\xaf\x8d\xe7\xbb\x84\xef\xbc\x9a") +
              current + string("\xef\xbc\x8c\xe8\xaf\xb7\xE6\x8C\x89") +
              string("ENTER\xe9\x94\xae\xe5\x8a\xa0\xe5\x85\xa5\xe6\x95\xb0\xe6"
                     "\x8d\xae\xe5\xba\x93"));
        else
          composingText->showToolTip(
              string("Currently marked: \"") + current +
              string("\", press ENTER to add into the database."));
      }
      composingText->updateDisplay();
      return true;
    } else {
      if (m_markMode && key->keyCode() == OVKeyCode::Return) {
        m_markMode = false;

        size_t from = m_markCursor;
        size_t to = m_cursor;

        if (from > to) swap(from, to);

        return addUserUnigram(from, to, composingText, loaderService);
      }

      if (m_markMode && (key->keyCode() == OVKeyCode::Esc ||
                         key->keyCode() == OVKeyCode::Left ||
                         key->keyCode() == OVKeyCode::Right)) {
        m_markMode = false;
        composingText->clear();
        composingText->setText(m_senshu.composedString());
        composingText->setCursorPosition(m_cursor -
                                         m_senshu.cursorLeftBound());
        composingText->updateDisplay();
        return true;
      }

      if (m_markMode) {
        loaderService->beep();
        m_cursor = m_markCursor;
        m_markMode = false;
      }
    }

    keyCode = key->keyCode();

    if (keyCode == OVKeyCode::Space) {
      if (m_module->m_cfgShowCandidateListWithSpace &&
          m_BPMFReading.isEmpty() && !key->isCapsLockOn()) {
        keyCode = OVKeyCode::Down;
      } else {
        if (!m_BPMFReading.isEmpty()) {
          shouldCompose = true;
          shouldCommitReadingIfNoCandidate = true;
        }
      }
    } else if (keyCode == 'q') {
      // translates q key if in Hsu layout
      const BopomofoKeyboardLayout* layout =
          BopomofoKeyboardLayout::LayoutForName(m_module->m_cfgKeyboardLayout);
      if (layout == BopomofoKeyboardLayout::HsuLayout()) {
        if (!key->isCapsLockOn() && !key->isShiftPressed() &&
            !key->isDirectTextKey() && !composingText->isEmpty()) {
          keyCode = OVKeyCode::Down;
          translatedCandidateKey = true;
        }
      }
    }

    switch (keyCode) {
      case OVKeyCode::Home:
      case OVKeyCode::End:
        if (!m_BPMFReading.isEmpty()) {
          loaderService->beep();
        } else {
          if (composingText->isEmpty()) return false;

          if (key->keyCode() == OVKeyCode::Home) {
            if (m_cursor > m_senshu.cursorLeftBound())
              m_cursor = m_senshu.cursorLeftBound();
            else
              loaderService->beep();
          } else {
            if (m_cursor < m_senshu.cursorRightBound())
              m_cursor = m_senshu.cursorRightBound();
            else
              loaderService->beep();
          }
        }
        break;
      case OVKeyCode::Left:
      case OVKeyCode::Right:
        if (!m_BPMFReading.isEmpty()) {
          loaderService->beep();
        } else {
          if (composingText->isEmpty()) return false;

          if (key->keyCode() == OVKeyCode::Left) {
            if (m_cursor > m_senshu.cursorLeftBound())
              m_cursor--;
            else
              loaderService->beep();
          } else {
            if (m_cursor < m_senshu.cursorRightBound())
              m_cursor++;
            else
              loaderService->beep();
          }
        }
        break;

      case OVKeyCode::Tab:
        if (key->isShiftPressed()) return false;
        if (!m_BPMFReading.isEmpty()) {
          loaderService->beep();
        } else {
          if (composingText->isEmpty()) return false;

          if (!m_senshu.toggleForcedBreakAt(m_cursor, &filter)) {
            loaderService->beep();
          }
        }
        break;

      // case OVKeyCode::Space:
      case OVKeyCode::Return:
      case OVKeyCode::Down:
      CallForthCandidateWindow:
        if (!m_BPMFReading.isEmpty()) {
          shouldCompose = true;
          if (key->keyCode() == OVKeyCode::Return) {
            shouldCommitReadingIfNoCandidate = true;
          }
        } else if (!composingText->isEmpty()) {
          if (key->keyCode() == OVKeyCode::Return) {
            shouldCommit = true;
          } else if (key->keyCode() == OVKeyCode::Space ||
                     key->keyCode() == OVKeyCode::Down ||
                     punctuationListLongJump || translatedCandidateKey) {
            // we use the original key code to determine the key

            size_t candidateCursor = m_cursor;
            // a symbol just typed is behind the cursor, wherever that is
            if (!m_module->m_cfgCandidateCursorAtEndOfTargetBlock &&
                (punctuationListLongJump ||
                 candidateCursor == m_senshu.cursorRightBound()))
              candidateCursor--;

            if (m_module->m_cfgCandidateCursorAtEndOfTargetBlock &&
                candidateCursor == m_senshu.cursorLeftBound())
              candidateCursor++;

            vector<string> candidates = m_senshu.collectCandidates(
                candidateCursor,
                m_module->m_cfgCandidateCursorAtEndOfTargetBlock);

            if (candidates.size() < 2) {
              loaderService->beep();
              // the text is already shown, and going on would jump here again
              if (punctuationListLongJump) return true;
            } else {
              m_candidateTarget =
                  m_module->m_cfgCandidateCursorAtEndOfTargetBlock
                      ? candidateCursor - 1
                      : candidateCursor;
              showCandidatePanel(candidates, candidateService, loaderService);
              return true;
            }
          } else {
            loaderService->beep();
            return true;
          }
        } else {
          return false;
        }
        break;

      case OVKeyCode::Esc:
        if (!m_BPMFReading.isEmpty()) {
          CHIAKEY_TYPING_LOG(m_typingRepairTracker.readingDiscarded();)
          m_BPMFReading.clear();
        } else {
          CHIAKEY_TYPING_LOG(m_typingRepairTracker.interrupt();)
          if (!composingText->isEmpty()) {
            if (!m_module->m_cfgClearComposingTextWithEsc) {
              loaderService->beep();
              return true;
            } else {
              CHIAKEY_TYPING_LOG(m_sentenceLogTracker.discarded();)
              m_senshu.clear();
            }
          } else {
            return false;
          }
        }
        break;

      case OVKeyCode::Backspace:
        if (!m_BPMFReading.isEmpty()) {
          CHIAKEY_TYPING_LOG(m_typingRepairTracker.readingBackspace();)
          m_BPMFReading.backspace();
        } else {
          if (!composingText->isEmpty()) {
            if (m_cursor > m_senshu.cursorLeftBound()) {
              m_senshu.backspaceAt(m_cursor, &filter);
              m_cursor--;
              CHIAKEY_TYPING_LOG(m_typingRepairTracker.composedBackspace(true);)
            } else {
              CHIAKEY_TYPING_LOG(m_typingRepairTracker.composedBackspace(false);)
              loaderService->beep();
            }
          } else {
            CHIAKEY_TYPING_LOG(m_typingRepairTracker.interrupt();)
            return false;
          }
        }
        break;

      case OVKeyCode::Delete:
        if (!m_BPMFReading.isEmpty()) {
          loaderService->beep();
          return true;
        } else {
          if (!composingText->isEmpty()) {
            if (m_cursor < m_senshu.cursorRightBound()) {
              m_senshu.deleteAt(m_cursor, &filter);
            } else {
              loaderService->beep();
            }
          } else {
            return false;
          }
        }
        break;

        /*
                        case 'q':
                                {
                            const BopomofoKeyboardLayout* layout =
           BopomofoKeyboardLayout::LayoutForName(m_module->m_cfgKeyboardLayout);
                            if (layout == BopomofoKeyboardLayout::HsuLayout())
                                        {
                                                if (!key->isCapsLockOn() &&
           !key->isShiftPressed() && !key->isDirectTextKey() &&
           (!composingText->isEmpty() || !readingText->isEmpty())) { return
           true;
                                                }
                                        }
                                }
        */
      default:
        if (!m_BPMFReading.isEmpty()) {
          // ignores space (shouldCompose == true)
          if (!shouldCompose) {
            loaderService->beep();
          }
        } else {
          if (ctrlOptX || ctrl0or1 || ctrlX) {
            // handles ctrl-opt-[x] or ctrl-alt-[x]
            string queryString;
            //					loaderService->logger("debug") << "blah"
            //<< endl;

            string keyString = key->receivedString();
            if (keyString.length() > 1) {
              // if received, say full-width character
              unsigned int kc = key->keyCode();
              if (kc && kc < 128) {
                if (kc >= 'A' && kc <= 'Z') {
                  keyString = string(1, kc - 'A' + 'a');
                } else {
                  keyString = string(1, kc);
                }
              }
            }

            if (ctrlOptX) {
              queryString = string("_ctrl_opt_") + keyString;
            } else if (ctrlX) {
              queryString = string("_ctrl_") + keyString;
            } else {
              queryString = string("_punctuation_list");
            }

            if (!queryString.size()) {
              loaderService->beep();
            } else if (!m_module->m_LM->isInDictionary(queryString, true,
                                                       &filter)) {
              //						loaderService->logger("debug")
              //<< "didn't find!" << endl;

#if defined(__APPLE__)
              if (readingText->isEmpty() && composingText->isEmpty()) {
                // don't eat up ctrl keys if not a punctuation key
                return false;
              } else {
                loaderService->beep();
              }
#else
              loaderService->beep();
#endif
            } else {
              if (m_senshu.insertAt(m_cursor, queryString, &filter)) {
                m_cursor++;
                m_senshu.update();

                UnigramVector univec =
                    m_module->m_LM->findUnigrams(queryString, true, &filter);

                // see if we need to call forth composition window for now
                if (univec.size() > 1) {
                  punctuationListLongJump = true;
                }
              }
            }
          } else {
            bool composingBufferEmpty = composingText->isEmpty();

            string prefix = "_punctuation_";
            string punctuation;
            bool found = false;
            bool byPassPunctuation =
                (key->isCapsLockOn() || key->isDirectTextKey() ||
                 !key->keyCode());

            if (!byPassPunctuation) {
              vector<string> punctuationQueries =
                  OVIMMandarinPunctuationQueriesForKey(currentKeyboardLayout(),
                                                       key);
              for (vector<string>::const_iterator iter =
                       punctuationQueries.begin();
                   iter != punctuationQueries.end(); ++iter) {
                if (!m_module->m_LM->isInDictionary(*iter, true, &filter))
                  continue;

                punctuation = *iter;
                found = true;
                break;
              }
            }

            string keystr = key->receivedString();
            if (!found && keystr.size()) {

              if (keystr.size() == 1 &&
                  (key->isCapsLockOn() || key->isShiftPressed())) {
                char c = keystr[0];

                if (key->isShiftPressed()) {
                  if (m_module->m_cfgShiftKeyAlwaysCommitUppercaseCharacters)
                    c = toupper(c);
                  else
                    c = tolower(c);
                } else if (key->isCapsLockOn()) {
                  c = toupper(c);
                }

                keystr = string(1, c);
              }

              prefix = "_passthru_";

              if (keystr == " ") keystr = "space";

              punctuation = string("_passthru_") + keystr + " ";
              found = true;
            }

            if (!found) {
              loaderService->beep();
            } else {
              string inserted;
              if (prefix == "_punctuation_") {
                m_senshu.setPunctuationWidth(m_module->m_cfgPunctuationWidth);
                // the query ends with the character the key typed
                inserted = m_senshu.insertPunctuationAt(
                    m_cursor, punctuation, punctuation[punctuation.size() - 1],
                    &filter);
                // keeps prefix so it stays composing like the lexicon's form
                if (inserted.size()) punctuation = inserted;
              } else if (m_senshu.insertAt(m_cursor, punctuation, &filter)) {
                inserted = punctuation;
              }

              if (inserted.size()) {
                m_cursor++;

                UnigramVector univec =
                    m_module->m_LM->findUnigrams(punctuation, true, &filter);
                if (composingBufferEmpty && univec.size() == 1) {
                  m_senshu.update();
                  m_senshu.logStats(loaderService);

                  if (prefix != "_punctuation_") shouldCommit = true;
                }
              } else {
                loaderService->beep();
              }
            }
          }
        }
    }  // switch
  }

  if (shouldCommit) {
    CHIAKEY_TYPING_LOG(m_sentenceLogTracker.committed(m_senshu.onScreenWords());
                       m_module->flushSentenceLog(true);)
    vector<string> textSegments = m_senshu.composedStringAsTextSegments();
    for (vector<string>::const_iterator tsiter = textSegments.begin();
         tsiter != textSegments.end(); ++tsiter) {
      composingText->setText(*tsiter);
      composingText->commitAsTextSegment();
    }

    m_senshu.clear();
    m_cursor = m_senshu.cursorLeftBound();
    m_markMode = false;
    m_markCursor = m_cursor;
    return true;
  }

  if (shouldCompose) {
    string BPMFQueryString = m_BPMFReading.syllable().absoluteOrderString();
    if (shouldCommitReadingIfNoCandidate &&
        (OVIMSmartMandarinReadingShouldComposeAsPassthrough(m_BPMFReading) ||
         !m_module->m_LM->isInDictionary(BPMFQueryString, true, &filter))) {
      BPMFQueryString = string("_passthru_") + m_BPMFReading.composedString() +
                        string(" ");
    }

    if (m_senshu.insertAt(m_cursor, BPMFQueryString, &filter)) {
      m_cursor++;
#if CHIAKEY_TYPING_LOGS
      if (trackTypingRepairs) {
        const BPMF syllable = m_BPMFReading.syllable();
        m_typingRepairTracker.syllableComposed(
            syllable, key->keyCode() == OVKeyCode::Space,
            m_module->m_LM->isInDictionary(syllable.absoluteOrderString(),
                                           true, &filter));
        m_module->flushTypingRepairs(true);
      }
#endif
      m_BPMFReading.clear();
    }
    // @pinyin
    // if (m_senshu.insertAt(m_cursor, key->receivedString())) {
    //     m_cursor++;
    // }
    // @pinyin
    else
      loaderService->beep();
  }

  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "cursor after: " <<
  // m_cursor << endl;

  if (!readingOnly) {
    m_senshu.update();
    m_senshu.logStats(loaderService);

    if (m_cursor < m_senshu.cursorLeftBound())
      m_cursor = m_senshu.cursorLeftBound();

    if (m_cursor > m_senshu.cursorRightBound())
      m_cursor = m_senshu.cursorRightBound();

#if CHIAKEY_TYPING_LOGS
    // deleted down to nothing: whatever comes next is another sentence
    if (m_senshu.cursorRightBound() <= m_senshu.cursorLeftBound() &&
        m_BPMFReading.isEmpty())
      m_sentenceLogTracker.discarded();
#endif
  }

  // comment out the two lines below for Pinyin
  readingText->setText(m_BPMFReading.composedString());
  readingText->updateDisplay();

  composingText->clear();

  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "Cursor bound: " <<
  // m_senshu.cursorRightBound() << endl;
  if (m_BPMFReading.isEmpty() &&
      m_senshu.cursorRightBound() >
          (m_module->m_cfgComposingTextBufferSize + 1) /* 31 */) {
    // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "popping" << endl;

    string popped;
    string nextComposed;
    bool continuePop;

    // we need to pop up the half-width spaces that come after the popped-up
    // chars, otherwise some Windows app (e.g. Outlook Express) will act with
    // quirks (e.g. repeated commit of present composing buffer)
    do {
      continuePop = false;
#if CHIAKEY_TYPING_LOGS
      const SentenceWords before = m_senshu.onScreenWords();
#endif
      pair<bool, string> shifted = m_senshu.shift();
      if (!shifted.first) break;
      popped += shifted.second;
#if CHIAKEY_TYPING_LOGS
      if (before.size()) {
        SentenceWord head = before[0];
        head.text = shifted.second;
        m_sentenceLogTracker.shifted(head);
      }
#endif
      if (m_cursor != m_senshu.cursorLeftBound()) {
        const size_t shiftedLength =
            OVUTF8Helper::SplitStringByCodePoint(shifted.second).size();
        const size_t cursorOffset = m_cursor - m_senshu.cursorLeftBound();
        m_cursor = shiftedLength >= cursorOffset ? m_senshu.cursorLeftBound()
                                                 : m_cursor - shiftedLength;
      }
      m_senshu.update();
      m_senshu.logStats(loaderService);

      nextComposed = m_senshu.composedString();
      if (nextComposed.size()) {
        if (nextComposed[0] == ' ') {
          continuePop = true;
        }
      }
    } while (continuePop);

    composingText->setText(popped);
    composingText->commitAsTextSegment();
  }

  vector<pair<size_t, size_t> > wordsegs = m_senshu.wordSegments();
  // for (vector<pair<size_t, size_t> >::iterator vpiter = wordsegs.begin() ;
  // vpiter != wordsegs.end() ; ++vpiter) {
  //     cerr << "word seg: (" << (*vpiter).first << ", " << (*vpiter).second <<
  //     ")" << endl;
  // }

  composingText->setText(m_senshu.composedString());
  composingText->setCursorPosition(m_cursor - m_senshu.cursorLeftBound());
  composingText->setWordSegments(wordsegs);
  composingText->updateDisplay();

  refreshPhraseCompletion(composingText, candidateService, loaderService);

  // a full buffer may have committed the symbol already
  if (punctuationListLongJump && m_cursor > m_senshu.cursorLeftBound()) {
    goto CallForthCandidateWindow;
  }

  return true;
}

void OVIMSmartMandarinContext::candidateCanceled(
    OVCandidateService* candidateService, OVTextBuffer* readingText,
    OVTextBuffer* composingText, OVLoaderService* loaderService) {
  composingText->clearToolTip();
  m_compositions.clear();
  if (!m_completions.empty()) {
    m_completionDismissedText =
        m_senshu.composedString() + m_BPMFReading.composedString();
    m_completions.clear();
    m_completionShiftCyclePending = false;
  }
}

bool OVIMSmartMandarinContext::candidateSelected(
    OVCandidateService* candidateService, const string& text, size_t index,
    OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVLoaderService* loaderService) {
  OVSQLiteReadBatch readBatch(m_module->m_LM ? m_module->m_LM->connection()
                                             : 0);
  if (!m_compositions.empty()) {
    OVIMSmartMandarinStringFilter filter(
        m_module->m_cfgUseCharactersSupportedByEncoding,
        loaderService->encodingService());
    const vector<ComponentComposition> compositions = m_compositions;
    m_compositions.clear();
    if (index < compositions.size() && m_cursor >= compositions[index].blocks &&
        m_senshu.composeBlocks(m_cursor - compositions[index].blocks,
                                 compositions[index], &filter)) {
      m_cursor -= compositions[index].blocks - 1;
      refreshComposingText(composingText);
      refreshPhraseCompletion(composingText, candidateService, loaderService);
    } else {
      loaderService->beep();
    }
    CHIAKEY_TYPING_LOG(updateTypingRepairSink(loaderService);
                       m_typingRepairTracker.interrupt());
    return true;
  }
  if (!m_completions.empty()) {
    OVIMSmartMandarinStringFilter filter(
        m_module->m_cfgUseCharactersSupportedByEncoding,
        loaderService->encodingService());
#if CHIAKEY_TYPING_LOGS
    updateSentenceLogSink(loaderService);
    m_sentenceLogTracker.beforePick(m_senshu.onScreenWords());
    const size_t pickedAt = m_cursor - m_senshu.cursorLeftBound();
#endif
    if (index < m_completions.size() &&
        m_senshu.acceptPhraseCompletion(m_completions[index], &filter)) {
#if CHIAKEY_TYPING_LOGS
      m_sentenceLogTracker.picked("completion", pickedAt, index,
                                  m_completions[index].phrase.current);
#endif
      m_BPMFReading.clear();
      readingText->clear();
      readingText->updateDisplay();
      m_cursor = m_senshu.cursorRightBound();
      refreshComposingText(composingText);
    } else {
      loaderService->beep();
    }
    m_completions.clear();
    m_completionShiftCyclePending = false;
    CHIAKEY_TYPING_LOG(updateTypingRepairSink(loaderService);
                       m_typingRepairTracker.interrupt());
    return true;
  }
#if CHIAKEY_TYPING_LOGS
  if (updateTypingRepairSink(loaderService))
    m_typingRepairTracker.candidatePicked(index);
  updateSentenceLogSink(loaderService);
  m_sentenceLogTracker.beforePick(m_senshu.onScreenWords());
  m_sentenceLogTracker.picked("candidate",
                              m_cursor - m_senshu.cursorLeftBound(), index,
                              text);
#endif
  m_senshu.setPunctuationWidth(m_module->m_cfgPunctuationWidth);
  size_t newCursorPosition =
      m_senshu.chooseCandidate(index, true, !loaderService->secureInputMode());
  composingText->setText(m_senshu.composedString());

  // if it's New Phonetic style, we move the cursor
  if (!m_module->m_cfgCandidateCursorAtEndOfTargetBlock) {
    m_cursor = newCursorPosition;
  }

  if (m_cursor < m_senshu.cursorLeftBound())
    m_cursor = m_senshu.cursorLeftBound();

  if (m_cursor > m_senshu.cursorRightBound())
    m_cursor = m_senshu.cursorRightBound();

  composingText->setCursorPosition(m_cursor - m_senshu.cursorLeftBound());
  vector<pair<size_t, size_t> > wordsegs = m_senshu.wordSegments();
  composingText->setWordSegments(wordsegs);

  composingText->updateDisplay();
  composingText->clearToolTip();
  refreshPhraseCompletion(composingText, candidateService, loaderService);
  return true;
}

bool OVIMSmartMandarinContext::candidateNonPanelKeyReceived(
    OVCandidateService* candidateService, const OVKey* key,
    OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVLoaderService* loaderService) {
  if (m_completions.empty()) {
    if (key->keyCode() != OVKeyCode::Backspace || key->isCombinedFunctionKey())
      return false;
    candidateService->useOneDimensionalCandidatePanel()->reset();
    // Ctrl+/ lists what the characters before the cursor build
    if (m_compositions.empty()) m_cursor = m_candidateTarget + 1;
    OVKey deleteKey = *key;
    return handleKey(&deleteKey, readingText, composingText, candidateService,
                     loaderService);
  }
  OVOneDimensionalCandidatePanel* panel =
      candidateService->useHorizontalCandidatePanel();
  if ((key->keyCode() == OVKeyCode::LeftShift ||
       key->keyCode() == OVKeyCode::RightShift) && !key->isShiftPressed()) {
    if (!m_completionShiftCyclePending) return true;
    if (key->isCtrlPressed() || key->isOptPressed() || key->isAltPressed() ||
        key->isCommandPressed() || key->isCapsLockOn()) {
      m_completionShiftCyclePending = false;
      return true;
    }
    const size_t index = panel->currentHightlightIndex();
    PhraseCompletion completion = m_completions[index];
    panel->reset();
    m_completions.clear();
    m_completionShiftCyclePending = false;
    OVIMSmartMandarinStringFilter filter(
        m_module->m_cfgUseCharactersSupportedByEncoding,
        loaderService->encodingService());
#if CHIAKEY_TYPING_LOGS
    updateSentenceLogSink(loaderService);
    m_sentenceLogTracker.beforePick(m_senshu.onScreenWords());
    const size_t pickedAt = m_cursor - m_senshu.cursorLeftBound();
#endif
    if (!m_senshu.acceptPhraseCompletion(completion, &filter)) {
      loaderService->beep();
      return true;
    }
#if CHIAKEY_TYPING_LOGS
    m_sentenceLogTracker.picked("completion", pickedAt, index,
                                completion.phrase.current);
#endif
    m_BPMFReading.clear();
    readingText->clear();
    readingText->updateDisplay();
    m_cursor = m_senshu.cursorRightBound();
    refreshComposingText(composingText);
    // Commit through the usual key path so text segments and output filters
    // behave exactly as they do for Enter.
    OVKey commitKey = loaderService->makeOVKey(OVKeyCode::Return);
    handleKey(&commitKey, readingText, composingText, candidateService,
              loaderService);
    return true;
  }
  if (key->keyCode() == OVKeyCode::Tab && key->isShiftPressed() &&
      !key->isCtrlPressed() && !key->isOptPressed() && !key->isAltPressed() &&
      !key->isCommandPressed() && !key->isCapsLockOn()) {
    m_completionShiftCyclePending = true;
    panel->setHighlightIndex((panel->currentHightlightIndex() + 1) %
                             m_completions.size());
    panel->updateDisplay();
    return true;
  }
  // Hand editing/phonetic keys back to Smart Mandarin instead of allowing the
  // candidate handler to consume arrows, Enter or tone digits.
  panel->reset();
  m_completions.clear();
  m_completionShiftCyclePending = false;
  if (key->keyCode() == OVKeyCode::Right)
    m_completionDismissedText =
        m_senshu.composedString() + m_BPMFReading.composedString();
  OVKey forwardedKey = *key;
  handleKey(&forwardedKey, readingText, composingText, candidateService,
            loaderService);
  return true;
}

OVIMSmartMandarin::OVIMSmartMandarin()
    : m_LM(0),
      m_cacheFlushKeyCounter(0)
      //    , m_BPMFDB(0)
      ,
      m_cfgCandidateCursorAtEndOfTargetBlock(
          Settings::kCandidateCursorAtEndOfTargetBlockDefault),
      m_cfgComposingTextBufferSize(Settings::kComposingTextBufferSizeDefault)
#ifndef WIN32
      ,
      m_cfgShowCandidateListWithSpace(
          Settings::kShowCandidateListWithSpaceDefault),
      m_cfgClearComposingTextWithEsc(
          Settings::kClearComposingTextWithEscDefault)
#else
      ,
      m_cfgShowCandidateListWithSpace(false),
      m_cfgClearComposingTextWithEsc(true)
#endif
      ,
      m_cfgShiftKeyAlwaysCommitUppercaseCharacters(
          Settings::kShiftKeyAlwaysCommitUppercaseCharactersDefault) {
}

OVIMSmartMandarin::~OVIMSmartMandarin() {
#if CHIAKEY_TYPING_LOGS
  flushTypingRepairs(false);
  delete m_typingRepairStore;
  flushSentenceLog(false);
  delete m_sentenceLogStore;
#endif

  if (m_LM) {
    // A loader reload deletes contexts without stopSession(), so this is the
    // only save for anything learned since the last one. Both hosts destroy
    // modules before the database service, so the connection is still live.
    m_LM->saveUserBigramCacheAndCandidateOverrideCache(true, true);
    delete m_LM;
  }

  // if (m_BPMFDB)
  //     delete m_BPMFDB;
}

vector<ComponentComposition> OVIMSmartMandarin::compositionsForKey(
    OVSQLiteConnection* db, const string& key) {
  vector<ComponentComposition> results;
  if (!db) return results;
  OVSQLiteStatementRef statement =
      db->prepare("SELECT value FROM compositions WHERE key = ?");
  if (!statement) return results;
  statement->bindTextToColumn(key, 1);
  if (statement->step() != SQLITE_ROW) return results;

  // each entry is a two-byte reading, then the character
  const string value = statement->textOfColumn(0);
  for (size_t at = 0; at + 2 < value.size();) {
    ComponentComposition composition;
    composition.qstring = value.substr(at, 2);
    at += 2;
    const size_t start = at++;
    while (at < value.size() && (value[at] & 0xc0) == 0x80) ++at;
    composition.text = value.substr(start, at - start);
    results.push_back(composition);
  }
  return results;
}

OVEventHandlingContext* OVIMSmartMandarin::createContext() {
  return new OVIMSmartMandarinContext(this);
}

const string OVIMSmartMandarin::identifier() const {
  return string(OVIMSMARTMANDARIN_IDENTIFIER);
}

const string OVIMSmartMandarin::localizedName(const string& locale) {
#ifndef _MSC_VER
  string tcname = "智慧注音";
  string scname = "智慧注音";
#else
  string tcname = "\xE6\x99\xBA\xE6\x85\xA7\xE6\xB3\xA8\xE9\x9F\xB3";
  string scname = "\xE6\x99\xBA\xE6\x85\xA7\xE6\xB3\xA8\xE9\x9F\xB3";
#endif

  if (locale == "zh_TW" || locale == "zh-Hant")
    return tcname;
  else if (locale == "zh_CN" || locale == "zh-Hans")
    return scname;
  else
    return string("Smart Mandarin");
}

bool OVIMSmartMandarin::initialize(OVPathInfo* pathInfo,
                                   OVLoaderService* loaderService) {
  OVSQLiteDatabaseService* dbService = dynamic_cast<OVSQLiteDatabaseService*>(
      loaderService->SQLiteDatabaseService());
  if (!dbService) {
    loaderService->logger(OVIMMANDARIN_IDENTIFIER)
        << "cannot obtain SQLite-backed DB service" << endl;
    return false;
  }

  // string dbPath = OVPathHelper::PathCat(pathInfo->resourcePath,
  // "OpenVanilla.db"); string dbPath = dbService->filename();
  //
  //     if (!OVPathHelper::PathExists(dbPath)) {
  //         loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "db not found: "
  //         << dbPath << endl; return false;
  //     }
  // else {
  //  loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "attempting to open: "
  //  << dbPath << endl;
  // }

  m_compositionsPath = OVPathHelper::PathCat(pathInfo->resourcePath,
                                             "ComponentCompositions.db");

  OVSQLiteConnection* lmdb = dbService->connection();

  // lmdb = OVSQLiteConnection::Open(dbPath);
  // if (!lmdb) {
  //     loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "cannot open: " <<
  //     dbPath << endl; return false;
  // }

  // A V2 lexicon has no bigrams table by design and must not be given one.
  if (lmdb->hasTable("parameters")) {
  } else if (!lmdb->hasTable("bigrams") || !lmdb->hasTable("unigrams")) {
    // The lexicon database isn't ready yet (e.g. on first launch before the
    // bundled/downloaded lexicon is in place). Instead of failing to
    // initialize -- which would mark Smart Mandarin as an unusable module, grey
    // it out in the menu, and make the loader fall back to another input method
    // such as Cangjie -- start in a degraded mode backed by empty placeholder
    // tables. Smart Mandarin then stays selectable and becomes the default;
    // once a real lexicon database is installed and the loader reloads, the
    // populated tables take over.
    loaderService->logger(OVIMMANDARIN_IDENTIFIER)
        << "required lexicon tables missing; starting in degraded mode with "
           "empty placeholder tables."
        << endl;
    if (!lmdb->hasTable("unigrams")) {
      lmdb->createTable("unigrams", "qstring, current, probability, backoff");
      lmdb->createIndexOnTable("unigrams_index", "unigrams", "qstring");
    }
    if (!lmdb->hasTable("bigrams")) {
      lmdb->createTable("bigrams", "qstring, previous, current, probability");
      lmdb->createIndexOnTable("bigrams_index", "bigrams", "qstring");
    }
  }

  //    loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "using: " << dbPath <<
  //    endl;

  OVKeyValueDataTableInterface* externalBPMFTable = 0;

  externalBPMFTable =
      loaderService->SQLiteDatabaseService()->createKeyValueDataTableInterface(
          "Mandarin-bpmf-cin");

  // dbPath = OVPathHelper::PathCat(pathInfo->resourcePath, "BPMF.db");
  // m_BPMFDB = OVSQLiteConnection::Open(dbPath);
  //
  // if (m_BPMFDB) {
  //     if (m_BPMFDB->hasTable("Manjusri-bpmf-cin")) {
  //         OVSQLiteDatabaseService* dbService =
  //         OVSQLiteDatabaseService::ServiceWithExistingConnection(m_BPMFDB);
  //         externalBPMFTable =
  //         dbService->createKeyValueDataTableInterface("Manjusri-bpmf-cin");
  //         if (externalBPMFTable)
  //             loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "using: " <<
  //             dbPath << endl;
  //     }
  // }

  if (!externalBPMFTable)
    loaderService->logger(OVIMMANDARIN_IDENTIFIER)
        << "no external BPMF table is used" << endl;

  bool useUserTable = false;

  OVDirectoryHelper::CheckDirectory(pathInfo->writablePath);

#if CHIAKEY_TYPING_LOGS
  // Opened on the first flush, so nothing is created unless logging is on.
  m_typingRepairStore = new TypingRepairStore(
      OVPathHelper::PathCat(pathInfo->writablePath, "TypingRepairLog.db"));
  m_sentenceLogStore = new SentenceLogStore(
      OVPathHelper::PathCat(pathInfo->writablePath, "TypingSentenceLog.db"),
      CHIAKEY_BUILD_COMMIT);
#endif

  string dbPath;
  dbPath =
      OVPathHelper::PathCat(pathInfo->writablePath, "SmartMandarinUserData.db");
  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "attempting to open " <<
  // dbPath << endl;

  OVSQLiteConnection* userDB = OVSQLiteConnection::Open(dbPath);
  // another process saving right now would otherwise turn learning off here
  if (userDB) userDB->setBusyTimeout(1000);

  // attempt to open the DB clear, if it's readable, we must rekey it
  //     if (userDB) {
  //         OVSQLiteStatement* tryStatement = userDB->prepare("SELECT * FROM
  //         sqlite_master"); if (tryStatement) {
  //             while (tryStatement->step() == SQLITE_ROW) {}
  //             loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "DB is in
  //             clear text, we must rekey" << endl;
  //
  //             char* key = UserDonnecle();
  //             int result = sqlite3_rekey(userDB->connection(), key,
  //             strlen(key)); free(key);
  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "Rekey returns: " <<
  // result << endl;
  //         }
  //         else {
  //             loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "DB is
  //             probably not in clear text" << endl;
  //         }
  //     }

  if (userDB) {
    //        pair<char*, size_t> cle = ObtenirUserDonneCle();
    //        if (cle.first) {
    //            sqlite3_key(userDB->connection(), cle.first, (int)cle.second);
    //            free(cle.first);
    //        }

    OVSQLiteStatementRef tryStatement;

    tryStatement = userDB->prepare("SELECT * FROM sqlite_master");
    if (tryStatement) {
      // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "DB opened with the
      // new key" << endl;
      while (tryStatement->step() == SQLITE_ROW) {
      }
    } else {
      delete userDB;
      userDB = OVSQLiteConnection::Open(dbPath);
      if (userDB) userDB->setBusyTimeout(1000);
      // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "DB is not openable,
      // retrying with the old key" << endl;

      //            pair<char*, size_t> cle = ObtenirUserDonneCle();
      //            if (cle.first) {
      //                sqlite3_key(userDB->connection(), cle.first,
      //                (int)cle.second); free(cle.first);
      //            }

      tryStatement = userDB->prepare("SELECT * FROM sqlite_master");
      if (!tryStatement) {
        delete userDB;
        userDB = 0;
        loaderService->logger(OVIMMANDARIN_IDENTIFIER)
            << "DB is not openable" << endl;
      } else {
        // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "DB opened with the
        // old key, rekeying" << endl;
        //                while (tryStatement->step() == SQLITE_ROW) {}
        //                sqlite3_rekey(userDB->connection(), "", 0);
        //                delete tryStatement;
      }
    }
  }

  if (userDB) {
    if (!userDB->hasTable("user_unigrams")) {
      userDB->createTable("user_unigrams",
                          "qstring, current, probability, backoff");
      userDB->createIndexOnTable("user_unigrams_index", "user_unigrams",
                                 "qstring");
      // for associated phrases, which add it to older databases themselves
      userDB->createIndexOnTable("user_unigrams_current_index",
                                 "user_unigrams", "current");
    }

    if (!userDB->hasTable("user_bigram_cache")) {
      userDB->createTable("user_bigram_cache",
                          "qstring, previous, current, probability");
      userDB->createIndexOnTable("user_bigram_cache_index", "user_bigram_cache",
                                 "qstring");
    }

    if (!userDB->hasTable("user_candidate_override_cache")) {
      userDB->createTable("user_candidate_override_cache", "qstring, current");
      userDB->createIndexOnTable("user_candidate_override_cache_index",
                                 "user_candidate_override_cache", "qstring");
    }

    LanguageModel::MigrateUserLearningTables(userDB);

    // import and remove the old database
    string oldDBPath;
    oldDBPath = OVPathHelper::PathCat(pathInfo->writablePath, "UserPhrase.db");
    //        loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "attempting to
    //        open old database: " << dbPath << endl;
    OVSQLiteConnection* oldUserDB;
    bool done = false;

    if (OVPathHelper::PathExists(oldDBPath)) {
      oldUserDB = OVSQLiteConnection::Open(oldDBPath);
    } else {
      //			loaderService->logger(OVIMMANDARIN_IDENTIFIER)
      //<< "Doesn't exist" << endl;
      oldUserDB = 0;
    }

    if (oldUserDB) {
      // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "old db opened,
      // importing" << endl;

      if (userDB->execute("BEGIN") == SQLITE_OK) {
        OVSQLiteStatementRef fetch =
            oldUserDB->prepare("SELECT * FROM user_unigrams");

        if (fetch) {
          while (fetch->step() == SQLITE_ROW) {
            // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "qstring " <<
            // fetch->textOfColumn(0) << endl;

            // #warning do we need to free textOfColumn()'s return value?
            // look-it up at SQLite doc
            userDB->execute("INSERT INTO user_unigrams VALUES(%Q, %Q, %Q, %f)",
                            fetch->textOfColumn(0), fetch->textOfColumn(1),
                            fetch->textOfColumn(2), fetch->doubleOfColumn(3));
          }
        } else {
          // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "prepare failed"
          // << endl;
        }

        if (userDB->execute("COMMIT") == SQLITE_OK) done = true;
      }

      if (done) {
        delete oldUserDB;
        OVPathHelper::RemoveEverythingAtPath(oldDBPath);
      } else {
        delete oldUserDB;
      }
    }

    if (userDB->execute("PRAGMA synchronous = OFF") == SQLITE_OK) {
      // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "pragma executed" <<
      // endl;
    } else {
      // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "pragma execution
      // failed" << endl;
    }

    // close userDB, now we'll attach the new stuff
    delete userDB;

    //        #ifndef OVIMSMARTMANDARIN_USE_SQLITE_CRYPTO
    if (lmdb->execute("ATTACH DATABASE %Q AS userdb", dbPath.c_str()) ==
        SQLITE_OK) {
      useUserTable = true;
      // Saves run on the input thread, so this stays short enough not to be
      // felt; a save that still times out is rolled back and retried later.
      lmdb->setBusyTimeout(200);
    }
    //        #else
    //            pair<char*, size_t> cle = ObtenirUserDonneCle();
    //            if (cle.first) {
    //                char* key = (char*)calloc(1, cle.second + 1);
    //                memcpy(key, cle.first, cle.second);
    //                if (lmdb->execute("ATTACH DATABASE %Q AS userdb KEY %Q",
    //                dbPath.c_str(), key) == SQLITE_OK)
    //                    useUserTable = true;
    //                free(key);
    //                free(cle.first);
    //            }
    //        #endif
  }

  // if (useUserTable)
  //     loaderService->logger(OVIMMANDARIN_IDENTIFIER) <<  "using user table: "
  //     << dbPath << endl;
  // else
  //     loaderService->logger(OVIMMANDARIN_IDENTIFIER) <<  "no user table is
  //     being used" << endl;

  // important! set ownsDBConnection to false!
  m_LM = new LanguageModel(lmdb, externalBPMFTable, useUserTable, false, false,
                           useUserTable, useUserTable);

  Node::ApplyLexiconParameters(m_LM->lexiconParameters());
  if (m_LM->lexiconParameters().realProbabilities) {
    // No bigram table to fall back on: failing here lets the host move to
    // another lexicon rather than run on single-word frequencies alone.
    string storeError;
    if (!m_LM->openPairedBigramStore(&storeError)) {
      loaderService->logger(OVIMMANDARIN_IDENTIFIER)
          << "V2 lexicon has no usable bigram store: " << storeError << endl;
      delete m_LM;
      m_LM = 0;
      return false;
    }
    if (!m_LM->lexiconParameters().rejected.empty())
      loaderService->logger(OVIMMANDARIN_IDENTIFIER)
          << "lexicon parameters ignored: "
          << m_LM->lexiconParameters().rejected << endl;
    // optional: the walk runs on unigrams and bigrams alone without them
    const string contextStores = m_LM->openPairedContextStores();
    if (!contextStores.empty())
      loaderService->logger(OVIMMANDARIN_IDENTIFIER)
          << "context stores: " << contextStores << endl;
  }

  // Suspend user-DB writes while the Phrase Editor holds its editing lock
  // (see ChiaKeyUserPhraseCoordination.h).
  m_LM->setUserPhraseEditingLockPath(OVPathHelper::PathCat(
      pathInfo->writablePath, "SmartMandarinUserData.editing"));

  // Phrases added before the p99 prior still carry the lexicon maximum or -1.0.
  m_LM->migrateUserPhrasePriors();

  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "loading user bigram
  // cache" << endl;
  m_LM->loadUserBigramCache();

  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "loading user candidate
  // override cache" << endl;
  m_LM->loadUserCandidateOverrideCache();

  Node::SetUNK(m_LM->UNKUnigram().probability, m_LM->UNKUnigram().backoff);

  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << OVIMMANDARIN_IDENTIFIER
  // << " initialized." << endl;
  return true;
}

void OVIMSmartMandarin::finalize() {}

#if CHIAKEY_TYPING_LOGS
// A failed write waits a minute before the next due attempt, so a locked
// file never costs a busy timeout on every key.
void OVIMSmartMandarin::flushSentenceLog(bool onlyIfDue) {
  if (onlyIfDue && (m_sentenceRecords.size() < 10 ||
                    time(NULL) < m_sentenceLogRetryAt))
    return;
  if (m_sentenceLogStore && !m_sentenceLogStore->flush(&m_sentenceRecords))
    m_sentenceLogRetryAt = time(NULL) + 60;
}

void OVIMSmartMandarin::flushTypingRepairs(bool onlyIfDue) {
  if (onlyIfDue && (++m_typingRepairSyllablesSinceFlush < 200 ||
                    time(NULL) < m_typingRepairRetryAt))
    return;
  if (!m_typingRepairStore) return;
  if (m_typingRepairStore->flush(&m_typingRepairCounts))
    m_typingRepairSyllablesSinceFlush = 0;
  else
    m_typingRepairRetryAt = time(NULL) + 60;
}
#endif

void OVIMSmartMandarin::loadConfig(OVKeyValueMap* moduleConfig,
                                   OVLoaderService* loaderService) {
  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "loading config" << endl;

  if (moduleConfig->hasKey(Settings::kKeyboardLayoutKey))
    m_cfgKeyboardLayout = moduleConfig->stringValueForKey(Settings::kKeyboardLayoutKey);
  else
    m_cfgKeyboardLayout = Settings::kKeyboardLayoutDefault;

  if (moduleConfig->hasKey(Settings::kCandidateSelectionKeysKey))
    m_cfgCandidateSelectionKeys =
        moduleConfig->stringValueForKey(Settings::kCandidateSelectionKeysKey);
  else
    m_cfgCandidateSelectionKeys = Settings::kCandidateSelectionKeysDefault;

  if (moduleConfig->hasKey(Settings::kCandidateCursorAtEndOfTargetBlockKey))
    m_cfgCandidateCursorAtEndOfTargetBlock =
        moduleConfig->isKeyTrue(Settings::kCandidateCursorAtEndOfTargetBlockKey);

  if (moduleConfig->hasKey(Settings::kUseCharactersSupportedByEncodingKey)) {
    string encoding =
        moduleConfig->stringValueForKey(Settings::kUseCharactersSupportedByEncodingKey);

    // if (encoding != m_cfgUseCharactersSupportedByEncoding)
    //     m_LM->flushCache();

    m_cfgUseCharactersSupportedByEncoding = encoding;
  }

  if (moduleConfig->hasKey(Settings::kShowCandidateListWithSpaceKey)) {
    m_cfgShowCandidateListWithSpace =
        moduleConfig->isKeyTrue(Settings::kShowCandidateListWithSpaceKey);
  }

  if (moduleConfig->hasKey(Settings::kClearComposingTextWithEscKey)) {
    m_cfgClearComposingTextWithEsc =
        moduleConfig->isKeyTrue(Settings::kClearComposingTextWithEscKey);
  }

  if (moduleConfig->hasKey(Settings::kComposingTextBufferSizeKey)) {
    size_t s = (size_t)moduleConfig->intValueForKey(Settings::kComposingTextBufferSizeKey);

    if (s > 0) m_cfgComposingTextBufferSize = s;
  }

  if (moduleConfig->hasKey(Settings::kShiftKeyAlwaysCommitUppercaseCharactersKey)) {
    m_cfgShiftKeyAlwaysCommitUppercaseCharacters =
        moduleConfig->isKeyTrue(Settings::kShiftKeyAlwaysCommitUppercaseCharactersKey);
  } else {
    m_cfgShiftKeyAlwaysCommitUppercaseCharacters =
        Settings::kShiftKeyAlwaysCommitUppercaseCharactersDefault;
  }

  m_cfgBacktickPunctuationPrefix =
      moduleConfig->hasKey(Settings::kBacktickPunctuationPrefixKey)
          ? moduleConfig->isKeyTrue(Settings::kBacktickPunctuationPrefixKey)
          : Settings::kBacktickPunctuationPrefixDefault;

  m_cfgToneKeyReplacesPreviousTone =
      moduleConfig->hasKey(Settings::kToneKeyReplacesPreviousToneKey)
          ? moduleConfig->isKeyTrue(Settings::kToneKeyReplacesPreviousToneKey)
          : Settings::kToneKeyReplacesPreviousToneDefault;
  // a value this build does not know keeps the lexicon's order
  const string punctuationWidth =
      moduleConfig->hasKey(Settings::kPunctuationWidthKey)
          ? moduleConfig->stringValueForKey(Settings::kPunctuationWidthKey)
          : string(Settings::kPunctuationWidthDefault);
  if (punctuationWidth == "FullWidth")
    m_cfgPunctuationWidth = kPunctuationWidthFull;
  else if (punctuationWidth == "HalfWidth")
    m_cfgPunctuationWidth = kPunctuationWidthHalf;
  else if (punctuationWidth == "MixedWidth")
    m_cfgPunctuationWidth = kPunctuationWidthMixed;
  else if (punctuationWidth == "Remembered")
    m_cfgPunctuationWidth = kPunctuationWidthRemembered;
  else
    m_cfgPunctuationWidth = kPunctuationWidthLexicon;

  m_cfgLearningPaused =
      moduleConfig->hasKey(Settings::kLearningPausedKey)
          ? moduleConfig->isKeyTrue(Settings::kLearningPausedKey)
          : Settings::kLearningPausedDefault;
  m_LM->setLearningPaused(m_cfgLearningPaused);

#if CHIAKEY_TYPING_LOGS
  m_cfgTypingRepairLog = moduleConfig->hasKey("TypingRepairLog") &&
                         moduleConfig->isKeyTrue("TypingRepairLog");
  if (!m_cfgTypingRepairLog) m_typingRepairCounts.clear();

  m_cfgTypingSentenceLog = moduleConfig->hasKey("TypingSentenceLog") &&
                           moduleConfig->isKeyTrue("TypingSentenceLog");
  if (!m_cfgTypingSentenceLog) m_sentenceRecords.clear();
#endif

  if (m_cfgUseCharactersSupportedByEncoding.length())
    if (!loaderService->encodingService()->isEncodingSupported(
            m_cfgUseCharactersSupportedByEncoding))
      m_cfgUseCharactersSupportedByEncoding = "";

  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "Using keyboard layout: "
  // << m_cfgKeyboardLayout << endl;
  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "Candidate cursor
  // precesdes block: " << m_cfgCandidateCursorAtEndOfTargetBlock << endl;

  m_LM->flushCache();
  m_LM->loadUserBigramCache();
  m_LM->loadUserCandidateOverrideCache();
}

static const char* PunctuationWidthName(PunctuationWidth width) {
  switch (width) {
    case kPunctuationWidthFull:
      return "FullWidth";
    case kPunctuationWidthHalf:
      return "HalfWidth";
    case kPunctuationWidthMixed:
      return "MixedWidth";
    case kPunctuationWidthRemembered:
      return "Remembered";
    default:
      return "Lexicon";
  }
}

void OVIMSmartMandarin::saveConfig(OVKeyValueMap* moduleConfig,
                                   OVLoaderService* loaderService) {
  moduleConfig->setKeyStringValue(Settings::kKeyboardLayoutKey, m_cfgKeyboardLayout);
  moduleConfig->setKeyBoolValue(Settings::kCandidateCursorAtEndOfTargetBlockKey,
                                m_cfgCandidateCursorAtEndOfTargetBlock);
  moduleConfig->setKeyStringValue(Settings::kUseCharactersSupportedByEncodingKey,
                                  m_cfgUseCharactersSupportedByEncoding);
  moduleConfig->setKeyBoolValue(Settings::kShowCandidateListWithSpaceKey,
                                m_cfgShowCandidateListWithSpace);
  moduleConfig->setKeyBoolValue(Settings::kClearComposingTextWithEscKey,
                                m_cfgClearComposingTextWithEsc);
  moduleConfig->setKeyBoolValue(Settings::kShiftKeyAlwaysCommitUppercaseCharactersKey,
                                m_cfgShiftKeyAlwaysCommitUppercaseCharacters);
  moduleConfig->setKeyBoolValue(Settings::kBacktickPunctuationPrefixKey,
                                m_cfgBacktickPunctuationPrefix);
  moduleConfig->setKeyBoolValue(Settings::kToneKeyReplacesPreviousToneKey,
                                m_cfgToneKeyReplacesPreviousTone);
  moduleConfig->setKeyBoolValue(Settings::kLearningPausedKey, m_cfgLearningPaused);
  moduleConfig->setKeyStringValue(Settings::kPunctuationWidthKey,
                                  PunctuationWidthName(m_cfgPunctuationWidth));
#if CHIAKEY_TYPING_LOGS
  moduleConfig->setKeyBoolValue("TypingRepairLog", m_cfgTypingRepairLog);
  moduleConfig->setKeyBoolValue("TypingSentenceLog", m_cfgTypingSentenceLog);
#endif

  moduleConfig->setKeyIntValue(Settings::kComposingTextBufferSizeKey,
                               (int)m_cfgComposingTextBufferSize);

  if (m_cfgCandidateSelectionKeys.size())
    moduleConfig->setKeyStringValue(Settings::kCandidateSelectionKeysKey,
                                    m_cfgCandidateSelectionKeys);
}

};  // namespace OpenVanilla
