// A V2 lexicon is recognised by its parameters table: its tuning values are
// read with range checks, its bigram store must carry the lexicon's pairing id,
// and user phrases are read at the lexicon's prior while -1.0 is what is stored.
#include <cmath>
#include <cstdio>
#include <iostream>

#include "BigramStoreWriter.h"
#include "Graph.h"
#include "LanguageModel.h"
#include "Node.h"

using namespace OpenVanilla;
using namespace Manjusri;

static int failures = 0;
#define CHECK(condition) do { if (!(condition)) { \
  std::cerr << "FAIL " << __LINE__ << ": " << #condition << std::endl; \
  ++failures; } } while (0)

static const string c_pairing = "0123456789abcdef";
static const char* c_pairingHex = "30313233343536373839616263646566";

struct NodeProbe : Node {
  static double bonus() { return (double)c_phraseLengthBonus; }
};

static bool Near(double a, double b) { return std::fabs(a - b) < 1e-4; }

static OVSQLiteConnection* OpenLexicon(const string& directory, bool v2,
                                       const char* pairingHex) {
  const string path = directory + "/lexicon.db";
  remove(path.c_str());
  OVSQLiteConnection* db = OVSQLiteConnection::Open(path);
  if (!db) return 0;
  db->execute("CREATE TABLE unigrams (qstring, current, probability, backoff)");
  db->execute("CREATE TABLE chiaki_db_metadata (key, value)");
  for (const char* key : {"!", "$", "*"})
    db->execute("INSERT INTO unigrams VALUES(%Q, '', -8, -0.5)", key);
  db->execute("INSERT INTO unigrams VALUES('a', '甲', -3, -0.5)");
  if (v2) {
    db->execute("CREATE TABLE parameters (key TEXT PRIMARY KEY, value TEXT)");
    db->execute("INSERT INTO parameters VALUES('phrase_length_bonus', '1.2')");
    db->execute("INSERT INTO parameters VALUES('user_phrase_prior', '-5.0')");
    db->execute("INSERT INTO parameters VALUES('backoff_weight', '-0.7')");
    // out of range and not a number: both ignored
    db->execute("INSERT INTO parameters VALUES('unigram_promotion', '7')");
    db->execute("INSERT INTO parameters VALUES('learned_bigram_score', 'x')");
    db->execute("INSERT INTO parameters VALUES('backoff_weight ', '1,5')");
    db->execute("INSERT INTO chiaki_db_metadata VALUES('pairing_id', %Q)",
                pairingHex);
  } else {
    db->execute(
        "CREATE TABLE bigrams (qstring, previous, current, probability)");
  }
  const string userPath = directory + "/user.db";
  remove(userPath.c_str());
  db->execute("ATTACH DATABASE %Q AS userdb", userPath.c_str());
  db->execute(
      "CREATE TABLE userdb.user_unigrams (qstring, current, probability, "
      "backoff)");
  db->execute("INSERT INTO userdb.user_unigrams VALUES('b', '乙', -0.89, 0)");
  // what builds before the p99 prior wrote
  db->execute("INSERT INTO userdb.user_unigrams VALUES('d', '丁', 0.001, 0)");
  return db;
}

static double Stored(OVSQLiteConnection* db, const char* column,
                     const char* text) {
  const string sql = string("SELECT ") + column +
                     " FROM userdb.user_unigrams WHERE current = ?";
  OVSQLiteStatementRef select = db->prepare(sql.c_str());
  select->bindTextToColumn(text, 1);
  double value = 1.0;
  while (select->step() == SQLITE_ROW) value = select->doubleOfColumn(0);
  return value;
}

