// Picking the lexicon's own text back over one the walk revised has to stick.
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

#include "Graph.h"
#include "LanguageModel.h"
#include "OVIMSmartMandarin.h"

using namespace std;
using namespace Manjusri;
using namespace OpenVanilla;

static int failures = 0;

#define CHECK(cond)                                         \
  do {                                                      \
    if (!(cond)) {                                          \
      cerr << "FAIL " << __LINE__ << ": " << #cond << endl; \
      failures++;                                           \
    }                                                       \
  } while (0)

static OVSQLiteConnection* BuildFixture(const string& path) {
  remove(path.c_str());
  OVSQLiteConnection* db = OVSQLiteConnection::Open(path);
  if (!db) return 0;

  db->execute("CREATE TABLE unigrams (qstring, current, probability, backoff)");
  db->execute("CREATE TABLE bigrams (qstring, previous, current, probability)");
  db->execute(
      "CREATE TABLE user_bigram_cache (qstring, previous, current, "
      "probability)");
  db->execute("CREATE TABLE user_candidate_override_cache (qstring, current)");
  db->execute("CREATE TABLE user_context_override_cache (qstring, current)");
  db->execute(
      "CREATE TABLE user_learning_stats (store, qstring, selection_count, "
      "last_used)");
  db->execute(
      "CREATE UNIQUE INDEX user_learning_stats_key ON user_learning_stats "
      "(store, qstring)");
  db->execute(
      "CREATE UNIQUE INDEX ovr_u ON user_candidate_override_cache (qstring)");
  db->execute(
      "CREATE UNIQUE INDEX ctx_u ON user_context_override_cache (qstring)");
  db->execute("CREATE UNIQUE INDEX big_u ON user_bigram_cache (qstring)");

  db->execute("INSERT INTO unigrams VALUES('*', '*', -8.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('!', '', 0.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('$', '', 0.0, 0.0)");

  // P is the lexicon's answer for R1, but the bigram Q -> N makes the walk
  // show Q at the start of the sentence
  db->execute("INSERT INTO unigrams VALUES('R1', 'P', -1.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R1', 'Q', -1.1, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R2', 'N', -1.3, 0.0)");
  db->execute("INSERT INTO bigrams VALUES('R1 R2', 'Q', 'N', -0.2)");

  return db;
}

// Types R1 R2 and, if want is given, picks it for R1. Returns the walk's text
// before any pick.
static const string Type(LanguageModel* lm, const string& want) {
  ManjusriComposer composer(lm);
  composer.clear();
  composer.insertAt(1, "R1");
  composer.insertAt(2, "R2");
  composer.update();

  const string got = composer.composedString();
  if (want.empty()) return got;

  vector<string> candidates =
      composer.collectCandidates(composer.cursorLeftBound(), false);
  for (size_t i = 0; i < candidates.size(); i++)
    if (candidates[i] == want) {
      composer.chooseCandidate(i);
      break;
    }

  return got;
}

int main(int argc, char** argv) {
  const string tempDir = argc > 1 ? argv[1] : "/tmp";
  const string path = tempDir + "/revised-word-correction.db";
  OVSQLiteConnection* db = BuildFixture(path);
  if (!db) {
    cerr << "cannot open fixture" << endl;
    return 1;
  }

  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    Node::SetUNK(lm.UNKUnigram().probability, lm.UNKUnigram().backoff);

    CHECK(Type(&lm, "P") == "QN");
    CHECK(Type(&lm, "") == "PN");

    // and picking the revised text again takes the correction back
    CHECK(Type(&lm, "Q") == "PN");
    CHECK(Type(&lm, "") == "QN");
  }
  delete db;
  remove(path.c_str());

  if (failures) {
    cerr << failures << " check(s) failed" << endl;
    return 1;
  }
  cout << "TestRevisedWordCorrectionSticks: OK" << endl;
  return 0;
}
