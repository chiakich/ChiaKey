//
// OVIMMandarinCandidateOrder.h
//
// Candidate order for Traditional Mandarin, which aims to list a reading's
// characters the way Microsoft Bopomofo does. Smart Mandarin does not use it.
//

#ifndef OVIMMandarinCandidateOrder_h
#define OVIMMandarinCandidateOrder_h

#include <algorithm>
#include <climits>
#include <map>
#include <string>
#include <utility>
#include <vector>

#if defined(__APPLE__)
#include <OpenVanilla/OpenVanilla.h>
#else
#include "OpenVanilla.h"
#endif

namespace OpenVanilla {
using namespace std;

inline bool OVIMMandarinIsSingleCharacter(const string& text) {
  if (text.empty()) return false;
  size_t starts = 0;
  for (size_t i = 0; i < text.size(); ++i)
    if (((unsigned char)text[i] & 0xc0) != 0x80) ++starts;
  return starts == 1;
}

// Reorders by the lexicon's optional single_char_order table; texts without a
// row follow the ranked ones in their current order. No table, no change.
inline void OVIMMandarinOrderBySingleCharacterRank(OVSQLiteConnection* db,
                                                   const string& qstring,
                                                   vector<string>* items) {
  OVSQLiteStatementRef select = db->prepare(
      "SELECT current, rank FROM main.single_char_order WHERE qstring = ?");
  if (!select) return;
  select->bindTextToColumn(qstring, 1);
  map<string, int> ranks;
  while (select->step() == SQLITE_ROW) {
    const char* text = select->textOfColumn(0);
    if (text) ranks[text] = select->intOfColumn(1);
  }
  if (ranks.empty()) return;

  vector<pair<pair<int, size_t>, string> > keyed;
  for (size_t i = 0; i < items->size(); ++i) {
    map<string, int>::const_iterator r = ranks.find((*items)[i]);
    keyed.push_back(make_pair(
        make_pair(r == ranks.end() ? INT_MAX : (*r).second, i), (*items)[i]));
  }
  sort(keyed.begin(), keyed.end());
  for (size_t i = 0; i < keyed.size(); ++i) (*items)[i] = keyed[i].second;
}

// The user's one-character phrases for a reading, most probable first. Empty
// when Smart Mandarin has not attached the learning database.
inline vector<string> OVIMMandarinSingleCharacterUserPhrases(
    OVSQLiteConnection* db, const string& qstring) {
  vector<string> phrases;
  OVSQLiteStatementRef select = db->prepare(
      "SELECT current FROM userdb.user_unigrams WHERE qstring = ? "
      "ORDER BY probability DESC");
  if (!select) return phrases;
  select->bindTextToColumn(qstring, 1);
  while (select->step() == SQLITE_ROW) {
    const char* text = select->textOfColumn(0);
    if (text && OVIMMandarinIsSingleCharacter(text) &&
        find(phrases.begin(), phrases.end(), string(text)) == phrases.end())
      phrases.push_back(text);
  }
  return phrases;
}

// User phrases first, then the lexicon's ranked characters, then the rest.
inline void OVIMMandarinOrderReadingCandidates(OVSQLiteConnection* db,
                                               const string& qstring,
                                               vector<string>* items) {
  if (!db || qstring.empty()) return;
  OVIMMandarinOrderBySingleCharacterRank(db, qstring, items);
  const vector<string> phrases =
      OVIMMandarinSingleCharacterUserPhrases(db, qstring);
  items->insert(items->begin(), phrases.begin(), phrases.end());
}

}  // namespace OpenVanilla

#endif