static void TestV2(const string& directory) {
  BigramStoreWriter writer(-12, 0);
  writer.addEntry("a", "甲");
  writer.addEntry("b", "乙");
  CHECK(writer.addRow("a", "甲", "b", "乙", -1.0));
  CHECK(writer.write(directory + "/bigrams.ckb", c_pairing));

  OVSQLiteConnection* db = OpenLexicon(directory, true, c_pairingHex);
  CHECK(db);
  if (!db) return;
  {
    LanguageModel lm(db, 0, true, false, false);
    const LexiconParameters& parameters = lm.lexiconParameters();
    CHECK(parameters.realProbabilities);
    CHECK(Near(parameters.phraseLengthBonus, 1.2));
    CHECK(Near(parameters.userPhrasePrior, -5.0));
    CHECK(Near(parameters.unigramPromotion, 1.0));
    CHECK(Near(parameters.learnedBigramScore, 0.0));
    CHECK(parameters.rejected.find("unigram_promotion") != string::npos);
    CHECK(parameters.rejected.find("learned_bigram_score") != string::npos);

    Node::ApplyLexiconParameters(parameters);
    CHECK(Near(NodeProbe::bonus(), 1.2));

    // the shared helper the editors call must never hand out a V2 value
    CHECK(Near(UserPhrasePriorProbability(db->connection(), "unigrams"), -1.0));

    // the stored -0.89 is a V1-scale value and must not be used
    UnigramVector found = lm.findUnigrams("b");
    CHECK(found.size() == 1);
    if (found.size() == 1) {
      CHECK(Near(found[0].probability, -5.0));
      CHECK(Near(found[0].backoff, -0.7));
    }

    CHECK(lm.addUserUnigram("c", "丙"));
    CHECK(Near(Stored(db, "probability", "丙"), -1.0));
    // the lexicon's own backoff (-0.5 here) must not reach the shared database
    CHECK(Near(Stored(db, "backoff", "丙"), 0.0));
    // an installed package must stay byte-for-byte what was verified
    CHECK(db->execute("INSERT INTO unigrams VALUES('z', '贅', -1, 0)") !=
          SQLITE_OK);
    CHECK(db->execute("CREATE TABLE bigrams (a)") != SQLITE_OK);
    found = lm.findUnigrams("c");
    CHECK(found.size() == 1 && Near(found[0].probability, -5.0));

    // migration must not move stored values onto the V2 scale
    CHECK(!lm.migrateUserPhrasePriors());
    CHECK(Near(Stored(db, "probability", "乙"), -0.89));
    CHECK(Near(Stored(db, "probability", "丙"), -1.0));
    CHECK(Near(Stored(db, "probability", "丁"), 0.001));

    string error;
    CHECK(lm.openPairedBigramStore(&error));
    CHECK(lm.hasBigramStore());
    CHECK(lm.findBigramsForReadings("a", "b").size() == 1);
  }
  delete db;

  db = OpenLexicon(directory, true, "00000000000000000000000000000000");
  CHECK(db);
  if (!db) return;
  {
    LanguageModel lm(db, 0, true, false, false);
    string error;
    CHECK(!lm.openPairedBigramStore(&error));
    CHECK(!lm.hasBigramStore());
    CHECK(!error.empty());
    // nothing to answer from, and no bigrams table to fall back on
    CHECK(lm.findBigramsForReadings("a", "b").empty());
  }
  delete db;

  remove((directory + "/bigrams.ckb").c_str());
  db = OpenLexicon(directory, true, c_pairingHex);
  CHECK(db);
  if (!db) return;
  {
    LanguageModel lm(db, 0, true, false, false);
    string error;
    CHECK(!lm.openPairedBigramStore(&error));
    CHECK(!lm.hasBigramStore());
  }
  delete db;
}

static void TestV1(const string& directory) {
  OVSQLiteConnection* db = OpenLexicon(directory, false, "");
  CHECK(db);
  if (!db) return;
  {
    LanguageModel lm(db, 0, true, false, false);
    CHECK(!lm.lexiconParameters().realProbabilities);
    // per host process, so kept small; the learning database keeps its own
    OVSQLiteStatementRef pages = db->prepare("PRAGMA main.cache_size");
    CHECK(pages && pages->step() == SQLITE_ROW && pages->intOfColumn(0) == 200);
    // a V1 lexicon loaded after a V2 one puts the built-in values back
    LanguageModel::SetLearnedBigramScore(-2.0);
    Node::ApplyLexiconParameters(lm.lexiconParameters());
    CHECK(Near(NodeProbe::bonus(), 1.0));
    CHECK(Near(LanguageModel::LearnedBigramScore(), 0.0));

    UnigramVector found = lm.findUnigrams("b");
    CHECK(found.size() == 1 && Near(found[0].probability, -0.89));

    string error;
    CHECK(!lm.openPairedBigramStore(&error));
    CHECK(lm.addUserUnigram("c", "丙"));
    // the only real word sits at -3, so that is the V1 prior
    CHECK(Near(Stored(db, "probability", "丙"), -3.0));
    CHECK(Near(Stored(db, "backoff", "丙"), -0.5));
    CHECK(db->execute("CREATE TABLE scratch (a)") == SQLITE_OK);
    CHECK(lm.migrateUserPhrasePriors());
    CHECK(Near(Stored(db, "probability", "丁"), -3.0));
  }
  delete db;
}

