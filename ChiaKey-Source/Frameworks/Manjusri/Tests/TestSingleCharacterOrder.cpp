// The lexicon's single_char_order table reorders the candidate menu of a
// one-syllable reading, while the walk keeps choosing by probability and a
// pick the user taught stays first.
#include <iostream>

#include "Graph.h"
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

static OVSQLiteConnection* BuildFixture(bool withOrder) {
  OVSQLiteConnection* db = OVSQLiteConnection::Open(":memory:");
  if (!db) return 0;
  db->execute("CREATE TABLE unigrams (qstring, current, probability, backoff)");
  db->execute("CREATE TABLE bigrams (qstring, previous, current, probability)");
  db->execute("INSERT INTO unigrams VALUES('*', '*', -8.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('!', '!', 0.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('$', '$', 0.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R1', 'A', -1.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R1', 'B', -2.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R1', 'C', -3.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R1', 'D', -4.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R2', 'E', -1.0, 0.0)");
  db->execute("INSERT INTO unigrams VALUES('R1R2', 'AE', -1.5, 0.0)");
  if (withOrder) {
    db->execute(
        "CREATE TABLE single_char_order (qstring TEXT, current TEXT, "
        "rank INTEGER, PRIMARY KEY(qstring, current))");
    db->execute("INSERT INTO single_char_order VALUES('R1', 'C', 0)");
    db->execute("INSERT INTO single_char_order VALUES('R1', 'A', 1)");
    // a phrase row is never consulted: only one-syllable nodes are reordered
    db->execute("INSERT INTO single_char_order VALUES('R1R2', 'AE', 0)");
  }
  return db;
}

// a correction the user taught for R1, as the override store would report it
class LearnedModel : public LanguageModel {
 public:
  LearnedModel(OVSQLiteConnection* db, const string& pick)
      : LanguageModel(db, 0, false, false, false, false, false), pick_(pick) {}
  const string fetchCachedOverrideSelection(const string& qstring) {
    return qstring == "R1" ? pick_ : string();
  }
  bool overrideGeneralizesAcrossContexts(const string& qstring) {
    return qstring == "R1" && pick_.size();
  }

 private:
  string pick_;
};

static string Menu(LanguageModel& lm, string* walk, size_t at = 1) {
  Graph graph(&lm);
  graph.clear();
  graph.insertQueryBlockAndBuild("R1", 1);
  if (at == 2) graph.insertQueryBlockAndBuild("R2", 2);
  const FastPath path = graph.fastWalk("", Location(0, 0));
  if (walk) *walk = FastPathAsString(path);
  string menu;
  AnnotatedCandidateVector candidates =
      graph.annotatedCandidatesAtIndex(1, path, false);
  for (size_t i = 0; i < candidates.size(); ++i) {
    if (i) menu += " ";
    menu += candidates[i].text;
    // the index still names the entry in the node's probability order
    const vector<string> texts = (*candidates[i].node).candidates();
    if (candidates[i].indexInNode >= texts.size() ||
        texts[candidates[i].indexInNode] != candidates[i].text)
      menu += "(bad index)";
  }
  return menu;
}

int main() {
  Node::SetPhraseLengthBonus(1.0);
  {
    OVSQLiteConnection* db = BuildFixture(true);
    {
      LanguageModel lm(db, 0, false, false, false, false, false);
      Node::SetUNK(lm.UNKUnigram().probability, lm.UNKUnigram().backoff);
      string walk;
      CHECK(Menu(lm, &walk) == "C A B D");
      CHECK(walk == "!A$");
      // the longer node keeps its place ahead of the single characters
      CHECK(Menu(lm, &walk, 2) == "AE C A B D");
    }
    {
      LearnedModel lm(db, "D");
      string walk;
      CHECK(Menu(lm, &walk) == "D C A B");
      CHECK(walk == "!D$");
    }
    delete db;
  }
  {
    OVSQLiteConnection* db = BuildFixture(false);
    {
      LanguageModel lm(db, 0, false, false, false, false, false);
      string walk;
      CHECK(Menu(lm, &walk) == "A B C D");
      CHECK(lm.singleCharacterOrder("R1").empty());
    }
    delete db;
  }
  if (failures) {
    cerr << failures << " check(s) failed" << endl;
    return 1;
  }
  cout << "TestSingleCharacterOrder: OK" << endl;
  return 0;
}
