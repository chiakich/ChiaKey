/*
Copyright (c) 2012, Yahoo! Inc.  All rights reserved.
Copyrights licensed under the New BSD License. See the accompanying LICENSE
file for terms.
*/

#ifndef Node_h
#define Node_h

#include "LanguageModel.h"
#include "StringVectorHelper.h"

namespace Manjusri {
using namespace std;

class Node {
 protected:
  static Score c_defaultUNKProbability;
  static Score c_defaultUNKBackoff;
  static Score c_defaultOverrideScore;
  static Score c_phraseLengthBonus;

 public:
  static void SetUNK(Score probability, Score backoff);
  static Score UNKProbability() { return c_defaultUNKProbability; }
  static void SetDefaultOverrideScore(Score override);
  static void SetPhraseLengthBonus(Score bonusPerExtraSyllable);
  // Call after opening a lexicon. A V1 lexicon carries the built-in values, so
  // loading one after a V2 lexicon in the same process restores them.
  static void ApplyLexiconParameters(const LexiconParameters& parameters);

  // How much of the gap to the reading's best candidate a learned pick is
  // credited with; see adjustScoreWithSelection(). 1.0 scores the pick as the
  // reading's best, 0.0 leaves it on its own probability.
  //
  // Softening it was measured and rejected. A generalised override does let a
  // split outscore a phrase that used to beat it -- not by gaining score, but
  // by changing which text the node emits, which can unlock a learned bigram
  // worth LearnedBigramScore(). Anything below 1.0 breaks that up, but the cost
  // lands on the common case: at 0.75 and below TestLearnedPickSurvivesWalk
  // fails, the learned rare pick swallowed by a competing segmentation, which
  // is the regression this promotion exists to prevent. Replay over 199k gold
  // sentences could not tell 1.0, 0.75 and 0.5 apart (132.0k/132.0k/132.0k
  // manual selections, accuracy within 0.05pp) and put 0.0 behind (132.3k).
  // So: no measurable gain, one tested behaviour lost. Left tunable so
  // Scripts/eval-walker-goldset.sh --unigram-promotion can re-sweep it.
  static Score& UnigramPromotion() {
    static Score promotion = (Score)1.0;
    return promotion;
  }
  static void SetUnigramPromotion(Score promotion);
  // bumped by every setter of the scores above, so a walk that kept scores
  // from an earlier one can tell they changed
  static unsigned& ScoringGeneration() {
    static unsigned generation = 0;
    return generation;
  }

 public:
  Node(const Location& location = Location(0, 0),
       const string& queryStirng = "");
  const Location location() const;
  const string queryString() const;

  bool isEmpty() const;
  void clear();
  bool isOverridden() const;
  bool carriesCorrection() const;
  // pins only hold what was on screen; they teach nothing
  bool carriesUserCorrection() const;
  void pinWithText(const string& text);
  bool isBypassableOverridden() const;
  void relocate(const Location& newLocation);

  void setOverridden();
  void overrideWithText(const string& text);
  void overrideWithSelection(size_t index);
  // bool isSelectedCandidateScoreHigherThanFirst(size_t index);
  // "Is this what the lexicon would have offered on its own?" -- the question
  // the learning path asks to decide between recording a correction and
  // forgetting one. It has to be answered against the order the lexicon
  // supplied, not against m_unigramCurrents, because adjustScoreWithSelection()
  // has already moved any learned pick to the front of that vector.
  bool isTextLexiconFirstCandidate(const string& text) const;

