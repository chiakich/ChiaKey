//
// MJSRBigramStoreFromLexicon.h
//
// Copyright (c) 2026 Chiaki.C. All rights reserved.
//

#ifndef MJSRBigramStoreFromLexicon_h
#define MJSRBigramStoreFromLexicon_h

// Fills a BigramStoreWriter from a lexicon that still keeps its bigrams in
// SQLite. Shared by BigramStoreTool and the core smoke test, which builds its
// own V2 package from a V1 lexicon.

#include <sqlite3.h>

#include <map>
#include <set>
#include <string>

#include "BigramStoreWriter.h"

namespace Manjusri {

class LexiconReadings {
 public:
  bool load(sqlite3* db) {
    sqlite3_stmt* statement = 0;
    if (sqlite3_prepare_v2(db, "SELECT qstring, current FROM unigrams", -1,
                           &statement, 0) != SQLITE_OK) {
      sqlite3_finalize(statement);
      return false;
    }
    while (sqlite3_step(statement) == SQLITE_ROW)
      readings_[Text(statement, 1)].insert(Text(statement, 0));
    sqlite3_finalize(statement);
    return true;
  }

  void addEntries(BigramStoreWriter& writer) const {
    for (Map::const_iterator t = readings_.begin(); t != readings_.end(); ++t)
      for (std::set<std::string>::const_iterator r = t->second.begin();
           r != t->second.end(); ++r)
        writer.addEntry(*r, t->first);
  }

  // The table stores "previous-reading current-reading" as one string, and a
  // reading may itself end in a space, so the split is recovered from the
  // readings the two texts are actually listed under.
  bool split(const std::string& combined, const std::string& previous,
             const std::string& current, std::string& previousReading,
             std::string& currentReading) const {
    Map::const_iterator p = readings_.find(previous);
    Map::const_iterator c = readings_.find(current);
    if (p == readings_.end() || c == readings_.end()) return false;
    for (std::set<std::string>::const_iterator r = p->second.begin();
         r != p->second.end(); ++r) {
      if (combined.size() <= r->size() + 1 ||
          combined.compare(0, r->size(), *r) || combined[r->size()] != ' ')
        continue;
      const std::string rest = combined.substr(r->size() + 1);
      if (c->second.count(rest)) {
        previousReading = *r;
        currentReading = rest;
        return true;
      }
    }
    return false;
  }

  static std::string Text(sqlite3_stmt* statement, int column) {
    const unsigned char* text = sqlite3_column_text(statement, column);
    return text ? std::string(reinterpret_cast<const char*>(text))
                : std::string();
  }

 private:
  typedef std::map<std::string, std::set<std::string> > Map;
  // text -> every reading it is listed under
  Map readings_;
};

// Entries and rows from the bigrams table; false without one. *dropped counts
// rows whose readings could not be recovered or the writer refused.
inline bool AddBigramsFromLexicon(sqlite3* db, BigramStoreWriter& writer,
                                  size_t* dropped) {
  LexiconReadings readings;
  if (!readings.load(db)) return false;
  readings.addEntries(writer);

  sqlite3_stmt* statement = 0;
  if (sqlite3_prepare_v2(
          db, "SELECT qstring, previous, current, probability FROM bigrams", -1,
          &statement, 0) != SQLITE_OK) {
    sqlite3_finalize(statement);
    return false;
  }
  size_t refused = 0;
  while (sqlite3_step(statement) == SQLITE_ROW) {
    const std::string previous = LexiconReadings::Text(statement, 1);
    const std::string current = LexiconReadings::Text(statement, 2);
    std::string previousReading, currentReading;
    if (!readings.split(LexiconReadings::Text(statement, 0), previous, current,
                        previousReading, currentReading) ||
        !writer.addRow(previousReading, previous, currentReading, current,
                       sqlite3_column_double(statement, 3)))
      refused++;
  }
  sqlite3_finalize(statement);
  if (dropped) *dropped = refused;
  return true;
}

}  // namespace Manjusri

#endif
