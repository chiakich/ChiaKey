// Typing-repair statistics: which slips get recorded, and how they persist.
#include <cstdio>
#include <iostream>
#include <string>

#include "OVIMMandarinTypingRepair.h"

using namespace std;
using namespace OpenVanilla;

static int failures = 0;
static string g_tempDir = "/tmp";

#define CHECK(cond)                                         \
  do {                                                      \
    if (!(cond)) {                                          \
      cerr << "FAIL " << __LINE__ << ": " << #cond << endl; \
      failures++;                                           \
    }                                                       \
  } while (0)

// Mirrors the calls OVIMSmartMandarinContext makes around its reading buffer.
struct Typist {
  TypingRepairCounts counts;
  TypingRepairTracker tracker;
  BopomofoReadingBuffer reading;

  explicit Typist(const BopomofoKeyboardLayout* layout =
                      BopomofoKeyboardLayout::StandardLayout())
      : reading(layout) {
    tracker.setSink(&counts);
    tracker.setLayout(layout);
  }

  void type(const string& keys) {
    for (char key : keys) {
      BPMF before = reading.syllable();
      reading.combineKey(key);
      tracker.readingKey(key, before, reading.syllable());
      if (reading.hasToneMarker()) compose(false);
    }
  }

  void space() { compose(true); }

  void compose(bool bySpace, bool inDictionary = true) {
    tracker.syllableComposed(reading.syllable(), bySpace, inDictionary);
    reading.clear();
  }

  void backspace() {
    if (!reading.isEmpty()) {
      tracker.readingBackspace();
      reading.backspace();
    } else {
      tracker.composedBackspace(true);
    }
  }

  size_t count(const string& kind, const string& typed = "",
               const string& intended = "") {
    TypingRepairKey key;
    key.layout = reading.keyboardLayout()->name();
    key.kind = kind;
    key.typed = typed;
    key.intended = intended;
    TypingRepairCounts::const_iterator iter = counts.find(key);
    return iter == counts.end() ? 0 : iter->second.count;
  }

  size_t countKind(const string& kind) {
    size_t total = 0;
    for (const auto& entry : counts)
      if (entry.first.kind == kind) total += entry.second.count;
    return total;
  }
};

// ㄕ then 5 turns the reading into ㄓ; the user backs out and types ㄕˋ.
static void TestZhPressedForFourthTone() {
  Typist t;
  t.type("g5");
  t.backspace();
  t.type("g4");

  CHECK(t.count("reading.sub", "5", "4") == 1);
  CHECK(t.count("overwrite.repaired", "5", "g") == 1);
  CHECK(t.count("syllable") == 1);
  CHECK(t.count("key", "g") == 1);
  CHECK(t.count("key", "4") == 1);
  TypingRepairKey key = {"Standard", "reading.sub", "5", "4"};
  CHECK(t.counts[key].typedLabel == "\xE3\x84\x93");  // ㄓ
  CHECK(t.counts[key].intendedLabel == "\xCB\x8B");   // ˋ
}

// A wrong tone completes the syllable at once, so it is fixed afterwards.
static void TestWrongToneFixedAfterComposing() {
  Typist t;
  t.type("g4");
  t.backspace();
  t.type("g6");

  CHECK(t.count("composed.sub", "4", "6") == 1);
  CHECK(t.count("syllable") == 2);
}

static void TestSpaceIsTheFirstToneKey() {
  Typist t;
  t.type("g");
  t.space();
  t.backspace();
  t.type("g4");

  CHECK(t.count("composed.sub", " ", "4") == 1);
  CHECK(t.count("key", " ") == 1);
}

// The abandoned reading never reached its tone; that is not a missing key.
static void TestUnfinishedReadingAttempt() {
  Typist t;
  t.type("gj");
  t.backspace();
  t.type("u4");

  CHECK(t.count("reading.sub", "j", "u") == 1);
  CHECK(t.countKind("reading.missing") == 0);
}