static int CountRows(OVSQLiteConnection* db, const char* table) {
  OVSQLiteStatementRef count = db->prepare("SELECT COUNT(*) FROM %s", table);
  return count && count->step() == SQLITE_ROW ? count->intOfColumn(0) : -1;
}

// A key is handled inside one read transaction; a save in the middle of it
// opens its own, which SQLite refuses to nest.
static void TestReadBatch(const string& directory) {
  const string path = directory + "/batch.db";
  remove(path.c_str());
  OVSQLiteConnection* db = OVSQLiteConnection::Open(path);
  CHECK(db != 0);
  if (!db) return;
  db->execute("CREATE TABLE t (x)");

  CHECK(db->beginReadBatch());
  CHECK(!db->beginReadBatch());
  CHECK(sqlite3_get_autocommit(db->connection()) == 0);
  CHECK(CountRows(db, "t") == 0);
  CHECK(db->execute("BEGIN") == SQLITE_OK);
  CHECK(db->execute("INSERT INTO t VALUES(1)") == SQLITE_OK);
  CHECK(db->execute("COMMIT") == SQLITE_OK);
  CHECK(sqlite3_get_autocommit(db->connection()) != 0);
  db->endReadBatch();
  CHECK(CountRows(db, "t") == 1);

  {
    OVSQLiteReadBatch batch(db);
    {
      OVSQLiteReadBatch inner(db);
      CHECK(CountRows(db, "t") == 1);
    }
    // an inner batch must not end the outer one
    CHECK(sqlite3_get_autocommit(db->connection()) == 0);
  }
  CHECK(sqlite3_get_autocommit(db->connection()) != 0);

  // SQL on the raw handle ended the batch: the next one must still open
  CHECK(db->beginReadBatch());
  CHECK(sqlite3_exec(db->connection(), "COMMIT", 0, 0, 0) == SQLITE_OK);
  CHECK(db->beginReadBatch());
  CHECK(sqlite3_get_autocommit(db->connection()) == 0);
  db->endReadBatch();
  CHECK(sqlite3_get_autocommit(db->connection()) != 0);

  // a transaction that is not the batch's is left alone
  CHECK(sqlite3_exec(db->connection(), "BEGIN", 0, 0, 0) == SQLITE_OK);
  CHECK(!db->beginReadBatch());
  db->endReadBatch();
  CHECK(sqlite3_get_autocommit(db->connection()) == 0);
  CHECK(sqlite3_exec(db->connection(), "COMMIT", 0, 0, 0) == SQLITE_OK);

  // A second connection reading the file makes this COMMIT busy while one of
  // our own statements is mid-step; the batch must still not stay open.
  db->execute("INSERT INTO t VALUES(7)");
  db->execute("INSERT INTO t VALUES(8)");
  {
    OVSQLiteConnection* other = OVSQLiteConnection::Open(path);
    CHECK(other != 0);
    OVSQLiteStatementRef otherRead = other->prepare("SELECT x FROM t");
    CHECK(otherRead && otherRead->step() == SQLITE_ROW);
    CHECK(db->beginReadBatch());
    OVSQLiteStatementRef ownRead = db->prepare("SELECT x FROM t");
    CHECK(ownRead && ownRead->step() == SQLITE_ROW);
    OVSQLiteStatementRef write = db->prepare("INSERT INTO t VALUES(9)");
    if (write) write->step();
    db->endReadBatch();
    CHECK(sqlite3_get_autocommit(db->connection()) != 0);
    otherRead.reset();
    delete other;
    CHECK(db->beginReadBatch());
    db->endReadBatch();
    db->execute("DELETE FROM t WHERE x >= 7");
  }

  {
    OVSQLiteReadBatch batch(db);
    CHECK(db->execute("INSERT INTO t VALUES(2)") == SQLITE_OK);
    CHECK(sqlite3_get_autocommit(db->connection()) != 0);
  }
  delete db;

  // what a second connection sees is what reached the file
  db = OVSQLiteConnection::Open(path);
  CHECK(db && CountRows(db, "t") == 2);
  delete db;
}

