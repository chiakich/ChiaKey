//
// OVIMTraditionalMandarin.h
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

#ifndef OVIMTraditionalMandarin_h
#define OVIMTraditionalMandarin_h

// the module reads the lexicon and learning tables; Xcode builds it without
// the flag, as it does Smart Mandarin
#ifndef OV_USE_SQLITE
#define OV_USE_SQLITE
#endif

#if defined(__APPLE__)
#include <OpenVanilla/OpenVanilla.h>
#else
#include "OpenVanilla.h"
#endif

#include "Mandarin.h"
#include "OVIMMandarinConfig.h"

namespace OpenVanilla {
using namespace std;
using namespace Formosa::Mandarin;

class OVIMTraditionalMandarin;

class OVIMTraditionalMandarinContext : public OVEventHandlingContext {
 public:
  OVIMTraditionalMandarinContext(OVIMTraditionalMandarin* module);

  virtual void startSession(OVLoaderService* loaderService);
  virtual void stopSession(OVLoaderService* loaderService);
  virtual bool handleKey(OVKey* key, OVTextBuffer* readingText,
                         OVTextBuffer* composingText,
                         OVCandidateService* candidateService,
                         OVLoaderService* loaderService);

  virtual void candidateCanceled(OVCandidateService* candidateService,
                                 OVTextBuffer* readingText,
                                 OVTextBuffer* composingText,
                                 OVLoaderService* loaderService);
  virtual bool candidateSelected(OVCandidateService* candidateService,
                                 const string& text, size_t index,
                                 OVTextBuffer* readingText,
                                 OVTextBuffer* composingText,
                                 OVLoaderService* loaderService);
  virtual bool candidateNonPanelKeyReceived(
      OVCandidateService* candidateService, const OVKey* key,
      OVTextBuffer* readingText, OVTextBuffer* composingText,
      OVLoaderService* loaderService);

 protected:
  virtual bool queryAndCompose(OVKeyValueDataTableInterface* dataTable,
                               const string& queryString,
                               OVTextBuffer* readingText,
                               OVTextBuffer* composingText,
                               OVCandidateService* candidateService,
                               OVLoaderService* loaderService,
                               bool punctuationKey = false);
  virtual bool handleBackspace(OVTextBuffer* readingText,
                               OVTextBuffer* composingText,
                               OVCandidateService* candidateService,
                               OVLoaderService* loaderService);

  pair<bool, string> findPunctuationKey(const OVKey* key);
  const BopomofoKeyboardLayout* currentKeyboardLayout();
  const string readingQueryString();

  // Ctrl+/ opens a run of parts, each picked as usual, that build one character
  bool handleComponentsKey(const OVKey* key, OVTextBuffer* readingText,
                           OVTextBuffer* composingText,
                           OVCandidateService* candidateService,
                           OVLoaderService* loaderService);
  void addComponent(const string& text, OVTextBuffer* readingText);
  void removeComponent(OVTextBuffer* readingText,
                       OVCandidateService* candidateService,
                       OVLoaderService* loaderService);
  bool showCompositions(OVCandidateService* candidateService,
                        OVLoaderService* loaderService);
  // a part never starts with its tone
  bool isToneKey(unsigned int code);
  void leaveComponents(OVTextBuffer* readingText);
  void showReading(const string& reading, OVTextBuffer* readingText);
  bool isCharacterSupported(const string& text, OVLoaderService* loaderService);

  BopomofoReadingBuffer m_readingBuffer;
  OVIMTraditionalMandarin* m_module;
  bool m_componentsOpen;
  // the panel lists what the parts build, not the characters of a reading
  bool m_compositionsListed;
  vector<string> m_components;
};

class OVIMTraditionalMandarin : public OVInputMethod {
 public:
  OVIMTraditionalMandarin();
  ~OVIMTraditionalMandarin();

  virtual OVEventHandlingContext* createContext();
  virtual const string identifier() const;
  virtual const string localizedName(const string& locale);
  virtual bool initialize(OVPathInfo* pathInfo, OVLoaderService* loaderService);
  virtual void finalize();
  virtual void loadConfig(OVKeyValueMap* moduleConfig,
                          OVLoaderService* loaderService);
  virtual void saveConfig(OVKeyValueMap* moduleConfig,
                          OVLoaderService* loaderService);

 protected:
  friend class OVIMTraditionalMandarinContext;

  OVKeyValueDataTableInterface* m_punctuationTable;
  OVKeyValueDataTableInterface* m_BPMFTable;
  // the lexicon's Ext-B characters, listed last only when the user asks for them
  OVKeyValueDataTableInterface* m_extensionBTable;
  bool m_useStandardLayoutQueryString;

  // Smart Mandarin attaches the learning database to the lexicon only once it
  // is loaded; a session that only uses this module opens it here instead.
  OVSQLiteConnection* userPhraseConnection();
  // each character the parts build, with its readings
  vector<pair<string, string>> compositionsForComponents(
      const string& components);
  string m_compositionsPath;
  string m_userPhrasePath;
  OVSQLiteConnection* m_userPhrases;

 protected:
  // configurable items
  string m_cfgKeyboardLayout;
  string m_cfgCandidateSelectionKeys;
  string m_cfgUseCharactersSupportedByEncoding;
  bool m_cfgShowExtensionBCharacters;
  // Menu lists a key's marks; anything else types one at once, Lexicon (the
  // default) its first, FullWidth or HalfWidth that width
  string m_cfgPunctuationWidth;
};
};  // namespace OpenVanilla

#endif