static void TestKeyThatChangesNothingIsIgnored() {
  Typist t;
  t.type("gjj");  // the second j only re-sets ㄨ
  t.backspace();
  t.type("j4");

  CHECK(t.countKind("reading.sub") == 0);
  CHECK(t.countKind("reading.extra") == 0);
  CHECK(t.countKind("reading.rewrite") == 0);
}

// The kept prefix tells where the slip was: u was pressed where 4 was meant.
static void TestSlipAfterAKeptPrefix() {
  Typist t;
  t.type("gu");
  t.backspace();
  t.type("4");

  CHECK(t.count("reading.sub", "u", "4") == 1);
}

static void TestExtraKeyInComposedSyllable() {
  Typist t;
  t.type("gj4");
  t.backspace();
  t.type("g4");

  CHECK(t.count("composed.extra", "j") == 1);
}

static void TestRetypingAnotherWordIsARewrite() {
  Typist t;
  t.type("g4");
  t.backspace();
  t.type("u6");

  CHECK(t.count("composed.rewrite", "g4", "u6") == 1);
  CHECK(t.countKind("composed.sub") == 0);
  TypingRepairKey key = {"Standard", "composed.rewrite", "g4", "u6"};
  CHECK(t.counts[key].typedLabel == "\xE3\x84\x95\xCB\x8B");     // ㄕˋ
  CHECK(t.counts[key].intendedLabel == "\xE3\x84\xA7\xCB\x8A");  // ㄧˊ
}

// 怎麼 with ˇ dropped composes as ㄇㄜ˙; the rewrite keeps both readings.
static void TestRewriteAfterAMergedSyllable() {
  Typist t;
  t.type("ypak7");
  t.backspace();
  t.type("yp3");

  CHECK(t.count("composed.rewrite", "ak7", "yp3") == 1);
}

// The abandoned reading is compared with as much of the retype as it reached.
static void TestReadingRewriteKeepsTheReachedPrefix() {
  Typist t;
  t.type("gj");
  t.backspace();
  t.backspace();
  t.type("1u4");

  CHECK(t.count("reading.rewrite", "gj", "1u") == 1);
}

// ㄕ was the slip: ㄓ is typed over it and the syllable composes as ㄓㄨˋ.
static void TestOverwriteFixedInPlaceIsKept() {
  Typist t;
  t.type("g5j4");

  CHECK(t.count("overwrite.kept", "5", "g") == 1);
  CHECK(t.countKind("overwrite.kept.late") == 0);
  CHECK(t.countKind("overwrite.repaired") == 0);
  CHECK(t.countKind("reading.sub") == 0);
}

// 不是 with its first ˋ dropped: ㄕ lands on ㄅㄨ and composes as ㄕㄨˋ.
static void TestOverwriteAfterALaterComponentIsLate() {
  Typist t;
  t.type("1jg4");

  CHECK(t.count("overwrite.kept.late", "g", "1") == 1);
  CHECK(t.countKind("overwrite.kept") == 0);
}

// 怎麼 with ˇ dropped: ㄇ is late, and ㄜ over ㄣ is part of the same merge.
static void TestOverwritesAfterALateOneAreLate() {
  Typist t;
  t.type("ypak7");

  CHECK(t.count("overwrite.kept.late", "a", "y") == 1);
  CHECK(t.count("overwrite.kept.late", "k", "p") == 1);
  CHECK(t.countKind("overwrite.kept") == 0);
}

static void TestMiddleVowelAfterVowelIsLate() {
  Typist t;
  t.type("jlu4");

  CHECK(t.count("overwrite.kept.late", "u", "j") == 1);
}

static void TestLateOverwriteDeleted() {
  Typist t;
  t.type("1jg");
  t.backspace();
  t.type("4");

  CHECK(t.count("overwrite.repaired.late", "g", "1") == 1);
}

// A lone key is one edit from any syllable, so it says nothing about a slip.
static void TestOneKeyRestartIsNotASub() {
  Typist t;
  t.type("f");
  t.backspace();
  t.type("j4");

  CHECK(t.count("reading.restart", "f", "j") == 1);
  CHECK(t.countKind("reading.sub") == 0);
}

