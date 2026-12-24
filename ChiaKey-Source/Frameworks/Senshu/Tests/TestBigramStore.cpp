// Round-trips a store through the writer and reader, feeds the reader damaged
// files, and checks LanguageModel answers from a store the way it does from
// the bigrams table.
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>

#include "BigramStore.h"
#include "BigramStoreWriter.h"
#include "LanguageModel.h"

using namespace OpenVanilla;
using namespace Manjusri;

static int failures = 0;
#define CHECK(condition) do { if (!(condition)) { \
  std::cerr << "FAIL " << __LINE__ << ": " << #condition << std::endl; \
  ++failures; } } while (0)

static const string c_pairing = "0123456789abcdef";
static const double c_step = 12.0 / 4095.0;

static string ReadFile(const string& path) {
  std::ifstream in(path.c_str(), std::ios::binary);
  return string((std::istreambuf_iterator<char>(in)),
                std::istreambuf_iterator<char>());
}

static void WriteFile(const string& path, const string& bytes) {
  std::ofstream out(path.c_str(), std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), (std::streamsize)bytes.size());
}

static void Put(string& bytes, size_t at, uint32_t value) {
  memcpy(&bytes[at], &value, 4);
}

static bool Has(const vector<BigramStore::Row>& rows, const string& previous,
                const string& current, double score, double step = c_step) {
  for (size_t i = 0; i < rows.size(); i++)
    if (rows[i].previous == previous && rows[i].current == current)
      return std::fabs(rows[i].score - score) <= step / 2 + 1e-9;
  return false;
}

static bool WriteSample(const string& path) {
  BigramStoreWriter writer;
  writer.addEntry("!", "");
  writer.addEntry("a", "甲");
  writer.addEntry("a", "乙");
  // a reading that extends another, and one that ends in a space
  writer.addEntry("a b", "丙");
  writer.addEntry("p ", "空");
  writer.addEntry("b", "丁");
  writer.addEntry("b", "戊");
  writer.addEntry("c", "己");

  CHECK(writer.addRow("!", "", "a", "甲", -1.5));
  CHECK(writer.addRow("a", "甲", "b", "丁", -2.0));
  CHECK(writer.addRow("a", "甲", "b", "戊", -3.0));
  CHECK(writer.addRow("a", "乙", "b", "丁", -4.0));
  CHECK(writer.addRow("a", "甲", "c", "己", -5.0));
  CHECK(writer.addRow("a b", "丙", "c", "己", -6.0));
  CHECK(writer.addRow("p ", "空", "b", "丁", -7.0));
  // repeated pair keeps the higher score; out-of-range scores are clamped
  CHECK(writer.addRow("b", "丁", "c", "己", -9.0));
  CHECK(writer.addRow("b", "丁", "c", "己", -8.0));
  CHECK(writer.addRow("b", "戊", "c", "己", -50.0));
  CHECK(writer.addRow("c", "己", "a", "甲", 3.0));
  CHECK(!writer.addRow("a", "不存在", "b", "丁", -1.0));

  string error;
  const bool written = writer.write(path, c_pairing, &error);
  if (!written) std::cerr << "write: " << error << std::endl;
  return written;
}

static void TestRoundTrip(const string& path) {
  BigramStore store;
  string error;
  CHECK(store.open(path, &error));
  CHECK(store.verify(&error));
  CHECK(store.entryCount() == 8);
  CHECK(store.rowCount() == 10);
  CHECK(store.pairingID() == c_pairing);

  vector<BigramStore::Row> rows;
  store.lookup("a", "b", rows);
  CHECK(rows.size() == 3);
  CHECK(Has(rows, "甲", "丁", -2.0));
  CHECK(Has(rows, "甲", "戊", -3.0));
  CHECK(Has(rows, "乙", "丁", -4.0));

  rows.clear();
  store.lookup("!", "a", rows);
  CHECK(rows.size() == 1 && Has(rows, "", "甲", -1.5));

  // "a" must not pick up the rows of "a b", nor the other way round
  rows.clear();
  store.lookup("a", "c", rows);
  CHECK(rows.size() == 1 && Has(rows, "甲", "己", -5.0));
  rows.clear();
  store.lookup("a b", "c", rows);
  CHECK(rows.size() == 1 && Has(rows, "丙", "己", -6.0));

  rows.clear();
  store.lookup("p ", "b", rows);
  CHECK(rows.size() == 1 && Has(rows, "空", "丁", -7.0));
  rows.clear();
  store.lookup("p", "b", rows);
  CHECK(rows.empty());

  rows.clear();
  store.lookup("b", "c", rows);
  CHECK(rows.size() == 2);
  CHECK(Has(rows, "丁", "己", -8.0));
  CHECK(Has(rows, "戊", "己", -12.0));
  rows.clear();
  store.lookup("c", "a", rows);
  CHECK(rows.size() == 1 && Has(rows, "己", "甲", 0.0));

  rows.clear();
  store.lookup("zz", "a", rows);
  store.lookup("a", "zz", rows);
  store.lookup("", "", rows);
  CHECK(rows.empty());
}

