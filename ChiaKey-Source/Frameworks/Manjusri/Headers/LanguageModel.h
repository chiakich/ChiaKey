/*
Copyright (c) 2012, Yahoo! Inc.  All rights reserved.
Copyrights licensed under the New BSD License. See the accompanying LICENSE
file for terms.
*/

#ifndef LanguageModel_h
#define LanguageModel_h

#include <sys/stat.h>
#include <time.h>

#include <algorithm>
#include <deque>
#include <iostream>
#include <list>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "BigramStore.h"
#include "ContextStores.h"
#include "MJSRLearningCacheTables.h"
#include "MJSRLexiconPairing.h"
#include "MJSRLexiconParameters.h"
#include "MJSRUserPhrasePrior.h"
#include "OVDependency.h"
#include "STLDependency.h"

#define MANJUSRI_USE_CACHE

namespace Manjusri {
using namespace std;
using namespace OpenVanilla;

template <class KeyType, class ValueType>
class DataCache {
 public:
  DataCache(size_t capacity = 200) : m_capacity(capacity) {}

  typename map<KeyType, ValueType>::iterator find(const KeyType& key) {
    return m_map.find(key);
  }

  typename map<KeyType, ValueType>::iterator begin() { return m_map.begin(); }

  typename map<KeyType, ValueType>::iterator end() { return m_map.end(); }

  void forcePush(const KeyType& key, const ValueType& value) {
    // Re-inserting an existing key must not add a second deque entry: a
    // duplicate would later let eviction erase this (still-live) key from
    // m_map while a stale copy of it lingers in m_deque.
    // std:: qualified because the unqualified name resolves to the member
    // find() above, which takes a key rather than a range.
    typename deque<KeyType>::iterator existing =
        std::find(m_deque.begin(), m_deque.end(), key);
    if (existing != m_deque.end()) {
      m_deque.erase(existing);
    } else if (m_deque.size() >= m_capacity) {
      KeyType oldKey = m_deque.front();
      m_deque.pop_front();
      m_map.erase(oldKey);
    }

    m_map[key] = value;
    m_deque.push_back(key);

    // cerr << "push in new entry, deque size: " << m_deque.size() << ", map
    // size: " << m_map.size() << endl;
  }

  void removeKey(const KeyType& key) { m_map.erase(key); }

  void flush() {
    m_map.clear();
    m_deque.clear();
  }

 protected:
  map<KeyType, ValueType> m_map;
  deque<KeyType> m_deque;
  size_t m_capacity;
};

// The user-learning stores hold the user's own corrections, which -- unlike
// everything in DataCache above -- cannot be recomputed from the lexicon.
// Losing an entry costs the user a re-selection, so this store differs from the
// query caches in three ways: a read refreshes recency, eviction drops the
// least-used entry instead of the oldest, and writes are tracked so they can go
// to disk incrementally rather than by rewriting the whole table.
//
// The recency refresh is memory-only on purpose: Graph::build() reads these
// stores for every candidate node on every keystroke, and dirtying an entry
// there would turn each one into a disk write. So the lastUsed that reaches
// disk is the last time the entry was *learned*, which is the order
// loadEntry() replays -- across sessions the eviction order is by last write,
// not last read.
template <class ValueType>
class LearningStore {
 public:
  struct Entry;

  // One recency list per selection count, least- to most-recently-used within
  // each bucket. Eviction wants "fewest selections, then least recent", which
  // is then just the front of the lowest non-empty bucket -- no scan of the
  // whole store, which matters because a heavy user sits permanently at
  // capacity and pays this on every correction. Empty buckets are dropped so
  // begin() is the lowest count present, and selectionCount is capped, so there
  // are never more than c_maxSelectionCount buckets.
  typedef list<Entry*> RecencyList;
  typedef map<size_t, RecencyList> RecencyBuckets;

  struct Entry {
    ValueType value;
    size_t selectionCount;
    time_t lastUsed;
    bool dirty;
    // Points at this entry's key in m_map. Map keys are stable for the lifetime
    // of the node, and the Entry cannot outlive it.
    const string* key;
    typename RecencyList::iterator recency;
  };

  typedef map<string, Entry> EntryMap;

  LearningStore(size_t capacity = 8000) : m_capacity(capacity) {}

  // Every Entry holds an iterator into m_recency and a pointer into m_map's
  // keys, so a copy would leave all of them pointing into the original.
  LearningStore(const LearningStore&) = delete;
  LearningStore& operator=(const LearningStore&) = delete;

  size_t size() const { return m_map.size(); }
  size_t capacity() const { return m_capacity; }

  // Lowering the capacity has to shed the excess right away: eviction otherwise
  // only runs on insert, so the store would stay oversized until that many new
  // corrections happened to arrive.
  void setCapacity(size_t capacity) {
    if (!capacity) return;

    m_capacity = capacity;
    while (m_map.size() > m_capacity)
      if (!evictOne()) break;
  }

  // A hit means the user typed this reading again, so it counts as recency
  // evidence even if they go on to pick something else.
  const ValueType* fetch(const string& key) {
    const Entry* entry = fetchEntry(key);
    return entry ? &entry->value : 0;
  }

  // Same read, but the caller also needs the statistics -- scoring a learned
  // entry depends on how often it was selected.
  const Entry* fetchEntry(const string& key) {
    typename EntryMap::iterator iter = m_map.find(key);
    if (iter == m_map.end()) return 0;

    touch((*iter).second);
    return &(*iter).second;
  }

  const Entry* peek(const string& key) const {
    typename EntryMap::const_iterator iter = m_map.find(key);
    if (iter == m_map.end()) return 0;

    return &(*iter).second;
  }

  // The user deliberately picked this text for this reading.
  void learn(const string& key, const ValueType& value) {
    typename EntryMap::iterator iter = m_map.find(key);
    if (iter != m_map.end()) {
      Entry& entry = (*iter).second;
      entry.value = value;
      entry.dirty = true;
      // Counts how often this reading needed a correction, not how often this
      // particular text won: a reading the user keeps revisiting is worth
      // keeping either way.
      promote(entry);
      touch(entry);
      return;
    }

    evictIfFull();
    insert(key, value, 1, time(NULL), true);
    m_pendingDeletes.erase(key);
  }

  void remove(const string& key) {
    typename EntryMap::iterator iter = m_map.find(key);
    if (iter == m_map.end()) return;

    unlink((*iter).second);
    m_map.erase(iter);
    m_pendingDeletes.insert(key);
  }

  // Populating from disk must never clobber newer in-memory state: loadConfig()
  // re-reads the tables every time preferences change. Callers feed rows
  // least-valuable first so the recency order survives a round trip.
  bool loadEntry(const string& key, const ValueType& value,
                 size_t selectionCount, time_t lastUsed) {
    if (m_map.find(key) != m_map.end()) return false;
    // A row already dropped in memory must not come back: a reload can easily
    // land between the drop and the save that deletes the row on disk.
    if (m_pendingDeletes.count(key)) return false;
    if (m_map.size() >= m_capacity) return false;

    // Clamp rather than trust the row: a garbled count would otherwise open a
    // bucket outside the capped range and never be reachable by promote().
    if (selectionCount < 1) selectionCount = 1;
    if (selectionCount > c_maxSelectionCount)
      selectionCount = c_maxSelectionCount;

    insert(key, value, selectionCount, lastUsed, false);
    return true;
  }

  const vector<string> dirtyKeys() const {
    vector<string> results;
    for (typename EntryMap::const_iterator iter = m_map.begin();
         iter != m_map.end(); ++iter)
      if ((*iter).second.dirty) results.push_back((*iter).first);

    return results;
  }

  const set<string>& pendingDeletes() const { return m_pendingDeletes; }

  bool hasPendingWrites() const {
    if (m_pendingDeletes.size()) return true;

    for (typename EntryMap::const_iterator iter = m_map.begin();
         iter != m_map.end(); ++iter)
      if ((*iter).second.dirty) return true;

    return false;
  }

  // Only call once the writes are known to have landed.
  void markClean() {
    m_pendingDeletes.clear();

    for (typename EntryMap::iterator iter = m_map.begin(); iter != m_map.end();
         ++iter)
      (*iter).second.dirty = false;
  }

  void flush() {
    m_map.clear();
    m_recency.clear();
    m_pendingDeletes.clear();
  }

 protected:
  Entry& insert(const string& key, const ValueType& value,
                size_t selectionCount, time_t lastUsed, bool dirty) {
    typename EntryMap::iterator iter =
        m_map.insert(typename EntryMap::value_type(key, Entry())).first;

    Entry& entry = (*iter).second;
    entry.value = value;
    entry.selectionCount = selectionCount;
    entry.lastUsed = lastUsed;
    entry.dirty = dirty;
    entry.key = &(*iter).first;

    RecencyList& bucket = m_recency[selectionCount];
    bucket.push_back(&entry);
    entry.recency = --bucket.end();
    return entry;
  }

  void touch(Entry& entry) {
    entry.lastUsed = time(NULL);

    typename RecencyBuckets::iterator biter =
        m_recency.find(entry.selectionCount);
    if (biter == m_recency.end()) return;

    // splice within the same list moves the node and keeps the iterator valid
    RecencyList& bucket = (*biter).second;
    bucket.splice(bucket.end(), bucket, entry.recency);
  }

  // Moving up a bucket is what makes a second selection protect an entry from
  // eviction.
  void promote(Entry& entry) {
    if (entry.selectionCount >= c_maxSelectionCount) return;

    typename RecencyBuckets::iterator from =
        m_recency.find(entry.selectionCount);
    // Every live entry is in the bucket for its own count. If that ever stops
    // holding, leave the entry where it is rather than relinking it and ending
    // up with it listed twice.
    if (from == m_recency.end()) return;

    entry.selectionCount++;
    // map insertion never invalidates existing iterators, so `from` survives.
    RecencyList& to = m_recency[entry.selectionCount];
    to.splice(to.end(), (*from).second, entry.recency);
    if ((*from).second.empty()) m_recency.erase(from);
  }

  void unlink(Entry& entry) {
    typename RecencyBuckets::iterator biter =
        m_recency.find(entry.selectionCount);
    if (biter == m_recency.end()) return;

    (*biter).second.erase(entry.recency);
    if ((*biter).second.empty()) m_recency.erase(biter);
  }

  void evictIfFull() {
    if (m_map.size() < m_capacity) return;

    evictOne();
  }

