//
// OVIMTraditionalMandarin.cpp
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

#include "OVIMTraditionalMandarin.h"

#include <algorithm>
#include <memory>

#include "OVIMMandarinCandidateOrder.h"
#include "OVIMMandarinKeyUtils.h"

namespace OpenVanilla {

using namespace Formosa::Mandarin;

static bool OVIMMandarinReadingShouldComposeAsPassthrough(
    const BopomofoReadingBuffer& reading) {
  BPMF syllable = reading.syllable();
  return syllable.hasConsonant() && !syllable.hasMiddleVowel() &&
         !syllable.hasVowel() && !syllable.hasToneMarker() &&
         !syllable.belongsToZCSRClass();
}

OVIMTraditionalMandarinContext::OVIMTraditionalMandarinContext(
    OVIMTraditionalMandarin* module)
    : m_module(module),
      m_readingBuffer(0),
      m_componentsOpen(false),
      m_compositionsListed(false) {}

const BopomofoKeyboardLayout*
OVIMTraditionalMandarinContext::currentKeyboardLayout() {
  const BopomofoKeyboardLayout* layout =
      BopomofoKeyboardLayout::LayoutForName(m_module->m_cfgKeyboardLayout);

  if (!layout) layout = BopomofoKeyboardLayout::StandardLayout();

  return layout;
}

const string OVIMTraditionalMandarinContext::readingQueryString() {
#ifndef OVIMTRADITIONALMANDARIN_USE_ABSOLUTE_ORDER_QUERY_STRING
  return m_readingBuffer.standardLayoutQueryString();
#else
  if (m_module->m_useStandardLayoutQueryString)
    return m_readingBuffer.standardLayoutQueryString();

  return m_readingBuffer.absoluteOrderQueryString();
#endif
}

void OVIMTraditionalMandarinContext::startSession(
    OVLoaderService* loaderService) {
  m_readingBuffer.setKeyboardLayout(currentKeyboardLayout());
  m_readingBuffer.clear();
  m_componentsOpen = m_compositionsListed = false;
  m_components.clear();
}

void OVIMTraditionalMandarinContext::stopSession(
    OVLoaderService* loaderService) {
  m_readingBuffer.clear();
  m_componentsOpen = m_compositionsListed = false;
  m_components.clear();
}

bool OVIMTraditionalMandarinContext::isCharacterSupported(
    const string& text, OVLoaderService* loaderService) {
  OVEncodingService* encodingService = loaderService->encodingService();
  const string& encoding = m_module->m_cfgUseCharactersSupportedByEncoding;
  return encoding.length()
             ? encodingService->stringSupportedByEncoding(text, encoding)
             : encodingService->stringSupportedBySystem(text);
}

bool OVIMTraditionalMandarinContext::isToneKey(unsigned int code) {
  BopomofoReadingBuffer first(m_readingBuffer);
  first.clear();
  return first.combineKey(code) && first.hasToneMarker();
}

void OVIMTraditionalMandarinContext::showReading(const string& reading,
                                                 OVTextBuffer* readingText) {
  // in the reading, not the composing text: no part is committed on its own
  readingText->setText(
      m_componentsOpen ? "/" + OVStringHelper::Join(m_components) + reading
                       : reading);
  readingText->updateDisplay();
}

void OVIMTraditionalMandarinContext::leaveComponents(
    OVTextBuffer* readingText) {
  m_componentsOpen = m_compositionsListed = false;
  m_components.clear();
  m_readingBuffer.clear();
  readingText->clear();
  readingText->updateDisplay();
}

void OVIMTraditionalMandarinContext::addComponent(const string& text,
                                                  OVTextBuffer* readingText) {
  m_components.push_back(text);
  m_readingBuffer.clear();
  showReading("", readingText);
}

void OVIMTraditionalMandarinContext::removeComponent(
    OVTextBuffer* readingText, OVCandidateService* candidateService,
    OVLoaderService* loaderService) {
  if (m_components.empty()) {
    leaveComponents(readingText);
    return;
  }
  m_components.pop_back();
  showReading("", readingText);
  showCompositions(candidateService, loaderService);
}

bool OVIMTraditionalMandarinContext::showCompositions(
    OVCandidateService* candidateService, OVLoaderService* loaderService) {
  m_compositionsListed = false;
  if (m_components.size() < 2) return false;
  vector<string> results;
  vector<string> readings;
  for (const pair<string, string>& found : m_module->compositionsForComponents(
           OVStringHelper::Join(m_components))) {
    if (!isCharacterSupported(found.first, loaderService)) continue;
    results.push_back(found.first);
    readings.push_back(found.second);
  }
  if (results.empty()) return false;

  OVOneDimensionalCandidatePanel* panel =
      candidateService->useOneDimensionalCandidatePanel();
  panel->reset();
  panel->candidateList()->setCandidates(results);
  panel->setCandidatePrompts(readings);
  // plain digits are Bopomofo keys, and the next part may start with one
  OVKeyVector keys;
  for (const char* c = "!@#$%^&*("; *c; ++c)
    keys.push_back(loaderService->makeOVKey(*c, false, false, false, true));
  panel->setCandidateKeys(keys);
  panel->setCandidatesPerPage(keys.size());
  panel->setPrompt("ENTER / SHIFT + 1-9");
  panel->updateDisplay();
  panel->show();
  panel->yieldToCandidateEventHandler();
  m_compositionsListed = true;
  return true;
}

bool OVIMTraditionalMandarinContext::handleComponentsKey(
    const OVKey* key, OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVCandidateService* candidateService, OVLoaderService* loaderService) {
  if (OVIMMandarinIsComposeByComponentsKey(key)) {
    if (!m_componentsOpen) {
      // Caps Lock types plain letters, so no part could follow
      if (!readingText->isEmpty() || key->isCapsLockOn()) {
        loaderService->beep();
        return true;
      }
      m_componentsOpen = true;
      showReading("", readingText);
    } else if (!m_readingBuffer.isEmpty()) {
      loaderService->beep();
    } else if (m_components.empty()) {
      leaveComponents(readingText);
    } else if (!showCompositions(candidateService, loaderService)) {
      loaderService->beep();
    }
    return true;
  }
  if (!m_componentsOpen) return false;

  const unsigned int code = key->keyCode();
  // a bare modifier is on its way to another key
  if (code == OVKeyCode::LeftShift || code == OVKeyCode::RightShift) return true;

  const bool plain = !key->isCombinedFunctionKey() && !key->isNumLockOn() &&
                     !key->isDirectTextKey();
  if (plain && code == OVKeyCode::Esc) {
    if (m_readingBuffer.isEmpty()) {
      leaveComponents(readingText);
    } else {
      m_readingBuffer.clear();
      showReading("", readingText);
    }
    return true;
  }
  if (plain && code == OVKeyCode::Backspace) {
    if (m_readingBuffer.isEmpty()) {
      removeComponent(readingText, candidateService, loaderService);
    } else {
      m_readingBuffer.backspace();
      showReading(m_readingBuffer.composedString(), readingText);
    }
    return true;
  }
  if (plain && (code == OVKeyCode::Space || code == OVKeyCode::Return) &&
      !m_readingBuffer.isEmpty())
    return queryAndCompose(m_module->m_BPMFTable, readingQueryString(),
                           readingText, composingText, candidateService,
                           loaderService);
  // the table holds two to four parts
  if (plain && code && !key->isCapsLockOn() &&
      !(key->isShiftPressed() && key->isKeyCodeAlpha()) &&
      m_components.size() < 4 &&
      !(m_readingBuffer.isEmpty() && isToneKey(code)) &&
      m_readingBuffer.combineKey(code)) {
    showReading(m_readingBuffer.composedString(), readingText);
    if (m_readingBuffer.hasToneMarker())
      return queryAndCompose(m_module->m_BPMFTable, readingQueryString(),
                             readingText, composingText, candidateService,
                             loaderService);
    return true;
  }
  loaderService->beep();
  return true;
}

bool OVIMTraditionalMandarinContext::queryAndCompose(
    OVKeyValueDataTableInterface* dataTable, const string& queryString,
    OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVCandidateService* candidateService, OVLoaderService* loaderService,
    bool punctuationKey) {
  vector<string> rawResults = dataTable->valuesForKey(queryString);
  vector<string> extensionRows;
  if (dataTable == m_module->m_BPMFTable && !m_readingBuffer.isEmpty()) {
    OVSQLiteDatabaseService* lexicon = dynamic_cast<OVSQLiteDatabaseService*>(
        loaderService->SQLiteDatabaseService());
    // the lexicon and the learning tables key readings in absolute order
    const string qstring = m_readingBuffer.absoluteOrderQueryString();
    if (lexicon) {
      OVSQLiteConnection* db = lexicon->connection();
      OVIMMandarinOrderBySingleCharacterRank(db, qstring, &rawResults);
      vector<string> phrases;
      if (!OVIMMandarinSingleCharacterUserPhrases(db, "userdb.user_unigrams",
                                                  qstring, &phrases))
        OVIMMandarinSingleCharacterUserPhrases(
            m_module->userPhraseConnection(), "user_unigrams", qstring,
            &phrases);
      rawResults.insert(rawResults.begin(), phrases.begin(), phrases.end());
    }
    // the option only adds to the full character set
    if (m_module->m_extensionBTable && m_module->m_cfgShowExtensionBCharacters &&
        m_module->m_cfgUseCharactersSupportedByEncoding.empty())
      extensionRows = m_module->m_extensionBTable->valuesForKey(qstring);
  }

  // now we filter out the characters/strings not supported by the current
  // encoding
  vector<string> results;
  if (!m_componentsOpen &&
      OVIMMandarinReadingShouldComposeAsPassthrough(m_readingBuffer)) {
    OVIMMandarinPushUniqueString(&results, m_readingBuffer.composedString());
  }

  OVEncodingService* encodingService = loaderService->encodingService();

  if (m_module->m_cfgUseCharactersSupportedByEncoding.length()) {
    for (vector<string>::iterator rsi = rawResults.begin();
         rsi != rawResults.end(); ++rsi)
      if (encodingService->stringSupportedByEncoding(
              *rsi, m_module->m_cfgUseCharactersSupportedByEncoding))
        OVIMMandarinPushUniqueString(&results, *rsi);
  } else {
    for (vector<string>::iterator rsi = rawResults.begin();
         rsi != rawResults.end(); ++rsi)
      if (encodingService->stringSupportedBySystem(*rsi))
        OVIMMandarinPushUniqueString(&results, *rsi);
  }
  for (vector<string>::iterator rsi = extensionRows.begin(); rsi != extensionRows.end(); ++rsi)
    if (encodingService->codepointDrawableByAnyFont(*rsi))
      OVIMMandarinPushUniqueString(&results, *rsi);

  // every style but the list types one mark at once
  const string& width = m_module->m_cfgPunctuationWidth;
  if (punctuationKey && !results.empty() && !queryString.empty() &&
      width != "Menu") {
    // the query ends with the character the key typed
    const string typed =
        width == "FullWidth" || width == "HalfWidth"
            ? OVIMMandarinPunctuationInWidth(
                  results, queryString[queryString.size() - 1],
                  width == "FullWidth")
            : results[0];
    if (!typed.empty()) results.assign(1, typed);
  }

  // the lexicon lists ㄇ for a lone ㄇ, and no character is built from it
  if (m_componentsOpen)
    results.erase(remove(results.begin(), results.end(),
                         m_readingBuffer.composedString()),
                  results.end());
  if (m_componentsOpen && results.size() < 2) {
    if (results.empty()) {
      loaderService->beep();
      m_readingBuffer.clear();
      showReading("", readingText);
    } else {
      addComponent(results[0], readingText);
      showCompositions(candidateService, loaderService);
    }
    return true;
  }

  if (!results.size()) {
    // if m_readingBuffer is empty, it's not querying a BPMF
    if (m_readingBuffer.isEmpty()) return false;

    composingText->setText(m_readingBuffer.composedString());
    composingText->commit();
    m_readingBuffer.clear();
    readingText->clear();
    readingText->updateDisplay();
    return true;
  } else if (results.size() == 1) {
    m_readingBuffer.clear();
    readingText->clear();
    readingText->updateDisplay();
    composingText->setText(results[0]);
    composingText->commit();
    return true;
  } else {
    showReading(results[0], readingText);

    OVOneDimensionalCandidatePanel* panel =
        candidateService->useOneDimensionalCandidatePanel();
    OVCandidateList* candidates = panel->candidateList();
    candidates->setCandidates(results);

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
      panel->setCandidatesPerPage(m_module->m_cfgCandidateSelectionKeys.size());
    } else {
      const BopomofoKeyboardLayout* layout =
          BopomofoKeyboardLayout::LayoutForName(m_module->m_cfgKeyboardLayout);

      if (layout == BopomofoKeyboardLayout::HsuLayout()) {
        panel->setCandidateKeys("asdfzxcv", loaderService);
        panel->setCandidatesPerPage(8);
      } else if (layout == BopomofoKeyboardLayout::ETen26Layout()) {
        panel->setCandidateKeys("asdfjkl;", loaderService);
        panel->setCandidatesPerPage(8);
      } else {
        panel->setCandidateKeys("123456789", loaderService);
        panel->setCandidatesPerPage(9);
      }
    }

    panel->updateDisplay();
    panel->show();
    panel->yieldToCandidateEventHandler();
    return true;
  }

