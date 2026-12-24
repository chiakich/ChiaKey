// Round-trips chars.ckc and trigrams.ckt, feeds the readers damaged files, and
// checks what the walk does with them: a trigram can change the third word, a
// character pair only scores a word pair the bigram store lacks, and neither
// store is used unless it pairs with the lexicon.
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>

#include "BigramStoreWriter.h"
#include "ContextStoreWriter.h"
#include "ContextStores.h"
#include "Graph.h"
#include "LanguageModel.h"

using namespace OpenVanilla;
using namespace Senshu;

static int failures = 0;
#define CHECK(condition) do { if (!(condition)) { \
  std::cerr << "FAIL " << __LINE__ << ": " << #condition << std::endl; \
  ++failures; } } while (0)

static const string c_pairing = "0123456789abcdef";
static const char* c_pairingHex = "30313233343536373839616263646566";
static const string c_otherPairing = "fedcba9876543210";

static string ReadFile(const string& path) {
  std::ifstream in(path.c_str(), std::ios::binary);
  return string((std::istreambuf_iterator<char>(in)),
                std::istreambuf_iterator<char>());
}

static void WriteFile(const string& path, const string& bytes) {
  std::ofstream out(path.c_str(), std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), (std::streamsize)bytes.size());
}

static bool Near(double a, double b, double step) {
  return std::fabs(a - b) <= step / 2 + 1e-9;
}

static void TestCodePoints() {
  CHECK(ContextScoring::FirstCodePoint("甲乙") == 0x7532);
  CHECK(ContextScoring::LastCodePoint("甲乙") == 0x4e59);
  CHECK(ContextScoring::FirstCodePoint("!") == '!');
  CHECK(ContextScoring::LastCodePoint("a😀") == 0x1f600);
  // a cut-off sequence maps to nothing a store holds
  CHECK(ContextScoring::FirstCodePoint(string("\xe7\x94", 2)) == 0xffffffff);
  // nor does an overlong spelling of 'A', a surrogate or a stray byte
  CHECK(ContextScoring::FirstCodePoint("\xc1\x81") == 0xffffffff);
  CHECK(ContextScoring::FirstCodePoint("\xed\xa0\x80") == 0xffffffff);
  CHECK(ContextScoring::LastCodePoint("a\x80") == 0xffffffff);
  CHECK(ContextScoring::IsOneCharacter("甲"));
  CHECK(!ContextScoring::IsOneCharacter("甲乙"));
  CHECK(!ContextScoring::IsOneCharacter("\xc1\x81"));
}

static void TestCharPairStore(const string& directory) {
  const string path = directory + "/chars.ckc";
  CharPairStoreWriter writer;
  CHECK(writer.add("甲", "乙", 1.25));
  CHECK(writer.add("乙", "甲", -0.5));
  CHECK(writer.add("a", "😀", 9.0));  // clamped to the range
  CHECK(!writer.add("甲乙", "丙", 0.0));
  CHECK(!writer.add("", "丙", 0.0));
  // an overlong 'a' must not overwrite the real pair
  CHECK(!writer.add("\xc1\xa1", "😀", -3.0));
  CHECK(writer.write(path, c_pairing));
  // a range float cannot tell apart would read back as a bad header
  CharPairStoreWriter narrow(1.0, 1.00000001);
  string rangeError;
  CHECK(!narrow.write(directory + "/narrow.ckc", c_pairing, &rangeError) &&
        rangeError == "bad score range");

  const double step = 6.0 / 255.0;
  CharPairStore store;
  string error;
  CHECK(store.open(path, &error));
  CHECK(store.verify(&error));
  CHECK(store.pairCount() == 3);
  CHECK(store.pairingID() == c_pairing);
  double score = 0;
  CHECK(store.lookup(0x7532, 0x4e59, score) && Near(score, 1.25, step));
  CHECK(store.lookup(0x4e59, 0x7532, score) && Near(score, -0.5, step));
  CHECK(store.lookup('a', 0x1f600, score) && Near(score, 3.0, step));
  CHECK(!store.lookup(0x7532, 0x7532, score));
  // Windows refuses to overwrite a mapped file.
  store.close();

  const string good = ReadFile(path);
  CharPairStore damaged;
  string bytes = good;
  bytes[0] = 'X';
  WriteFile(path, bytes);
  CHECK(!damaged.open(path, &error) && error == "bad magic");
  WriteFile(path, good.substr(0, good.size() - 1));
  CHECK(!damaged.open(path, &error));
  // swapping the first two keys keeps the header valid but breaks the order
  bytes = good;
  std::swap_ranges(bytes.begin() + 64, bytes.begin() + 72, bytes.begin() + 72);
  WriteFile(path, bytes);
  CHECK(damaged.open(path, &error));
  CHECK(!damaged.verify(&error));
  damaged.close();
  WriteFile(path, good);
}

