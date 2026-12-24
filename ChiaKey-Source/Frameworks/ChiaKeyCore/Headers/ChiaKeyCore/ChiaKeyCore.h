//
// ChiaKeyCore.h
//
// A small, host-neutral facade for embedding ChiaKey's Mandarin engine in
// platform shells (Windows TSF, Fcitx, keyboard extensions, tests).
// One Runtime per process, one Engine per text field.
//

#ifndef ChiaKeyCore_h
#define ChiaKeyCore_h

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "OVIMSmartMandarinSettings.h"

namespace ChiaKey {

struct KeyModifiers {
  bool alt = false;
  bool opt = false;
  bool ctrl = false;
  bool shift = false;
  bool command = false;
  bool capsLock = false;
  bool numLock = false;
  bool directText = false;
};

struct KeyEvent {
  int keyCode = 0;
  std::string receivedString;
  KeyModifiers modifiers;
};

struct RuntimePaths {
  std::string loadedPath;
  std::string resourcePath;
  // user data: learning DB, user phrases, and the core's own preference plists
  std::string writablePath;
  // The lexicon.db of the V2 package shipped with the app, its bigrams.ckb
  // beside it: used when nothing usable is installed under lexiconPackageRoot.
  // V1 lexicons are refused.
  std::string lexiconDatabasePath;
  // Optional: the LexiconV2 directory. A usable package installed there is
  // loaded instead of lexiconDatabasePath.
  std::string lexiconPackageRoot;
  // For an installer's probes only: the lexicon.db of a package that is not
  // installed yet. Loaded as a package with no fallback and no in-use lock;
  // lexiconDatabasePath and lexiconPackageRoot are then ignored.
  std::string stagedPackageLexiconPath;
};

using EnginePaths = RuntimePaths;

// Applied runtime-wide, not per Engine.
struct EngineConfig {
  std::string locale = "zh_TW";
  std::string keyboardLayout =
      OpenVanilla::SmartMandarinSettings::kKeyboardLayoutDefault;
  std::string candidateSelectionKeys =
      OpenVanilla::SmartMandarinSettings::kCandidateSelectionKeysDefault;
  bool candidateCursorAtEndOfTargetBlock =
      OpenVanilla::SmartMandarinSettings::kCandidateCursorAtEndOfTargetBlockDefault;
  bool showCandidateListWithSpace =
      OpenVanilla::SmartMandarinSettings::kShowCandidateListWithSpaceDefault;
  // Right arrow expands a vertical candidate list into columns of pages
  bool expandableCandidatePanel = true;
  // the candidate list runs in a row instead of a column
  bool horizontalCandidatePanel = false;
  bool clearComposingTextWithEsc =
      OpenVanilla::SmartMandarinSettings::kClearComposingTextWithEscDefault;
  bool shiftKeyAlwaysCommitUppercaseCharacters =
      OpenVanilla::SmartMandarinSettings::kShiftKeyAlwaysCommitUppercaseCharactersDefault;
  // ` then a punctuation key types its full-width form, as in MS New Phonetic
  bool backtickPunctuationPrefix =
      OpenVanilla::SmartMandarinSettings::kBacktickPunctuationPrefixDefault;
  // a tone key with nothing typed re-tones the syllable before the cursor
  bool toneKeyReplacesPreviousTone =
      OpenVanilla::SmartMandarinSettings::kToneKeyReplacesPreviousToneDefault;
  // Lexicon, FullWidth, HalfWidth or Remembered
  std::string punctuationWidth =
      OpenVanilla::SmartMandarinSettings::kPunctuationWidthDefault;
  // picks stop teaching Smart Mandarin; what it already learned still applies
  bool learningPaused =
      OpenVanilla::SmartMandarinSettings::kLearningPausedDefault;
  std::size_t composingTextBufferSize =
      OpenVanilla::SmartMandarinSettings::kComposingTextBufferSizeDefault;
};

struct TextRange {
  std::size_t location = 0;
  std::size_t length = 0;
};

struct CandidateState {
  bool visible = false;
  bool horizontal = false;
  // Smart Mandarin's phrase suggestions, which share the horizontal panel
  bool phraseCompletion = false;
  std::vector<std::string> candidates;
  // aligned with candidates; true = the preceding text promotes this pick
  std::vector<bool> contextPicks;
  // aligned with candidates when a list has them, e.g. the readings of what Ctrl+/ composes
  std::vector<std::string> candidatePrompts;
  // one per candidate on the current page, as the user types them
  std::vector<std::string> selectionKeys;
  std::size_t currentPage = 0;
  std::size_t pageCount = 0;
  std::size_t candidatesPerPage = 0;
  std::size_t highlightedIndex = 0;
  std::size_t highlightedCandidateIndex = 0;
  // when expanded, pages [expandedFirstPage, +expandedPageCount) show as columns
  bool expanded = false;
  std::size_t expandedFirstPage = 0;
  std::size_t expandedPageCount = 0;
};

struct EngineState {
  std::string readingText;
  std::string composingText;
  std::string committedText;
  std::vector<std::string> committedTextSegments;
  std::size_t cursorPosition = 0;
  TextRange highlight;
  std::vector<TextRange> wordSegments;
  std::string tooltip;
  CandidateState candidateState;
  bool beeped = false;
  std::vector<std::string> notifications;
};

struct SymbolItem {
  // what is typed
  std::string text;
  // what is shown, when it differs from text
  std::string label;
  // from the category's SymbolMetadata, if any
  std::string name;
  std::string description;
};

struct SymbolCategory {
  std::string name;
  // a grid of single symbols; otherwise a list of canned messages
  bool buttons = false;
  std::vector<SymbolItem> items;
};

class Engine;

class Runtime : public std::enable_shared_from_this<Runtime> {
 public:
  // The host owns the config: every Create() reapplies the EngineConfig given
  // here, so a host that lets users change settings has to persist them and
  // pass them back. The primary input method is the exception -- it is stored
  // under writablePath and survives a Runtime rebuild.
  static std::shared_ptr<Runtime> Create(const RuntimePaths& paths,
                                         const EngineConfig& config,
                                         std::string* errorMessage = nullptr);

