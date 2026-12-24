//
// OVIMMandarinKeyUtils.h
//
// Shared key helpers for Mandarin input methods.
//

#ifndef OVIMMandarinKeyUtils_h
#define OVIMMandarinKeyUtils_h

#if defined(__APPLE__)
#include <OpenVanilla/OpenVanilla.h>
#else
#include "OpenVanilla.h"
#endif

#include <cctype>

#include "Mandarin.h"

namespace OpenVanilla {
using namespace std;
using namespace Formosa::Mandarin;

inline void OVIMMandarinPushUniqueString(vector<string>* items,
                                         const string& item) {
  if (!item.size()) return;

  for (vector<string>::const_iterator iter = items->begin();
       iter != items->end(); ++iter) {
    if (*iter == item) return;
  }

  items->push_back(item);
}

inline bool OVIMMandarinIsComposeByComponentsKey(const OVKey* key) {
  return key->keyCode() == '/' && key->isCtrlPressed() &&
         !key->isShiftPressed() && !key->isAltPressed() &&
         !key->isOptPressed() && !key->isCommandPressed();
}

// The mac's system check only knows its main font, which has no Extension B.
inline bool OVIMMandarinCanShowComposition(OVEncodingService* service,
                                           const string& encoding,
                                           const string& text) {
  return encoding.empty() ? service->codepointDrawableByAnyFont(text)
                          : service->stringSupportedByEncoding(text, encoding);
}

// What a composed character is read as, for someone who only knew its parts.
inline string OVIMMandarinReadingsOfCharacter(OVSQLiteConnection* db,
                                              const string& character) {
  OVSQLiteStatementRef statement =
      db->prepare("SELECT value FROM readings WHERE key = ?");
  if (!statement) return string();
  statement->bindTextToColumn(character, 1);
  if (statement->step() != SQLITE_ROW) return string();
  const string value = statement->textOfColumn(0);
  string result;
  for (size_t at = 0; at + 2 <= value.size(); at += 2) {
    if (at) result += " / ";
    result += BPMF::FromAbsoluteOrderString(value.substr(at, 2)).composedString();
  }
  return result;
}

inline string OVIMMandarinShiftedASCIIString(unsigned int keyCode) {
  switch (keyCode) {
    case '`':
      return "~";
    case '1':
      return "!";
    case '2':
      return "@";
    case '3':
      return "#";
    case '4':
      return "$";
    case '5':
      return "%";
    case '6':
      return "^";
    case '7':
      return "&";
    case '8':
      return "*";
    case '9':
      return "(";
    case '0':
      return ")";
    case '-':
      return "_";
    case '=':
      return "+";
    case '[':
      return "{";
    case ']':
      return "}";
    case '\\':
      return "|";
    case ';':
      return ":";
    case '\'':
      return "\"";
    case ',':
      return "<";
    case '.':
      return ">";
    case '/':
      return "?";
    default:
      return string();
  }
}

inline vector<string> OVIMMandarinPunctuationKeyStringsForKey(
    const OVKey* key) {
  vector<string> results;
  if (!key) return results;

  unsigned int keyCode = key->keyCode();

  if (key->isShiftPressed()) {
    OVIMMandarinPushUniqueString(
        &results, OVIMMandarinShiftedASCIIString(keyCode));
  }

  OVIMMandarinPushUniqueString(&results, key->receivedString());

  if (keyCode >= 32 && keyCode <= 126) {
    OVIMMandarinPushUniqueString(&results, string(1, (char)keyCode));
  }

  return results;
}

// U+FF01..U+FF5E mirror ASCII ! through ~; the period becomes 。
inline string OVIMMandarinFullWidthPunctuation(char c) {
  if (c <= ' ' || c >= 127 || isalnum((unsigned char)c)) return string();
  if (c == '.') return "\xe3\x80\x82";

  unsigned int cp = 0xFF01 + (c - '!');
  string result;
  result += (char)(0xE0 | (cp >> 12));
  result += (char)(0x80 | ((cp >> 6) & 0x3F));
  result += (char)(0x80 | (cp & 0x3F));
  return result;
}

// not in the lexicon: it ships apart from the app and may predate this
inline string OVIMMandarinBacktickPunctuationForKey(const OVKey* key) {
  if (!key || key->isCombinedFunctionKey()) return string();

  // loaders pass the character the layout already produced with Shift
  unsigned int keyCode = key->keyCode();
  if (keyCode <= ' ' || keyCode >= 127) return string();
  return OVIMMandarinFullWidthPunctuation((char)keyCode);
}

// The ASCII key a punctuation text is a half- or full-width form of, or 0.
inline char OVIMMandarinPunctuationWidthBase(const string& text) {
  if (text.size() == 1) {
    char c = text[0];
    return c > ' ' && c < 127 && !isalnum((unsigned char)c) ? c : 0;
  }
  if (text.size() != 3 || ((unsigned char)text[0] & 0xF0) != 0xE0) return 0;

  unsigned int cp = (((unsigned char)text[0] & 0x0F) << 12) |
                    (((unsigned char)text[1] & 0x3F) << 6) |
                    ((unsigned char)text[2] & 0x3F);
  if (cp >= 0xFF01 && cp <= 0xFF5E) {
    char c = (char)(cp - 0xFEE0);
    return isalnum((unsigned char)c) ? 0 : c;
  }
  if (cp == 0x3002) return '.';
  // KeyKey's full-width caret and the wave dash
  if (cp == 0xFE3F) return '^';
  if (cp == 0x301C) return '~';
  return 0;
}

// The lexicon's top mark says which character the key means (Shift+, is a comma).
inline string OVIMMandarinPunctuationInWidth(const vector<string>& candidates,
                                             char keyCharacter,
                                             bool fullWidth) {
  if (candidates.empty()) return string();
  const char base = OVIMMandarinPunctuationWidthBase(candidates[0]);
  if (!base) {
    if (fullWidth || keyCharacter <= ' ' || keyCharacter >= 127 ||
        isalnum((unsigned char)keyCharacter))
      return candidates[0];
    return string(1, keyCharacter);
  }

  for (vector<string>::const_iterator iter = candidates.begin();
       iter != candidates.end(); ++iter) {
    if (OVIMMandarinPunctuationWidthBase(*iter) == base &&
        ((*iter).size() > 1) == fullWidth)
      return *iter;
  }
  return fullWidth ? OVIMMandarinFullWidthPunctuation(base) : string(1, base);
}

// Half width for everything but the comma and the period.
inline string OVIMMandarinPunctuationInMixedWidth(
    const vector<string>& candidates, char keyCharacter) {
  const char base =
      candidates.empty() ? 0 : OVIMMandarinPunctuationWidthBase(candidates[0]);
  return OVIMMandarinPunctuationInWidth(candidates, keyCharacter,
                                        base == ',' || base == '.');
}

inline vector<string> OVIMMandarinPunctuationQueriesForKey(
    const BopomofoKeyboardLayout* layout, const OVKey* key) {
  vector<string> results;
  vector<string> keyStrings = OVIMMandarinPunctuationKeyStringsForKey(key);
  string prefix = "_punctuation_";

  for (vector<string>::const_iterator iter = keyStrings.begin();
       iter != keyStrings.end(); ++iter) {
    if (layout) {
      OVIMMandarinPushUniqueString(
          &results, prefix + layout->name() + "_" + *iter);
    }

    OVIMMandarinPushUniqueString(&results, prefix + *iter);
  }

  return results;
}
};  // namespace OpenVanilla

#endif
