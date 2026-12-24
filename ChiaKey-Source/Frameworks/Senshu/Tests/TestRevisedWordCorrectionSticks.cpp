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

  // the lexicon picks P for R1; the bigram Q -> N makes the walk show Q
  db->execute("INSERT INTO unigrams VALUES('R1', 'P', -1.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R1', 'Q', -1.1, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R2', 'N', -1.3, 0.0)");
  db->execute("INSERT INTO bigrams VALUES('R1 R2', 'Q', 'N', -0.2)");
  // a sentence opener that shift() can commit
  db->execute("INSERT INTO unigrams VALUES('R0', 'A', -1.0, 0.0)");

  // abc wins through b -> c; once c is picked, a2 -> b2 would take over
  db->execute("INSERT INTO unigrams VALUES('S1', 'a', -1.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('S1', 'a2', -1.1, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('S2', 'b', -1.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('S2', 'b2', -1.1, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('S3', 'c', -1.3, 0.0)");
  db->execute("INSERT INTO bigrams VALUES('S1 S2', 'a2', 'b2', -0.2)");
  db->execute("INSERT INTO bigrams VALUES('S2 S3', 'b', 'c', -0.05)");

  // XY outscores x y; W is typed into the middle of it later
  db->execute("INSERT INTO unigrams VALUES('T1', 'x', -2.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('T2', 'y', -2.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('T1T2', 'XY', -1.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('T3', 'z', -1.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('T4', 'w', -1.0, 0.0)");

  // UV outscores u v, so v's context pick for R1 does not apply after UV
  db->execute("INSERT INTO unigrams VALUES('U1', 'u', -2.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('U2', 'v', -2.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('U1U2', 'UV', -1.0, 0.0)");
  db->execute("INSERT INTO bigrams VALUES('U1U2 R1', 'UV', 'Q', -0.5)");

  return db;
}

static bool Pick(ManjusriComposer& composer, size_t word, const string& want) {
  vector<string> candidates =
      composer.collectCandidates(composer.cursorLeftBound() + word, false);
  for (size_t i = 0; i < candidates.size(); i++)
    if (candidates[i] == want) {
      composer.chooseCandidate(i);
      return true;
    }
  return false;
}

static void Start(ManjusriComposer& composer, const vector<string>& readings) {
  composer.clear();
  for (size_t i = 0; i < readings.size(); i++)
    composer.insertAt(i + 1, readings[i]);
  composer.update();
}

static const string Type(LanguageModel* lm, const string& want) {
  ManjusriComposer composer(lm);
  Start(composer, vector<string>({"R1", "R2"}));

  const string got = composer.composedString();
  if (want.size()) Pick(composer, 0, want);
  return got;
}

// the user table only; the lexicon may hold the same pair
static bool HasUserBigram(LanguageModel& lm, OVSQLiteConnection& db,
                          const string& previous, const string& current) {
  lm.saveUserBigramCacheAndCandidateOverrideCache(true, true);
  OVSQLiteStatementRef st = db.prepare(
      "SELECT 1 FROM user_bigram_cache WHERE previous = %Q AND current = %Q",
      previous.c_str(), current.c_str());
  return st && st->step() == SQLITE_ROW;
}