  ~Runtime();

  Runtime(const Runtime&) = delete;
  Runtime& operator=(const Runtime&) = delete;

  std::unique_ptr<Engine> createEngine(std::string* errorMessage = nullptr);

  // Applies to this Runtime only; the next Create() reapplies its own config.
  // Locale is fixed at Create and ignored here.
  void setConfig(const EngineConfig& config);
  EngineConfig config() const;

  // identifier / localized name pairs, in the loader's suggested order
  std::vector<std::pair<std::string, std::string>> inputMethods() const;
  std::string primaryInputMethod() const;
  // Rebuilds every Engine's context: any composition in progress is dropped.
  bool setPrimaryInputMethod(const std::string& identifier);

  bool associatedPhrasesEnabled() const;
  // Rebuilds every Engine's context: any composition in progress is dropped.
  void setAssociatedPhrasesEnabled(bool enabled);
  std::vector<std::pair<std::string, std::string>> reverseLookupMethods() const;
  std::string reverseLookupMethod() const;
  // Empty disables lookup. A change rebuilds contexts and drops active compositions.
  bool setReverseLookupMethod(const std::string& identifier);

  // The symbol table: the lexicon's canned_messages, then UserCannedMessages.plist
  // and UserCannedMessages.txt under writablePath, read afresh on every call.
  std::vector<SymbolCategory> symbolCategories() const;
  // UserCannedMessages.txt, created with its header line if missing
  std::string userCannedMessagesPath() const;

  // The V2 package in use (its directory name), empty on the V1 lexicon.
  std::string lexiconPackageName() const;
  // manifest version of that package, empty on the V1 lexicon
  std::string lexiconPackageVersion() const;
  // Why the installed package was passed over for the bundled one; empty when
  // it is in use or none is installed. Holds no paths, so a host may log it.
  std::string lexiconPackageFailure() const;

  // Learning Smart Mandarin holds that no save has written yet: an editor
  // session or a busy database put the save off, and the next one writes it.
  // Ending the runtime now would lose it, so a host that lets an unused
  // runtime go keeps this one until this turns false.
  bool hasUnsavedLearning() const;
  // Tries that save now, as ending the runtime would; true once nothing is
  // left unsaved, so ending it loses nothing.
  bool saveLearning();

  // For when a phrase editor has changed the user database (its dirty flag
  // moved): drops what Smart Mandarin cached and reads the user tables again.
  void reloadUserPhrases();

  static const char* SmartMandarinIdentifier();
  static const char* TraditionalMandarinIdentifier();

 private:
  friend class Engine;
  class Impl;

  explicit Runtime(std::unique_ptr<Impl> impl);

  std::unique_ptr<Impl> impl_;
};

class Engine {
 public:
  // Convenience for single-context hosts: creates a private Runtime.
  static std::unique_ptr<Engine> Create(const RuntimePaths& paths,
                                        const EngineConfig& config,
                                        std::string* errorMessage = nullptr);

  ~Engine();

  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  bool handleKey(const KeyEvent& event);
  // True only after a context has armed a Shift+Tab completion gesture.
  bool wantsShiftRelease() const;
  bool handleAsciiKey(char key, const KeyModifiers& modifiers = KeyModifiers());
  // absolute index into CandidateState::candidates
  bool selectCandidate(std::size_t candidateIndex);
  void reset();

  EngineState snapshot() const;
  // what snapshot() would report as reading, composing text or a visible panel
  bool isComposing() const;
  void acknowledgeCommit();

  std::shared_ptr<Runtime> runtime() const;

 private:
  friend class Runtime;
  class Impl;

  explicit Engine(std::unique_ptr<Impl> impl);

  std::unique_ptr<Impl> impl_;
};

}  // namespace ChiaKey

#endif