  void adjustScoreWithSelection(const string& currentText);
  // adjustScoreWithSelection() confined to the paths that arrive from one of
  // previousTexts. A correction learned after one preceding reading has no
  // business winning after another the user never corrected it after, and the
  // preceding node's texts are what the walk hands to findHighestScorePair().
  void addContextPick(const string& currentText,
                      const vector<string>& previousTexts);
  void cancelOverride();
  const vector<string> candidates() const;
  // candidates() in place, flagging entries the context outscores per
  // findHighestScorePair's gating; hoisting is the host's call
  const vector<pair<string, bool> > candidatesForContext(
      const string& previous) const;
  const StringScorePair findHighestScorePair(const string& previous = "") const;
  // True when the walk tries only the first text after previous: a correction
  // must not compete with the texts it replaced.
  bool keepsOneCandidate(const string& previous) const;
  // the walk tries these so a later bigram can revise this node's text
  const StringScorePairVector scoredCandidates(
      const string& previous, size_t limit,
      const ContextScoring* scoring = 0) const;

  // Length prior credit per extra syllable (0 for single-syllable/overridden); lets a phrase outscore a char-split.
  Score lengthPrior() const;

  // The rows a text is scored from, for tools that explain a walk.
  bool unigramScore(const string& text, Score* score) const;
  Score backoffAfter(const string& previous) const;
  bool bigramScore(const string& previous, const string& text,
                   Score* score) const;

  void addSortedBigrams(const BigramVector& bigrams);
  void addSortedUnigrams(const UnigramVector& unigrams);
  void addUnigramBackoffs(const UnigramVector& unigrams);
  // a text the lexicon has no row for: it can be picked, never learned
  void addUnlistedCandidate(const string& text);
  bool isUnlistedCandidate(const string& text) const;
  // rebuilding this node from the lexicon would lose the text for good
  bool holdsUnlistedText() const;

  bool operator==(const Node& another) const;
  bool operator<(const Node& another) const;

  bool isPreceding(const Location& location) const;
  bool isFollowing(const Location& location) const;
  bool isOverlapping(const Location& location) const;

  friend ostream& operator<<(ostream& stream, const Node& node);

 protected:
  Location m_location;
  string m_queryString;

  bool m_overridden;
  size_t m_overriddenSelection;

  bool m_hasOverriddenText;
  string m_overriddenText;

  map<string, StringScorePairVector> m_bigramMap;
  StringScorePairVector m_unigramCurrents;
  StringScoreMap m_unigramPreviousBackoffs;

  // Preceding text -> the text the user corrected this reading to after it.
  // See addContextPick() for why these are not bigrams.
  map<string, string> m_contextPicks;

  // The lexicon's own top candidate for this reading, captured before
  // adjustScoreWithSelection() gets a chance to reorder m_unigramCurrents.
  // See isTextLexiconFirstCandidate().
  string m_lexiconFirstCurrent;