static bool OffersFive(const string& maxSyllables) {
  OVSQLiteConnection* db = OVSQLiteConnection::Open(":memory:");
  if (!db) return false;
  db->execute("CREATE TABLE unigrams (qstring, current, probability, backoff)");
  db->execute("CREATE TABLE parameters (key, value)");
  if (!maxSyllables.empty())
    db->execute("INSERT INTO parameters VALUES('max_phrase_syllables', %Q)",
                maxSyllables.c_str());
  for (const char* key : {"!", "$", "*"})
    db->execute("INSERT INTO unigrams VALUES(%Q, '', -8, 0)", key);
  const char* const singles[][2] = {
      {"R1", "甲"}, {"R2", "乙"}, {"R3", "丙"}, {"R4", "丁"}, {"R5", "戊"}};
  for (const auto& single : singles)
    db->execute("INSERT INTO unigrams VALUES(%Q, %Q, -6, 0)", single[0],
                single[1]);
  db->execute("INSERT INTO unigrams VALUES('R1R2R3R4', '甲乙丙丁', -2, 0)");
  db->execute("INSERT INTO unigrams VALUES('R1R2R3R4R5', '甲乙丙丁戊', -1, 0)");

  bool inGraph = false, completed = false, fourCompleted = false;
  {
    LanguageModel lm(db, 0, false, false, false, false, false);
    Graph graph(&lm);
    graph.clear();
    const char* const readings[] = {"R1", "R2", "R3", "R4", "R5"};
    for (size_t i = 0; i < 5; ++i)
      graph.insertQueryBlockAndBuild(readings[i], i + 1);
    CandidateVector candidates = graph.candidatesAtIndex(1);
    for (size_t i = 0; i < candidates.size(); ++i)
      if (candidates[i].first.first == "甲乙丙丁戊") inGraph = true;
    UnigramVector found = lm.findPhraseCompletions("R1", "甲");
    for (size_t i = 0; i < found.size(); ++i) {
      if (found[i].current == "甲乙丙丁戊") completed = true;
      if (found[i].current == "甲乙丙丁") fourCompleted = true;
    }
  }
  delete db;
  CHECK(fourCompleted);
  CHECK(inGraph == completed);
  return inGraph;
}

static void TestMaxPhraseSyllables() {
  LexiconParameters parameters;
  CHECK(parameters.maxPhraseSyllables == 8);
  ApplyLexiconParameter(parameters, "max_phrase_syllables", 10);
  CHECK(parameters.maxPhraseSyllables == 10);
  for (double bad : {3.0, 13.0, 9.5}) {
    LexiconParameters rejecting;
    ApplyLexiconParameter(rejecting, "max_phrase_syllables", bad);
    CHECK(rejecting.maxPhraseSyllables == 8);
    CHECK(rejecting.rejected == "max_phrase_syllables ");
  }
  // the graph and completion both stop at the lexicon's limit
  CHECK(OffersFive(""));
  CHECK(!OffersFive("4"));
  CHECK(OffersFive("5"));
}

int main(int argc, char** argv) {
  const string directory = argc > 1 ? argv[1] : ".";
  TestReadBatch(directory);
  TestV2(directory);
  TestV1(directory);
  TestMaxPhraseSyllables();
  if (failures) return 1;
  std::cout << "TestLexiconV2 passed." << std::endl;
  return 0;
}
