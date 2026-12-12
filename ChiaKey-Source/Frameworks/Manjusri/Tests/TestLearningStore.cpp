// Standalone checks for the LearningStore rewrite: eviction policy, read
// recency, and the incremental SQLite round trip (including a table in the old
// 4-column / 2-column shape).
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <thread>

#include "LanguageModel.h"

using namespace std;
using namespace Manjusri;

static int failures = 0;

#define CHECK(cond)                                         \
  do {                                                      \
    if (!(cond)) {                                          \
      cerr << "FAIL " << __LINE__ << ": " << #cond << endl; \
      failures++;                                           \
    }                                                       \
  } while (0)

static void TestEvictionPrefersLeastUsed() {
  LearningStore<string> store(3);
  store.learn("a", "1");
  store.learn("b", "2");
  store.learn("b", "2");  // b now has two selections
  store.learn("c", "3");

  store.learn("d", "4");  // full: must drop a single-selection entry

  CHECK(store.peek("b") != 0);  // twice-selected survives
  CHECK(store.peek("d") != 0);
  CHECK(store.size() == 3);
  // a was the least recently used single-selection entry
  CHECK(store.peek("a") == 0);
  CHECK(store.pendingDeletes().count("a") == 1);
}

static void TestReadRefreshesRecency() {
  LearningStore<string> store(2);
  store.learn("a", "1");
  store.learn("b", "2");
  CHECK(store.fetch("a") != 0);  // a is now the most recent

  store.learn("c", "3");
  CHECK(store.peek("a") != 0);  // survived because the read refreshed it
  CHECK(store.peek("b") == 0);
}

// With nothing left that was picked only once, the victim is still the entry
// with the fewest selections rather than simply the oldest.
static void TestEvictionRanksByCountWhenNothingIsSingle() {
  LearningStore<string> store(3);
  store.learn("a", "1");  // ends up at three selections
  store.learn("a", "1");
  store.learn("a", "1");
  store.learn("b", "2");  // two
  store.learn("b", "2");
  store.learn("c", "3");  // one

  store.learn("d", "4");
  CHECK(store.peek("c") == 0);  // the single-selection entry goes first
  CHECK(store.peek("a") != 0);
  CHECK(store.peek("b") != 0);

  // now a(3), b(2), d(1): the fresh single-selection entry is the cheapest
  // again
  store.learn("e", "5");
  CHECK(store.peek("d") == 0);
  CHECK(store.peek("a") != 0);
  CHECK(store.peek("b") != 0);

  // a(3), b(2), e(1) -> promote e past b, so b becomes the weakest
  store.learn("e", "5");
  store.learn("e", "5");
  store.learn("f", "6");
  CHECK(store.peek("b") == 0);
  CHECK(store.peek("a") != 0);
  CHECK(store.peek("e") != 0);
}

// Lowering the capacity has to shed the excess immediately, not one entry per
// subsequent insertion.
static void TestCapacityShrinkEvictsNow() {
  LearningStore<string> store(10);
  for (int i = 0; i < 8; i++) {
    char key[8];
    snprintf(key, sizeof(key), "k%d", i);
    store.learn(key, "v");
  }
  CHECK(store.size() == 8);

  store.setCapacity(3);
  CHECK(store.capacity() == 3);
  CHECK(store.size() == 3);
  // the survivors are the most recent, and every drop is queued for the disk
  CHECK(store.peek("k7") != 0);
  CHECK(store.peek("k0") == 0);
  CHECK(store.pendingDeletes().count("k0") == 1);

  store.setCapacity(0);  // ignored: a zero-capacity store could hold nothing
  CHECK(store.capacity() == 3);
}

static void TestSelectionCountAndDirtyTracking() {
  LearningStore<string> store(10);
  CHECK(!store.hasPendingWrites());

  store.learn("a", "1");
  CHECK(store.hasPendingWrites());
  CHECK(store.dirtyKeys().size() == 1);
  CHECK(store.peek("a")->selectionCount == 1);

  store.learn("a", "2");
  CHECK(store.peek("a")->selectionCount == 2);
  CHECK(store.peek("a")->value == "2");

  store.markClean();
  CHECK(!store.hasPendingWrites());
  CHECK(store.dirtyKeys().empty());

  // a read must not make the entry dirty again
  store.fetch("a");
  CHECK(!store.hasPendingWrites());

  store.remove("a");
  CHECK(store.peek("a") == 0);
  CHECK(store.pendingDeletes().count("a") == 1);
}

static void TestLoadDoesNotClobberNewerMemory() {
  LearningStore<string> store(10);
  store.learn("a", "fresh");
  CHECK(!store.loadEntry("a", "stale", 9, 1));
  CHECK(store.peek("a")->value == "fresh");
  CHECK(store.peek("a")->selectionCount == 1);
}

// ---- persistence -----------------------------------------------------------

static string g_tempDir = "/tmp";

static const string TempPath(const string& name) {
  return g_tempDir + "/" + name;
}

static int CountRows(OVSQLiteConnection* db, const char* table) {
  OVSQLiteStatementRef s = db->prepare("SELECT COUNT(*) FROM %s", table);
  if (!s) return -1;

  int n = -1;
  while (s->step() == SQLITE_ROW) n = s->intOfColumn(0);
  return n;
}

static string FirstText(OVSQLiteConnection* db, const char* sql) {
  OVSQLiteStatementRef s = db->prepare("%s", sql);
  if (!s) return "";

  string text;
  while (s->step() == SQLITE_ROW) {
    const char* column = s->textOfColumn(0);
    if (column) text = column;
    break;
  }
  return text;
}