  return false;
}

bool OVIMTraditionalMandarinContext::handleBackspace(
    OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVCandidateService* candidateService, OVLoaderService* loaderService) {
  if (m_readingBuffer.isEmpty()) {
    if (!readingText->isEmpty()) {
      // no BPMF reading, but composing buffer not empty... it's punctuation
      readingText->clear();
      readingText->updateDisplay();
      composingText->clear();
      composingText->updateDisplay();
    }

    return false;
  }

  m_readingBuffer.backspace();
  readingText->setText(m_readingBuffer.composedString());
  readingText->updateDisplay();
  return true;
}

bool OVIMTraditionalMandarinContext::handleKey(
    OVKey* key, OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVCandidateService* candidateService, OVLoaderService* loaderService) {
  // loaderService->logger("OVIMTraditionalMandarinContext") << "received key
  // code: " << key->keyCode()
  //     << ", string: " << key->receivedString() << endl;

  if (handleComponentsKey(key, readingText, composingText, candidateService,
                          loaderService))
    return true;

  // handles ctrl-opt-[x] or ctrl-alt-[x]
  if (key->isCtrlPressed() && (key->isOptPressed() || key->isAltPressed()) &&
      readingText->isEmpty())
    return queryAndCompose(m_module->m_punctuationTable,
                           string("_ctrl_opt_") + key->receivedString(),
                           readingText, composingText, candidateService,
                           loaderService);

  // handles ctrl-0 and ctrl-1
  if ((key->receivedString() == "0" || key->receivedString() == "1") &&
      key->isCtrlPressed() && readingText->isEmpty())
    return queryAndCompose(m_module->m_punctuationTable,
                           string("_punctuation_list"), readingText,
                           composingText, candidateService, loaderService);

  // if it's non-printable key and the composing text is empty, we return the
  // event
  if (!key->receivedString().size() && readingText->isEmpty()) {
    return false;
  }

  if ((!key->keyCode() || key->isDirectTextKey()) && readingText->isEmpty() &&
      key->receivedString().size()) {
    composingText->setText(key->receivedString());
    composingText->commit();
    return true;
  }

  // filter out combined function keys
  if (key->isCombinedFunctionKey() || key->isNumLockOn()) {
    if (readingText->isEmpty())
      return false;
    else {
      loaderService->beep();
      return true;
    }
  }

  // CAPS LOCK or SHIFT
  if (key->isCapsLockOn() || key->isNumLockOn() ||
      (key->isShiftPressed() && key->isKeyCodeAlpha())) {
    if (!readingText->isEmpty()) {
      readingText->clear();
      readingText->updateDisplay();
      m_readingBuffer.clear();
    }

    if (key->receivedString().size() > 1) {
      composingText->setText(key->receivedString());
    } else {
      // reverse the case that is sent in
      char c = key->keyCode();

      if (c >= 'A' && c <= 'Z')
        c = tolower(c);
      else
        c = toupper(c);

      // OS X doesn't send lower case letters when CAPS LOCK + SHIFT are both
      // on, so here
      if (key->isCapsLockOn() && key->isShiftPressed()) c = toupper(c);

      composingText->setText(string(1, c));
    }
    composingText->commit();
    return true;
  }

  // so, if we're here, only two conditions are possible:
  // 1. composing text is not empty and it's a non-printable key (return,
  // backspace, escape, and everything else)
  // 2. it's a printable key (regardless the composing text state)

  OVOneDimensionalCandidatePanel* panel =
      candidateService->useVerticalCandidatePanel();

  // see if it's the compose key
  if (key->keyCode() == OVKeyCode::Space ||
      key->keyCode() == OVKeyCode::Return) {
    if (m_readingBuffer.isEmpty()) {
      if (key->keyCode() == OVKeyCode::Space) {
        composingText->setText(key->receivedString());
        composingText->commit();
        return true;
      }

      return false;
    }

    return queryAndCompose(m_module->m_BPMFTable, readingQueryString(),
                           readingText, composingText, candidateService,
                           loaderService);
  }

  if (key->keyCode() == OVKeyCode::Esc) {
    if (m_readingBuffer.isEmpty()) return false;

    m_readingBuffer.clear();
    readingText->clear();
    readingText->updateDisplay();
    return true;
  }

  if (key->keyCode() == OVKeyCode::Backspace)
    return handleBackspace(readingText, composingText, candidateService,
                           loaderService);

  if (key->keyCode() && m_readingBuffer.combineKey(key->keyCode()) &&
      !key->isDirectTextKey()) {
    readingText->setText(m_readingBuffer.composedString());
    readingText->updateDisplay();

    if (m_readingBuffer.hasToneMarker())
      return queryAndCompose(m_module->m_BPMFTable, readingQueryString(),
                             readingText, composingText, candidateService,
                             loaderService);

    return true;
  }

  if (key->isDirectTextKey() && key->receivedString().size()) {
    m_readingBuffer.clear();
    readingText->clear();
    readingText->updateDisplay();
    composingText->setText(key->receivedString());
    composingText->commit();
    return true;
  }

  if (!m_readingBuffer.isEmpty()) {
    loaderService->beep();
    return true;
  }

  pair<bool, string> hasPunctuation;
  hasPunctuation = findPunctuationKey(key);
  if (hasPunctuation.first)
    return queryAndCompose(m_module->m_punctuationTable, hasPunctuation.second,
                           readingText, composingText, candidateService,
                           loaderService, true);

  if (key->receivedString().size()) {
    composingText->setText(key->receivedString());
    composingText->commit();
    return true;
  }

  return false;
}