static void TestOneKeyRetypedIsNothing() {
  Typist t;
  t.type("f");
  t.backspace();
  t.type("fu4");

  CHECK(t.countKind("reading.restart") == 0);
  CHECK(t.countKind("reading.sub") == 0);
}

// ㄓ landed on ㄕ when ˋ was meant, and ㄕ was pressed again to undo it.
static void TestPressingBackIsOneSlipOnTheNextKey() {
  Typist t;
  t.type("g5g4");

  CHECK(t.count("overwrite.reverted", "5", "4") == 1);
  CHECK(t.countKind("overwrite.kept") == 0);
  CHECK(t.count("key", "5") == 0);
  CHECK(t.count("syllable") == 1);
}

static void TestPressingBackBeforeSpace() {
  Typist t;
  t.type("g5g");
  t.space();

  CHECK(t.count("overwrite.reverted", "5", " ") == 1);
}

static void TestPressingBackAfterAnotherKey() {
  Typist t;
  t.type("g5jg4");

  CHECK(t.count("overwrite.reverted", "5", "j") == 1);
  CHECK(t.countKind("overwrite.kept") == 0);
}

static void TestDetourLeavesTheAttempt() {
  Typist t;
  t.type("g5gu");
  t.backspace();
  t.type("j4");

  CHECK(t.count("reading.sub", "u", "j") == 1);
  CHECK(t.count("overwrite.reverted", "5", "u") == 1);
}

static void TestPressingBackWithNothingAfter() {
  Typist t;
  t.type("g5g");
  t.tracker.readingDiscarded();
  t.reading.clear();

  CHECK(t.count("overwrite.reverted", "5", "") == 1);
}

static void TestDeletedOverwriteCannotBePressedBack() {
  Typist t;
  t.type("g5");
  t.backspace();
  t.type("5g4");

  CHECK(t.countKind("overwrite.reverted") == 0);
}

static void TestEscRepairsOverwrites() {
  Typist t;
  t.type("g5");
  t.tracker.readingDiscarded();
  t.reading.clear();

  CHECK(t.count("overwrite.repaired", "5", "g") == 1);
}

static void TestInterruptForgetsTheLastSyllable() {
  Typist t;
  t.type("g4");
  t.tracker.interrupt();  // e.g. an arrow key
  t.backspace();
  t.type("g6");

  CHECK(t.countKind("composed.sub") == 0);
}

static void TestSecondDeletionIsNotASlip() {
  Typist t;
  t.type("g4");
  t.type("u6");
  t.backspace();
  t.backspace();
  t.type("g6");

  CHECK(t.countKind("composed.sub") == 0);
}

static void TestNoCandidate() {
  Typist t;
  t.type("g");
  t.compose(false, false);

  CHECK(t.count("no_candidate", "g") == 1);
}

static void TestCandidatePick() {
  Typist t;
  t.type("g4");
  t.tracker.candidatePicked(3);
  t.tracker.candidatePicked(12);
  t.backspace();
  t.type("g6");

  CHECK(t.count("candidate.pick", "3") == 1);
  CHECK(t.count("candidate.pick", "9+") == 1);
  CHECK(t.countKind("composed.sub") == 0);
}

static void TestNullSinkRecordsNothing() {
  Typist t;
  t.tracker.setSink(0);
  t.type("g5");
  t.backspace();
  t.type("g4");

  CHECK(t.counts.empty());
}

// ㄍ under secure input, ˋ after it ends: the syllable is dropped whole, and
// the next one counts again.
static void TestTaintedReadingIsDropped() {
  Typist t;
  t.tracker.taint();
  t.type("g");
  t.type("4");
  CHECK(t.counts.empty());
  t.backspace();
  t.type("g6");
  CHECK(t.count("syllable") == 1);
  CHECK(t.countKind("composed.sub") == 0);
}