static OVSQLiteConnection* MakeLegacyUserDB(const string& path) {
  remove(path.c_str());
  OVSQLiteConnection* db = OVSQLiteConnection::Open(path);
  assert(db);
  // the pre-migration shapes, as created by older ChiaKey and by the Phrase
  // Editor's CREATE TABLE IF NOT EXISTS
  db->execute(
      "CREATE TABLE user_bigram_cache (qstring, previous, current, "
      "probability)");
  db->execute("CREATE TABLE user_candidate_override_cache (qstring, current)");
  db->execute(
      "CREATE TABLE user_unigrams (qstring, current, probability, backoff)");
  db->execute("CREATE TABLE unigrams (qstring, current, probability, backoff)");
  db->execute("CREATE TABLE bigrams (qstring, previous, current, probability)");
  db->execute("INSERT INTO unigrams VALUES('x', 'X', -1.0, -0.5)");
  // a legacy row with no selection_count/last_used, plus a duplicate qstring
  db->execute(
      "INSERT INTO user_candidate_override_cache VALUES('legacy', 'L1')");
  db->execute(
      "INSERT INTO user_candidate_override_cache VALUES('legacy', 'L2')");
  return db;
}

// An older ChiaKey build writes these tables positionally; that must keep
// working after the migration, or its learning silently stops persisting.
static void TestOldBuildStillWrites(OVSQLiteConnection* db) {
  CHECK(db->execute("DELETE FROM user_bigram_cache") == SQLITE_OK);
  CHECK(db->execute(
            "INSERT INTO user_bigram_cache VALUES('oq','op','oc',-1.5)") ==
        SQLITE_OK);
  CHECK(db->execute("DELETE FROM user_candidate_override_cache") == SQLITE_OK);
  CHECK(db->execute(
            "INSERT INTO user_candidate_override_cache VALUES('oq','oc')") ==
        SQLITE_OK);
}

// The rollback also has to survive a second migration pass: the grandfather
// marker is already there, so its probe hits a row. An open cursor left over
// from that probe makes the rebuild's DROP TABLE fail as locked, which the
// migration cannot see -- and a dev install sharing this database with the
// release install can perfectly well re-add the columns after the marker.
static void TestRollsBackAfterGrandfatherMarkerExists() {
  const string path = TempPath("learningstore-rollback-again.db");
  remove(path.c_str());
  OVSQLiteConnection* db = OVSQLiteConnection::Open(path);
  assert(db);
  db->execute("CREATE TABLE user_candidate_override_cache (qstring, current)");
  db->execute(
      "CREATE TABLE user_bigram_cache "
      "(qstring, previous, current, probability)");

  // first pass writes the marker
  LanguageModel::MigrateUserLearningTables(db);

  // then an older build re-adds the inline columns
  db->execute("ALTER TABLE user_bigram_cache ADD COLUMN selection_count");
  db->execute("ALTER TABLE user_bigram_cache ADD COLUMN last_used");
  db->execute(
      "INSERT INTO user_bigram_cache VALUES('bq','bp','bc',-2.5,4,99)");

  LanguageModel::MigrateUserLearningTables(db);

  CHECK(!UserTableHasColumn(db, "user_bigram_cache", "selection_count"));
  CHECK(!db->hasTable("user_bigram_cache_rebuild"));
  CHECK(CountRows(db, "user_bigram_cache") == 1);

  {
    OVSQLiteStatementRef s = db->prepare(
        "SELECT selection_count, last_used FROM user_learning_stats "
        "WHERE store = 'bigram' AND qstring = 'bq'");
    CHECK(s != 0);
    if (s) {
      CHECK(s->step() == SQLITE_ROW);
      CHECK(s->intOfColumn(0) == 4);
      CHECK(s->intOfColumn(1) == 99);
    }
  }

  TestOldBuildStillWrites(db);

  delete db;
  remove(path.c_str());
}

// A database that an interim build left with inline stat columns has to come
// back to the original shape, keeping both the rows and the statistics.
static void TestRollsBackInlineStatColumns() {
  const string path = TempPath("learningstore-rollback.db");
  remove(path.c_str());
  OVSQLiteConnection* db = OVSQLiteConnection::Open(path);
  assert(db);
  db->execute(
      "CREATE TABLE user_candidate_override_cache "
      "(qstring, current, selection_count DEFAULT 1, last_used DEFAULT 0)");
  db->execute(
      "CREATE TABLE user_bigram_cache "
      "(qstring, previous, current, probability, "
      "selection_count DEFAULT 1, last_used DEFAULT 0)");
  db->execute(
      "INSERT INTO user_candidate_override_cache VALUES('q','V',7,1234)");

  LanguageModel::MigrateUserLearningTables(db);

  CHECK(!UserTableHasColumn(db, "user_candidate_override_cache",
                            "selection_count"));
  CHECK(!UserTableHasColumn(db, "user_bigram_cache", "selection_count"));
  CHECK(CountRows(db, "user_candidate_override_cache") == 1);

  // the statistics moved to the side table rather than being dropped
  {
    OVSQLiteStatementRef s = db->prepare(
        "SELECT selection_count, last_used FROM user_learning_stats "
        "WHERE store = 'override' AND qstring = 'q'");
    CHECK(s != 0);
    if (s) {
      CHECK(s->step() == SQLITE_ROW);
      CHECK(s->intOfColumn(0) == 7);
      CHECK(s->intOfColumn(1) == 1234);
    }
  }

  // Scoped: statements must be finalized before delete db below.
  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.loadUserCandidateOverrideCache();
    CHECK(lm.fetchCachedOverrideSelection("q") == "V");
  }

  TestOldBuildStillWrites(db);

  delete db;
  remove(path.c_str());
}