int main(int argc, char** argv) {
  const string tempDir = argc > 1 ? argv[1] : "/tmp";
  const string path = tempDir + "/revised-word-correction.db";

  {
    OVSQLiteConnection* db = BuildFixture(path);
    LanguageModel* lm =
        new LanguageModel(db, 0, false, false, false, true, true);
    Node::SetUNK(lm->UNKUnigram().probability, lm->UNKUnigram().backoff);

    CHECK(Type(lm, "P") == "QN");
    CHECK(Type(lm, "") == "PN");

    // and picking the revised text again takes the correction back
    CHECK(Type(lm, "Q") == "PN");
    CHECK(Type(lm, "") == "QN");
    delete lm;
    delete db;
  }

  // confirming N keeps the revised Q and learns the bigram that was on screen
  {
    OVSQLiteConnection* db = BuildFixture(path);
    LanguageModel* lm =
        new LanguageModel(db, 0, false, false, false, true, true);
    Node::SetUNK(lm->UNKUnigram().probability, lm->UNKUnigram().backoff);

    ManjusriComposer composer(lm);
    Start(composer, vector<string>({"R1", "R2"}));
    CHECK(composer.composedString() == "QN");
    CHECK(Pick(composer, 1, "N"));
    CHECK(composer.composedString() == "QN");
    CHECK(!HasUserBigram(*lm, *db, "P", "N"));
    CHECK(HasUserBigram(*lm, *db, "Q", "N"));
    CHECK(Type(lm, "") == "QN");
    delete lm;
    delete db;
  }

  // a shift() pin is no user correction, so picking P over it must stick
  {
    OVSQLiteConnection* db = BuildFixture(path);
    LanguageModel* lm =
        new LanguageModel(db, 0, false, false, false, true, true);
    Node::SetUNK(lm->UNKUnigram().probability, lm->UNKUnigram().backoff);

    ManjusriComposer composer(lm);
    Start(composer, vector<string>({"R0", "R1", "R2"}));
    CHECK(composer.composedString() == "AQN");
    pair<bool, string> shifted = composer.shift();
    CHECK(shifted.first && shifted.second == "A");
    composer.update();
    CHECK(composer.composedString() == "QN");
    CHECK(Pick(composer, 0, "P"));
    CHECK(composer.composedString() == "PN");
    CHECK(Type(lm, "") == "PN");
    delete lm;
    delete db;
  }

  // nor may it change a word further left whose own text was never revised
  {
    OVSQLiteConnection* db = BuildFixture(path);
    LanguageModel* lm =
        new LanguageModel(db, 0, false, false, false, true, true);
    Node::SetUNK(lm->UNKUnigram().probability, lm->UNKUnigram().backoff);

    ManjusriComposer composer(lm);
    Start(composer, vector<string>({"S1", "S2", "S3"}));
    CHECK(composer.composedString() == "abc");
    CHECK(Pick(composer, 2, "c"));
    CHECK(composer.composedString() == "abc");
    CHECK(!HasUserBigram(*lm, *db, "b2", "c"));
    CHECK(HasUserBigram(*lm, *db, "b", "c"));
    delete lm;
    delete db;
  }

  // a held word split by typing inside it has to give way to the new reading
  {
    OVSQLiteConnection* db = BuildFixture(path);
    LanguageModel* lm =
        new LanguageModel(db, 0, false, false, false, true, true);
    Node::SetUNK(lm->UNKUnigram().probability, lm->UNKUnigram().backoff);

    ManjusriComposer composer(lm);
    Start(composer, vector<string>({"T1", "T2", "T3"}));
    CHECK(composer.composedString() == "XYz");
    CHECK(Pick(composer, 2, "z"));
    CHECK(composer.insertAt(2, "T4"));
    composer.update();
    CHECK(composer.composedString() == "xwyz");
    delete lm;
    delete db;
  }

  // a context pick learned after another previous word is no correction here
  {
    OVSQLiteConnection* db = BuildFixture(path);
    LanguageModel* lm =
        new LanguageModel(db, 0, false, false, false, true, true);
    Node::SetUNK(lm->UNKUnigram().probability, lm->UNKUnigram().backoff);

    {
      ManjusriComposer composer(lm);
      Start(composer, vector<string>({"U2", "R1"}));
      CHECK(composer.composedString() == "vP");
      CHECK(Pick(composer, 1, "Q"));
    }

    ManjusriComposer composer(lm);
    Start(composer, vector<string>({"U1", "U2", "R1"}));
    CHECK(composer.composedString() == "UVQ");
    CHECK(Pick(composer, 2, "P"));

    Start(composer, vector<string>({"U1", "U2", "R1"}));
    CHECK(composer.composedString() == "UVP");
    delete lm;
    delete db;
  }
  // A sentence-start pick made right after typing the word is at the end of
  // the input; once the next reading is typed, the pick must hold for that
  // sentence opening, not only for input that stops there.
  {
    OVSQLiteConnection* db = BuildFixture(path);
    LanguageModel* lm =
        new LanguageModel(db, 0, false, false, false, true, true);
    Node::SetUNK(lm->UNKUnigram().probability, lm->UNKUnigram().backoff);

    ManjusriComposer composer(lm);
    Start(composer, vector<string>({"R1"}));
    CHECK(composer.composedString() == "P");
    CHECK(Pick(composer, 0, "Q"));
    composer.insertAt(2, "T3");
    composer.update();
    CHECK(composer.composedString() == "Qz");

    ManjusriComposer later(lm);
    Start(later, vector<string>({"R1", "T3"}));
    CHECK(later.composedString() == "Qz");
    Start(later, vector<string>({"R1"}));
    CHECK(later.composedString() == "Q");
    // another reading after it is another sentence
    Start(later, vector<string>({"R1", "T4"}));
    CHECK(later.composedString() == "Pw");

    // taking the lexicon's text back forgets both
    Start(later, vector<string>({"R1", "T3"}));
    CHECK(Pick(later, 0, "P"));
    Start(later, vector<string>({"R1", "T3"}));
    CHECK(later.composedString() == "Pz");
    Start(later, vector<string>({"R1"}));
    CHECK(later.composedString() == "P");
    delete lm;
    delete db;
  }
  remove(path.c_str());

  if (failures) {
    cerr << failures << " check(s) failed" << endl;
    return 1;
  }
  cout << "TestRevisedWordCorrectionSticks: OK" << endl;
  return 0;
}