void OVIMTraditionalMandarinContext::candidateCanceled(
    OVCandidateService* candidateService, OVTextBuffer* readingText,
    OVTextBuffer* composingText, OVLoaderService* loaderService) {
  m_compositionsListed = false;
  m_readingBuffer.clear();
  if (m_componentsOpen) {
    showReading("", readingText);
    return;
  }
  readingText->clear();
  readingText->updateDisplay();
}

bool OVIMTraditionalMandarinContext::candidateSelected(
    OVCandidateService* candidateService, const string& text, size_t index,
    OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVLoaderService* loaderService) {
  if (m_componentsOpen && !m_compositionsListed) {
    addComponent(text, readingText);
    showCompositions(candidateService, loaderService);
    return true;
  }
  leaveComponents(readingText);
  composingText->setText(text);
  composingText->commit();
  return true;
}

bool OVIMTraditionalMandarinContext::candidateNonPanelKeyReceived(
    OVCandidateService* candidateService, const OVKey* key,
    OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVLoaderService* loaderService) {
  OVOneDimensionalCandidatePanel* panel =
      candidateService->useOneDimensionalCandidatePanel();
  pair<bool, string> hasPunctuation;

  OVCandidateList* candidates = panel->candidateList();
  string currentString = candidates->candidateAtIndex(
      panel->currentHightlightIndexInCandidateList());

  // its / would otherwise commit the highlighted character and start ㄥ
  if (OVIMMandarinIsComposeByComponentsKey(key)) return false;

  if (m_componentsOpen) {
    const unsigned int code = key->keyCode();
    const bool backspace = code == OVKeyCode::Backspace;
    // a bare Shift is on its way to Shift+digit
    if (code == OVKeyCode::LeftShift || code == OVKeyCode::RightShift)
      return true;
    if (!backspace &&
        (!m_readingBuffer.isValidKey(code) || key->isCombinedFunctionKey() ||
         key->isDirectTextKey() || key->isCapsLockOn() || key->isNumLockOn() ||
         key->isShiftPressed() || isToneKey(code)))
      return false;
    const bool listed = m_compositionsListed;
    // a fifth part has nowhere to go
    if (!backspace && m_components.size() + (listed ? 0 : 1) >= 4) return false;
    m_compositionsListed = false;
    panel->hide();
    panel->cancelEventHandler();
    if (backspace) {
      if (listed) {
        removeComponent(readingText, candidateService, loaderService);
      } else {
        m_readingBuffer.backspace();
        showReading(m_readingBuffer.composedString(), readingText);
      }
      return true;
    }
    if (!listed) addComponent(currentString, readingText);
    m_readingBuffer.clear();
    m_readingBuffer.combineKey(code);
    showReading(m_readingBuffer.composedString(), readingText);
    return true;
  }

  if (key->keyCode() == OVKeyCode::Backspace) {
    panel->hide();
    panel->cancelEventHandler();
    return handleBackspace(readingText, composingText, candidateService,
                           loaderService);
  }

  if (currentString.length()) {
    // is it a valid key or a valid puncuation?
    int state = 0;

    if (m_readingBuffer.isValidKey(key->keyCode()) && !key->isDirectTextKey())
      state = 1;
    else {
      hasPunctuation = findPunctuationKey(key);
      if (hasPunctuation.first) state = 2;
    }

    if (state) {
      // commit the key first
      composingText->setText(currentString);
      composingText->commit();
      panel->hide();
      panel->cancelEventHandler();

      if (state == 1) {
        m_readingBuffer.clear();
        m_readingBuffer.combineKey(key->keyCode());
        readingText->setText(m_readingBuffer.composedString());
        readingText->updateDisplay();
      } else if (state == 2) {
        m_readingBuffer.clear();
        readingText->clear();
        readingText->updateDisplay();
        queryAndCompose(m_module->m_punctuationTable, hasPunctuation.second,
                        readingText, composingText, candidateService,
                        loaderService, true);
      }

      return true;
    }
  }

  return false;
}