static void TestMigrationAndRoundTrip() {
  const string path = TempPath("learningstore-roundtrip.db");
  OVSQLiteConnection* db = MakeLegacyUserDB(path);
  LanguageModel::MigrateUserLearningTables(db);

  // dedupe kept exactly one row for the duplicated qstring
  CHECK(CountRows(db, "user_candidate_override_cache") == 1);

  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.loadUserCandidateOverrideCache();

    // a legacy row survives migration and is readable
    CHECK(lm.fetchCachedOverrideSelection("legacy") == "L2");

    lm.cacheOverrideSelection("q1", "A");
    lm.cacheOverrideSelection("q2", "B");
    lm.cacheUserBigram("p q1", "P", "A");
    lm.saveUserBigramCacheAndCandidateOverrideCache(true, true);
  }

  // reopen against the same tables: learning must come back
  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.loadUserCandidateOverrideCache();
    lm.loadUserBigramCache();
    CHECK(lm.fetchCachedOverrideSelection("q1") == "A");
    CHECK(lm.fetchCachedOverrideSelection("q2") == "B");
    CHECK(lm.fetchCachedOverrideSelection("legacy") == "L2");

    BigramVector bv = lm.findBigrams("p q1");
    CHECK(bv.size() == 1);
    if (bv.size()) CHECK(bv[0].current == "A");

    // re-learning the same key must update in place, not duplicate the row
    lm.cacheOverrideSelection("q1", "C");
    lm.saveUserBigramCacheAndCandidateOverrideCache(true, true);
    CHECK(CountRows(db, "user_candidate_override_cache") == 3);

    // a removal has to reach the table
    lm.removeCachedSelection("q2");
    lm.saveUserBigramCacheAndCandidateOverrideCache(true, true);
    CHECK(CountRows(db, "user_candidate_override_cache") == 2);
  }

  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.loadUserCandidateOverrideCache();
    CHECK(lm.fetchCachedOverrideSelection("q1") == "C");
    CHECK(lm.fetchCachedOverrideSelection("q2") == "");

    // flushing user learning must empty the tables, not just memory
    lm.flushUserCache();
    CHECK(CountRows(db, "user_candidate_override_cache") == 0);
    CHECK(CountRows(db, "user_bigram_cache") == 0);
  }

  delete db;
  remove(path.c_str());
}

// A correction is trusted in the context it was made in immediately, but only
// applies context-free once it has proved general.
static void TestContextKeyedOverrides() {
  const string path = TempPath("learningstore-context.db");
  OVSQLiteConnection* db = MakeLegacyUserDB(path);
  LanguageModel::MigrateUserLearningTables(db);

  {
    LanguageModel lm(db, 0, false, false, false, true, true);

    lm.cacheContextOverrideSelection("p1", "q", "A");
    CHECK(lm.fetchCachedContextOverrideSelection("p1", "q") == "A");
    // a different preceding reading must not inherit it
    CHECK(lm.fetchCachedContextOverrideSelection("p2", "q") == "");
    // and one context is not enough to generalise
    CHECK(!lm.overrideGeneralizesAcrossContexts("q"));

    lm.cacheContextOverrideSelection("p2", "q", "A");
    CHECK(!lm.overrideGeneralizesAcrossContexts("q"));

    // third distinct context: the correction has proved itself for a
    // reading of two or more syllables...
    lm.cacheContextOverrideSelection("p3", "q", "A");
    CHECK(lm.overrideGeneralizesAcrossContexts("q"));
    CHECK(lm.overrideGeneralizesAcrossContexts("q", 2));
    // ...but a single syllable, with its many homophones, needs five
    CHECK(!lm.overrideGeneralizesAcrossContexts("q", 1));
    lm.cacheContextOverrideSelection("p4", "q", "A");
    CHECK(!lm.overrideGeneralizesAcrossContexts("q", 1));
    lm.cacheContextOverrideSelection("p5", "q", "A");
    CHECK(lm.overrideGeneralizesAcrossContexts("q", 1));

    // every sentence start is one context, whatever reading follows it
    lm.cacheContextOverrideSelection(lm.sentenceStartContext("n1"), "s", "A");
    lm.cacheContextOverrideSelection(lm.sentenceStartContext("n2"), "s", "A");
    lm.cacheContextOverrideSelection("p1", "s", "A");
    CHECK(!lm.overrideGeneralizesAcrossContexts("s", 2));
    lm.cacheContextOverrideSelection("p2", "s", "A");
    CHECK(lm.overrideGeneralizesAcrossContexts("s", 2));

    // re-learning a context already seen must not inflate the breadth
    lm.cacheContextOverrideSelection("p1", "other", "B");
    lm.cacheContextOverrideSelection("p1", "other", "B");
    lm.cacheContextOverrideSelection("p1", "other", "B");
    CHECK(!lm.overrideGeneralizesAcrossContexts("other"));

    lm.saveUserBigramCacheAndCandidateOverrideCache(true, true);
  }

  // breadth and context entries have to survive a reload
  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.loadUserCandidateOverrideCache();
    CHECK(lm.fetchCachedContextOverrideSelection("p1", "q") == "A");
    CHECK(lm.fetchCachedContextOverrideSelection("p9", "q") == "");
    CHECK(lm.overrideGeneralizesAcrossContexts("q"));
    CHECK(!lm.overrideGeneralizesAcrossContexts("other"));

    // removing the context entry leaves the reading's breadth alone: the user
    // did make those corrections, whatever is currently resident
    lm.removeCachedContextSelection("p1", "q");
    CHECK(lm.fetchCachedContextOverrideSelection("p1", "q") == "");
    CHECK(lm.overrideGeneralizesAcrossContexts("q"));
    lm.saveUserBigramCacheAndCandidateOverrideCache(true, true);
  }

  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.loadUserCandidateOverrideCache();
    CHECK(lm.fetchCachedContextOverrideSelection("p1", "q") == "");
    CHECK(lm.fetchCachedContextOverrideSelection("p2", "q") == "A");

    lm.flushUserCache();
    CHECK(CountRows(db, "user_context_override_cache") == 0);
    CHECK(!lm.overrideGeneralizesAcrossContexts("q"));
  }

  delete db;
  remove(path.c_str());
}