  bool m_hasLearnedSelection;
  bool m_pinned;
  string m_unlistedCandidate;
};

typedef set<Node> NodeSet;

ostream& operator<<(ostream& stream, const StringScorePairVector& vec);
NodeSet::iterator FindNodeAtLocation(NodeSet& nodeset,
                                     const Location& location);
NodeSet::iterator FindNodeWithNode(NodeSet& nodeset, const Node& queryNode);
const vector<NodeSet::const_iterator> FindNodesPreceding(
    const NodeSet& nodeset, const Location& location);
const vector<NodeSet::const_iterator> FindNodesFollowing(
    const NodeSet& nodeset, const Location& location);
const vector<NodeSet::const_iterator> FindNodesOverlapping(
    const NodeSet& nodeset, const Location& location);

inline NodeSet::iterator FindNodeAtLocation(NodeSet& nodeset,
                                            const Location& location) {
  return nodeset.find(Node(location));
}

inline NodeSet::iterator FindNodeWithNode(NodeSet& nodeset,
                                          const Node& queryNode) {
  return nodeset.find(queryNode);
}

// The set is ordered by (location.first, queryString), so we bound the scan to
// the range of start positions that can possibly match, then apply the exact
// predicate. This preserves both the matches and their set order.

inline const vector<NodeSet::const_iterator> FindNodesPreceding(
    const NodeSet& nodeset, const Location& location) {
  vector<NodeSet::const_iterator> results;
  // preceding nodes end at location.first, so their start is < location.first
  NodeSet::const_iterator end = nodeset.lower_bound(Node(Location(location.first, 0)));
  for (NodeSet::const_iterator iter = nodeset.begin(); iter != end; ++iter)
    if ((*iter).isPreceding(location)) results.push_back(iter);

  return results;
}

inline const vector<NodeSet::const_iterator> FindNodesFollowing(
    const NodeSet& nodeset, const Location& location) {
  vector<NodeSet::const_iterator> results;
  // following nodes start exactly at location.first + location.second
  size_t start = location.first + location.second;
  NodeSet::const_iterator iter = nodeset.lower_bound(Node(Location(start, 0)));
  for (; iter != nodeset.end() && (*iter).location().first == start; ++iter)
    if ((*iter).isFollowing(location)) results.push_back(iter);

  return results;
}

inline const vector<NodeSet::const_iterator> FindNodesOverlapping(
    const NodeSet& nodeset, const Location& location) {
  vector<NodeSet::const_iterator> results;
  // overlapping nodes have start <= location.first
  NodeSet::const_iterator end =
      nodeset.lower_bound(Node(Location(location.first + 1, 0)));
  for (NodeSet::const_iterator iter = nodeset.begin(); iter != end; ++iter)
    if ((*iter).isOverlapping(location)) results.push_back(iter);

  return results;
}

inline Node::Node(const Location& location, const string& queryStirng)
    : m_location(location),
      m_queryString(queryStirng),
      m_overridden(false),
      m_overriddenSelection(0),
      m_hasOverriddenText(false),
      m_hasLearnedSelection(false),
      m_pinned(false) {}

inline const Location Node::location() const { return m_location; }

inline const string Node::queryString() const { return m_queryString; }

inline bool Node::isEmpty() const {
  return m_bigramMap.size() == 0 && m_unigramCurrents.size() == 0 &&
         m_unigramPreviousBackoffs.size() == 0;
}

inline void Node::clear() {
  m_location = Location(0, 0);
  m_queryString = "";
  m_overridden = false;
  m_overriddenSelection = 0;
  m_overriddenText = "";
  m_hasOverriddenText = false;

  m_bigramMap.clear();
  m_unigramCurrents.clear();
  m_unigramPreviousBackoffs.clear();
  m_lexiconFirstCurrent.clear();
  m_hasLearnedSelection = false;
  m_pinned = false;
  m_unlistedCandidate.clear();
}

inline void Node::relocate(const Location& newLocation) {
  m_location = newLocation;
}

inline bool Node::isOverridden() const { return m_overridden; }

inline bool Node::carriesCorrection() const {
  return m_overridden || m_hasLearnedSelection || m_contextPicks.size();
}

inline bool Node::carriesUserCorrection() const {
  return (m_overridden && !m_pinned) || m_hasLearnedSelection ||
         m_contextPicks.size();
}

inline void Node::pinWithText(const string& text) {
  overrideWithText(text);
  m_pinned = true;
}

inline bool Node::isBypassableOverridden() const {
  // strlen("_punctuation_") == 13

  if (m_overridden) {
    if (m_queryString.length() > 13 &&
        m_queryString.substr(0, 13) == "_punctuation_") {
      return true;
    }
  }

  return false;
}

inline void Node::setOverridden() {
  if (!m_overridden) {
    m_overridden = true;
    m_overriddenSelection = 0;
    m_hasOverriddenText = false;
  }
}

inline void Node::overrideWithText(const string& text) {
  m_overridden = true;
  m_pinned = false;
  m_overriddenText = text;
  m_hasOverriddenText = true;
  m_overriddenSelection = 0;
}

inline void Node::overrideWithSelection(size_t index) {
  m_pinned = false;
  if (index < m_unigramCurrents.size()) {
    m_overridden = true;
    m_overriddenSelection = index;
    m_hasOverriddenText = false;
  } else {
    m_overridden = false;
  }
}

inline bool Node::isTextLexiconFirstCandidate(const string& text) const {
  if (!m_lexiconFirstCurrent.size()) return false;

  return m_lexiconFirstCurrent == text;
}

// inline bool Node::isSelectedCandidateScoreHigherThanFirst(size_t index)
// {
//     if (index >= m_unigramCurrents.size())
//         return false;
//
//     StringScorePair ssp1 = m_unigramCurrents[0];
//     StringScorePair ssp2 = m_unigramCurrents[index];
//
//     return (ssp2.second >= ssp1.second);
// }

inline void Node::adjustScoreWithSelection(const string& currentText) {
  // cerr << "adjusting score, currentText = " << currentText << endl;

  StringScorePairVector::iterator sspi;
  for (sspi = m_unigramCurrents.begin(); sspi != m_unigramCurrents.end();
       ++sspi) {
    if ((*sspi).first == currentText) break;
  }

  if (sspi == m_unigramCurrents.end()) return;

  m_hasLearnedSelection = true;
  StringScorePair ssp = *sspi;

  // Moving the pick to the front is not enough. findHighestScorePair() scores
  // the node from its first entry, so a rare pick used to drag the whole node
  // below competing segmentations -- the walk then chose a different split and
  // the learned pick never showed up at all. Score it as the reading's best
  // candidate instead: the pick wins inside its own node without the node
  // outscoring anything it did not outscore before.
  if (m_unigramCurrents[0].second > ssp.second)
    ssp.second = m_unigramCurrents[0].second * UnigramPromotion() +
                 ssp.second * (1.0 - UnigramPromotion());

  m_unigramCurrents.erase(sspi);
  m_unigramCurrents.insert(m_unigramCurrents.begin(), ssp);

  // Same reasoning per context: keep each bigram's own score, swap in the
  // user's text. The override store is keyed by reading alone, so a learned
  // pick applies in every context -- otherwise a strong bigram would keep
  // reinstating the text the user just corrected away from.
  for (map<string, StringScorePairVector>::iterator miter = m_bigramMap.begin();
       miter != m_bigramMap.end(); ++miter) {
    StringScorePairVector& sspv = (*miter).second;
    if (!sspv.size()) continue;
    if (sspv[0].first == ssp.first) continue;

    sspv.insert(sspv.begin(), StringScorePair(ssp.first, sspv[0].second));
  }
}

inline void Node::addContextPick(const string& currentText,
                                 const vector<string>& previousTexts) {
  // A stale override naming text this reading no longer offers stays out, as
  // in adjustScoreWithSelection().
  bool known = false;
  for (StringScorePairVector::const_iterator iter = m_unigramCurrents.begin();
       iter != m_unigramCurrents.end(); ++iter)
    if ((*iter).first == currentText) {
      known = true;
      break;
    }

  if (!known) return;

  // Kept out of m_bigramMap on purpose. Injecting the pick there with a score
  // high enough to win would also raise what this node is worth in that
  // context, and the walk would start preferring the segmentation that carries
  // the correction over one it used to lose to -- the same trap
  // adjustScoreWithSelection() documents for the unigram case, in reverse.
  for (vector<string>::const_iterator piter = previousTexts.begin();
       piter != previousTexts.end(); ++piter)
    m_contextPicks[*piter] = currentText;
}

inline void Node::cancelOverride() {
  m_overridden = false;
  m_pinned = false;
  m_overriddenSelection = 0;
  m_hasOverriddenText = false;
  m_overriddenText = "";
}

inline const vector<string> Node::candidates() const {
  vector<string> results;
  for (StringScorePairVector::const_iterator iter = m_unigramCurrents.begin();
       iter != m_unigramCurrents.end(); ++iter)
    results.push_back((*iter).first);

  return results;
}

inline const vector<pair<string, bool> > Node::candidatesForContext(
    const string& previous) const {
  vector<pair<string, bool> > results;
  const vector<string> unigrams = candidates();
  results.reserve(unigrams.size());

  // a user override already shows the user's pick; don't flag under it
  const bool flaggable = previous.size() && !(m_overridden && !m_pinned);
  map<string, StringScorePairVector>::const_iterator miter =
      flaggable ? m_bigramMap.find(previous) : m_bigramMap.end();

  set<string> promoted;
  if (miter != m_bigramMap.end()) {
    Score backoffWeight = Node::c_defaultUNKBackoff;
    StringScoreMap::const_iterator siter =
        m_unigramPreviousBackoffs.find(previous);
    if (siter != m_unigramPreviousBackoffs.end())
      backoffWeight = (*siter).second;

    Score unigramTop = m_unigramCurrents.size()
                           ? m_unigramCurrents[0].second + backoffWeight
                           : backoffWeight + Node::c_defaultUNKProbability;

    const StringScorePairVector& bucket = (*miter).second;
    for (StringScorePairVector::const_iterator biter = bucket.begin();
         biter != bucket.end(); ++biter) {
      if (!((*biter).second > unigramTop)) continue;
      // the top entry needs no flag; it is the lexicon's own pick
      if (unigrams.size() && (*biter).first == unigrams[0]) continue;
      promoted.insert((*biter).first);
    }
  }

  // A learned pick for this context is what findHighestScorePair() shows here,
  // so it is flagged on the same footing as a bigram the context promotes.
  if (flaggable) {
    map<string, string>::const_iterator piter = m_contextPicks.find(previous);
    if (piter != m_contextPicks.end() &&
        !(unigrams.size() && (*piter).second == unigrams[0]))
      promoted.insert((*piter).second);
  }

  // flags land on unigram entries only, so every flagged pick stays
  // selectable and learnable
  for (vector<string>::const_iterator uiter = unigrams.begin();
       uiter != unigrams.end(); ++uiter)
    results.push_back(pair<string, bool>(
        *uiter, promoted.find(*uiter) != promoted.end()));

  return results;
}

inline const StringScorePair Node::findHighestScorePair(
    const string& previous) const {
  if (m_overridden) {
    if (m_hasOverriddenText)
      return StringScorePair(m_overriddenText, c_defaultOverrideScore);

    return StringScorePair(m_unigramCurrents[m_overriddenSelection].first,
                           c_defaultOverrideScore);
  }

  map<string, StringScorePairVector>::const_iterator miter =
      m_bigramMap.find(previous);
  StringScorePair bigramResult;
  bool hasBigramResult = false;

  if (miter != m_bigramMap.end()) {
    bigramResult = (*miter).second.at(0);
    hasBigramResult = true;
  }

  Score backoffWeight = Node::c_defaultUNKBackoff;
  StringScoreMap::const_iterator siter =
      m_unigramPreviousBackoffs.find(previous);
  if (siter != m_unigramPreviousBackoffs.end()) backoffWeight = (*siter).second;

  StringScorePair result;

  if (m_unigramCurrents.size()) {
    result = m_unigramCurrents[0];
    result.second += backoffWeight;
  } else {
    result.first = "";
    result.second = backoffWeight + Node::c_defaultUNKProbability;
  }

  if (hasBigramResult)
    if (bigramResult.second > result.second) result = bigramResult;

  // The user's correction for this context wins the text, and only the text:
  // the score stays whatever would have won, so promoting the pick cannot move
  // this node's standing against a competing segmentation.
  map<string, string>::const_iterator piter = m_contextPicks.find(previous);
  if (piter != m_contextPicks.end()) result.first = (*piter).second;

  return result;
}

inline bool Node::keepsOneCandidate(const string& previous) const {
  return m_overridden || m_hasLearnedSelection ||
         m_contextPicks.find(previous) != m_contextPicks.end();
}

inline const StringScorePairVector Node::scoredCandidates(
    const string& previous, size_t limit, const ContextScoring* scoring) const {
  StringScorePairVector results;
  results.push_back(findHighestScorePair(previous));

  if (keepsOneCandidate(previous)) return results;

  Score backoffWeight = Node::c_defaultUNKBackoff;
  StringScoreMap::const_iterator siter =
      m_unigramPreviousBackoffs.find(previous);
  if (siter != m_unigramPreviousBackoffs.end()) backoffWeight = (*siter).second;

  map<string, StringScorePairVector>::const_iterator miter =
      m_bigramMap.find(previous);

  for (size_t i = 0; i < m_unigramCurrents.size() && i < limit; ++i) {
    StringScorePair entry = m_unigramCurrents[i];
    if (entry.first == results[0].first) continue;
    entry.second += backoffWeight;

    if (miter != m_bigramMap.end()) {
      const StringScorePairVector& bucket = (*miter).second;
      for (StringScorePairVector::const_iterator biter = bucket.begin();
           biter != bucket.end(); ++biter)
        if ((*biter).first == entry.first) {
          if ((*biter).second > entry.second) entry.second = (*biter).second;
          break;
        }
    }

    results.push_back(entry);
  }

  // The character pair stands in for a word pair the bigram store lacks, so a
  // score a stored bigram set is left alone.
  if (scoring && scoring->charsOn()) {
    for (StringScorePairVector::iterator r = results.begin();
         r != results.end(); ++r) {
      bool fromBigram = false;
      if (miter != m_bigramMap.end())
        for (StringScorePairVector::const_iterator b = (*miter).second.begin();
             b != (*miter).second.end(); ++b)
          if ((*b).first == (*r).first) {
            fromBigram = (*b).second >= (*r).second - 1e-9;
            break;
          }
      if (!fromBigram) (*r).second += scoring->charScore(previous, (*r).first);
    }
  }
  return results;
}

inline void Node::addSortedBigrams(const BigramVector& bigrams) {
  // insert in score order: grams merged from several preceding nodes may
  // interleave, and readers treat element 0 as the bucket's best
  for (BigramVector::const_iterator iter = bigrams.begin();
       iter != bigrams.end(); ++iter) {
    StringScorePairVector& bucket = m_bigramMap[(*iter).previous];
    StringScorePair entry((*iter).current, (*iter).probability);
    StringScorePairVector::iterator pos = bucket.begin();
    while (pos != bucket.end() && (*pos).second >= entry.second) ++pos;
    bucket.insert(pos, entry);
  }
}

inline void Node::addSortedUnigrams(const UnigramVector& unigrams) {
  for (UnigramVector::const_iterator iter = unigrams.begin();
       iter != unigrams.end(); ++iter)
    m_unigramCurrents.push_back(
        StringScorePair((*iter).current, (*iter).probability));

  // Only the first fill is the lexicon speaking for itself.
  if (!m_lexiconFirstCurrent.size() && m_unigramCurrents.size())
    m_lexiconFirstCurrent = m_unigramCurrents[0].first;
}

inline void Node::addUnlistedCandidate(const string& text) {
  Score score;
  if (unigramScore(text, &score)) return;
  m_unigramCurrents.push_back(StringScorePair(text, -99.0));
  m_unlistedCandidate = text;
}

inline bool Node::isUnlistedCandidate(const string& text) const {
  return !text.empty() && m_unlistedCandidate == text;
}

inline bool Node::holdsUnlistedText() const {
  return m_overridden && m_hasOverriddenText &&
         isUnlistedCandidate(m_overriddenText);
}

inline void Node::addUnigramBackoffs(const UnigramVector& unigrams) {
  for (UnigramVector::const_iterator iter = unigrams.begin();
       iter != unigrams.end(); ++iter)
    m_unigramPreviousBackoffs[(*iter).current] = (*iter).backoff;
}

inline bool Node::operator==(const Node& another) const {
  if (m_location == another.m_location)
    return m_queryString == another.m_queryString;
  else
    return false;
}

inline bool Node::operator<(const Node& another) const {
  if (m_location == another.m_location)
    return m_queryString < another.m_queryString;
  else
    return m_location < another.m_location;
}

inline bool Node::isPreceding(const Location& location) const {
  return m_location.first + m_location.second == location.first;
}

inline bool Node::isFollowing(const Location& location) const {
  return m_location.first == location.first + location.second;
}

inline bool Node::isOverlapping(const Location& location) const {
  size_t p1 = m_location.first, p2 = p1 + m_location.second;
  size_t q1 = location.first, q2 = q1 + location.second;

  return q1 >= p1 && q1 < p2 && q2 >= p1 && q2 <= p2;
}

inline void Node::SetUNK(Score probability, Score backoff) {
  c_defaultUNKProbability = probability;
  c_defaultUNKBackoff = backoff;
  ++ScoringGeneration();
}

inline void Node::SetUnigramPromotion(Score promotion) {
  UnigramPromotion() = promotion;
  ++ScoringGeneration();
}

inline void Node::ApplyLexiconParameters(const LexiconParameters& parameters) {
  SetPhraseLengthBonus((Score)parameters.phraseLengthBonus);
  SetUnigramPromotion((Score)parameters.unigramPromotion);
  LanguageModel::SetLearnedBigramScore(parameters.learnedBigramScore);
}

inline void Node::SetPhraseLengthBonus(Score bonusPerExtraSyllable) {
  c_phraseLengthBonus = bonusPerExtraSyllable;
  ++ScoringGeneration();
}

inline bool Node::unigramScore(const string& text, Score* score) const {
  for (StringScorePairVector::const_iterator iter = m_unigramCurrents.begin();
       iter != m_unigramCurrents.end(); ++iter)
    if ((*iter).first == text) {
      *score = (*iter).second;
      return true;
    }
  return false;
}

inline Score Node::backoffAfter(const string& previous) const {
  StringScoreMap::const_iterator siter =
      m_unigramPreviousBackoffs.find(previous);
  return siter == m_unigramPreviousBackoffs.end() ? Node::c_defaultUNKBackoff
                                                  : (*siter).second;
}

inline bool Node::bigramScore(const string& previous, const string& text,
                              Score* score) const {
  map<string, StringScorePairVector>::const_iterator miter =
      m_bigramMap.find(previous);
  if (miter == m_bigramMap.end()) return false;
  // buckets are kept in score order, so the first match is the best
  for (StringScorePairVector::const_iterator biter = (*miter).second.begin();
       biter != (*miter).second.end(); ++biter)
    if ((*biter).first == text) {
      *score = (*biter).second;
      return true;
    }
  return false;
}

inline Score Node::lengthPrior() const {
  if (m_overridden || m_location.second <= 1) return (Score)0;
  return c_phraseLengthBonus * (Score)(m_location.second - 1);
}

inline ostream& operator<<(ostream& stream, const Node& node) {
  stream << "Node (" << node.m_location.first << ", " << node.m_location.second
         << "), queryString: '" << node.m_queryString << "'";
  stream << ", overridden: " << (node.m_overridden ? "true" : "false");
  if (node.m_overridden) {
    if (node.m_hasOverriddenText)
      stream << ", overridden text: " << node.m_overriddenText;
    else
      stream << ", overridden index: " << node.m_overriddenSelection;
  }
  stream << endl;

  for (map<string, StringScorePairVector>::const_iterator miter =
           node.m_bigramMap.begin();
       miter != node.m_bigramMap.end(); ++miter)
    stream << "bigram " << (*miter).first << " -> " << (*miter).second << endl;

  stream << "unigrams: " << node.m_unigramCurrents << endl;

  stream << "backoffs:";
  for (StringScoreMap::const_iterator siter =
           node.m_unigramPreviousBackoffs.begin();
       siter != node.m_unigramPreviousBackoffs.end();) {
    stream << "BOW(" << (*siter).first << ") = " << (*siter).second;
    if (++siter != node.m_unigramPreviousBackoffs.end()) stream << ", ";
  }

  return stream;
}

inline ostream& operator<<(ostream& stream, const StringScorePairVector& vec) {
  for (StringScorePairVector::const_iterator iter = vec.begin();
       iter != vec.end(); ++iter) {
    stream << (*iter).first << " (" << (*iter).second << ")";
    if (iter + 1 != vec.end()) stream << ", ";
  }

  return stream;
}

};  // namespace Manjusri

#endif