pair<bool, string> OVIMTraditionalMandarinContext::findPunctuationKey(
    const OVKey* key) {
  vector<string> queries =
      OVIMMandarinPunctuationQueriesForKey(currentKeyboardLayout(), key);

  for (vector<string>::const_iterator iter = queries.begin();
       iter != queries.end(); ++iter) {
    vector<string> results = m_module->m_punctuationTable->valuesForKey(*iter);
    if (results.size()) return pair<bool, string>(true, *iter);
  }

  return pair<bool, string>(false, "");
}

OVIMTraditionalMandarin::OVIMTraditionalMandarin()
    : m_punctuationTable(0),
      m_BPMFTable(0),
      m_extensionBTable(0),
      m_useStandardLayoutQueryString(false),
      m_userPhrases(0),
      m_cfgShowExtensionBCharacters(false),
      m_cfgPunctuationWidth("Lexicon") {}

OVIMTraditionalMandarin::~OVIMTraditionalMandarin() {
  if (m_punctuationTable && m_punctuationTable != m_BPMFTable)
    delete m_punctuationTable;

  if (m_BPMFTable) delete m_BPMFTable;
  delete m_extensionBTable;
  delete m_userPhrases;
}

OVSQLiteConnection* OVIMTraditionalMandarin::userPhraseConnection() {
  // never creates the file: that is Smart Mandarin's to set up
  if (!m_userPhrases && m_userPhrasePath.size() &&
      OVPathHelper::PathExists(m_userPhrasePath))
    m_userPhrases = OVSQLiteConnection::Open(m_userPhrasePath);
  return m_userPhrases;
}