// Overrides that predate context keying are credited to one short of the gate:
// dormant on the day of the upgrade, so a stray one cannot force itself on
// every context, but one confirmation away from the reach they used to have.
// The credit has to be a one-off -- entries learned afterwards earn it.
static void TestPreExistingOverridesAreGrandfathered() {
  const string path = TempPath("learningstore-grandfather.db");
  OVSQLiteConnection* db = MakeLegacyUserDB(path);
  db->execute("INSERT INTO user_candidate_override_cache VALUES('old', 'O')");

  LanguageModel::MigrateUserLearningTables(db);

  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.loadUserCandidateOverrideCache();
    CHECK(lm.fetchCachedOverrideSelection("old") == "O");
    // Not forced everywhere yet...
    CHECK(!lm.overrideGeneralizesAcrossContexts("old"));

    // ...but the next confirmation in any context gets it there.
    lm.cacheContextOverrideSelection("p1", "old", "O");
    CHECK(lm.overrideGeneralizesAcrossContexts("old"));

    // something learned now starts from one context, not from credit
    lm.cacheOverrideSelection("fresh", "F");
    lm.cacheContextOverrideSelection("p1", "fresh", "F");
    CHECK(!lm.overrideGeneralizesAcrossContexts("fresh"));
    lm.saveUserBigramCacheAndCandidateOverrideCache(true, true);
  }

  // a second migration pass must not hand out free breadth
  LanguageModel::MigrateUserLearningTables(db);
  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.loadUserCandidateOverrideCache();
    CHECK(!lm.overrideGeneralizesAcrossContexts("fresh"));
    CHECK(lm.overrideGeneralizesAcrossContexts("old"));
  }

  delete db;
  remove(path.c_str());
}

// A save that cannot reach the disk must leave the stores dirty so the next one
// retries. Marking them clean on a failed commit loses the correction outright:
// nothing on disk, and nothing in memory saying anything was owed.
static void TestFailedSaveKeepsLearningDirty() {
  const string path = TempPath("learningstore-busy.db");
  OVSQLiteConnection* db = MakeLegacyUserDB(path);
  LanguageModel::MigrateUserLearningTables(db);

  // A second connection holding a write lock: the Phrase Editor, or any other
  // process sharing this database.
  sqlite3* blocker = 0;
  CHECK(sqlite3_open(path.c_str(), &blocker) == SQLITE_OK);
  CHECK(sqlite3_exec(blocker, "BEGIN IMMEDIATE", 0, 0, 0) == SQLITE_OK);

  // Scoped: statements must be finalized before delete db below.
  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.cacheOverrideSelection("q1", "A");
    lm.cacheUserBigram("p q1", "P", "A");

    CHECK(!lm.saveUserBigramCacheAndCandidateOverrideCache(true, true));
    CHECK(CountRows(db, "user_candidate_override_cache") ==
          1);  // only 'legacy'
    CHECK(CountRows(db, "user_bigram_cache") == 0);

    sqlite3_exec(blocker, "COMMIT", 0, 0, 0);
    sqlite3_close(blocker);

    // the retry finds the work still outstanding and lands it
    CHECK(lm.saveUserBigramCacheAndCandidateOverrideCache(true, true));
    CHECK(CountRows(db, "user_candidate_override_cache") == 2);
    CHECK(CountRows(db, "user_bigram_cache") == 1);
    CHECK(lm.fetchCachedOverrideSelection("q1") == "A");
  }

  delete db;
  remove(path.c_str());
}

// A reader, unlike the writer above, lets every write through and blocks only
// the COMMIT. SQLite then leaves the transaction open, so a save that simply
// returned would wedge the connection: every later BEGIN fails "within a
// transaction", and learning stops until the process restarts.
static void TestFailedCommitDoesNotWedgeTheConnection() {
  const string path = TempPath("learningstore-commitbusy.db");
  OVSQLiteConnection* db = MakeLegacyUserDB(path);
  LanguageModel::MigrateUserLearningTables(db);

  sqlite3* reader = 0;
  CHECK(sqlite3_open(path.c_str(), &reader) == SQLITE_OK);
  CHECK(sqlite3_exec(reader, "BEGIN", 0, 0, 0) == SQLITE_OK);
  CHECK(sqlite3_exec(reader, "SELECT * FROM user_bigram_cache", 0, 0, 0) ==
        SQLITE_OK);

  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.cacheOverrideSelection("q1", "A");
    lm.cacheUserBigram("p q1", "P", "A");

    CHECK(!lm.saveUserBigramCacheAndCandidateOverrideCache(true, true));
    CHECK(sqlite3_get_autocommit(db->connection()) == 1);

    sqlite3_exec(reader, "COMMIT", 0, 0, 0);
    sqlite3_close(reader);

    CHECK(lm.saveUserBigramCacheAndCandidateOverrideCache(true, true));
  }

  // A fresh connection sees only committed rows; db itself would also see an
  // uncommitted transaction left open on it.
  OVSQLiteConnection* check = OVSQLiteConnection::Open(path);
  assert(check);
  CHECK(CountRows(check, "user_candidate_override_cache") == 2);
  CHECK(CountRows(check, "user_bigram_cache") == 1);
  delete check;

  delete db;
  remove(path.c_str());
}