  // Drops the entry the user picked fewest times, and among those the least
  // recently seen -- the front of the lowest non-empty bucket.
  bool evictOne() {
    typename RecencyBuckets::iterator biter = m_recency.begin();
    while (biter != m_recency.end() && (*biter).second.empty()) ++biter;
    if (biter == m_recency.end()) return false;

    RecencyList& bucket = (*biter).second;
    // Copy the key out: the pointer into it dies with the map node.
    const string key = *bucket.front()->key;

    bucket.pop_front();
    if (bucket.empty()) m_recency.erase(biter);
    m_map.erase(key);

    // Memory is the source of truth for these tables, so an eviction has to
    // reach the disk too -- otherwise the table would grow without bound and
    // reload rows we already decided to drop.
    m_pendingDeletes.insert(key);
    return true;
  }

  static const size_t c_maxSelectionCount = 255;

  EntryMap m_map;
  RecencyBuckets m_recency;
  set<string> m_pendingDeletes;
  size_t m_capacity;
};

class Bigram {
 public:
  Bigram(const string& pQS = "", const string& pPrev = "",
         const string& pC = "", double pProb = 0.0)
      : queryString(pQS), previous(pPrev), current(pC), probability(pProb) {}

  friend ostream& operator<<(ostream& stream, const Bigram& bigram);

  string queryString;
  string previous;
  string current;
  double probability;
};

inline ostream& operator<<(ostream& stream, const Bigram& bigram) {
  stream << "Bigram '" << bigram.queryString << "', P(" << bigram.current << "|"
         << bigram.previous << ")=" << bigram.probability;
  return stream;
}

class Unigram {
 public:
  Unigram(const string& pQS = "", const string& pC = "", double pProb = 0.0,
          double pB = 0.0)
      : queryString(pQS), current(pC), probability(pProb), backoff(pB) {}

  friend ostream& operator<<(ostream& stream, const Unigram& unigram);

  string queryString;
  string current;
  double probability;
  double backoff;
};

template <class T>
class GramCompare {
 public:
  int operator()(const T& g1, const T& g2) const {
    return g1.probability > g2.probability;
  }
};

inline ostream& operator<<(ostream& stream, const Unigram& unigram) {
  stream << "Unigram '" << unigram.queryString << "', P(" << unigram.current
         << ")=" << unigram.probability << ", BOW('" << unigram.current
         << "')=" << unigram.backoff;
  return stream;
}

typedef vector<Bigram> BigramVector;
typedef vector<Unigram> UnigramVector;

inline ostream& operator<<(ostream& stream, const BigramVector& vec) {
  stream << "bigram (" << vec.size() << " bigrams)";
  for (BigramVector::const_iterator iter = vec.begin(); iter != vec.end();
       ++iter)
    stream << endl << "    " << *iter;
  return stream;
}

inline ostream& operator<<(ostream& stream, const UnigramVector& vec) {
  stream << "unigram (" << vec.size() << " unigrams)";
  for (UnigramVector::const_iterator iter = vec.begin(); iter != vec.end();
       ++iter)
    stream << endl << "    " << *iter;
  return stream;
}

class StringFilter {
 public:
  virtual bool shouldPass(const string& text) = 0;
};

// textOfColumn() hands back SQLite's raw pointer, which is NULL for a NULL
// column -- reachable here because the Phrase Editor's import path fills only
// the columns the old export format carried.
inline const string SafeColumnText(OVSQLiteStatement* statement, int column) {
  const char* text = statement->textOfColumn(column);
  return text ? string(text) : string();
}

// For a reading used as a LIKE prefix: readings are plain reading strings, but
// nothing above guarantees they never contain a wildcard byte.
inline const string EscapeLikePattern(const string& text) {
  string escaped;
  for (string::size_type i = 0; i < text.size(); ++i) {
    char c = text[i];
    if (c == '%' || c == '_' || c == '\\') escaped += '\\';
    escaped += c;
  }
  return escaped;
}

// Row shapes for the two-pass load in loadUser*Cache().
struct LoadedBigram {
  string key;
  Bigram value;
  size_t selectionCount;
  time_t lastUsed;
};

struct LoadedOverride {
  string key;
  string value;
  size_t selectionCount;
  time_t lastUsed;
};

class LanguageModel {
 public:
  // owns the connection, owns the externalTable
  // if you have userTable (user_unigrams), it must be attached under the db
  // name "userdb"
  // Learning-store capacities. Measured against a 417k-token LINE corpus: the
  // user needs ~3.7k distinct overrides and ~32k distinct user bigrams, and the
  // old 200-entry stores forced 12k re-selections of things already learned.
  // Overrides get comfortable headroom; bigrams are capped below what perfect
  // recall would need because each entry is much larger in memory.
  static const size_t c_defaultOverrideStoreCapacity = 8000;
  static const size_t c_defaultBigramStoreCapacity = 16000;

  LanguageModel(OVSQLiteConnection* connection,
                OVKeyValueDataTableInterface* externalTable = 0,
                bool useUserTable = false,
                bool combineBigramQueryString = false,
                bool ownsDBConnection = true, bool useUserBigramCache = false,
                bool useUserCandidateOverrideCache = false,
                size_t bigramStoreCapacity = c_defaultBigramStoreCapacity,
                size_t overrideStoreCapacity =
                    c_defaultOverrideStoreCapacity);
  virtual ~LanguageModel();

  virtual const BigramVector findBigrams(const string& queryString,
                                         StringFilter* filter = 0);
  // The two readings kept apart: a store is keyed by reading, and the combined
  // query string cannot be split back because some readings end in a space.
  virtual const BigramVector findBigramsForReadings(
      const string& previousReading, const string& currentReading,
      StringFilter* filter = 0);
  // Once a store is open the lexicon's bigrams table is no longer consulted.
  virtual bool openBigramStore(const string& path, string* error = 0);
  virtual bool hasBigramStore() const { return m_bigramStore.isOpen(); }
  // Opens bigrams.ckb beside a V2 lexicon and checks the two were built
  // together. False for a V1 lexicon, which keeps its bigrams in SQLite.
  virtual bool openPairedBigramStore(string* error = 0);
  // chars.ckc and trigrams.ckt beside a V2 lexicon, each used only when it is
  // there and pairs with the lexicon. A format 2 package has neither. Returns
  // the stores in use, or why one is not, for the host to log.
  string openPairedContextStores();
  bool openCharPairStore(const string& path, string* error = 0);
  bool openTrigramStore(const string& path, string* error = 0);
  ContextScoring contextScoring() const;
  const LexiconParameters& lexiconParameters() const { return m_parameters; }
  // For tools tuning a value the lexicon carries; the same range checks apply.
  void applyLexiconParameter(const string& key, double value) {
    ApplyLexiconParameter(m_parameters, key, value);
  }
  virtual const UnigramVector findUnigrams(const string& queryString,
                                           bool withExternalData = true,
                                           StringFilter* filter = 0);
  virtual const string combineBigramQueryString(const string& previous,
                                                const string& current);
  virtual bool isInDictionary(const string& queryString,
                              bool withExternalData = true,
                              StringFilter* filter = 0);

  virtual bool addUserUnigram(const string& qstring, const string& current);
  // Returns false when nothing could be written, e.g. the editor holds its lock.
  virtual bool migrateUserPhrasePriors();

  // Match both the confirmed text and its reading. The qstring range uses the
  // existing lexicon index, including on older DBs without a current index.
  virtual UnigramVector findPhraseCompletions(const string& readingPrefix,
                                             const string& textPrefix,
                                             StringFilter* filter = 0,
                                             StringFilter* nextReadingFilter = 0,
                                             bool allowHomophones = false);

  virtual const Unigram& UNKUnigram();
  virtual const Unigram& BOSUnigram();
  virtual const Unigram& EOSUnigram();
  virtual const string UNKQueryString();
  virtual const string BOSQueryString();
  virtual const string EOSQueryString();

  virtual void resetQueryCount();
  virtual size_t queryCount();
  virtual size_t cachedQueryCount();
  OVSQLiteConnection* connection() { return m_connection; }

  virtual void flushCache();
  // False when nothing was discarded, so the caller can avoid telling the user
  // their learning is gone when it is not.
  virtual bool flushUserCache();

  // How many distinct preceding readings a reading must have been corrected
  // after before its context-free override is trusted everywhere. Measured on
  // the LINE corpus: gating at 3 cuts the cases where learning overrides an
  // already-correct lexicon answer by 22% while still needing fewer manual
  // selections than trusting it unconditionally.
  static const size_t c_overrideGeneralizationContexts = 3;
  static const int c_lexiconCachePages = 200;

  // Contexts a one-syllable reading needs before its override generalises:
  // homophones are many there, and at 3 刪 beat 山 and 聲 beat 生 everywhere.
  // Measured on the user's LINE corpus (replay one half, evaluate the other,
  // both ways): at 5, manual selections drop on both passes (2483 -> 2422,
  // 768 -> 687) and held-out exact rises (10040 -> 10058). Tunable for
  // Scripts/eval-walker-goldset.sh --single-syllable-generalization.
  static size_t& SingleSyllableGeneralizationContexts() {
    static size_t contexts = 5;
    return contexts;
  }
  // The context a sentence-start pick is kept under: BOS plus the reading
  // after the picked span (EOS when the span ends the input). The start of a
  // sentence alone says nothing about what is typed, so one 我再 picked there
  // turned every sentence-initial 我在 into 我再. Plain BOS rows from earlier
  // builds no longer match anything.
  const string sentenceStartContext(const string& nextQString) {
    return BOSQueryString() + nextQString;
  }
  static size_t BreadthCap() {
    const size_t single = SingleSyllableGeneralizationContexts();
    return single > c_overrideGeneralizationContexts
               ? single
               : (size_t)c_overrideGeneralizationContexts;
  }

  // What a learned bigram is worth, as an explicit decision rather than a
  // side effect. This used to come from cachedMaxUnigramProbability(), which on
  // the shipped lexicon evaluates to ~0.0 -- log10(1), a certainty no real
  // n-gram can have -- only because a few punctuation rows sit at 0 or +0.001.
  // So a single selection outscored every bigram in the lexicon (they span
  // -3.35 to -0.05, median -1.10), by accident.
  //
  // Weakening it was measured and rejected. Scaling the first pick down to the
  // lexicon's 90th percentile and letting repeated picks climb back cost 11%
  // more manual selections on replayed material (206 vs 185 per pass) and bought
  // nothing on held-out sentences (84.05% vs 83.73% exact, 2 sentences in 627).
  // Users rely on one correction sticking. Keep it decisive -- but keep it
  // stated here, not inherited from whatever MAX(probability) happens to be in
  // the current lexicon. Tunable so Scripts/eval-walker-goldset.sh can re-sweep.
  //
  // A function-local static rather than a static data member so this class stays
  // header-only like the rest of the file; a data member would need an
  // out-of-line definition in some arbitrary .cpp.
  static double& LearnedBigramScore() {
    static double score = 0.0;  // log10(1.0)
    return score;
  }
  static void SetLearnedBigramScore(double score);