vector<pair<string, string>> OVIMTraditionalMandarin::compositionsForComponents(
    const string& components) {
  vector<pair<string, string>> results;
  if (m_compositionsPath.empty()) return results;
  // open only for the lookup: on Windows an open file blocks the installer
  const unique_ptr<OVSQLiteConnection> db(
      OVSQLiteConnection::OpenReadOnly(m_compositionsPath));
  if (!db) return results;
  OVSQLiteStatementRef statement =
      db->prepare("SELECT value FROM characters WHERE key = ?");
  if (!statement) return results;
  statement->bindTextToColumn(components, 1);
  if (statement->step() != SQLITE_ROW) return results;
  for (const string& text :
       OVUTF8Helper::SplitStringByCodePoint(statement->textOfColumn(0)))
    results.push_back(
        make_pair(text, OVIMMandarinReadingsOfCharacter(db.get(), text)));
  return results;
}

OVEventHandlingContext* OVIMTraditionalMandarin::createContext() {
  return new OVIMTraditionalMandarinContext(this);
}

const string OVIMTraditionalMandarin::identifier() const {
  return string(OVIMTRADITIONALMANDARIN_IDENTIFIER);
}

const string OVIMTraditionalMandarin::localizedName(const string& locale) {
#ifndef _MSC_VER
  string tcname = "傳統注音";
  string scname = "传统繁体注音";
#else
  string tcname = "\xe5\x82\xb3\xe7\xb5\xb1\xe6\xb3\xa8\xe9\x9f\xb3";
  string scname =
      "\xe4\xbc\xa0\xe7\xbb\x9f\xe7\xb9\x81\xe4\xbd\x93\xe6\xb3\xa8\xe9\x9f"
      "\xb3";
#endif

  if (locale == "zh_TW" || locale == "zh-Hant")
    return tcname;
  else if (locale == "zh_CN" || locale == "zh-Hans")
    return scname;
  else
    return string("Traditional Mandarin (Bopomofo)");
}