// With a busy timeout the same reader is waited out rather than failed on,
// provided it lets go within the timeout.
static void TestBusyTimeoutRidesOutAReader() {
  const string path = TempPath("learningstore-busytimeout.db");
  OVSQLiteConnection* db = MakeLegacyUserDB(path);
  LanguageModel::MigrateUserLearningTables(db);
  db->setBusyTimeout(2000);

  sqlite3* reader = 0;
  CHECK(sqlite3_open(path.c_str(), &reader) == SQLITE_OK);
  CHECK(sqlite3_exec(reader, "BEGIN", 0, 0, 0) == SQLITE_OK);
  CHECK(sqlite3_exec(reader, "SELECT * FROM user_bigram_cache", 0, 0, 0) ==
        SQLITE_OK);
  std::thread release([reader]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    sqlite3_exec(reader, "COMMIT", 0, 0, 0);
  });

  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.cacheOverrideSelection("q1", "A");
    CHECK(lm.saveUserBigramCacheAndCandidateOverrideCache(true, true));
  }

  release.join();
  sqlite3_close(reader);
  delete db;
  remove(path.c_str());
}

// Flushing has to be all or nothing. Clearing memory while the tables survive
// just means the next load brings the discarded learning back, and the IME
// would have told the user it was gone.
static void TestFlushRefusedWhileEditorHoldsLock() {
  const string path = TempPath("learningstore-flushlock.db");
  const string lockPath = TempPath("learningstore-flushlock.lock");
  OVSQLiteConnection* db = MakeLegacyUserDB(path);
  LanguageModel::MigrateUserLearningTables(db);

  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.cacheOverrideSelection("q1", "A");
    CHECK(lm.saveUserBigramCacheAndCandidateOverrideCache(true, true));
  }

  FILE* lock = fopen(lockPath.c_str(), "w");
  CHECK(lock != 0);
  if (lock) fclose(lock);

  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.setUserPhraseEditingLockPath(lockPath);
    lm.loadUserCandidateOverrideCache();

    CHECK(!lm.flushUserCache());
    // neither the tables nor the resident entries were touched
    CHECK(CountRows(db, "user_candidate_override_cache") == 2);
    CHECK(lm.fetchCachedOverrideSelection("q1") == "A");
  }

  remove(lockPath.c_str());

  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.setUserPhraseEditingLockPath(lockPath);
    lm.loadUserCandidateOverrideCache();

    CHECK(lm.flushUserCache());
    CHECK(CountRows(db, "user_candidate_override_cache") == 0);
    CHECK(lm.fetchCachedOverrideSelection("q1") == "");
  }

  delete db;
  remove(path.c_str());
}

// The Phrase Editor's dirty flag advanced: an import may have replaced the
// tables wholesale, so what is on disk supersedes what is held in memory.
static void TestExternalChangeSupersedesMemory() {
  const string path = TempPath("learningstore-external.db");
  const string lockPath = TempPath("learningstore-external.editing");
  const string dirtyPath = TempPath("learningstore-external.dirty");
  remove(lockPath.c_str());
  remove(dirtyPath.c_str());

  OVSQLiteConnection* db = MakeLegacyUserDB(path);
  LanguageModel::MigrateUserLearningTables(db);

  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.setUserPhraseEditingLockPath(lockPath);
    lm.cacheOverrideSelection("q1", "A");
    CHECK(lm.saveUserBigramCacheAndCandidateOverrideCache(true, true));

    // The editor replaces the table wholesale and touches the dirty flag.
    CHECK(db->execute("UPDATE user_candidate_override_cache "
                      "SET current = 'B'") == SQLITE_OK);
    FILE* dirty = fopen(dirtyPath.c_str(), "w");
    CHECK(dirty != 0);
    if (dirty) fclose(dirty);

    // A reload yields to the disk, dropping the resident entry.
    lm.loadUserCandidateOverrideCache();
    CHECK(lm.fetchCachedOverrideSelection("q1") == "B");

    // And nothing stale is owed back to the tables.
    CHECK(!lm.saveUserBigramCacheAndCandidateOverrideCache(true, true));
    CHECK(FirstText(db, "SELECT current FROM user_candidate_override_cache") ==
          "B");
  }

  delete db;
  remove(path.c_str());
  remove(dirtyPath.c_str());
}

// The same dirty flag advances on an ordinary phrase add/edit/delete, which
// leaves the learning tables alone. Writes are suspended for the whole editor
// session, so anything learned during it exists only in memory: dropping on
// that flag alone threw away every correction the user made while the editor
// happened to be open.
static void TestPhraseEditKeepsPendingLearning() {
  const string path = TempPath("learningstore-phraseedit.db");
  const string lockPath = TempPath("learningstore-phraseedit.editing");
  const string dirtyPath = TempPath("learningstore-phraseedit.dirty");
  remove(lockPath.c_str());
  remove(dirtyPath.c_str());

  OVSQLiteConnection* db = MakeLegacyUserDB(path);
  LanguageModel::MigrateUserLearningTables(db);

  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.setUserPhraseEditingLockPath(lockPath);

    // Learned while the editor holds the lock, so nothing reaches the tables.
    FILE* lock = fopen(lockPath.c_str(), "w");
    CHECK(lock != 0);
    if (lock) fclose(lock);
    lm.cacheOverrideSelection("q1", "A");
    CHECK(!lm.saveUserBigramCacheAndCandidateOverrideCache(true, true));

    // The editor renames a phrase: user_unigrams changes, the learning tables
    // do not, and the dirty flag advances all the same.
    CHECK(db->execute("INSERT INTO user_unigrams VALUES "
                      "('aJ wl', 'X', '-1.0', '0.0')") == SQLITE_OK);
    FILE* dirty = fopen(dirtyPath.c_str(), "w");
    CHECK(dirty != 0);
    if (dirty) fclose(dirty);

    // Session over: the correction is still owed, and this time it lands.
    remove(lockPath.c_str());
    CHECK(lm.saveUserBigramCacheAndCandidateOverrideCache(true, true));
    CHECK(FirstText(db, "SELECT current FROM user_candidate_override_cache "
                        "WHERE qstring = 'q1'") == "A");
    CHECK(lm.fetchCachedOverrideSelection("q1") == "A");
  }

  delete db;
  remove(path.c_str());
  remove(dirtyPath.c_str());
}