  virtual double learnedBigramScore(size_t selectionCount);

  // Stops picks from writing to (or retracting from) the learning stores; what
  // is already learned keeps applying, and explicit phrase adds still work.
  void setLearningPaused(bool paused) { m_learningPaused = paused; }
  bool learningPaused() const { return m_learningPaused; }

  // @in-research: the candidate-selection cache
  virtual void cacheOverrideSelection(const string& qstring,
                                      const string& current);
  virtual void removeCachedSelection(const string& qstring);
  virtual const string fetchCachedOverrideSelection(const string& qstring);

  // Context-keyed overrides. The key is combineBigramQueryString(previous
  // reading, this reading); a hit here beats the context-free entry above,
  // which only applies once the correction has proved itself general.
  virtual void cacheContextOverrideSelection(const string& previousQString,
                                             const string& qstring,
                                             const string& current);
  virtual void removeCachedContextSelection(const string& previousQString,
                                            const string& qstring);
  virtual const string fetchCachedContextOverrideSelection(
      const string& previousQString, const string& qstring);
  // syllables: the reading's length, 0 when unknown
  virtual bool overrideGeneralizesAcrossContexts(const string& qstring,
                                                 size_t syllables = 0);

  virtual void cacheUserBigram(const string& combinedQueryString,
                               const string& previous, const string& current);

  // Brings an existing user database up to what the stores below need: the
  // user_learning_stats side table, and a unique key on qstring so saves can be
  // incremental. Lives here rather than in the IME module because it encodes
  // the same schema the load/save paths depend on. Idempotent.
  static void MigrateUserLearningTables(OVSQLiteConnection* userDB);

  virtual void loadUserBigramCache();
  virtual void saveUserBigramCache(bool useTransaction = true);
  virtual void loadUserCandidateOverrideCache();
  virtual void saveUserCandidateOverrideCache(bool useTransaction = true);
  virtual bool saveUserBigramCacheAndCandidateOverrideCache(
      bool useTransaction = true, bool forced = false);
  // Learning no save has written yet: the stores keep it until one lands,
  // which an editor session or a busy database can put off. Whoever would
  // drop the model while it still holds some has to keep it instead.
  bool hasUnsavedLearning();

  // Emit the pending changes without touching the stores' dirty state, and stop
  // at the first statement that fails. Only whoever owns the transaction can
  // know that the rows really landed, so only they may markClean(); see
  // saveUserBigramCacheAndCandidateOverrideCache().
  virtual bool writeUserBigramCache();
  virtual bool writeUserCandidateOverrideCache();

  // While the Phrase Editor holds its editing-lock file, all writes to the
  // user tables are suspended (see ChiaKeyUserPhraseCoordination.h for the
  // protocol). The lock path is set by the module after it resolves the user
  // data directory.
  virtual void setUserPhraseEditingLockPath(const string& path);
  virtual bool userPhraseWritesSuspended();

  // The dirty flag next to the lock advanced: the Phrase Editor committed. If
  // that commit replaced the learning tables (an import or a restore), what is
  // on disk supersedes everything held here -- pending writes included -- so
  // the stores are dropped and the caller's load repopulates them. An ordinary
  // phrase edit advances the same flag and must not cost the user anything, so
  // the tables themselves are what decides; see userLearningFingerprint().
  virtual bool dropUserLearningDataIfChangedExternally();

 protected:
  static long long DirtyFlagStamp(const struct stat& st);

  // Folds the contents of the learning tables into one number. The dirty flag
  // says the editor committed, never which tables it touched, and the editor's
  // ordinary add/edit/delete leaves the learning tables alone: comparing this
  // across a commit is what tells an import apart from a phrase edit. It scans
  // the tables, which is affordable only because it runs when the flag has
  // actually advanced -- never on the keystroke path.
  virtual long long userLearningFingerprint();

  // Drops everything the stores hold in memory, pending writes included.
  void clearResidentLearningState() {
    m_userBigramCache.flush();
    m_candidateOverrideCache.flush();
    m_contextOverrideCache.flush();
    m_overrideContextBreadth.clear();
    clearBreadthBookkeeping();
  }

  void clearBreadthBookkeeping() {
    m_dirtyContextBreadth.clear();
    m_pendingBreadthDeletes.clear();
    m_dirtyBreadthContexts.clear();
    m_pendingBreadthContextClears.clear();
  }

  // Our own writes move the fingerprint too; re-baseline after each one, or the
  // next editor commit reads them as somebody else's import.
  void noteUserLearningWritten() {
    m_lastSeenUserLearningFingerprint = userLearningFingerprint();
  }

  virtual double cachedMaxUnigramProbability();
  virtual double cachedUserPhrasePriorProbability();

  // Only call once the override writes are known to have reached the disk.
  void markUserCandidateOverrideCacheClean() {
    m_candidateOverrideCache.markClean();
    m_contextOverrideCache.markClean();
    clearBreadthBookkeeping();
  }

  static const string BreadthContextKey(const string& previousQString,
                                        const string& qstring) {
    // every sentence start is one context, whatever reading follows it
    return qstring + "\t" +
           (previousQString.size() && previousQString[0] == '!'
                ? string("!")
                : previousQString);
  }

  virtual bool breadthContextCounted(const string& contextKey);

  OVSQLiteConnection* m_connection;
  bool m_ownsDBConnection;
  OVKeyValueDataTableInterface* m_externalUnigramDataTable;

  bool m_cfgUseUserTable;
  bool m_cfgCombineBigramQueryString;
  bool m_cfgUseUserBigramCache;
  bool m_cfgUseUserCandidateOverrideCache;
  bool m_learningPaused = false;

  OVSQLiteStatementRef m_selectBigram;
  OVSQLiteStatementRef m_selectUnigram;
  OVSQLiteStatementRef m_insertUserUnigram;

  double m_maxUnigramProbability;
  double m_userPhrasePriorProbability;
  LexiconParameters m_parameters;

  // user_unigrams columns as the walker should see them
  string userUnigramColumns() const;

  Unigram m_UNK;
  Unigram m_BOS;
  Unigram m_EOS;

  string m_UNKText;
  string m_BOSText;
  string m_EOSText;

  size_t m_queryCount;
  size_t m_cachedQueryCount;

  DataCache<string, UnigramVector> m_unigramCache;
  DataCache<string, BigramVector> m_bigramCache;
  BigramStore m_bigramStore;
  CharPairStore m_charPairStore;
  TrigramStore m_trigramStore;
  template <typename Store>
  void openPairedStore(Store& store, const string& path, const char* name,
                       string& report);

  virtual const BigramVector lookUpBigrams(const string& queryString,
                                           const string* previousReading,
                                           const string* currentReading,
                                           StringFilter* filter);

  LearningStore<Bigram> m_userBigramCache;
  LearningStore<string> m_candidateOverrideCache;
  LearningStore<string> m_contextOverrideCache;

  // Reading -> how many distinct preceding readings the user has corrected it
  // after. Monotonic under eviction on purpose: "this correction turned out to
  // be general" is a fact about the user's history, not about what is currently
  // resident, so dropping an entry to make room must not walk it back.
  //
  // It is dropped when the user *reverts* a reading to the lexicon's own answer,
  // though -- see removeCachedSelection(). That both keeps the map bounded by
  // the same population as the override table (which is why it needs no
  // capacity of its own) and stops a since-abandoned override from silently
  // generalising the moment it is learned again.
  map<string, size_t> m_overrideContextBreadth;
  set<string> m_dirtyContextBreadth;
  set<string> m_pendingBreadthDeletes;

  // (reading, context) pairs already counted toward the breadth above, kept
  // durably (store 'override_breadth_ctx') so evicting a context entry cannot
  // let the same context count twice. Keyed "reading\tprevious" so a revert
  // can drop every row belonging to one reading by prefix.
  set<string> m_dirtyBreadthContexts;
  set<string> m_pendingBreadthContextClears;  // readings whose rows go away

  OVBenchmark m_userCacheTimer;