static void TestTrigramStore(const string& directory) {
  const string path = directory + "/trigrams.ckt";
  TrigramStoreWriter writer;
  CHECK(writer.add("甲", "乙", "丙", 1.0));
  CHECK(writer.add("甲", "乙", "丁", -0.5));
  CHECK(writer.add("乙", "丙", "甲", 0.75));
  CHECK(!writer.add("甲", "", "丙", 1.0));
  CHECK(writer.write(path, c_pairing));

  const double step = 4.0 / 255.0;
  TrigramStore store;
  string error;
  CHECK(store.open(path, &error));
  CHECK(store.verify(&error));
  CHECK(store.wordCount() == 4 && store.prefixCount() == 2 &&
        store.rowCount() == 3);
  const uint32_t a = store.wordID("甲"), b = store.wordID("乙"),
                 c = store.wordID("丙"), d = store.wordID("丁");
  CHECK(store.wordID("戊") == TrigramStore::c_none);
  CHECK(store.wordID("") == TrigramStore::c_none);
  double score = 0;
  CHECK(store.lookup(store.prefix(a, b), c, score) && Near(score, 1.0, step));
  CHECK(store.lookup(store.prefix(a, b), d, score) && Near(score, -0.5, step));
  CHECK(store.lookup(store.prefix(b, c), a, score) && Near(score, 0.75, step));
  CHECK(store.prefix(b, a) == TrigramStore::c_none);
  CHECK(!store.lookup(store.prefix(b, c), c, score));
  CHECK(!store.lookup(TrigramStore::c_none, c, score));
  // Windows refuses to overwrite a mapped file.
  store.close();

  const string good = ReadFile(path);
  TrigramStore damaged;
  string bytes = good;
  WriteFile(path, good.substr(0, good.size() - 4));
  CHECK(!damaged.open(path, &error));
  // the last row names a word past the end
  bytes = good;
  const uint32_t beyond = (77u << 8);
  memcpy(&bytes[bytes.size() - 4], &beyond, 4);
  WriteFile(path, bytes);
  CHECK(damaged.open(path, &error));
  CHECK(!damaged.verify(&error));
  damaged.close();
  WriteFile(path, good);
}

static void TestParameters() {
  LexiconParameters parameters;
  CHECK(parameters.charPairWeight == 0 && parameters.trigramWeight == 0);
  ApplyLexiconParameter(parameters, "char_pair_weight", 0.15);
  ApplyLexiconParameter(parameters, "char_pair_unseen", -1.5);
  ApplyLexiconParameter(parameters, "trigram_weight", 0.75);
  CHECK(parameters.charPairWeight == 0.15 && parameters.charPairUnseen == -1.5 &&
        parameters.trigramWeight == 0.75);
  ApplyLexiconParameter(parameters, "trigram_weight", 3);
  ApplyLexiconParameter(parameters, "char_pair_unseen", 1);
  CHECK(parameters.trigramWeight == 0.75 && parameters.charPairUnseen == -1.5);
  CHECK(parameters.rejected == "trigram_weight char_pair_unseen ");
}

// R1 R2 R3 walk to 甲乙丁 on unigrams alone; 戊 is the close second at R3.
static OVSQLiteConnection* OpenLexicon(const string& directory,
                                       const char* parameters) {
  const string path = directory + "/lexicon.db";
  remove(path.c_str());
  OVSQLiteConnection* db = OVSQLiteConnection::Open(path);
  if (!db) return 0;
  db->execute("CREATE TABLE unigrams (qstring, current, probability, backoff)");
  db->execute("CREATE TABLE chiaki_db_metadata (key, value)");
  db->execute("INSERT INTO chiaki_db_metadata VALUES('pairing_id', %Q)",
              c_pairingHex);
  db->execute("CREATE TABLE parameters (key TEXT PRIMARY KEY, value TEXT)");
  db->execute("INSERT INTO parameters VALUES('phrase_length_bonus', '0.5')");
  db->execute("INSERT INTO parameters VALUES('backoff_weight', '0')");
  if (parameters) db->execute(parameters);
  db->execute("INSERT INTO unigrams VALUES('*', '*', -8, 0)");
  db->execute("INSERT INTO unigrams VALUES('!', '!', 0, 0)");
  db->execute("INSERT INTO unigrams VALUES('$', '$', 0, 0)");
  db->execute("INSERT INTO unigrams VALUES('R1', '甲', -1, 0)");
  db->execute("INSERT INTO unigrams VALUES('R2', '乙', -2, 0)");
  db->execute("INSERT INTO unigrams VALUES('R2', '丙', -2.5, 0)");
  db->execute("INSERT INTO unigrams VALUES('R3', '丁', -2, 0)");
  db->execute("INSERT INTO unigrams VALUES('R3', '戊', -2.1, 0)");
  return db;
}