bool OVIMTraditionalMandarin::initialize(OVPathInfo* pathInfo,
                                         OVLoaderService* loaderService) {
  vector<OVDatabaseService*> databases;

  if (loaderService->CINDatabaseService())
    databases.push_back(loaderService->CINDatabaseService());

  if (loaderService->SQLiteDatabaseService())
    databases.push_back(loaderService->SQLiteDatabaseService());

  for (vector<OVDatabaseService*>::iterator iter = databases.begin();
       iter != databases.end(); ++iter) {
    vector<string> tables;

    tables = (*iter)->tables();

    if (!m_punctuationTable) {
      tables = (*iter)->tables(
          string(OVIMMANDARIN_PUNCTUATIONS_TABLE_PREFIX "-punctuation*"));
      if (tables.size())
        m_punctuationTable =
            (*iter)->createKeyValueDataTableInterface(tables[0]);
    }

    if (!m_BPMFTable) {
      tables = (*iter)->tables(string(OVIMMANDARIN_DATA_TABLE_PREFIX "-bpmf*"));
      if (tables.size())
        m_BPMFTable = (*iter)->createKeyValueDataTableInterface(tables[0]);
    }
  }

  // the lexicon's punctuation rows outrank the older KeyKey table the Mac app bundles
  if (!m_punctuationTable && m_BPMFTable &&
      !m_BPMFTable->valuesForKey("_punctuation_list").empty())
    m_punctuationTable = m_BPMFTable;

  for (vector<OVDatabaseService*>::iterator iter = databases.begin();
       iter != databases.end(); ++iter) {
    vector<string> tables;

    if (!m_punctuationTable) {
      tables = (*iter)->tables(string("bpmf-punctuation*"));
      if (tables.size())
        m_punctuationTable =
            (*iter)->createKeyValueDataTableInterface(tables[0]);
    }

    if (!m_BPMFTable) {
      tables = (*iter)->tables(string("bpmf-cin"));
      if (!tables.size()) tables = (*iter)->tables(string("bpmf*"));

      for (vector<string>::iterator table = tables.begin();
           table != tables.end() && !m_BPMFTable; ++table) {
        if ((*table).find("punctuation") != string::npos) continue;
        m_BPMFTable = (*iter)->createKeyValueDataTableInterface(*table);
        if (m_BPMFTable) m_useStandardLayoutQueryString = true;
      }
    }
  }

  if (!m_punctuationTable) m_punctuationTable = m_BPMFTable;

  // lexicons before this table simply offer no Ext-B characters
  OVDatabaseService* lexicon = loaderService->SQLiteDatabaseService();
  if (!m_extensionBTable && lexicon && lexicon->tables(OVWildcard("ExtensionB-bpmf")).size())
    m_extensionBTable = lexicon->createKeyValueDataTableInterface("ExtensionB-bpmf");

  if (!m_punctuationTable || !m_BPMFTable) {
    // loaderService->logger("OVIMTraditionalMandarin") << "Cannot get the
    // proper table." << endl;
    return false;
  }

  m_compositionsPath =
      OVPathHelper::PathCat(pathInfo->resourcePath, "ComponentCompositions.db");
  m_userPhrasePath =
      OVPathHelper::PathCat(pathInfo->writablePath, "SmartMandarinUserData.db");

  // loaderService->logger("OVIMTraditionalMandarin") <<
  // "OVIMTraditionalMandarin initialized." << endl;
  return true;
}