// None of these may crash; each must be refused by open() or by verify().
static void TestDamagedFiles(const string& path, const string& scratch) {
  const string good = ReadFile(path);
  CHECK(good.size() > 64);

  struct Case {
    const char* name;
    string bytes;
  };
  vector<Case> cases;

  Case truncated = {"truncated", good.substr(0, good.size() - 4)};
  cases.push_back(truncated);
  Case header = {"header only", good.substr(0, 40)};
  cases.push_back(header);
  Case empty = {"empty", string()};
  cases.push_back(empty);

  Case magic = {"magic", good};
  magic.bytes[0] = 'X';
  cases.push_back(magic);
  Case version = {"version", good};
  Put(version.bytes, 4, 99);
  cases.push_back(version);
  Case entries = {"entry count", good};
  Put(entries.bytes, 24, 0x00ffffff);
  cases.push_back(entries);
  Case rowCount = {"row count", good};
  Put(rowCount.bytes, 28, 0x7fffffff);
  cases.push_back(rowCount);
  Case range = {"score range", good};
  memcpy(&range.bytes[32], &range.bytes[36], 4);
  cases.push_back(range);

  uint32_t rowOffsetsAt, rowsAt, entryOffsetsAt;
  memcpy(&entryOffsetsAt, &good[40], 4);
  memcpy(&rowOffsetsAt, &good[52], 4);
  memcpy(&rowsAt, &good[56], 4);

  Case entryOffset = {"entry offset", good};
  Put(entryOffset.bytes, entryOffsetsAt + 8, 0xfffffff0);
  cases.push_back(entryOffset);
  Case rowOffset = {"row offset", good};
  Put(rowOffset.bytes, rowOffsetsAt + 8, 0xfffffff0);
  cases.push_back(rowOffset);
  Case rowTarget = {"row target", good};
  Put(rowTarget.bytes, rowsAt,
      (uint32_t)0x000ffffe << BigramStore::c_scoreBits);
  cases.push_back(rowTarget);

  for (size_t i = 0; i < cases.size(); i++) {
    WriteFile(scratch, cases[i].bytes);
    BigramStore store;
    string error;
    bool accepted = store.open(scratch, &error);
    vector<BigramStore::Row> rows;
    if (accepted) {
      // lookups stay in bounds on a file open() let through
      store.lookup("a", "b", rows);
      store.lookup("!", "a", rows);
      store.lookup("b", "c", rows);
      accepted = store.verify(&error);
    }
    if (accepted)
      std::cerr << "FAIL damaged file accepted: " << cases[i].name << std::endl;
    CHECK(!accepted);
  }

  BigramStore missing;
  CHECK(!missing.open(scratch + ".does-not-exist"));
}

// Two paths 0.02 apart used to land on one 8-bit step and tie.
static void TestCloseScoresStayApart(const string& path) {
  BigramStoreWriter writer;
  writer.addEntry("!", "");
  writer.addEntry("a", "甲");
  writer.addEntry("a", "乙");
  CHECK(writer.addRow("!", "", "a", "甲", -3.900));
  CHECK(writer.addRow("!", "", "a", "乙", -3.920));
  CHECK(writer.write(path, c_pairing));
  BigramStore store;
  CHECK(store.open(path) && store.verify());
  vector<BigramStore::Row> rows;
  store.lookup("!", "a", rows);
  CHECK(rows.size() == 2);
  if (rows.size() == 2) CHECK(rows[0].score != rows[1].score);
}