// Breadth counts distinct contexts; evicting the context entry and correcting
// in the same context again must not count that context twice.
static void TestEvictionDoesNotRecountContext() {
  const string path = TempPath("learningstore-recount.db");
  OVSQLiteConnection* db = MakeLegacyUserDB(path);
  LanguageModel::MigrateUserLearningTables(db);

  {
    // Context store capacity 2 (override capacity * 2), so two corrections
    // for another reading evict q1's context entry.
    LanguageModel lm(db, 0, false, false, false, true, true, 100, 1);
    lm.cacheContextOverrideSelection("p1", "q1", "A");
    lm.cacheContextOverrideSelection("x1", "r1", "B");
    lm.cacheContextOverrideSelection("x2", "r1", "B");  // q1@p1 evicted

    // The same context corrected again is not new evidence.
    lm.cacheContextOverrideSelection("p1", "q1", "A");
    lm.cacheContextOverrideSelection("p2", "q1", "A");
    CHECK(!lm.overrideGeneralizesAcrossContexts("q1"));

    // A genuinely new third context still generalizes.
    lm.cacheContextOverrideSelection("p3", "q1", "A");
    CHECK(lm.overrideGeneralizesAcrossContexts("q1"));

    CHECK(lm.saveUserBigramCacheAndCandidateOverrideCache(true, true));
    CHECK(FirstText(db, "SELECT COUNT(*) FROM user_learning_stats "
                        "WHERE store = 'override_breadth_ctx'") == "5");

    // The counted pair survives a save + eviction round trip too: correcting
    // an evicted context again after the save adds no new pair row.
    lm.cacheContextOverrideSelection("x3", "r1", "B");
    lm.cacheContextOverrideSelection("x4", "r1", "B");  // q1@p3 evicted
    lm.cacheContextOverrideSelection("p3", "q1", "A");
    CHECK(lm.saveUserBigramCacheAndCandidateOverrideCache(true, true));
    // +x3 and x4: r1 counts up to LanguageModel::BreadthCap(), the highest
    // gate. Re-correcting the evicted q1@p3 adds nothing because its pair row
    // already exists.
    CHECK(FirstText(db, "SELECT COUNT(*) FROM user_learning_stats "
                        "WHERE store = 'override_breadth_ctx'") == "7");

    // A revert forgets the counted contexts along with the breadth.
    lm.removeCachedSelection("q1");
    CHECK(lm.saveUserBigramCacheAndCandidateOverrideCache(true, true));
    CHECK(FirstText(db, "SELECT COUNT(*) FROM user_learning_stats "
                        "WHERE store = 'override_breadth_ctx' "
                        "AND qstring LIKE 'q1%'") == "0");
    CHECK(FirstText(db, "SELECT COUNT(*) FROM user_learning_stats "
                        "WHERE store = 'override_breadth_ctx'") == "4");
  }

  delete db;
  remove(path.c_str());
}

// Taking a reading back to the lexicon's own answer drops the breadth with it,
// so a later correction has to earn its way to being general again.
static void TestRevertingAnOverrideDropsItsBreadth() {
  const string path = TempPath("learningstore-breadth.db");
  OVSQLiteConnection* db = MakeLegacyUserDB(path);
  LanguageModel::MigrateUserLearningTables(db);

  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.cacheOverrideSelection("q1", "A");
    lm.cacheContextOverrideSelection("p1", "q1", "A");
    lm.cacheContextOverrideSelection("p2", "q1", "A");
    lm.cacheContextOverrideSelection("p3", "q1", "A");
    CHECK(lm.overrideGeneralizesAcrossContexts("q1"));
    CHECK(lm.saveUserBigramCacheAndCandidateOverrideCache(true, true));

    lm.removeCachedSelection("q1");
    CHECK(!lm.overrideGeneralizesAcrossContexts("q1"));

    // a reload in between (loadConfig() does this on every preference change)
    // must not resurrect the row we just dropped -- neither the breadth nor
    // the override entry itself
    lm.loadUserCandidateOverrideCache();
    CHECK(!lm.overrideGeneralizesAcrossContexts("q1"));
    CHECK(lm.fetchCachedOverrideSelection("q1") == "");
    CHECK(lm.saveUserBigramCacheAndCandidateOverrideCache(true, true));
  }

  {
    LanguageModel lm(db, 0, false, false, false, true, true);
    lm.loadUserCandidateOverrideCache();
    CHECK(!lm.overrideGeneralizesAcrossContexts("q1"));
    // re-learning starts over rather than generalising for free
    lm.cacheOverrideSelection("q1", "B");
    lm.cacheContextOverrideSelection("p1", "q1", "B");
    CHECK(!lm.overrideGeneralizesAcrossContexts("q1"));
  }

  delete db;
  remove(path.c_str());
}

