//
// OVIMSmartMandarinSettings.h
//
// Smart Mandarin's setting names in its plist and what a missing one means.
// Users' files hold these names: renaming one or changing a default silently
// resets their choice. The settings apps in C# and Objective-C repeat them;
// Scripts/tests/test_smart_mandarin_settings.py compares those with this file
// and reads the declarations below, so keep one per line.
//

#ifndef OVIMSmartMandarinSettings_h
#define OVIMSmartMandarinSettings_h

namespace OpenVanilla {
namespace SmartMandarinSettings {

constexpr char kKeyboardLayoutKey[] = "KeyboardLayout";
constexpr char kKeyboardLayoutDefault[] = "Standard";

// empty lets the keyboard layout decide
constexpr char kCandidateSelectionKeysKey[] = "CandidateSelectionKeys";
constexpr char kCandidateSelectionKeysDefault[] = "";

constexpr char kCandidateCursorAtEndOfTargetBlockKey[] = "CandidateCursorAtEndOfTargetBlock";
constexpr bool kCandidateCursorAtEndOfTargetBlockDefault = false;

constexpr char kUseCharactersSupportedByEncodingKey[] = "UseCharactersSupportedByEncoding";
constexpr char kUseCharactersSupportedByEncodingDefault[] = "";

constexpr char kShowCandidateListWithSpaceKey[] = "ShowCandidateListWithSpace";
constexpr bool kShowCandidateListWithSpaceDefault = true;

constexpr char kClearComposingTextWithEscKey[] = "ClearComposingTextWithEsc";
constexpr bool kClearComposingTextWithEscDefault = false;

constexpr char kComposingTextBufferSizeKey[] = "ComposingTextBufferSize";
constexpr int kComposingTextBufferSizeDefault = 20;

constexpr char kShiftKeyAlwaysCommitUppercaseCharactersKey[] = "ShiftKeyAlwaysCommitUppercaseCharacters";
constexpr bool kShiftKeyAlwaysCommitUppercaseCharactersDefault = false;

constexpr char kBacktickPunctuationPrefixKey[] = "BacktickPunctuationPrefix";
constexpr bool kBacktickPunctuationPrefixDefault = false;

constexpr char kToneKeyReplacesPreviousToneKey[] = "ToneKeyReplacesPreviousTone";
constexpr bool kToneKeyReplacesPreviousToneDefault = true;

constexpr char kPunctuationWidthKey[] = "PunctuationWidth";
constexpr char kPunctuationWidthDefault[] = "Lexicon";

constexpr char kLearningPausedKey[] = "LearningPaused";
constexpr bool kLearningPausedDefault = false;

}  // namespace SmartMandarinSettings
}  // namespace OpenVanilla

#endif