// Packages already installed carry format 1 (24-bit entry, 8-bit score).
static void TestFormatOneStillReads(const string& path, const string& scratch) {
  string bytes = ReadFile(path);
  uint32_t rowCount, rowsAt;
  memcpy(&rowCount, &bytes[28], 4);
  memcpy(&rowsAt, &bytes[56], 4);
  Put(bytes, 4, 1);
  for (uint32_t r = 0; r < rowCount; r++) {
    uint32_t packed;
    memcpy(&packed, &bytes[rowsAt + r * 4], 4);
    const uint32_t q = (uint32_t)std::floor((packed & 0xfff) * 255.0 / 4095.0 + 0.5);
    Put(bytes, rowsAt + r * 4, ((packed >> 12) << 8) | q);
  }
  WriteFile(scratch, bytes);

  BigramStore store;
  string error;
  CHECK(store.open(scratch, &error));
  CHECK(store.verify(&error));
  vector<BigramStore::Row> rows;
  store.lookup("a", "b", rows);
  const double step = 12.0 / 255.0;
  CHECK(rows.size() == 3);
  CHECK(Has(rows, "甲", "丁", -2.0, step * 2));
  CHECK(Has(rows, "乙", "丁", -4.0, step * 2));
  rows.clear();
  store.lookup("b", "c", rows);
  CHECK(Has(rows, "戊", "己", -12.0, step * 2));
}

static void TestLanguageModel(const string& path) {
  auto db = OVSQLiteConnection::Open(":memory:");
  CHECK(db);
  if (!db) return;
  db->execute("CREATE TABLE unigrams (qstring, current, probability, backoff)");
  db->execute("CREATE TABLE bigrams (qstring, previous, current, probability)");
  for (const char* key : {"!", "$", "*"})
    db->execute("INSERT INTO unigrams VALUES(%Q, '', -8, 0)", key);
  // the table disagrees with the store, so the source of an answer is visible
  db->execute("INSERT INTO bigrams VALUES('a b', '甲', '丁', -0.25)");
  db->execute("INSERT INTO bigrams VALUES('a b', '表', '格', -0.5)");
  {
    LanguageModel lm(db, 0, false, false, false);
    BigramVector table = lm.findBigramsForReadings("a", "b");
    CHECK(table.size() == 2 && table[0].current == "丁" &&
          table[0].probability == -0.25);
    CHECK(lm.findBigrams("a b").size() == 2);

    string error;
    CHECK(!lm.openBigramStore(path + ".does-not-exist", &error));
    CHECK(!lm.hasBigramStore());
    CHECK(lm.findBigramsForReadings("a", "b").size() == 2);

    CHECK(lm.openBigramStore(path, &error));
    CHECK(lm.hasBigramStore());
    // opening drops the cached table answer
    BigramVector stored = lm.findBigramsForReadings("a", "b");
    CHECK(stored.size() == 3);
    if (stored.size() == 3) {
      CHECK(stored[0].previous == "甲" && stored[0].current == "丁");
      CHECK(std::fabs(stored[0].probability + 2.0) <= c_step / 2);
      CHECK(stored[0].queryString == "a b");
      CHECK(stored[1].probability >= stored[2].probability);
    }
    BigramVector cached = lm.findBigramsForReadings("a", "b");
    CHECK(cached.size() == 3);
    // the table is out of the picture, and a bare query string has no readings
    CHECK(lm.findBigrams("a b").empty() || lm.findBigrams("a b").size() == 3);
    CHECK(lm.findBigramsForReadings("a", "zz").empty());
  }
  delete db;
}

int main(int argc, char** argv) {
  const string directory = argc > 1 ? argv[1] : ".";
  const string path = directory + "/sample.ckb";
  const string scratch = directory + "/damaged.ckb";

  if (!WriteSample(path)) return 1;
  TestRoundTrip(path);
  TestDamagedFiles(path, scratch);
  TestFormatOneStillReads(path, scratch);
  TestLanguageModel(path);
  TestCloseScoresStayApart(directory + "/close.ckb");

  if (failures) return 1;
  std::cout << "TestBigramStore passed." << std::endl;
  return 0;
}