// A cache hit is handed straight back now, so what goes into the cache has to
// be sorted; otherwise the walk would read whatever row SQLite happened to
// yield first.
static void TestCachedBigramsComeBackSorted() {
  const string path = TempPath("learningstore-bigramsort.db");
  remove(path.c_str());
  OVSQLiteConnection* db = OVSQLiteConnection::Open(path);
  assert(db);
  db->execute("CREATE TABLE unigrams (qstring, current, probability, backoff)");
  db->execute("CREATE TABLE bigrams (qstring, previous, current, probability)");
  db->execute(
      "CREATE TABLE user_bigram_cache "
      "(qstring, previous, current, probability)");
  db->execute("CREATE TABLE user_candidate_override_cache (qstring, current)");
  // deliberately inserted worst-first
  db->execute("INSERT INTO bigrams VALUES('p q', 'P', 'WORST', -3.0)");
  db->execute("INSERT INTO bigrams VALUES('p q', 'P', 'BEST', -0.5)");
  db->execute("INSERT INTO bigrams VALUES('p q', 'P', 'MIDDLE', -1.5)");
  LanguageModel::MigrateUserLearningTables(db);

  // Scoped: statements must be finalized before delete db below.
  {
    LanguageModel lm(db, 0, false, false, false, true, true);

    BigramVector first = lm.findBigrams("p q");
    CHECK(first.size() == 3);
    if (first.size() == 3) CHECK(first[0].current == "BEST");

    // second call comes from m_bigramCache
    BigramVector cached = lm.findBigrams("p q");
    CHECK(cached.size() == 3);
    if (cached.size() == 3) CHECK(cached[0].current == "BEST");

    // and a learned entry still outranks the lexicon on a cache hit
    lm.cacheUserBigram("p q", "P", "LEARNED");
    BigramVector merged = lm.findBigrams("p q");
    CHECK(merged.size() == 4);
    if (merged.size() == 4) CHECK(merged[0].current == "LEARNED");
  }

  delete db;
  remove(path.c_str());
}

// A hand-added phrase lands at the lexicon's 99th-percentile probability, not
// above every real word; a lexicon with no real words falls back to -1.0.
static void TestAddedPhraseGetsNeutralPrior() {
  const string path = TempPath("learningstore-phrase-prior.db");
  const string userPath = TempPath("learningstore-phrase-prior-user.db");
  remove(path.c_str());
  remove(userPath.c_str());
  OVSQLiteConnection* db = OVSQLiteConnection::Open(path);
  assert(db);
  db->execute("CREATE TABLE unigrams (qstring, current, probability, backoff)");
  db->execute("CREATE TABLE bigrams (qstring, previous, current, probability)");
  // 300 real words from -0.01 downwards, plus the rows that sit at or above 0
  for (int i = 1; i <= 300; i++)
    db->execute("INSERT INTO unigrams VALUES('q%d', 'w%d', -0.01 * %d, 0.0)",
                i, i, i);
  db->execute("INSERT INTO unigrams VALUES('!', '', 0.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('p', '、', 0.001, 0.0)");
  db->execute("ATTACH DATABASE %Q AS userdb", userPath.c_str());
  db->execute(
      "CREATE TABLE userdb.user_unigrams (qstring, current, probability, "
      "backoff)");

  {
    LanguageModel lm(db, 0, true, false, false, true, true);
    CHECK(lm.addUserUnigram("new", "NEW"));
    // the same phrase again is still refused, not reinforced
    CHECK(!lm.addUserUnigram("new", "NEW"));
  }

  double stored = 1.0;
  {
    OVSQLiteStatementRef s = db->prepare(
        "SELECT probability FROM userdb.user_unigrams WHERE qstring = 'new'");
    if (s) {
      while (s->step() == SQLITE_ROW) stored = s->doubleOfColumn(0);
    }
  }
  // 300 real words: the cut-off is the 4th highest, -0.04
  CHECK(fabs(stored - (-0.04)) < 1e-9);

  // no real words at all: fall back to what the Phrase Editor writes
  CHECK(db->execute("DELETE FROM unigrams WHERE probability < 0") == SQLITE_OK);
  {
    LanguageModel lm(db, 0, true, false, false, true, true);
    CHECK(lm.addUserUnigram("bare", "BARE"));
  }
  stored = 1.0;
  {
    OVSQLiteStatementRef s = db->prepare(
        "SELECT probability FROM userdb.user_unigrams WHERE qstring = 'bare'");
    if (s) {
      while (s->step() == SQLITE_ROW) stored = s->doubleOfColumn(0);
    }
  }
  CHECK(fabs(stored - (-1.0)) < 1e-9);

  // a supplement lexicon takes over the unigram table name; the percentile
  // must be read through the schema-qualified name, not a quoted one
  db->execute("ATTACH DATABASE ':memory:' AS supplement");
  db->execute(
      "CREATE TABLE supplement.unigrams (qstring, current, probability, "
      "backoff)");
  for (int i = 1; i <= 200; i++)
    db->execute(
        "INSERT INTO supplement.unigrams VALUES('s%d', 'v%d', -0.01 * %d, 0.0)",
        i, i, i);
  {
    LanguageModel lm(db, 0, true, false, false, true, true);
    CHECK(lm.addUserUnigram("supp", "SUPP"));
  }
  stored = 1.0;
  {
    OVSQLiteStatementRef s = db->prepare(
        "SELECT probability FROM userdb.user_unigrams WHERE qstring = 'supp'");
    if (s) {
      while (s->step() == SQLITE_ROW) stored = s->doubleOfColumn(0);
    }
  }
  // 200 real words: the cut-off is the 3rd highest, -0.03
  CHECK(fabs(stored - (-0.03)) < 1e-9);

  delete db;
  remove(path.c_str());
  remove(userPath.c_str());
}

static double UserProbability(OVSQLiteConnection* db, const string& qstring) {
  double stored = 1.0;
  OVSQLiteStatementRef s = db->prepare(
      "SELECT probability FROM userdb.user_unigrams WHERE qstring = %Q",
      qstring.c_str());
  if (s) {
    while (s->step() == SQLITE_ROW) stored = s->doubleOfColumn(0);
  }
  return stored;
}