  string m_unigramTableName;
  string m_userPhraseEditingLockPath;
  string m_userPhraseDirtyFlagPath;
  long long m_lastSeenUserPhraseDirtyStamp = 0;
  long long m_lastSeenUserLearningFingerprint = 0;
};

inline void LanguageModel::setUserPhraseEditingLockPath(const string& path) {
  m_userPhraseEditingLockPath = path;

  // The dirty flag lives next to the lock; its mtime advances on every
  // Phrase Editor commit (see ChiaKeyUserPhraseCoordination.h).
  m_userPhraseDirtyFlagPath.clear();
  const string lockSuffix = ".editing";
  if (path.length() > lockSuffix.length() &&
      path.compare(path.length() - lockSuffix.length(), lockSuffix.length(),
                   lockSuffix) == 0) {
    m_userPhraseDirtyFlagPath =
        path.substr(0, path.length() - lockSuffix.length()) + ".dirty";
  }

  struct stat st;
  m_lastSeenUserPhraseDirtyStamp =
      (m_userPhraseDirtyFlagPath.length() &&
       stat(m_userPhraseDirtyFlagPath.c_str(), &st) == 0)
          ? DirtyFlagStamp(st)
          : 0;

  // Baseline for the comparison the dirty flag alone cannot make. Set here
  // because this runs after the tables have been migrated into their current
  // shape and before anything has been learned.
  m_lastSeenUserLearningFingerprint = userLearningFingerprint();
}

// Sub-second, or two editor commits inside one second look identical.
inline long long LanguageModel::DirtyFlagStamp(const struct stat& st) {
#if defined(__APPLE__)
  return (long long)st.st_mtimespec.tv_sec * 1000000000LL +
         (long long)st.st_mtimespec.tv_nsec;
#else
  return (long long)st.st_mtime * 1000000000LL;
#endif
}

inline long long LanguageModel::userLearningFingerprint() {
  if (!m_connection) return 0;

  long long fingerprint = 0;
  for (size_t i = 0; i < kLearningCacheTableCount; ++i) {
    const LearningCacheTable& table = kLearningCacheTables[i];

    // Every column a restore replaces, because a rewrite that keeps the row
    // count and only changes the values is still a rewrite. A table an older
    // database has not got yet folds in as absent, and creating it is itself
    // the change we want to notice.
    OVSQLiteStatementRef statement =
        m_connection->prepare("SELECT %s FROM %s", table.columns, table.name);
    if (!statement) continue;

    const int columns = statement->columnCount();
    while (statement->step() == SQLITE_ROW) {
      long long row = (long long)(i + 1);
      for (int column = 0; column < columns; ++column) {
        const string text = SafeColumnText(statement.get(), column);
        row = row * 131 + (long long)text.size();
        for (size_t at = 0; at < text.size(); ++at)
          row = row * 131 + (unsigned char)text[at];
      }
      // Summed, not chained: SELECT without ORDER BY may hand the same rows
      // back in a different order after a rewrite.
      fingerprint += row;
    }
  }

  return fingerprint;
}

inline bool LanguageModel::dropUserLearningDataIfChangedExternally() {
  if (!m_userPhraseDirtyFlagPath.length()) return false;

  struct stat st;
  if (stat(m_userPhraseDirtyFlagPath.c_str(), &st) != 0) return false;
  if (DirtyFlagStamp(st) <= m_lastSeenUserPhraseDirtyStamp) return false;

  m_lastSeenUserPhraseDirtyStamp = DirtyFlagStamp(st);

  // The editor commits phrase edits and learning-table restores through the
  // same flag. Dropping on either used to discard every correction learned
  // while the editor was open -- writes are suspended for the whole session, so
  // those corrections exist nowhere else yet -- for the sake of an import that
  // in most cases never happened.
  const long long fingerprint = userLearningFingerprint();
  if (fingerprint == m_lastSeenUserLearningFingerprint) return false;

  m_lastSeenUserLearningFingerprint = fingerprint;
  clearResidentLearningState();
  return true;
}

inline bool LanguageModel::userPhraseWritesSuspended() {
  if (!m_userPhraseEditingLockPath.length()) return false;

  struct stat st;
  if (stat(m_userPhraseEditingLockPath.c_str(), &st)) return false;

  // A stale lock means the editor crashed; never suspend writes forever.
  // Keep in sync with ChiaKeyPhraseEditorSessionTimeout.
  const time_t kEditingLockTimeout = 30 * 60;
  return (time(NULL) - st.st_mtime) < kEditingLockTimeout;
}

// A SELECT expected to fail logged a SQLite error per table on every launch.
inline bool UserTableHasColumn(OVSQLiteConnection* userDB, const char* table,
                               const char* column) {
  OVSQLiteStatementRef probe =
      userDB->prepare("PRAGMA table_info(%Q)", table);
  if (!probe) return false;

  bool found = false;
  while (probe->step() == SQLITE_ROW) {
    const char* name = probe->textOfColumn(1);
    if (name && string(name) == column) found = true;
  }

  return found;
}

// Rebuilds one learning table in its original column shape, moving the
// selection_count/last_used pair an earlier build added into
// user_learning_stats. Shipped ChiaKey builds INSERT into these tables
// positionally, so an extra column makes their learning writes fail outright --
// and because a dev install shares this database with the release install, that
// breakage is not hypothetical. The stats have to live beside the table, not
// inside it. The bundled SQLite (3.6.11) has no DROP COLUMN, hence the rebuild.
inline void RollBackInlineLearningStats(OVSQLiteConnection* userDB,
                                       const char* table, const char* store,
                                       const char* columns) {
  if (!UserTableHasColumn(userDB, table, "selection_count")) return;

  if (userDB->execute("BEGIN") != SQLITE_OK) return;

  bool ok =
      userDB->execute(
          "INSERT OR REPLACE INTO user_learning_stats "
          "(store, qstring, selection_count, last_used) "
          "SELECT %Q, qstring, selection_count, last_used FROM %s",
          store, table) == SQLITE_OK &&
      userDB->execute("CREATE TABLE %s_rebuild (%s)", table, columns) ==
          SQLITE_OK &&
      userDB->execute("INSERT INTO %s_rebuild SELECT %s FROM %s", table,
                      columns, table) == SQLITE_OK &&
      userDB->execute("DROP TABLE %s", table) == SQLITE_OK &&
      userDB->execute("ALTER TABLE %s_rebuild RENAME TO %s", table, table) ==
          SQLITE_OK;

  // A failure mid-rebuild (the DB busy under another process is the ordinary
  // case) must not leave the transaction open for whoever writes next; the
  // untouched table is simply rebuilt on another launch.
  if (!ok || userDB->execute("COMMIT") != SQLITE_OK)
    userDB->execute("ROLLBACK");
}

inline void LanguageModel::MigrateUserLearningTables(
    OVSQLiteConnection* userDB) {
  if (!userDB->hasTable("user_learning_stats")) {
    userDB->createTable("user_learning_stats",
                        "store, qstring, selection_count, last_used");
  }
  userDB->execute(
      "CREATE UNIQUE INDEX IF NOT EXISTS user_learning_stats_key "
      "ON user_learning_stats (store, qstring)");

  if (!userDB->hasTable("user_context_override_cache")) {
    userDB->createTable("user_context_override_cache", "qstring, current");
  }
  userDB->execute(
      "CREATE UNIQUE INDEX IF NOT EXISTS "
      "user_context_override_cache_qstring_unique "
      "ON user_context_override_cache (qstring)");

  // Overrides learned before context keying existed carry no breadth, so an
  // upgrade would leave them inert and throw away learning the user relies on.
  // Crediting them at the gate is the opposite mistake: it exempts the whole
  // historical table from the check that stops one stray pick from overriding
  // every context. One short of the multi-syllable gate does neither --
  // dormant on upgrade, and one confirmation restores the ones still wanted
  // (three for a single syllable, which needs five contexts). The marker keeps this
  // to a single migration; re-running it would promote entries for free.
  OVSQLiteStatementRef grandfathered = userDB->prepare(
      "SELECT 1 FROM user_learning_stats "
      "WHERE store = 'schema' AND qstring = 'override_breadth_grandfathered'");
  bool alreadyDone = grandfathered && grandfathered->step() == SQLITE_ROW;
  // A cursor left open here makes the rebuild's DROP TABLE fail as locked.
  grandfathered.reset();

  if (!alreadyDone) {
    // The marker only lands once the credit did, or a busy DB here would
    // skip the grandfathering forever while claiming it happened.
    if (userDB->execute(
            "INSERT OR REPLACE INTO user_learning_stats "
            "(store, qstring, selection_count, last_used) "
            "SELECT 'override_breadth', qstring, %d, 0 "
            "FROM user_candidate_override_cache WHERE qstring NOT IN "
            "(SELECT qstring FROM user_learning_stats WHERE "
            "store = 'override_breadth')",
            (int)c_overrideGeneralizationContexts - 1) == SQLITE_OK) {
      userDB->execute(
          "INSERT OR REPLACE INTO user_learning_stats "
          "(store, qstring, selection_count, last_used) "
          "VALUES('schema', 'override_breadth_grandfathered', 1, 0)");
    }
  }

  RollBackInlineLearningStats(userDB, "user_bigram_cache", "bigram",
                              "qstring, previous, current, probability");
  RollBackInlineLearningStats(userDB, "user_candidate_override_cache",
                              "override", "qstring, current");

  // The old full-table rewrite wrote one row per qstring, but an imported file
  // could carry duplicates; they have to go before a unique index can exist.
  userDB->execute(
      "DELETE FROM user_bigram_cache WHERE rowid NOT IN "
      "(SELECT MAX(rowid) FROM user_bigram_cache GROUP BY qstring)");
  userDB->execute(
      "DELETE FROM user_candidate_override_cache WHERE rowid NOT IN "
      "(SELECT MAX(rowid) FROM user_candidate_override_cache GROUP BY qstring)");

  userDB->execute(
      "CREATE UNIQUE INDEX IF NOT EXISTS user_bigram_cache_qstring_unique "
      "ON user_bigram_cache (qstring)");
  userDB->execute(
      "CREATE UNIQUE INDEX IF NOT EXISTS "
      "user_candidate_override_cache_qstring_unique "
      "ON user_candidate_override_cache (qstring)");
}

inline void LanguageModel::loadUserBigramCache() {
  dropUserLearningDataIfChangedExternally();

  if (!m_cfgUseUserBigramCache) return;

  // Best entries first so a table larger than the store (an imported file, or a
  // lowered capacity) keeps what the user actually uses; then replayed in
  // reverse so the store's recency order matches what was saved.
  OVSQLiteStatementRef statement = m_connection->prepare(
      "SELECT c.qstring, c.previous, c.current, c.probability, "
      "COALESCE(s.selection_count, 1), COALESCE(s.last_used, 0) "
      "FROM user_bigram_cache c LEFT JOIN user_learning_stats s "
      "ON s.store = 'bigram' AND s.qstring = c.qstring "
      "ORDER BY COALESCE(s.selection_count, 1) DESC, "
      "COALESCE(s.last_used, 0) DESC LIMIT %d",
      (int)m_userBigramCache.capacity());
  if (!statement) return;

  vector<LoadedBigram> rows;
  while (statement->step() == SQLITE_ROW) {
    LoadedBigram row;
    row.key = SafeColumnText(statement.get(), 0);
    row.value = Bigram(row.key, SafeColumnText(statement.get(), 1),
                       SafeColumnText(statement.get(), 2),
                       statement->doubleOfColumn(3));
    row.selectionCount = (size_t)statement->intOfColumn(4);
    row.lastUsed = (time_t)statement->intOfColumn(5);
    rows.push_back(row);
  }

  for (vector<LoadedBigram>::reverse_iterator iter = rows.rbegin();
       iter != rows.rend(); ++iter)
    m_userBigramCache.loadEntry((*iter).key, (*iter).value,
                                (*iter).selectionCount, (*iter).lastUsed);
}

inline bool LanguageModel::writeUserBigramCache() {
  if (!m_cfgUseUserBigramCache) return true;

  const set<string>& deletes = m_userBigramCache.pendingDeletes();
  for (set<string>::const_iterator iter = deletes.begin();
       iter != deletes.end(); ++iter) {
    if (m_connection->execute("DELETE FROM user_bigram_cache WHERE qstring = %Q",
                              (*iter).c_str()) != SQLITE_OK)
      return false;

    if (m_connection->execute(
            "DELETE FROM user_learning_stats WHERE store = 'bigram' AND "
            "qstring = %Q",
            (*iter).c_str()) != SQLITE_OK)
      return false;
  }

  vector<string> dirty = m_userBigramCache.dirtyKeys();
  for (vector<string>::iterator iter = dirty.begin(); iter != dirty.end();
       ++iter) {
    const LearningStore<Bigram>::Entry* entry = m_userBigramCache.peek(*iter);
    if (!entry) continue;

    const Bigram& bigram = entry->value;
    if (m_connection->execute(
            "INSERT OR REPLACE INTO user_bigram_cache "
            "(qstring, previous, current, probability) VALUES(%Q, %Q, %Q, %f)",
            bigram.queryString.c_str(), bigram.previous.c_str(),
            bigram.current.c_str(), bigram.probability) != SQLITE_OK)
      return false;

    if (m_connection->execute(
            "INSERT OR REPLACE INTO user_learning_stats "
            "(store, qstring, selection_count, last_used) "
            "VALUES('bigram', %Q, %d, %d)",
            (*iter).c_str(), (int)entry->selectionCount,
            (int)entry->lastUsed) != SQLITE_OK)
      return false;
  }

  return true;
}

inline void LanguageModel::saveUserBigramCache(bool useTransaction) {
  if (!m_cfgUseUserBigramCache) return;

  // The caller owns the transaction, so it also owns the markClean() decision.
  if (!useTransaction) {
    writeUserBigramCache();
    return;
  }

  if (m_connection->execute("BEGIN") != SQLITE_OK) return;

  if (!writeUserBigramCache()) {
    m_connection->execute("ROLLBACK");
    return;
  }

  if (m_connection->execute("COMMIT") != SQLITE_OK) {
    m_connection->execute("ROLLBACK");
    return;
  }

  m_userBigramCache.markClean();
  noteUserLearningWritten();
}

inline void LoadOverrideTable(OVSQLiteConnection* connection,
                             const char* table, const char* store,
                             LearningStore<string>& target) {
  OVSQLiteStatementRef statement = connection->prepare(
      "SELECT c.qstring, c.current, COALESCE(s.selection_count, 1), "
      "COALESCE(s.last_used, 0) "
      "FROM %s c LEFT JOIN user_learning_stats s "
      "ON s.store = %Q AND s.qstring = c.qstring "
      "ORDER BY COALESCE(s.selection_count, 1) DESC, "
      "COALESCE(s.last_used, 0) DESC LIMIT %d",
      table, store, (int)target.capacity());
  if (!statement) return;

  vector<LoadedOverride> rows;
  while (statement->step() == SQLITE_ROW) {
    LoadedOverride row;
    row.key = SafeColumnText(statement.get(), 0);
    row.value = SafeColumnText(statement.get(), 1);
    row.selectionCount = (size_t)statement->intOfColumn(2);
    row.lastUsed = (time_t)statement->intOfColumn(3);
    rows.push_back(row);
  }

  for (vector<LoadedOverride>::reverse_iterator iter = rows.rbegin();
       iter != rows.rend(); ++iter)
    target.loadEntry((*iter).key, (*iter).value, (*iter).selectionCount,
                     (*iter).lastUsed);
}

inline void LanguageModel::loadUserCandidateOverrideCache() {
  dropUserLearningDataIfChangedExternally();

  if (!m_cfgUseUserCandidateOverrideCache) return;

  LoadOverrideTable(m_connection, "user_candidate_override_cache", "override",
                    m_candidateOverrideCache);
  LoadOverrideTable(m_connection, "user_context_override_cache",
                    "context_override", m_contextOverrideCache);

  OVSQLiteStatementRef breadth = m_connection->prepare(
      "SELECT qstring, selection_count FROM user_learning_stats "
      "WHERE store = 'override_breadth'");
  if (!breadth) return;

  while (breadth->step() == SQLITE_ROW) {
    const string qstring = SafeColumnText(breadth.get(), 0);
    // A row we have already dropped in memory must not come back: loadConfig()
    // re-reads these tables on every preference change, which can easily land
    // between the drop and the save that clears the row.
    if (m_pendingBreadthDeletes.count(qstring)) continue;

    size_t count = (size_t)breadth->intOfColumn(1);
    // Never lower a breadth already advanced in this session.
    if (m_overrideContextBreadth[qstring] < count)
      m_overrideContextBreadth[qstring] = count;
  }
}

inline bool SaveOverrideTable(OVSQLiteConnection* connection, const char* table,
                              const char* store,
                              LearningStore<string>& source) {
  const set<string>& deletes = source.pendingDeletes();
  for (set<string>::const_iterator iter = deletes.begin();
       iter != deletes.end(); ++iter) {
    if (connection->execute("DELETE FROM %s WHERE qstring = %Q", table,
                            (*iter).c_str()) != SQLITE_OK)
      return false;

    if (connection->execute(
            "DELETE FROM user_learning_stats WHERE store = %Q AND qstring = %Q",
            store, (*iter).c_str()) != SQLITE_OK)
      return false;
  }

  vector<string> dirty = source.dirtyKeys();
  for (vector<string>::iterator iter = dirty.begin(); iter != dirty.end();
       ++iter) {
    const LearningStore<string>::Entry* entry = source.peek(*iter);
    if (!entry) continue;

    if (connection->execute(
            "INSERT OR REPLACE INTO %s (qstring, current) VALUES(%Q, %Q)", table,
            (*iter).c_str(), entry->value.c_str()) != SQLITE_OK)
      return false;

    if (connection->execute(
            "INSERT OR REPLACE INTO user_learning_stats "
            "(store, qstring, selection_count, last_used) "
            "VALUES(%Q, %Q, %d, %d)",
            store, (*iter).c_str(), (int)entry->selectionCount,
            (int)entry->lastUsed) != SQLITE_OK)
      return false;
  }

  return true;
}

inline bool LanguageModel::writeUserCandidateOverrideCache() {
  if (!m_cfgUseUserCandidateOverrideCache) return true;

  if (!SaveOverrideTable(m_connection, "user_candidate_override_cache",
                         "override", m_candidateOverrideCache))
    return false;

  if (!SaveOverrideTable(m_connection, "user_context_override_cache",
                         "context_override", m_contextOverrideCache))
    return false;

  for (set<string>::iterator iter = m_pendingBreadthDeletes.begin();
       iter != m_pendingBreadthDeletes.end(); ++iter)
    if (m_connection->execute(
            "DELETE FROM user_learning_stats WHERE store = 'override_breadth' "
            "AND qstring = %Q",
            (*iter).c_str()) != SQLITE_OK)
      return false;

  // Clears first: a context re-counted after a revert in the same save window
  // is in the dirty set below and survives its own reading's clear.
  for (set<string>::iterator iter = m_pendingBreadthContextClears.begin();
       iter != m_pendingBreadthContextClears.end(); ++iter)
    if (m_connection->execute(
            "DELETE FROM user_learning_stats "
            "WHERE store = 'override_breadth_ctx' AND qstring LIKE %Q "
            "ESCAPE '\\'",
            (EscapeLikePattern(*iter) + "\t%").c_str()) != SQLITE_OK)
      return false;

  for (set<string>::iterator iter = m_dirtyContextBreadth.begin();
       iter != m_dirtyContextBreadth.end(); ++iter)
    if (m_connection->execute(
            "INSERT OR REPLACE INTO user_learning_stats "
            "(store, qstring, selection_count, last_used) "
            "VALUES('override_breadth', %Q, %d, 0)",
            (*iter).c_str(), (int)m_overrideContextBreadth[*iter]) != SQLITE_OK)
      return false;

  for (set<string>::iterator iter = m_dirtyBreadthContexts.begin();
       iter != m_dirtyBreadthContexts.end(); ++iter)
    if (m_connection->execute(
            "INSERT OR REPLACE INTO user_learning_stats "
            "(store, qstring, selection_count, last_used) "
            "VALUES('override_breadth_ctx', %Q, 1, 0)",
            (*iter).c_str()) != SQLITE_OK)
      return false;

  return true;
}

inline void LanguageModel::saveUserCandidateOverrideCache(bool useTransaction) {
  if (!m_cfgUseUserCandidateOverrideCache) return;

  // The caller owns the transaction, so it also owns the markClean() decision.
  if (!useTransaction) {
    writeUserCandidateOverrideCache();
    return;
  }

  if (m_connection->execute("BEGIN") != SQLITE_OK) return;

  if (!writeUserCandidateOverrideCache()) {
    m_connection->execute("ROLLBACK");
    return;
  }

  if (m_connection->execute("COMMIT") != SQLITE_OK) {
    m_connection->execute("ROLLBACK");
    return;
  }

  markUserCandidateOverrideCacheClean();
  noteUserLearningWritten();
}

inline bool LanguageModel::hasUnsavedLearning() {
  return m_userBigramCache.hasPendingWrites() ||
         m_candidateOverrideCache.hasPendingWrites() ||
         m_contextOverrideCache.hasPendingWrites() ||
         !m_dirtyContextBreadth.empty() || !m_pendingBreadthDeletes.empty() ||
         !m_dirtyBreadthContexts.empty() || !m_pendingBreadthContextClears.empty();
}

inline bool LanguageModel::saveUserBigramCacheAndCandidateOverrideCache(
    bool useTransaction, bool forced) {
  if (!m_cfgUseUserCandidateOverrideCache) return false;

  // Editor session in progress: keep the caches in memory; they will be
  // written at the first save after the session ends.
  if (userPhraseWritesSuspended()) return false;

  // The editor changed the tables since the last load: memory is stale and
  // must not be written back over what the user just imported or edited.
  if (dropUserLearningDataIfChangedExternally()) {
    loadUserBigramCache();
    loadUserCandidateOverrideCache();
    return false;
  }

  if (m_userCacheTimer.elapsedSeconds() < 3.5 && !forced) return false;

  // Writes are incremental now, so an idle save has nothing to do.
  if (!hasUnsavedLearning()) return false;

  m_userCacheTimer.start();

  if (useTransaction) {
    if (m_connection->execute("BEGIN") != SQLITE_OK) return false;
  }

  // The stores keep their dirty flags until the commit is known to have landed.
  // Marking them clean any earlier is unrecoverable: a busy database -- the
  // Phrase Editor holding a write lock is the ordinary case -- would leave
  // nothing on disk and no record in memory that anything was still owed, so
  // the corrections would be gone for good rather than retried in 3.5 seconds.
  bool written = writeUserBigramCache() && writeUserCandidateOverrideCache();

  if (useTransaction) {
    if (!written) {
      m_connection->execute("ROLLBACK");
      return false;
    }

    // A busy COMMIT leaves the transaction open; without the rollback every
    // later BEGIN fails and learning stops until the process restarts.
    if (m_connection->execute("COMMIT") != SQLITE_OK) {
      m_connection->execute("ROLLBACK");
      return false;
    }
  } else if (!written) {
    return false;
  }

  m_userBigramCache.markClean();
  markUserCandidateOverrideCacheClean();
  noteUserLearningWritten();
  return true;
}

inline void LanguageModel::SetLearnedBigramScore(double score) {
  LearnedBigramScore() = score;
}

// selectionCount is accepted but unused: see LearnedBigramScore() for why
// count-scaling was measured and dropped. Kept in the signature because it is
// the natural hook if a future measurement changes the answer.
inline double LanguageModel::learnedBigramScore(size_t selectionCount) {
  (void)selectionCount;
  return LearnedBigramScore();
}

inline void LanguageModel::cacheUserBigram(const string& combinedQueryString,
                                           const string& previous,
                                           const string& current) {
  if (m_cfgUseUserBigramCache && !m_learningPaused) {
    m_userBigramCache.learn(combinedQueryString,
                            Bigram(combinedQueryString, previous, current,
                                   cachedMaxUnigramProbability()));
  }
}

inline void LanguageModel::cacheOverrideSelection(const string& qstring,
                                                  const string& current) {
  if (m_cfgUseUserCandidateOverrideCache && !m_learningPaused) {
    m_candidateOverrideCache.learn(qstring, current);
  }
}

inline void LanguageModel::removeCachedSelection(const string& qstring) {
  if (!m_cfgUseUserCandidateOverrideCache || m_learningPaused) return;

  m_candidateOverrideCache.remove(qstring);

  // The user just took this reading back to the lexicon's own answer, so the
  // breadth that would have made a future correction generalise immediately is
  // no longer evidence of anything. Dropping it is also what keeps the map from
  // accumulating a row per reading ever corrected, for the lifetime of the
  // profile.
  if (m_overrideContextBreadth.erase(qstring)) {
    m_dirtyContextBreadth.erase(qstring);
    m_pendingBreadthDeletes.insert(qstring);
  }

  // The contexts counted so far are no longer evidence either; forgetting
  // them is what lets a future correction earn its way to general again.
  m_pendingBreadthContextClears.insert(qstring);
  const string prefix = qstring + "\t";
  for (set<string>::iterator iter = m_dirtyBreadthContexts.lower_bound(prefix);
       iter != m_dirtyBreadthContexts.end() &&
       iter->compare(0, prefix.size(), prefix) == 0;)
    m_dirtyBreadthContexts.erase(iter++);
}

inline const string LanguageModel::fetchCachedOverrideSelection(
    const string& qstring) {
  if (m_cfgUseUserCandidateOverrideCache) {
    const string* cached = m_candidateOverrideCache.fetch(qstring);
    if (cached) return *cached;
  }

  return string();
}

inline void LanguageModel::cacheContextOverrideSelection(
    const string& previousQString, const string& qstring,
    const string& current) {
  if (!m_cfgUseUserCandidateOverrideCache || m_learningPaused) return;

  const string key = combineBigramQueryString(previousQString, qstring);
  const string contextKey = BreadthContextKey(previousQString, qstring);
  // Breadth counts *distinct* contexts the user has ever corrected in. A
  // resident entry is not enough evidence of newness: once the entry has been
  // evicted, re-correcting in the same context used to count it again, so the
  // counted pairs are also remembered durably.
  // A row whose clear is still queued (a revert this save window) is already
  // gone as far as counting is concerned.
  bool counted = m_dirtyBreadthContexts.count(contextKey) ||
                 (!m_pendingBreadthContextClears.count(qstring) &&
                  breadthContextCounted(contextKey));
  bool isNewContext = m_contextOverrideCache.peek(key) == 0 && !counted;
  m_contextOverrideCache.learn(key, current);

  if (isNewContext) {
    size_t& breadth = m_overrideContextBreadth[qstring];
    // Beyond the highest generalization gate the count means nothing more;
    // capping it also caps how many counted pairs one reading ever stores.
    // The syllable count is not known here, so every reading counts to it.
    if (breadth < BreadthCap()) {
      breadth++;
      m_dirtyContextBreadth.insert(qstring);
      m_dirtyBreadthContexts.insert(contextKey);
      // Outranks a delete queued earlier in the same save window. The queued
      // context clear stays: it only removes rows the revert invalidated,
      // and this pair is re-inserted after the clear runs.
      m_pendingBreadthDeletes.erase(qstring);
    }
  }
}

inline bool LanguageModel::breadthContextCounted(const string& contextKey) {
  OVSQLiteStatementRef statement = m_connection->prepare(
      "SELECT 1 FROM user_learning_stats WHERE store = 'override_breadth_ctx' "
      "AND qstring = %Q",
      contextKey.c_str());
  if (!statement) return false;

  bool counted = false;
  while (statement->step() == SQLITE_ROW) counted = true;
  return counted;
}

inline void LanguageModel::removeCachedContextSelection(
    const string& previousQString, const string& qstring) {
  if (m_cfgUseUserCandidateOverrideCache && !m_learningPaused)
    m_contextOverrideCache.remove(
        combineBigramQueryString(previousQString, qstring));
}

inline const string LanguageModel::fetchCachedContextOverrideSelection(
    const string& previousQString, const string& qstring) {
  if (m_cfgUseUserCandidateOverrideCache) {
    const string* cached = m_contextOverrideCache.fetch(
        combineBigramQueryString(previousQString, qstring));
    if (cached) return *cached;
  }

  return string();
}

inline bool LanguageModel::overrideGeneralizesAcrossContexts(
    const string& qstring, size_t syllables) {
  map<string, size_t>::iterator iter = m_overrideContextBreadth.find(qstring);
  if (iter == m_overrideContextBreadth.end()) return false;

  return (*iter).second >= (syllables == 1
                                ? SingleSyllableGeneralizationContexts()
                                : c_overrideGeneralizationContexts);
}

inline LanguageModel::LanguageModel(
    OVSQLiteConnection* connection, OVKeyValueDataTableInterface* externalTable,
    bool useUserTable, bool combineBigramQueryString, bool ownsDBConnection,
    bool useUserBigramCache, bool useUserCandidateOverrideCache,
    size_t bigramStoreCapacity, size_t overrideStoreCapacity)
    : m_connection(connection),
      m_externalUnigramDataTable(externalTable),
      m_cfgUseUserTable(useUserTable),
      m_cfgCombineBigramQueryString(combineBigramQueryString),
      m_selectBigram(),
      m_selectUnigram(),
      m_insertUserUnigram(),
      m_maxUnigramProbability(0.0),
      m_userPhrasePriorProbability(0.0),
      m_UNKText("*"),
      m_BOSText("!"),
      m_EOSText("$"),
      m_queryCount(0),
      m_cachedQueryCount(0),
      m_ownsDBConnection(ownsDBConnection),
      m_cfgUseUserBigramCache(useUserBigramCache),
      m_cfgUseUserCandidateOverrideCache(useUserCandidateOverrideCache),
      m_userBigramCache(bigramStoreCapacity),
      m_candidateOverrideCache(overrideStoreCapacity),
      m_contextOverrideCache(overrideStoreCapacity * 2),
      m_unigramTableName("unigrams") {
  // Every host process keeps its own cache of a file the OS already caches;
  // the default 2000 pages cost 12-16 MB each, and 200 measured no slower.
  m_connection->execute("PRAGMA main.cache_size = %d", c_lexiconCachePages);

  // see if table 'supplement.unigrams' exists
  OVSQLiteStatementRef supplementFind =
      m_connection->prepare("SELECT * FROM supplement.unigrams LIMIT 1");
  if (supplementFind) {
    cerr << "LM: Supplement find" << endl;

    m_unigramTableName = "supplement.unigrams";
    while (supplementFind->step() == SQLITE_ROW)
      ;
  }

  m_parameters = ReadLexiconParameters(m_connection->connection());
  if (m_parameters.realProbabilities)
    ProtectLexiconFromWrites(m_connection->connection());

  if (m_cfgUseUserTable)
    m_insertUserUnigram = m_connection->prepare(
        "INSERT INTO userdb.user_unigrams VALUES(?, ?, ?, ?)");

  m_selectBigram = m_connection->prepare("SELECT * FROM bigrams WHERE qstring = ?" /* " ORDER BY previous, probability DESC" */);

  string selectUnigramCommand;
  if (m_cfgUseUserTable) {
    selectUnigramCommand = "SELECT * FROM ";
    selectUnigramCommand += m_unigramTableName;
    selectUnigramCommand +=
        " WHERE qstring = ? UNION SELECT " + userUnigramColumns() +
        " from userdb.user_unigrams WHERE qstring = ?";
    /* " ORDER BY probability DESC, current" */ /*, m_unigramTableName.c_str()
                                                 */
  } else {
    selectUnigramCommand = "SELECT * FROM ";
    selectUnigramCommand += m_unigramTableName;
    selectUnigramCommand +=
        " WHERE qstring = ?"; /* " ORDER BY probability DESC, current" */
  }

  // cerr << selectUnigramCommand << endl;
  m_selectUnigram = m_connection->prepare(selectUnigramCommand.c_str());

  // cerr << "m_selectUnigram: " << m_selectUnigram << endl;

  UnigramVector uvec;
  uvec = findUnigrams(m_UNKText, false);
  if (uvec.size()) m_UNK = uvec[0];

  uvec = findUnigrams(m_BOSText, false);
  if (uvec.size()) m_BOS = uvec[0];

  uvec = findUnigrams(m_EOSText, false);
  if (uvec.size()) m_EOS = uvec[0];

  m_userCacheTimer.start();
}

inline LanguageModel::~LanguageModel() {
  // Members would otherwise be released after the delete below.
  m_selectUnigram.reset();
  m_selectBigram.reset();
  m_insertUserUnigram.reset();

  if (m_ownsDBConnection) delete m_connection;
}

inline bool LanguageModel::openBigramStore(const string& path, string* error) {
  const bool opened = m_bigramStore.open(path, error);
  m_bigramCache.flush();
  return opened;
}

inline bool LanguageModel::openPairedBigramStore(string* error) {
  if (!m_parameters.realProbabilities) return false;

  if (!openBigramStore(PairedBigramStorePath(m_connection->filename()), error))
    return false;

  if (!BigramStoreBelongsToLexicon(m_connection->connection(), m_bigramStore)) {
    m_bigramStore.close();
    m_bigramCache.flush();
    if (error) *error = "bigrams.ckb does not belong to this lexicon";
    return false;
  }
  return true;
}

inline bool LanguageModel::openCharPairStore(const string& path, string* error) {
  return m_charPairStore.open(path, error);
}

inline bool LanguageModel::openTrigramStore(const string& path, string* error) {
  return m_trigramStore.open(path, error);
}

inline string LanguageModel::openPairedContextStores() {
  if (!m_parameters.realProbabilities) return "";
  const string lexicon = m_connection->filename();
  string report;
  openPairedStore(m_charPairStore, PairedCharPairStorePath(lexicon), "chars.ckc",
                  report);
  openPairedStore(m_trigramStore, PairedTrigramStorePath(lexicon),
                  "trigrams.ckt", report);
  return report;
}

template <typename Store>
inline void LanguageModel::openPairedStore(Store& store, const string& path,
                                           const char* name, string& report) {
  string error;
  if (!store.open(path, &error)) {
    // a format 2 package has no such file, which is not worth a line
    if (error != MappedFile::c_cannotOpen)
      report += string(name) + " unusable: " + error + "; ";
    return;
  }
  if (!StoreBelongsToLexicon(m_connection->connection(), store)) {
    store.close();
    report += string(name) + " does not belong to this lexicon; ";
    return;
  }
  report += string(name) + " in use; ";
}

inline ContextScoring LanguageModel::contextScoring() const {
  ContextScoring scoring;
  scoring.chars = &m_charPairStore;
  scoring.charWeight = m_parameters.charPairWeight;
  scoring.charUnseen = m_parameters.charPairUnseen;
  scoring.trigrams = &m_trigramStore;
  scoring.trigramWeight = m_parameters.trigramWeight;
  return scoring;
}

// A V2 lexicon is on a different scale from whatever the user database stored,
// so its rows are read at the lexicon's own prior.
inline string LanguageModel::userUnigramColumns() const {
  if (!m_parameters.realProbabilities)
    return "qstring, current, probability, backoff";
  char* columns = sqlite3_mprintf("qstring, current, %.6f, %.6f",
                                  m_parameters.userPhrasePrior,
                                  m_parameters.backoffWeight);
  const string result = columns ? columns : "";
  sqlite3_free(columns);
  return result;
}

inline const BigramVector LanguageModel::findBigrams(const string& queryString,
                                                     StringFilter* filter) {
  return lookUpBigrams(queryString, 0, 0, filter);
}

inline const BigramVector LanguageModel::findBigramsForReadings(
    const string& previousReading, const string& currentReading,
    StringFilter* filter) {
  return lookUpBigrams(
      combineBigramQueryString(previousReading, currentReading),
      &previousReading, &currentReading, filter);
}

inline const BigramVector LanguageModel::lookUpBigrams(
    const string& queryString, const string* previousReading,
    const string* currentReading, StringFilter* filter) {
  BigramVector results;
  const bool useStore = m_bigramStore.isOpen();
  if (!useStore && !m_selectBigram) return results;

  // A learned bigram competes with the lexicon rather than replacing it. It
  // used to be returned alone, which made one selection final regardless of how
  // strongly the lexicon disagreed. Looked up first so a cache hit with nothing
  // to merge can be handed back untouched: Graph::build() calls this for every
  // candidate edge on every keystroke, and copying and re-sorting the cached
  // vector there is pure overhead.
  const LearningStore<Bigram>::Entry* learned = 0;
  if (m_cfgUseUserBigramCache)
    learned = m_userBigramCache.fetchEntry(queryString);

  bool haveLexiconResults = false;

#ifdef MANJUSRI_USE_CACHE
  map<string, BigramVector>::iterator citer = m_bigramCache.find(queryString);
  if (citer != m_bigramCache.end()) {
    m_cachedQueryCount++;
    // cerr << "using cached result for: " << queryString << endl;
    if (!learned) return (*citer).second;

    results = (*citer).second;
    haveLexiconResults = true;
  }
#endif

  if (!haveLexiconResults) {
    m_queryCount++;
    if (useStore) {
      // without the separate readings there is nothing to key the store by
      if (previousReading && currentReading) {
        vector<BigramStore::Row> rows;
        m_bigramStore.lookup(*previousReading, *currentReading, rows);
        for (vector<BigramStore::Row>::const_iterator riter = rows.begin();
             riter != rows.end(); ++riter)
          if (!filter || filter->shouldPass((*riter).current))
            results.push_back(Bigram(queryString, (*riter).previous,
                                     (*riter).current, (*riter).score));
      }
    } else {
      m_selectBigram->reset();
      m_selectBigram->bindTextToColumn(queryString, 1);

      while (m_selectBigram->step() == SQLITE_ROW) {
        const string previous = SafeColumnText(m_selectBigram.get(), 1);
        const string current = SafeColumnText(m_selectBigram.get(), 2);
        if (!filter || filter->shouldPass(current))
          results.push_back(Bigram(queryString, previous, current,
                                   m_selectBigram->doubleOfColumn(3)));
      }
    }

    // Sort before caching, not after merging: what goes in the cache has to be
    // the sorted lexicon answer, because that is what a later hit returns
    // directly, and everything downstream reads only element 0.
    stable_sort(results.begin(), results.end(), GramCompare<Bigram>());

#ifdef MANJUSRI_USE_CACHE
    // cache the lexicon's own answer; the learned entry is merged per call
    // because its score moves as the user keeps picking it
    m_bigramCache.forcePush(queryString, results);
#endif
  }

  if (learned) {
    m_cachedQueryCount++;
    Bigram scored = learned->value;
    scored.probability = learnedBigramScore(learned->selectionCount);
    if (!filter || filter->shouldPass(scored.current)) {
      results.push_back(scored);
      stable_sort(results.begin(), results.end(), GramCompare<Bigram>());
    }
  }

  return results;
}

inline UnigramVector LanguageModel::findPhraseCompletions(
    const string& readingPrefix, const string& textPrefix, StringFilter* filter,
    StringFilter* nextReadingFilter, bool allowHomophones) {
  UnigramVector results;
  if (readingPrefix.empty() || textPrefix.empty()) return results;

  // Query-local functions apply the exact existing predicates before SQL
  // sorts or limits rows. Their data remains alive until the statement dies.
  struct CompletionFilters {
    sqlite3* db;
    StringFilter* text;
    StringFilter* reading;
    static void pass(sqlite3_context* context, int, sqlite3_value** values) {
      StringFilter* filter = static_cast<StringFilter*>(sqlite3_user_data(context));
      const unsigned char* value = sqlite3_value_text(values[0]);
      sqlite3_result_int(context, value && filter->shouldPass(
          reinterpret_cast<const char*>(value)));
    }
    ~CompletionFilters() {
      if (text) sqlite3_create_function(db, "completion_text_pass", 1,
                                       SQLITE_UTF8, 0, 0, 0, 0);
      if (reading) sqlite3_create_function(db, "completion_reading_pass", 1,
                                          SQLITE_UTF8, 0, 0, 0, 0);
    }
  } predicates = {m_connection->connection(), filter, nextReadingFilter};
  if (filter && sqlite3_create_function(predicates.db, "completion_text_pass", 1,
      SQLITE_UTF8, filter, CompletionFilters::pass, 0, 0) != SQLITE_OK) return results;
  if (nextReadingFilter && sqlite3_create_function(predicates.db,
      "completion_reading_pass", 1, SQLITE_UTF8, nextReadingFilter,
      CompletionFilters::pass, 0, 0) != SQLITE_OK) return results;
  string predicatesSQL;
  if (filter) predicatesSQL += " AND completion_text_pass(current)";
  if (nextReadingFilter)
    predicatesSQL += " AND completion_reading_pass(substr(qstring, length(?1) + 1, 2))";

  string upper = readingPrefix;
  ++upper[upper.size() - 1];  // absolute-order reading bytes are ASCII 48..126
  string textMatch = allowHomophones ? "" :
      "substr(current, 1, length(?3)) = ?3 AND ";
  string sql = "SELECT qstring, current, probability, backoff FROM " +
      m_unigramTableName +
      " WHERE qstring >= ?1 AND qstring < ?2 AND " + textMatch +
      "length(current) > length(?3) "
      "AND length(current) <= ?4" + predicatesSQL;
  if (m_cfgUseUserTable) {
    sql += " UNION SELECT " + userUnigramColumns() + " FROM "
        "userdb.user_unigrams WHERE qstring >= ?1 AND qstring < ?2 AND " +
        textMatch + "length(current) > length(?3) "
        "AND length(current) <= ?4" + predicatesSQL;
  }
  sql += " ORDER BY probability DESC, current, qstring";
  OVSQLiteStatementRef statement = m_connection->prepare(sql.c_str());
  if (!statement) return results;
  statement->bindTextToColumn(readingPrefix, 1);
  statement->bindTextToColumn(upper, 2);
  statement->bindTextToColumn(textPrefix, 3);
  statement->bindIntToColumn((int)m_parameters.maxPhraseSyllables, 4);
  // For a fixed prefix, the composer identifies candidates by suffix (or
  // full text for partial readings), so duplicate texts share one slot.
  set<string> seen;
  while (statement->step() == SQLITE_ROW) {
    string text = SafeColumnText(statement.get(), 1);
    if (!seen.insert(text).second) continue;
    results.push_back(Unigram(SafeColumnText(statement.get(), 0),
                              text,
                              statement->doubleOfColumn(2),
                              statement->doubleOfColumn(3)));
    if (results.size() == 32) break;
  }
  return results;
}

inline const UnigramVector LanguageModel::findUnigrams(
    const string& queryString, bool withExternalData, StringFilter* filter) {
  // cerr << "findUnigrams " << (filter ? "has filter" : "has no filter") <<
  // endl;

  if (!m_selectUnigram) return UnigramVector();

#ifdef MANJUSRI_USE_CACHE
  map<string, UnigramVector>::iterator citer = m_unigramCache.find(queryString);
  if (citer != m_unigramCache.end()) {
    m_cachedQueryCount++;
    return (*citer).second;
  }
#endif

  UnigramVector results;

  m_queryCount++;
  m_selectUnigram->reset();
  m_selectUnigram->bindTextToColumn(queryString, 1);
  if (m_cfgUseUserTable) m_selectUnigram->bindTextToColumn(queryString, 2);

  set<string> strset;

  while (m_selectUnigram->step() == SQLITE_ROW) {
    const string current = SafeColumnText(m_selectUnigram.get(), 1);
    if (!filter || filter->shouldPass(current))
      results.push_back(Unigram(queryString, current,
                                m_selectUnigram->doubleOfColumn(2),
                                m_selectUnigram->doubleOfColumn(3)));

    strset.insert(current);
  }

  stable_sort(results.begin(), results.end(), GramCompare<Unigram>());

  if (withExternalData && m_externalUnigramDataTable) {
    vector<string> externals =
        m_externalUnigramDataTable->valuesForKey(queryString);
    for (vector<string>::iterator iter = externals.begin();
         iter != externals.end(); ++iter)
      if (strset.find(*iter) == strset.end()) {
        strset.insert(*iter);

        if (!filter) {
          // cerr << "no filter passed: " << *iter << endl;
          results.push_back(
              Unigram(queryString, *iter, m_UNK.probability, m_UNK.backoff));
        } else {
          if (filter->shouldPass(*iter)) {
            // cerr << "passed: " << *iter << endl;
            results.push_back(
                Unigram(queryString, *iter, m_UNK.probability, m_UNK.backoff));
          }
        }
      }
  }

  if (!results.size()) {
    // passthru chars must end in this form "_passthru_[char] ", and an ending
    // space must be the last char this is to prevent this kind of combination
    // "_passthru_a _passthru_b "
    if (queryString.size() > 10) {
      if (queryString.substr(0, 10) == "_passthru_") {
        size_t index = 11;

        for (; index < queryString.size(); ++index) {
          if (queryString[index] == ' ') break;
        }

        if (index == queryString.size() - 1) {
          string back = queryString.substr(10, queryString.size() - 11);

          if (back == "space") back = " ";

          results.push_back(
              Unigram(queryString, back, m_UNK.probability, m_UNK.backoff));
        }
      }
    }
  }

#ifdef MANJUSRI_USE_CACHE
  m_unigramCache.forcePush(queryString, results);
#endif

  return results;
}

inline bool LanguageModel::isInDictionary(const string& queryString,
                                          bool withExternalData,
                                          StringFilter* filter) {
  // cerr << "isInDict " << (filter ? "has filter" : "has no filter") << endl;

  UnigramVector univec = findUnigrams(queryString, withExternalData, filter);
  return univec.size() != 0;

  // m_queryCount++;
  // m_selectUnigram->reset();
  // m_selectUnigram->bindTextToColumn(queryString, 1);
  // if (m_cfgUseUserTable)
  //     m_selectUnigram->bindTextToColumn(queryString, 2);
  //
  // bool result = false;
  //
  // while (m_selectUnigram->step() == SQLITE_ROW) {
  //     result = true;
  // }
  //
  // if (!result && withExternalData && m_externalUnigramDataTable) {
  //     vector<string> externals =
  //     m_externalUnigramDataTable->valuesForKey(queryString); result =
  //     externals.size() > 0;
  // }
  //
  // return result;
}

inline const string LanguageModel::combineBigramQueryString(
    const string& previous, const string& current) {
  if (m_cfgCombineBigramQueryString) return previous + current;

  return previous + " " + current;
}

inline const Unigram& LanguageModel::UNKUnigram() { return m_UNK; }

inline const Unigram& LanguageModel::BOSUnigram() { return m_BOS; }

inline const Unigram& LanguageModel::EOSUnigram() { return m_EOS; }

inline const string LanguageModel::UNKQueryString() { return m_UNKText; }

inline const string LanguageModel::BOSQueryString() { return m_BOSText; }

inline const string LanguageModel::EOSQueryString() { return m_EOSText; }

inline void LanguageModel::resetQueryCount() {
  m_queryCount = 0;
  m_cachedQueryCount = 0;
}

inline size_t LanguageModel::queryCount() { return m_queryCount; }

inline size_t LanguageModel::cachedQueryCount() { return m_cachedQueryCount; }

inline bool LanguageModel::addUserUnigram(const string& qstring,
                                          const string& current) {
  if (!m_cfgUseUserTable) return false;
  if (userPhraseWritesSuspended()) return false;

  // check if it's already in either unigram table
  // this is a time-consuming operation anyway, so we'll prepare a statement
  // here
  string selectCommand = "SELECT * FROM ";
  selectCommand += m_unigramTableName;
  selectCommand +=
      " WHERE qstring = ? AND current = ? UNION SELECT * from "
      "userdb.user_unigrams WHERE qstring = ? AND current = ?";
  OVSQLiteStatementRef select = m_connection->prepare(selectCommand.c_str());
  if (!select) return false;

  select->bindTextToColumn(qstring, 1);
  select->bindTextToColumn(current, 2);
  select->bindTextToColumn(qstring, 3);
  select->bindTextToColumn(current, 4);
  if (select->step() == SQLITE_ROW) {
    // we have found something, uh-oh. won't add this in
    while (select->step() == SQLITE_ROW) {
    }
    return false;
  }

  if (!m_insertUserUnigram) return false;

  m_connection->endReadBatch();
  m_insertUserUnigram->reset();
  m_insertUserUnigram->bindTextToColumn(qstring, 1);
  m_insertUserUnigram->bindTextToColumn(current, 2);
  m_insertUserUnigram->bindDoubleToColumn(cachedUserPhrasePriorProbability(),
                                          3);
  // The user database is shared with V1 engines, which read this as stored.
  m_insertUserUnigram->bindDoubleToColumn(
      m_parameters.realProbabilities ? 0.0 : m_UNK.backoff, 4);
  // Reporting success regardless let the IME tell the user a phrase was
  // added while the write had failed.
  const bool inserted = m_insertUserUnigram->step() == SQLITE_DONE;
  if (inserted) flushCache();
  return inserted;
}

inline double LanguageModel::cachedMaxUnigramProbability() {
  if (m_maxUnigramProbability != 0.0) return m_maxUnigramProbability;

  // No index on probability, so this reads the whole table. Through the
  // default 2000-page cache that held 8 MB at once on the first learned
  // pick, the input method's peak footprint. A 16-page limit reads the same
  // rows; the old limit is back before any lookup (the pages the scan
  // evicted were evicted by the full-size scan too).
  const size_t dot = m_unigramTableName.find('.');
  const string schema =
      dot == string::npos ? string() : m_unigramTableName.substr(0, dot + 1);
  // prepared rather than execute()d, which would end a read batch
  int cacheSize = 0;
  OVSQLiteStatementRef pragma =
      m_connection->prepare("PRAGMA %scache_size", schema.c_str());
  if (pragma && pragma->step() == SQLITE_ROW) cacheSize = pragma->intOfColumn(0);
  if (cacheSize > 0) {
    pragma = m_connection->prepare("PRAGMA %scache_size = 16", schema.c_str());
    if (pragma) pragma->step();
  }
  pragma = OVSQLiteStatementRef();

  string selectMaxCommand = "SELECT MAX(probability) from '";
  selectMaxCommand += m_unigramTableName;
  selectMaxCommand += "'";
  OVSQLiteStatementRef selectMax =
      m_connection->prepare(selectMaxCommand.c_str());
  if (selectMax) {
    while (selectMax->step() == SQLITE_ROW) {
      m_maxUnigramProbability = selectMax->doubleOfColumn(0);
      // cerr << "max probability: " << m_maxUnigramProbability << endl;
    }
  }
  selectMax = OVSQLiteStatementRef();

  if (cacheSize > 0) {
    pragma = m_connection->prepare("PRAGMA %scache_size = %d", schema.c_str(),
                                   cacheSize);
    if (pragma) pragma->step();
  }

  // make it non-zero
  if (m_maxUnigramProbability == 0.0) m_maxUnigramProbability = -0.0000001;

  return m_maxUnigramProbability;
}

inline double LanguageModel::cachedUserPhrasePriorProbability() {
  if (m_parameters.realProbabilities) return kFallbackUserPhrasePrior;
  if (m_userPhrasePriorProbability == 0.0)
    m_userPhrasePriorProbability = UserPhrasePriorProbability(
        m_connection->connection(), m_unigramTableName);
  return m_userPhrasePriorProbability;
}

inline bool LanguageModel::migrateUserPhrasePriors() {
  if (!m_cfgUseUserTable || userPhraseWritesSuspended()) return false;
  // Stored values are never read under V2; leave them for a V1 engine to move.
  if (m_parameters.realProbabilities) return false;
  // Runs in every host process at startup, and the prior scans the lexicon.
  if (!UserPhrasePriorsNeedMigration(m_connection->connection(),
                                     "userdb.user_unigrams"))
    return false;
  const bool migrated =
      MigrateUserPhrasePriors(m_connection->connection(), "userdb.user_unigrams",
                              cachedUserPhrasePriorProbability());
  if (migrated) flushCache();
  return migrated;
}

inline void LanguageModel::flushCache() {
  m_bigramCache.flush();
  m_unigramCache.flush();
}

inline bool LanguageModel::flushUserCache() {
  // The stores are the source of truth for these tables. Now that saves are
  // incremental, dropping the entries in memory no longer empties the tables as
  // a side effect, and the next load would bring the discarded learning back.
  // So refuse the whole thing rather than clear half of it: the caller tells the
  // user whether their learning was actually discarded.
  if (userPhraseWritesSuspended()) return false;

  if (m_connection->execute("BEGIN") != SQLITE_OK) return false;

  if (m_connection->execute("DELETE FROM user_bigram_cache") != SQLITE_OK ||
      m_connection->execute("DELETE FROM user_candidate_override_cache") !=
          SQLITE_OK ||
      m_connection->execute("DELETE FROM user_context_override_cache") !=
          SQLITE_OK ||
      m_connection->execute("DELETE FROM user_learning_stats") != SQLITE_OK) {
    m_connection->execute("ROLLBACK");
    return false;
  }

  if (m_connection->execute("COMMIT") != SQLITE_OK) {
    m_connection->execute("ROLLBACK");
    return false;
  }

  clearResidentLearningState();
  noteUserLearningWritten();
  return true;
}
};  // namespace Manjusri

#endif
