// Converts a lexicon's bigrams table into bigrams.ckb and checks a store
// against the table it came from. A development tool: release stores are
// written by the lexicon builder.
//
//   BigramStoreTool build --lexicon DB --out CKB [--score-min X] [--score-max X] [--pairing-id HEX]
//   BigramStoreTool verify --lexicon DB --store CKB

#include <sqlite3.h>

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "BigramStore.h"
#include "BigramStoreWriter.h"

using namespace std;
using namespace Manjusri;

namespace {

string ArgValue(const vector<string>& args, const string& name,
                const string& fallback = "") {
  for (size_t i = 0; i + 1 < args.size(); i++)
    if (args[i] == name) return args[i + 1];
  return fallback;
}

string ColumnText(sqlite3_stmt* statement, int column) {
  const unsigned char* text = sqlite3_column_text(statement, column);
  return text ? string(reinterpret_cast<const char*>(text)) : string();
}

struct Lexicon {
  sqlite3* db;
  // text -> every reading it is listed under
  map<string, set<string> > readings;

  Lexicon() : db(0) {}
  ~Lexicon() {
    if (db) sqlite3_close(db);
  }

  bool open(const string& path) {
    if (sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READONLY, 0) !=
        SQLITE_OK) {
      cerr << "cannot open lexicon: " << path << endl;
      return false;
    }
    sqlite3_stmt* statement = 0;
    if (sqlite3_prepare_v2(db, "SELECT qstring, current FROM unigrams", -1,
                           &statement, 0) != SQLITE_OK) {
      cerr << "lexicon has no unigrams table" << endl;
      return false;
    }
    while (sqlite3_step(statement) == SQLITE_ROW)
      readings[ColumnText(statement, 1)].insert(ColumnText(statement, 0));
    sqlite3_finalize(statement);
    return true;
  }

  // The table stores "previous-reading current-reading" as one string, and a
  // reading may itself end in a space, so the split is recovered from the
  // readings the two texts are actually listed under.
  bool split(const string& combined, const string& previous,
             const string& current, string& previousReading,
             string& currentReading) const {
    map<string, set<string> >::const_iterator p = readings.find(previous);
    map<string, set<string> >::const_iterator c = readings.find(current);
    if (p == readings.end() || c == readings.end()) return false;
    for (set<string>::const_iterator r = p->second.begin();
         r != p->second.end(); ++r) {
      if (combined.size() <= r->size() + 1 ||
          combined.compare(0, r->size(), *r) || combined[r->size()] != ' ')
        continue;
      const string rest = combined.substr(r->size() + 1);
      if (c->second.count(rest)) {
        previousReading = *r;
        currentReading = rest;
        return true;
      }
    }
    return false;
  }
};

int Build(const vector<string>& args) {
  const string out = ArgValue(args, "--out");
  Lexicon lexicon;
  if (out.empty() || !lexicon.open(ArgValue(args, "--lexicon"))) return 1;

  BigramStoreWriter writer(atof(ArgValue(args, "--score-min", "-12").c_str()),
                           atof(ArgValue(args, "--score-max", "0").c_str()));
  for (map<string, set<string> >::const_iterator t = lexicon.readings.begin();
       t != lexicon.readings.end(); ++t)
    for (set<string>::const_iterator r = t->second.begin();
         r != t->second.end(); ++r)
      writer.addEntry(*r, t->first);

  sqlite3_stmt* statement = 0;
  if (sqlite3_prepare_v2(
          lexicon.db, "SELECT qstring, previous, current, probability FROM bigrams",
          -1, &statement, 0) != SQLITE_OK) {
    cerr << "lexicon has no bigrams table" << endl;
    return 1;
  }
  size_t dropped = 0;
  while (sqlite3_step(statement) == SQLITE_ROW) {
    const string previous = ColumnText(statement, 1);
    const string current = ColumnText(statement, 2);
    string previousReading, currentReading;
    if (!lexicon.split(ColumnText(statement, 0), previous, current,
                       previousReading, currentReading) ||
        !writer.addRow(previousReading, previous, currentReading, current,
                       sqlite3_column_double(statement, 3)))
      dropped++;
  }
  sqlite3_finalize(statement);

  // Zeroed unless --pairing-id gives the 32 hex digits the lexicon carries.
  string pairingID(BigramStore::c_pairingIDSize, '\0');
  const string hex = ArgValue(args, "--pairing-id");
  if (!hex.empty()) {
    if (hex.size() != pairingID.size() * 2 ||
        hex.find_first_not_of("0123456789abcdef") != string::npos) {
      cerr << "--pairing-id must be 32 lowercase hex digits" << endl;
      return 1;
    }
    for (size_t i = 0; i < pairingID.size(); ++i)
      pairingID[i] = (char)strtol(hex.substr(i * 2, 2).c_str(), 0, 16);
  }
  string error;
  if (!writer.write(out, pairingID, &error)) {
    cerr << "cannot write " << out << ": " << error << endl;
    return 1;
  }
  cout << "entries: " << writer.entryCount() << "\nrows: " << writer.rowCount()
       << "\ndropped (reading not recoverable): " << dropped << endl;
  return 0;
}