// Counts how often the prior is asked for: each first ask scans the lexicon.
class PriorCountingModel : public LanguageModel {
 public:
  explicit PriorCountingModel(OVSQLiteConnection* db)
      : LanguageModel(db, 0, true, false, false, true, true) {}
  double cachedUserPhrasePriorProbability() override {
    ++asks;
    return LanguageModel::cachedUserPhrasePriorProbability();
  }
  int asks = 0;
};

static void TestOldPhraseWeightsMigrate() {
  const string path = TempPath("learningstore-phrase-migrate.db");
  const string userPath = TempPath("learningstore-phrase-migrate-user.db");
  remove(path.c_str());
  remove(userPath.c_str());
  OVSQLiteConnection* db = OVSQLiteConnection::Open(path);
  assert(db);
  db->execute("CREATE TABLE unigrams (qstring, current, probability, backoff)");
  db->execute("CREATE TABLE bigrams (qstring, previous, current, probability)");
  for (int i = 1; i <= 300; i++)
    db->execute("INSERT INTO unigrams VALUES('q%d', 'w%d', -0.01 * %d, 0.0)",
                i, i, i);
  db->execute("ATTACH DATABASE %Q AS userdb", userPath.c_str());
  db->execute(
      "CREATE TABLE userdb.user_unigrams (qstring, current, probability, "
      "backoff)");
  // the engine's old maximum, its zero fallback, the editors' -1.0 as a number
  // and as the text an importer bound, and one weight nobody wrote by default
  db->execute("INSERT INTO userdb.user_unigrams VALUES('max', 'A', 0.001, 0)");
  db->execute("INSERT INTO userdb.user_unigrams VALUES('zero', 'B', -1e-7, 0)");
  db->execute("INSERT INTO userdb.user_unigrams VALUES('ed', 'C', -1.0, 0)");
  db->execute("INSERT INTO userdb.user_unigrams VALUES('txt', 'D', '-1.0', 0)");
  db->execute("INSERT INTO userdb.user_unigrams VALUES('own', 'E', -2.5, 0)");

  {
    LanguageModel lm(db, 0, true, false, false, true, true);
    CHECK(lm.migrateUserPhrasePriors());
  }
  CHECK(fabs(UserProbability(db, "max") - (-0.04)) < 1e-9);
  CHECK(fabs(UserProbability(db, "zero") - (-0.04)) < 1e-9);
  CHECK(fabs(UserProbability(db, "ed") - (-0.04)) < 1e-9);
  CHECK(fabs(UserProbability(db, "txt") - (-0.04)) < 1e-9);
  CHECK(fabs(UserProbability(db, "own") - (-2.5)) < 1e-9);

  // the editor's lock suspends every user-DB write, this one included
  const string lockPath = TempPath("learningstore-phrase-migrate.editing");
  FILE* lock = fopen(lockPath.c_str(), "w");
  if (lock) fclose(lock);
  db->execute("UPDATE userdb.user_unigrams SET probability = 0.001 "
              "WHERE qstring = 'max'");
  {
    LanguageModel lm(db, 0, true, false, false, true, true);
    lm.setUserPhraseEditingLockPath(lockPath);
    CHECK(!lm.migrateUserPhrasePriors());
  }
  CHECK(fabs(UserProbability(db, "max") - 0.001) < 1e-9);
  remove(lockPath.c_str());

  // a placeholder left: the prior is computed once and the row moves
  {
    PriorCountingModel lm(db);
    CHECK(lm.migrateUserPhrasePriors());
    CHECK(lm.asks == 1);
  }
  CHECK(fabs(UserProbability(db, "max") - (-0.04)) < 1e-9);

  // nothing left to move: every start after that skips the lexicon scan
  {
    PriorCountingModel lm(db);
    CHECK(!lm.migrateUserPhrasePriors());
    CHECK(lm.asks == 0);
  }
  CHECK(!UserPhrasePriorsNeedMigration(db->connection(), "userdb.user_unigrams"));
  db->execute("INSERT INTO userdb.user_unigrams VALUES('txt2', 'F', '-1.0', 0)");
  CHECK(UserPhrasePriorsNeedMigration(db->connection(), "userdb.user_unigrams"));
  // a missing table is nothing to move, not an error
  CHECK(!UserPhrasePriorsNeedMigration(db->connection(), "userdb.no_such_table"));

  delete db;
  remove(path.c_str());
  remove(userPath.c_str());
}

int main(int argc, char** argv) {
  if (argc > 1) g_tempDir = argv[1];

  TestEvictionPrefersLeastUsed();
  TestReadRefreshesRecency();
  TestEvictionRanksByCountWhenNothingIsSingle();
  TestCapacityShrinkEvictsNow();
  TestSelectionCountAndDirtyTracking();
  TestLoadDoesNotClobberNewerMemory();
  TestMigrationAndRoundTrip();
  TestRollsBackInlineStatColumns();
  TestRollsBackAfterGrandfatherMarkerExists();
  TestContextKeyedOverrides();
  TestPreExistingOverridesAreGrandfathered();
  TestFailedSaveKeepsLearningDirty();
  TestFailedCommitDoesNotWedgeTheConnection();
  TestBusyTimeoutRidesOutAReader();
  TestFlushRefusedWhileEditorHoldsLock();
  TestExternalChangeSupersedesMemory();
  TestPhraseEditKeepsPendingLearning();
  TestEvictionDoesNotRecountContext();
  TestRevertingAnOverrideDropsItsBreadth();
  TestCachedBigramsComeBackSorted();
  TestAddedPhraseGetsNeutralPrior();
  TestOldPhraseWeightsMigrate();

  if (failures) {
    cerr << failures << " check(s) failed" << endl;
    return 1;
  }
  cout << "TestLearningStore: OK" << endl;
  return 0;
}