void OVIMTraditionalMandarin::finalize() {
  delete m_userPhrases;
  m_userPhrases = 0;
}

void OVIMTraditionalMandarin::loadConfig(OVKeyValueMap* moduleConfig,
                                         OVLoaderService* loaderService) {
  if (moduleConfig->hasKey("KeyboardLayout"))
    m_cfgKeyboardLayout = moduleConfig->stringValueForKey("KeyboardLayout");
  else
    m_cfgKeyboardLayout = "Standard";

  if (moduleConfig->hasKey("CandidateSelectionKeys"))
    m_cfgCandidateSelectionKeys =
        moduleConfig->stringValueForKey("CandidateSelectionKeys");
  else
    m_cfgCandidateSelectionKeys = "";

  // loaderService->logger("OVIMTraditionalMandarin") << "Using keyboard layout
  // " << m_cfgKeyboardLayout << endl;

  if (moduleConfig->hasKey("UseCharactersSupportedByEncoding")) {
    m_cfgUseCharactersSupportedByEncoding =
        moduleConfig->stringValueForKey("UseCharactersSupportedByEncoding");
  }

  if (m_cfgUseCharactersSupportedByEncoding.length())
    if (!loaderService->encodingService()->isEncodingSupported(
            m_cfgUseCharactersSupportedByEncoding))
      m_cfgUseCharactersSupportedByEncoding = "";

  m_cfgShowExtensionBCharacters = moduleConfig->isKeyTrue("ShowExtensionBCharacters");
  m_cfgPunctuationWidth = moduleConfig->hasKey("PunctuationWidth")
                              ? moduleConfig->stringValueForKey("PunctuationWidth")
                              : string("Lexicon");
}

void OVIMTraditionalMandarin::saveConfig(OVKeyValueMap* moduleConfig,
                                         OVLoaderService* loaderService) {
  moduleConfig->setKeyStringValue("KeyboardLayout", m_cfgKeyboardLayout);
  moduleConfig->setKeyStringValue("UseCharactersSupportedByEncoding",
                                  m_cfgUseCharactersSupportedByEncoding);
  moduleConfig->setKeyBoolValue("ShowExtensionBCharacters", m_cfgShowExtensionBCharacters);
  moduleConfig->setKeyStringValue("PunctuationWidth", m_cfgPunctuationWidth);

  if (m_cfgCandidateSelectionKeys.size())
    moduleConfig->setKeyStringValue("CandidateSelectionKeys",
                                    m_cfgCandidateSelectionKeys);
}

};  // namespace OpenVanilla