static void WriteBigrams(const string& directory, bool withRow) {
  BigramStoreWriter writer(-12, 0);
  const char* const entries[][2] = {{"!", "!"},  {"$", "$"},  {"*", "*"},
                                    {"R1", "甲"}, {"R2", "乙"}, {"R2", "丙"},
                                    {"R3", "丁"}, {"R3", "戊"}};
  for (size_t i = 0; i < sizeof(entries) / sizeof(entries[0]); ++i)
    writer.addEntry(entries[i][0], entries[i][1]);
  // stored, so the character pair below must leave 丁 alone after 乙
  if (withRow) CHECK(writer.addRow("R2", "乙", "R3", "丁", -1.5));
  CHECK(writer.write(directory + "/bigrams.ckb", c_pairing));
}

static string Walk(const string& directory, const char* parameters,
                   string* report = 0) {
  OVSQLiteConnection* db = OpenLexicon(directory, parameters);
  CHECK(db);
  if (!db) return "";
  string result;
  {
    LanguageModel lm(db, 0, false, false, false);
    string error;
    CHECK(lm.openPairedBigramStore(&error));
    const string opened = lm.openPairedContextStores();
    if (report) *report = opened;
    Node::ApplyLexiconParameters(lm.lexiconParameters());
    Node::SetUNK(lm.UNKUnigram().probability, lm.UNKUnigram().backoff);
    Graph graph(&lm);
    graph.clear();
    graph.insertQueryBlockAndBuild("R1", 1);
    graph.insertQueryBlockAndBuild("R2", 2);
    graph.insertQueryBlockAndBuild("R3", 3);
    result = FastPathAsString(graph.fastWalk("", Location(0, 0)));
  }
  delete db;
  return result;
}

static void TestTrigramWalk(const string& directory) {
  std::filesystem::create_directory(directory);
  WriteBigrams(directory, false);
  TrigramStoreWriter trigrams;
  CHECK(trigrams.add("甲", "乙", "戊", 1.0));
  CHECK(trigrams.write(directory + "/trigrams.ckt", c_pairing));

  string report;
  // the store is there but the lexicon gives it no weight
  CHECK(Walk(directory, 0, &report) == "!甲乙丁$");
  CHECK(report == "trigrams.ckt in use; ");
  CHECK(Walk(directory,
             "INSERT INTO parameters VALUES('trigram_weight', '0.5')") ==
        "!甲乙戊$");

  // built for another lexicon: not used
  CHECK(trigrams.write(directory + "/trigrams.ckt", c_otherPairing));
  CHECK(Walk(directory,
             "INSERT INTO parameters VALUES('trigram_weight', '0.5')",
             &report) == "!甲乙丁$");
  CHECK(report == "trigrams.ckt does not belong to this lexicon; ");
  remove((directory + "/trigrams.ckt").c_str());
}

static void TestCharPairWalk(const string& directory) {
  std::filesystem::create_directory(directory);
  CharPairStoreWriter chars;
  CHECK(chars.add("乙", "戊", 3.0));
  CHECK(chars.write(directory + "/chars.ckc", c_pairing));
  const char* const weights =
      "INSERT INTO parameters VALUES('char_pair_weight', '0.15'); "
      "INSERT INTO parameters VALUES('char_pair_unseen', '-1.5')";

  string report;
  WriteBigrams(directory, false);
  CHECK(Walk(directory, 0, &report) == "!甲乙丁$");
  CHECK(report == "chars.ckc in use; ");
  // 戊 -2.1 + 0.45 beats 丁 -2 - 0.225
  CHECK(Walk(directory, weights) == "!甲乙戊$");
  // with 乙 丁 stored at -1.5, 丁 keeps it and beats 戊 at -1.65
  WriteBigrams(directory, true);
  CHECK(Walk(directory, weights) == "!甲乙丁$");
  remove((directory + "/chars.ckc").c_str());

  // a format 2 package: nothing to report
  CHECK(Walk(directory, weights, &report) == "!甲乙丁$");
  CHECK(report.empty());
}

int main(int argc, char** argv) {
  const string directory = argc > 1 ? argv[1] : ".";
  TestCodePoints();
  TestCharPairStore(directory);
  TestTrigramStore(directory);
  TestParameters();
  TestTrigramWalk(directory + "/walk-trigram");
  TestCharPairWalk(directory + "/walk-chars");
  if (failures) return 1;
  std::cout << "TestContextStores passed." << std::endl;
  return 0;
}