static void TestMultiComponentKeysSkipOverwrites() {
  Typist t(BopomofoKeyboardLayout::HsuLayout());
  t.type("gl");
  t.type("f");

  CHECK(t.countKind("overwrite.kept") == 0);
  CHECK(t.countKind("overwrite.repaired") == 0);
}

static void TestPinyinIsNotTracked() {
  TypingRepairCounts counts;
  TypingRepairTracker tracker;
  tracker.setSink(&counts);
  tracker.setLayout(BopomofoKeyboardLayout::HanyuPinyinLayout());
  tracker.readingKey('s', BPMF(), BPMF(BPMF::S));
  tracker.syllableComposed(BPMF(BPMF::S), true, true);

  CHECK(counts.empty());
}

static void TestStoreAccumulates() {
  const string path = g_tempDir + "/TypingRepairLog.db";
  remove(path.c_str());

  {
    TypingRepairStore store(path);
    Typist t;
    t.type("g5");
    t.backspace();
    t.type("g4");
    CHECK(store.flush(&t.counts));
    CHECK(t.counts.empty());

    t.type("g5");
    t.backspace();
    t.type("g4");
    CHECK(store.flush(&t.counts));
  }

  OVSQLiteConnection* db = OVSQLiteConnection::Open(path);
  CHECK(db != 0);
  if (!db) return;
  OVSQLiteStatementRef statement = db->prepare(
      "SELECT count, typed_label, intended_label FROM typing_repair_stats "
      "WHERE layout = 'Standard' AND kind = 'reading.sub' AND typed = '5' "
      "AND intended = '4'");
  CHECK(statement && statement->step() == SQLITE_ROW);
  if (statement) {
    CHECK(statement->intOfColumn(0) == 2);
    CHECK(string(statement->textOfColumn(1)) == "\xE3\x84\x93");
    CHECK(statement->step() == SQLITE_DONE);
  }
  statement = db->prepare(
      "SELECT count FROM typing_repair_stats WHERE kind = 'syllable'");
  CHECK(statement && statement->step() == SQLITE_ROW &&
        statement->intOfColumn(0) == 2);
  statement = OVSQLiteStatementRef();
  delete db;
  remove(path.c_str());
}

int main(int argc, char** argv) {
  if (argc > 1) g_tempDir = argv[1];

  TestZhPressedForFourthTone();
  TestWrongToneFixedAfterComposing();
  TestSpaceIsTheFirstToneKey();
  TestUnfinishedReadingAttempt();
  TestKeyThatChangesNothingIsIgnored();
  TestSlipAfterAKeptPrefix();
  TestExtraKeyInComposedSyllable();
  TestRetypingAnotherWordIsARewrite();
  TestRewriteAfterAMergedSyllable();
  TestReadingRewriteKeepsTheReachedPrefix();
  TestOverwriteFixedInPlaceIsKept();
  TestOverwriteAfterALaterComponentIsLate();
  TestOverwritesAfterALateOneAreLate();
  TestMiddleVowelAfterVowelIsLate();
  TestLateOverwriteDeleted();
  TestOneKeyRestartIsNotASub();
  TestOneKeyRetypedIsNothing();
  TestPressingBackIsOneSlipOnTheNextKey();
  TestPressingBackBeforeSpace();
  TestPressingBackAfterAnotherKey();
  TestDetourLeavesTheAttempt();
  TestPressingBackWithNothingAfter();
  TestDeletedOverwriteCannotBePressedBack();
  TestEscRepairsOverwrites();
  TestInterruptForgetsTheLastSyllable();
  TestSecondDeletionIsNotASlip();
  TestNoCandidate();
  TestCandidatePick();
  TestNullSinkRecordsNothing();
  TestTaintedReadingIsDropped();
  TestMultiComponentKeysSkipOverwrites();
  TestPinyinIsNotTracked();
  TestStoreAccumulates();

  if (failures) {
    cerr << failures << " failure(s)" << endl;
    return 1;
  }
  cout << "TestTypingRepair passed." << endl;
  return 0;
}