int Verify(const vector<string>& args) {
  Lexicon lexicon;
  if (!lexicon.open(ArgValue(args, "--lexicon"))) return 1;

  BigramStore store;
  string error;
  if (!store.open(ArgValue(args, "--store"), &error) || !store.verify(&error)) {
    cerr << "bad store: " << error << endl;
    return 1;
  }

  const double scoreMin = atof(ArgValue(args, "--score-min", "-12").c_str());
  const double scoreMax = atof(ArgValue(args, "--score-max", "0").c_str());
  const double tolerance = (scoreMax - scoreMin) / 255.0 / 2.0 + 1e-6;

  sqlite3_stmt* statement = 0;
  if (sqlite3_prepare_v2(
          lexicon.db, "SELECT qstring, previous, current, probability FROM bigrams",
          -1, &statement, 0) != SQLITE_OK) {
    cerr << "lexicon has no bigrams table" << endl;
    return 1;
  }
  size_t checked = 0, skipped = 0, missing = 0, wrongScore = 0;
  double worst = 0;
  vector<BigramStore::Row> rows;
  while (sqlite3_step(statement) == SQLITE_ROW) {
    const string previous = ColumnText(statement, 1);
    const string current = ColumnText(statement, 2);
    string previousReading, currentReading;
    if (!lexicon.split(ColumnText(statement, 0), previous, current,
                       previousReading, currentReading)) {
      skipped++;
      continue;
    }
    double expected = sqlite3_column_double(statement, 3);
    if (expected < scoreMin) expected = scoreMin;
    if (expected > scoreMax) expected = scoreMax;

    rows.clear();
    store.lookup(previousReading, currentReading, rows);
    bool found = false;
    for (size_t i = 0; i < rows.size(); i++) {
      if (rows[i].previous != previous || rows[i].current != current) continue;
      found = true;
      // a repeated pair keeps its highest score, so only a lower one is wrong
      const double difference = expected - rows[i].score;
      if (difference > worst) worst = difference;
      if (difference > tolerance) wrongScore++;
      break;
    }
    if (!found) missing++;
    checked++;
  }
  sqlite3_finalize(statement);

  cout << "store rows: " << store.rowCount() << "\nchecked: " << checked
       << "\nskipped (reading not recoverable): " << skipped
       << "\nmissing: " << missing << "\nwrong score: " << wrongScore
       << "\nworst score error: " << worst << endl;
  return missing || wrongScore ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  vector<string> args(argv + (argc > 1 ? 1 : argc), argv + argc);
  if (!args.empty() && args[0] == "build") return Build(args);
  if (!args.empty() && args[0] == "verify") return Verify(args);
  cerr << "Usage:\n"
       << "  BigramStoreTool build --lexicon DB --out CKB\n"
       << "        [--score-min X] [--score-max X]\n"
       << "  BigramStoreTool verify --lexicon DB --store CKB\n";
  return 1;
}
