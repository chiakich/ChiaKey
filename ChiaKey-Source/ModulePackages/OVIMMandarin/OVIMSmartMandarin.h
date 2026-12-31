//
// OVIMSmartMandarin.h
//
// Copyright (c) 2004-2010 The OpenVanilla Project (http://openvanilla.org)
// All rights reserved.
//
// Permission is hereby granted, free of charge, to any person
// obtaining a copy of this software and associated documentation
// files (the "Software"), to deal in the Software without
// restriction, including without limitation the rights to use,
// copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the
// Software is furnished to do so, subject to the following
// conditions:
//
// The above copyright notice and this permission notice shall be
// included in all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
// EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
// OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
// NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
// HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
// WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
// OTHER DEALINGS IN THE SOFTWARE.
//

#ifndef OVIMSmartMandarin_h
#define OVIMSmartMandarin_h

#ifndef OV_USE_SQLITE
#define OV_USE_SQLITE
#endif

#if defined(__APPLE__)
#include <OpenVanilla/OpenVanilla.h>
#else
#include "OpenVanilla.h"
#endif

#include "Mandarin.h"
#include "Senshu.h"
#include "OVAFAssociatedPhrase.h"
#include "OVIMMandarinKeyUtils.h"

// The typing logs keep what is typed, so only macOS dev-install builds
// (CHIAKEY_DEV_LOGGING) compile them; release binaries carry none of the code.
#if CHIAKEY_DEV_LOGGING && defined(__APPLE__)
#define CHIAKEY_TYPING_LOGS 1
#include "OVIMMandarinSentenceLog.h"
#include "OVIMMandarinTypingRepair.h"
#define CHIAKEY_TYPING_LOG(...) __VA_ARGS__
#else
#define CHIAKEY_TYPING_LOGS 0
#define CHIAKEY_TYPING_LOG(...)
#endif

namespace OpenVanilla {
using namespace std;
using namespace Formosa::Mandarin;
using namespace Senshu;

class OVIMSmartMandarin;

class CandidateFilter {
 public:
  virtual bool shouldPass(const string& text) = 0;
};

struct PhraseCompletion {
  Unigram phrase;
  size_t prefixLength = 0;
  string suffix;
};

// A character its parts spell: 木木 before the cursor can become 林.
struct ComponentComposition {
  string qstring;
  string text;
  size_t blocks = 0;
};

enum PunctuationWidth {
  kPunctuationWidthLexicon,
  kPunctuationWidthFull,
  kPunctuationWidthHalf,
  kPunctuationWidthMixed,
  kPunctuationWidthRemembered
};

class SenshuComposer {
 public:
  // we don't own lm
  SenshuComposer(LanguageModel* lm)
      : m_graph(lm /* , 20 */ /* pinyin */),
        m_LM(lm),
        m_cursorLeftBound(0),
        m_cursorRightBound(0) {
    m_pendingStartEnd = 0;
  }

  void clear() {
    m_pendingStartEnd = 0;
    m_graph.clear();
    m_latestCandidate.clear();
    m_latestCandidateContextPicks.clear();
    update();
  }

  bool insertAt(size_t index, const string qstring, StringFilter* filter = 0) {
    // A sentence-start pick made at the end of the input could only be keyed
    // to EOS; the reading typed right after it is the context it belongs to.
    // Learned before the build so the rebuilt node keeps the pick.
    if (m_pendingStartEnd && index == m_pendingStartEnd)
      m_LM->cacheContextOverrideSelection(
          m_LM->sentenceStartContext(qstring), m_pendingStartQString,
          m_pendingStartText);
    m_pendingStartEnd = 0;
    return m_graph.insertQueryBlockAndBuild(qstring, index, filter);
  }

  void setPunctuationWidth(PunctuationWidth width) {
    m_punctuationWidth = width;
  }

  // Decided before inserting: swapping blocks afterwards drops picks next to it.
  string insertPunctuationAt(size_t index, const string& qstring,
                             char keyCharacter, StringFilter* filter) {
    string text;
    vector<string> texts;
    if (m_punctuationWidth != kPunctuationWidthLexicon) {
      const UnigramVector unigrams = m_LM->findUnigrams(qstring, true, filter);
      for (UnigramVector::const_iterator iter = unigrams.begin();
           iter != unigrams.end(); ++iter)
        texts.push_back((*iter).current);
    }
    if (!texts.empty()) {
      if (m_punctuationWidth == kPunctuationWidthRemembered) {
        text = m_LM->fetchCachedOverrideSelection(qstring);
        if (find(texts.begin(), texts.end(), text) == texts.end() ||
            OVIMMandarinPunctuationWidthBase(text) !=
                OVIMMandarinPunctuationWidthBase(texts[0]))
          text.clear();
      } else if (m_punctuationWidth == kPunctuationWidthMixed) {
        text = OVIMMandarinPunctuationInMixedWidth(texts, keyCharacter);
      } else {
        text = OVIMMandarinPunctuationInWidth(
            texts, keyCharacter, m_punctuationWidth == kPunctuationWidthFull);
      }
      if (text == texts[0]) text.clear();
    }

    if (!text.empty() && find(texts.begin(), texts.end(), text) == texts.end()) {
      const string passthru = string("_passthru_") + text + " ";
      if (insertAt(index, passthru, filter)) return passthru;
      text.clear();
    }

    if (!insertAt(index, qstring, filter)) return string();
    if (text.empty()) return qstring;

    CandidateVector candidates = m_graph.candidatesAtIndex(index, false);
    for (CandidateVector::const_iterator iter = candidates.begin();
         iter != candidates.end(); ++iter) {
      const Node& node = *((*iter).second);
      if (node.location().first == index && node.location().second == 1 &&
          node.queryString() == qstring) {
        m_graph.pinNodeText(node, text);
        break;
      }
    }
    return qstring;
  }

  void deleteAt(size_t index, StringFilter* filter = 0) {
    m_pendingStartEnd = 0;
    m_graph.removeQueryBlockAndBuild(index, filter);
  }

  void backspaceAt(size_t index, StringFilter* filter = 0) {
    m_pendingStartEnd = 0;
    m_graph.removeQueryBlockAndBuild(index - 1, filter);
  }

  bool hasForcedBreakAt(size_t index) const {
    return m_graph.hasForcedBreakAt(index);
  }

  void restoreForcedBreakAt(size_t index) {
    m_graph.restoreForcedBreakAt(index);
  }

  string queryBlockAt(size_t index) const {
    const StringVector blocks = m_graph.queryBlocks();
    return index < blocks.size() ? blocks[index] : string();
  }

  bool toggleForcedBreakAt(size_t index, StringFilter* filter = 0) {
    m_pendingStartEnd = 0;
    return m_graph.toggleForcedBreakAt(index, filter);
  }

  size_t cursorLeftBound() { return m_cursorLeftBound; }

  size_t cursorRightBound() { return m_cursorRightBound; }

  const string composedString() { return m_composedString; }

  vector<PhraseCompletion> phraseCompletions(StringFilter* filter = 0,
                                             BPMF partial = BPMF()) {
    struct NextReadingFilter : StringFilter {
      BPMF partial;
      explicit NextReadingFilter(BPMF value) : partial(value) {}
      bool shouldPass(const string& reading) {
        if (reading.size() != 2) return false;
        BPMF full = BPMF::FromAbsoluteOrderString(reading);
        return !full.isEmpty() && full.absoluteOrderString() == reading &&
               full.composedString().compare(0, partial.composedString().size(),
                                             partial.composedString()) == 0;
      }
    } nextReadingFilter(partial);
    vector<PhraseCompletion> results;
    set<string> seen;
    vector<string> chars = OVUTF8Helper::SplitStringByCodePoint(m_composedString);
    StringVector readings = m_graph.queryBlocks();
    // Completion relies on one reading block per Han character.
    if (readings.size() != chars.size() + 2 || chars.empty()) return results;
    // a completion adds at least one syllable to the prefix
    size_t maxPrefix =
        min(chars.size(), m_LM->lexiconParameters().maxPhraseSyllables - 1);
    for (size_t length = maxPrefix; length >= 1; --length) {
      if (m_graph.phraseCrossesForcedBreak(readings.size() - 1 - length,
                                          length)) continue;
      string text, reading;
      bool valid = true;
      for (size_t i = chars.size() - length; i < chars.size(); ++i) {
        unsigned int cp = OVUTF8Helper::CodePointFromSingleUTF8String(chars[i]);
        if (!((cp >= 0x3400 && cp <= 0x9fff) ||
              (cp >= 0x20000 && cp <= 0x323af)) || readings[i + 1].size() != 2) {
          valid = false;
          break;
        }
        text += chars[i];
        reading += readings[i + 1];
      }
      if (!valid) continue;
      // Automatic composition is provisional: a partial next reading may
      // disambiguate the preceding homophones. Preserve existing overrides.
      const size_t prefixStart = readings.size() - 1 - length;
      bool textLocked = false;
      for (auto iter = m_latestFastPath.begin();
           iter + 1 != m_latestFastPath.end(); ++iter) {
        const Node& node = *iter->nodePointer;
        Location location = node.location();
        if (node.isOverridden() && location.first < readings.size() - 1 &&
            location.first + location.second > prefixStart) textLocked = true;
      }
      UnigramVector matches = m_LM->findPhraseCompletions(
          reading, text, filter, partial.isEmpty() ? 0 : &nextReadingFilter,
          !partial.isEmpty() && !textLocked);
      for (const Unigram& phrase : matches) {
        vector<string> full = OVUTF8Helper::SplitStringByCodePoint(phrase.current);
        if (phrase.queryString.size() != full.size() * 2) continue;
        bool validReading = true;
        for (size_t i = 0; i < phrase.queryString.size(); i += 2) {
          string syllable = phrase.queryString.substr(i, 2);
          BPMF bpmf = BPMF::FromAbsoluteOrderString(syllable);
          if (bpmf.isEmpty() || bpmf.absoluteOrderString() != syllable)
            validReading = false;
        }
        if (!validReading) continue;
        string suffix = SVH::Join(SVH::SubVector(full, length, full.size() - length));
        if (!seen.insert(partial.isEmpty() ? suffix : phrase.current).second) continue;
        PhraseCompletion completion;
        completion.phrase = phrase;
        completion.prefixLength = length;
        completion.suffix = suffix;
        results.push_back(completion);
        if (results.size() == 3) return results;
      }
      if (!results.empty()) return results;
    }
    return results;
  }

  bool acceptPhraseCompletion(const PhraseCompletion& completion,
                              StringFilter* filter = 0) {
    if (completion.suffix.empty() || completion.prefixLength >
        m_cursorRightBound - m_cursorLeftBound) return false;
    // Stage the graph so missing readings or a forced break cannot partially
    // insert a completion or disturb the existing selected candidates.
    Graph staged(m_graph);
    size_t end = m_cursorRightBound;
    for (size_t i = completion.prefixLength * 2;
         i < completion.phrase.queryString.size(); i += 2) {
      if (!staged.insertQueryBlockAndBuild(
              completion.phrase.queryString.substr(i, 2), end++, filter))
        return false;
    }
    CandidateVector candidates = staged.candidatesAtIndex(end, true);
    for (const Candidate& candidate : candidates) {
      const Node& node = *candidate.second;
      if (node.location().first == m_cursorRightBound - completion.prefixLength &&
          node.queryString() == completion.phrase.queryString &&
          candidate.first.first == completion.phrase.current) {
        staged.overrideNodeCandidate(node, completion.phrase.current, false);
        m_graph = staged;
        m_latestCandidate.clear();
        m_latestCandidateContextPicks.clear();
        update();
        return true;
      }
    }
    return false;
  }

  bool composeBlocks(size_t from, const ComponentComposition& composition,
                     StringFilter* filter = 0) {
    // staged so a refused reading leaves the parts as they were
    Graph staged(m_graph);
    const bool brokeBefore = staged.hasForcedBreakAt(from);
    for (size_t i = 0; i < composition.blocks; ++i)
      if (!staged.removeQueryBlockAndBuild(from, filter)) return false;
    if (!staged.insertQueryBlockAndBuild(composition.qstring, from, filter))
      return false;
    if (brokeBefore) staged.restoreForcedBreakAt(from);

    const Node node(Location(from, 1), composition.qstring);
    // Extension B characters are in the parts table, not among the unigrams
    if (!staged.ensureCandidate(node, composition.text)) return false;
    // never learned: the reading itself still means its usual character
    staged.overrideNodeCandidate(node, composition.text, false);
    keepWordsAround(staged, from, composition.blocks);
    m_pendingStartEnd = 0;
    m_graph = staged;
    m_latestCandidate.clear();
    m_latestCandidateContextPicks.clear();
    update();
    return true;
  }

  // Rebuilding rescores the words next to the edit. As with a candidate pick,
  // the left stays as shown and the right only where the user picked.
  void keepWordsAround(Graph& staged, size_t from, size_t blocks) {
    for (size_t i = 1; i + 1 < m_latestFastPath.size(); ++i) {
      const Node& node = *(m_latestFastPath[i].nodePointer);
      const string& text = m_latestFastPath[i].text;
      const size_t begin = node.location().first;
      const size_t end = begin + node.location().second;
      if (end <= from) {
        staged.keepWord(node, begin, text);
      } else if (begin >= from + blocks) {
        if (node.isOverridden()) staged.keepWord(node, begin + 1 - blocks, text);
      } else if (begin < from) {
        // a word that ran into the parts: its characters before them stay
        const vector<string> chars = OVUTF8Helper::SplitStringByCodePoint(text);
        if (chars.size() != end - begin) continue;
        for (size_t at = begin; at < from; ++at) {
          const CandidateVector candidates = staged.candidatesAtIndex(at, false);
          for (const Candidate& candidate : candidates)
            if (candidate.second->location() == Location(at, 1)) {
              staged.pinNodeText(*candidate.second, chars[at - begin]);
              break;
            }
        }
      }
    }
  }

#if CHIAKEY_TYPING_LOGS
  const SentenceWords onScreenWords() {
    SentenceWords results;
    if (m_latestFastPath.size() < 3) return results;
    const StringVector blocks = m_graph.queryBlocks();
    for (FastPath::const_iterator iter = m_latestFastPath.begin() + 1;
         iter != (m_latestFastPath.end() - 2); ++iter) {
      const Location loc = (*(*iter).nodePointer).location();
      SentenceWord word;
      for (size_t i = loc.first; i < loc.first + loc.second && i < blocks.size();
           ++i)
        word.readings.push_back(blocks[i]);
      word.text = (*iter).text;
      results.push_back(word);
    }
    return results;
  }
#endif

  const vector<string> composedStringAsTextSegments() {
    return FastPathAsTextSegments(m_latestFastPath);
  }

  // characters before the block; a word may show more or fewer than it has
  size_t characterOffset(size_t block) const {
    size_t offset = 0;
    for (size_t i = 1; i + 1 < m_latestFastPath.size(); ++i) {
      const Location loc = (*m_latestFastPath[i].nodePointer).location();
      if (loc.first >= block) break;
      const size_t length =
          OVUTF8Helper::SplitStringByCodePoint(m_latestFastPath[i].text).size();
      offset += loc.first + loc.second <= block
                    ? length
                    : min(block - loc.first, length);
    }
    return offset;
  }

  const vector<pair<size_t, size_t> > wordSegments() {
    vector<pair<size_t, size_t> > results;

    if (m_latestFastPath.size() < 3) return results;

    size_t offset = 0;
    for (FastPath::const_iterator iter = m_latestFastPath.begin() + 1;
         iter != (m_latestFastPath.end() - 2); ++iter) {
      const size_t length =
          OVUTF8Helper::SplitStringByCodePoint((*iter).text).size();
      results.push_back(pair<size_t, size_t>(offset, length));
      offset += length;
    }

    /*
                if (m_latestPath.size() < 3)
                    return results;

                for (Path::const_iterator iter = m_latestPath.begin() + 1; iter
       != (m_latestPath.end() - 2); ++iter) { Location loc =
       (*(*iter).second).location();

                    results.push_back(pair<size_t, size_t>(loc.first -
       m_cursorLeftBound, loc.second));
                }
    */

    return results;
  }

  const pair<bool, string> shift() {
    if (m_latestFastPath.size() < 3) return pair<bool, string>(false, "");

    const Node& node = *(m_latestFastPath[1].nodePointer);
    const Node& node2 = *(m_latestFastPath[2].nodePointer);

    /*
                if (m_latestPath.size() < 3)
                    return string();

                const StringScoreNodeSetIteratorPair& ssnsip = m_latestPath[1];
                const Node& node = *(ssnsip.second);
                Location loc = node.location(); */

    return m_graph.shiftNodeAndMaintainPathWalk(
        node, node2, m_latestFastPath[1].text, m_latestFastPath[2].text);
  }

  void update() {
    StringVector qblocks = m_graph.queryBlocks();
    if (!qblocks.size()) {
      clear();
      return;
    }

    /*
    // use aggressive walk
    vector<Path> paths = m_graph.walk("", Location(0, 0), true);
    if (!paths.size()) {
        clear();
        return;
    }

    m_latestPath = paths[0];

    */

    m_latestFastPath = m_graph.fastWalk("", Location(0, 0));
    if (!m_latestFastPath.size()) {
      clear();
      return;
    }

    m_cursorLeftBound = 1;
    m_cursorRightBound = qblocks.size() - 1;

    m_composedString = FastPathAsString(m_latestFastPath);

    // cerr << "update result: " << m_latestFastPath << endl;
  }

  vector<string> collectCandidates(size_t cursor,
                                   bool candidateCursorAtEndOfTargetBlock) {
    vector<string> results;

    // the annotated form lists the same candidates in the same order, so the
    // picks stay aligned by construction rather than by a text lookup
    AnnotatedCandidateVector annotated = m_graph.annotatedCandidatesAtIndex(
        cursor, m_latestFastPath, candidateCursorAtEndOfTargetBlock);

    m_latestCandidate.clear();
    m_latestCandidateContextPicks.clear();
    for (AnnotatedCandidateVector::iterator iter = annotated.begin();
         iter != annotated.end(); ++iter) {
      results.push_back((*iter).text);
      m_latestCandidate.push_back(Candidate(
          pair<string, size_t>((*iter).text, (*iter).indexInNode),
          (*iter).node));
      m_latestCandidateContextPicks.push_back((*iter).origin ==
                                              kCandidateOriginBigram);
    }

    return results;
  }

  // aligned with the last collectCandidates() result
  const vector<bool>& latestCandidateContextPicks() const {
    return m_latestCandidateContextPicks;
  }

  size_t chooseCandidate(size_t index,
                         bool shouldUpdate = true,
                         bool shouldLearnFromSelection = true) {
    if (index >= m_latestCandidate.size()) return 0;

    Candidate& candi = m_latestCandidate[index];
    const Node& node = *(candi.second);
    if (node.isUnlistedCandidate(candi.first.first)) {
      shouldLearnFromSelection = false;
      // the pick this one takes back is not learned either
      m_pendingStartEnd = 0;
    }
    bool shouldCacheSelection = shouldLearnFromSelection;

    // we disallow BPMF symbols
    BPMF bpmf = BPMF::FromComposedString(candi.first.first);
    if (!bpmf.isEmpty()) shouldCacheSelection = false;

    // picking the lexicon's text over a bigram's revision is a correction too
    bool keepLexiconFirst = false;
    for (FastPath::const_iterator fpiter = m_latestFastPath.begin();
         fpiter + 1 < m_latestFastPath.end(); ++fpiter)
      if ((*fpiter).nodePointer == candi.second) {
        const bool shown = (*fpiter).text == candi.first.first;
        keepLexiconFirst = node.carriesUserCorrection() ? shown : !shown;
        break;
      }

    // a pick must not change the words to its left
    vector<pair<NodeSet::const_iterator, string> > left;
    for (size_t i = 1; i + 1 < m_latestFastPath.size(); i++) {
      const Node& leftNode = *(m_latestFastPath[i].nodePointer);
      if (leftNode.location().first + leftNode.location().second <=
              node.location().first &&
          !leftNode.isOverridden())
        left.push_back(pair<NodeSet::const_iterator, string>(
            m_latestFastPath[i].nodePointer, m_latestFastPath[i].text));
    }

    m_graph.overrideNodeCandidate(node /*.location() */, candi.first.first,
                                  shouldCacheSelection);
    if (m_punctuationWidth == kPunctuationWidthRemembered &&
        shouldLearnFromSelection)
      rememberPunctuationWidth(node, candi.first.first);

    for (size_t i = 0; i < left.size(); i++)
      m_graph.pinNodeText(*(left[i].first), left[i].second);

    if (shouldUpdate) update();

    // remember MSC is more strict on undefined iterator pointer, so we can't go
    // to this path's end, whose node pointer points to graph's m_set's end(),
    // which is a "bad ptr" for MSC
    for (FastPath::iterator fpiter = m_latestFastPath.begin();
         fpiter + 1 != m_latestFastPath.end(); ++fpiter) {
      if ((*(*fpiter).nodePointer).isPreceding(node.location())) {
        string previous = (*(*fpiter).nodePointer).queryString();

        // don't learn from punctuation and friends
        if (!shouldLearnFromSelection ||
            OVWildcard::Match(node.queryString(), "_punctuation_*") ||
            OVWildcard::Match(node.queryString(), "_passthru_*") ||
            OVWildcard::Match(node.queryString(), "_ctrl_*")) {
          continue;
        }

        // The context-keyed override has to be learned here rather than in
        // overrideNodeCandidate(): only the walked path knows which node
        // actually precedes this one. Unlike the bigram below this accepts a
        // BOS predecessor -- "at the start of a sentence" is a real context,
        // and skipping it would leave sentence-initial picks unlearnable,
        // since they could never accumulate the breadth the context-free
        // store now requires. Mirrors the context-free store otherwise: a
        // pick the lexicon would have made anyway needs no override, and
        // clears any stale one.
        if (shouldCacheSelection) {
          string context = previous;
          bool atEnd = false;
          const bool atStart = previous == m_LM->BOSQueryString();
          if (atStart) {
            const StringVector blocks = m_graph.queryBlocks();
            const size_t next = node.location().first + node.location().second;
            if (next < blocks.size()) {
              context = m_LM->sentenceStartContext(blocks[next]);
              atEnd = blocks[next] == m_LM->EOSQueryString();
            }
          }
          m_pendingStartEnd = 0;
          if (node.isTextLexiconFirstCandidate(candi.first.first) &&
              !keepLexiconFirst) {
            m_LM->removeCachedContextSelection(context, node.queryString());
            // and the pick made when this was still the end of the input
            if (atStart)
              m_LM->removeCachedContextSelection(
                  m_LM->sentenceStartContext(m_LM->EOSQueryString()),
                  node.queryString());
          } else {
            m_LM->cacheContextOverrideSelection(context, node.queryString(),
                                                candi.first.first);
            // queued only when learning: an unpause before the next key would
            // otherwise learn a pick made while paused
            if (atEnd && !m_LM->learningPaused()) {
              m_pendingStartEnd =
                  node.location().first + node.location().second;
              m_pendingStartQString = node.queryString();
              m_pendingStartText = candi.first.first;
            }
          }
        }

        if (previous != m_LM->BOSQueryString() &&
            !(*(*fpiter).nodePointer).isUnlistedCandidate((*fpiter).text)) {
          // cerr << "caching user bigram, preceeding text = " << (*fpiter).text
          // << ", our text = " << candi.first.first << ", so qstring: "
          //     << previous << " + " << node.queryString() << endl;
          m_LM->cacheUserBigram(
              m_LM->combineBigramQueryString(previous, node.queryString()),
              (*fpiter).text, candi.first.first);
        }
      }
    }

    return node.location().first + node.location().second;
  }

  const string currentlyMarkedUnigram(size_t from, size_t to) {
    const size_t start = characterOffset(from);
    return SVH::Join(
        SVH::SubVector(OVUTF8Helper::SplitStringByCodePoint(m_composedString),
                       start, characterOffset(to) - start));
  }

  const pair<bool, string> addUserUnigram(size_t from, size_t to) {
    string qstring =
        SVH::Join(SVH::SubVector(m_graph.queryBlocks(), from, to - from));
    string current = currentlyMarkedUnigram(from, to);
    // the rest of a word shown as fewer characters
    if (current.empty()) return pair<bool, string>(false, current);

    // cerr << "adding unigram, qstring: " << qstring << ", current: " <<
    // current << endl;
    bool result = m_LM->addUserUnigram(qstring, current);
    return pair<bool, string>(result, current);
  }

  void logStats(OVLoaderService* loaderService) {
    static double accuBuildTime = 0.0;
    static double accuBuildCount = 0;

    // loaderService->logger("SenshuComposer") << "LM SQL query count: " <<
    // m_LM->queryCount() << ", cached query: " << m_LM->cachedQueryCount() <<
    // ", hit rate: " << (double)m_LM->cachedQueryCount() /
    // (double)(m_LM->queryCount() + m_LM->cachedQueryCount()) * 100.0 << "%" <<
    // endl; loaderService->logger("SenshuComposer") << "Last build time: " <<
    // m_graph.lastBuildTime() << " secs, walk time: " << m_graph.lastWalkTime()
    // << " secs" << ", build/walk ratio = " << m_graph.lastBuildTime() /
    // m_graph.lastWalkTime() << endl;

    accuBuildTime += m_graph.lastBuildTime();
    accuBuildCount += 1.0;
    // loaderService->logger("SenshuComposer") << "Avg build time: " <<
    // accuBuildTime / accuBuildCount << " secs" << endl;

    m_LM->resetQueryCount();
  }

 protected:
  // Only width switches are kept: an arrow picked on _ must not become what _ types.
  void rememberPunctuationWidth(const Node& node, const string& text) {
    if (!OVWildcard::Match(node.queryString(), "_punctuation_*")) return;

    const vector<string> texts = node.candidates();
    if (texts.empty()) return;
    const char base = OVIMMandarinPunctuationWidthBase(texts[0]);
    if (!base || OVIMMandarinPunctuationWidthBase(text) != base) return;

    if (text == texts[0])
      m_LM->removeCachedSelection(node.queryString());
    else
      m_LM->cacheOverrideSelection(node.queryString(), text);
  }

  PunctuationWidth m_punctuationWidth = kPunctuationWidthLexicon;
  Graph m_graph;
  // a sentence-start pick made at the end of the input, waiting for the
  // reading that follows it; 0 when there is none
  size_t m_pendingStartEnd;
  string m_pendingStartQString;
  string m_pendingStartText;
  //      Path m_latestPath;
  FastPath m_latestFastPath;

  CandidateVector m_latestCandidate;
  vector<bool> m_latestCandidateContextPicks;
  string m_composedString;

  LanguageModel* m_LM;

  size_t m_cursorLeftBound;
  size_t m_cursorRightBound;
};

class OVIMSmartMandarinContext : public OVEventHandlingContext {
 public:
  OVIMSmartMandarinContext(OVIMSmartMandarin* module);

  virtual bool wantsShiftRelease() const {
    return m_completionShiftCyclePending && !m_completions.empty();
  }

  virtual bool activateReplacingAroundFilter(const string& identifier) {
    if (identifier != OVAFASSOCIATEDPHRASE_IDENTIFIER) return false;
    m_phraseCompletionEnabled = true;
    return true;
  }

  virtual void startSession(OVLoaderService* loaderService);
  virtual void stopSession(OVLoaderService* loaderService);
  virtual void clear(OVLoaderService* loaderService);
  virtual bool handleKey(OVKey* key, OVTextBuffer* readingText,
                         OVTextBuffer* composingText,
                         OVCandidateService* candidateService,
                         OVLoaderService* loaderService);

  virtual void candidateCanceled(OVCandidateService* candidateService,
                                 OVTextBuffer* readingText,
                                 OVTextBuffer* composingText,
                                 OVLoaderService* loaderService);
  virtual bool candidateSelected(OVCandidateService* candidateService,
                                 const string& text, size_t index,
                                 OVTextBuffer* readingText,
                                 OVTextBuffer* composingText,
                                 OVLoaderService* loaderService);
  virtual bool candidateNonPanelKeyReceived(
      OVCandidateService* candidateService, const OVKey* key,
      OVTextBuffer* readingText, OVTextBuffer* composingText,
      OVLoaderService* loaderService);

  bool hasPhraseCompletions() const { return !m_completions.empty(); }

  // aligned with the candidate list the composer last collected
  const vector<bool>& latestCandidateContextPicks() const {
    static const vector<bool> empty;
    if (!m_completions.empty() || !m_compositions.empty()) return empty;
    return m_senshu.latestCandidateContextPicks();
  }

 protected:
  const BopomofoKeyboardLayout* currentKeyboardLayout();
  bool retonePreviousSyllable(char keyCode, StringFilter* filter,
                              OVLoaderService* loaderService);
  bool addUserUnigram(size_t from, size_t to, OVTextBuffer* composingText,
                      OVLoaderService* loaderService);
  bool handleQuickUserUnigramKey(const OVKey* key, OVTextBuffer* composingText,
                                 OVLoaderService* loaderService);
  bool handleComposeByComponentsKey(const OVKey* key,
                                    OVTextBuffer* composingText,
                                    OVCandidateService* candidateService,
                                    OVLoaderService* loaderService);
  void showCandidatePanel(const vector<string>& candidates,
                          OVCandidateService* candidateService,
                          OVLoaderService* loaderService);
  void refreshComposingText(OVTextBuffer* composingText);
  void refreshPhraseCompletion(OVTextBuffer* composingText,
                               OVCandidateService* candidateService,
                               OVLoaderService* loaderService);
#if CHIAKEY_TYPING_LOGS
  bool updateTypingRepairSink(OVLoaderService* loaderService);
  void updateSentenceLogSink(OVLoaderService* loaderService);
#endif

  OVIMSmartMandarin* m_module;
#if CHIAKEY_TYPING_LOGS
  TypingRepairTracker m_typingRepairTracker;
  SentenceLogTracker m_sentenceLogTracker;
#endif

  BopomofoReadingBuffer m_BPMFReading;
  SenshuComposer m_senshu;
  size_t m_cursor;

  bool m_markMode;
  size_t m_markCursor;
  // the block the open candidate list is for
  size_t m_candidateTarget = 0;
  vector<PhraseCompletion> m_completions;
  // what the open candidate panel lists, when Ctrl+/ opened it
  vector<ComponentComposition> m_compositions;
  bool m_phraseCompletionEnabled = false;
  bool m_completionShiftCyclePending = false;
  string m_completionDismissedText;
  // a lone ` waiting for the key it turns into full-width punctuation
  bool m_backtickPending = false;
};

class OVIMSmartMandarin : public OVInputMethod {
 public:
  OVIMSmartMandarin();
  ~OVIMSmartMandarin();

  virtual OVEventHandlingContext* createContext();
  virtual const string identifier() const;
  virtual const string localizedName(const string& locale);
  virtual bool initialize(OVPathInfo* pathInfo, OVLoaderService* loaderService);
  virtual void finalize();
  virtual void loadConfig(OVKeyValueMap* moduleConfig,
                          OVLoaderService* loaderService);
  virtual void saveConfig(OVKeyValueMap* moduleConfig,
                          OVLoaderService* loaderService);

  // see LanguageModel::hasUnsavedLearning()
  bool hasUnsavedLearning() { return m_LM && m_LM->hasUnsavedLearning(); }
  // the save this module's destructor makes; true once nothing is left unsaved
  bool saveLearning() {
    if (!m_LM) return true;
    m_LM->saveUserBigramCacheAndCandidateOverrideCache(true, true);
    return !m_LM->hasUnsavedLearning();
  }

 protected:
  friend class OVIMSmartMandarinContext;

#if CHIAKEY_TYPING_LOGS
  void flushTypingRepairs(bool onlyIfDue);
  void flushSentenceLog(bool onlyIfDue);
#endif

 protected:
  // likeliest first; empty without the table
  vector<ComponentComposition> compositionsForKey(OVSQLiteConnection* db,
                                                  const string& key);

  LanguageModel* m_LM;
  string m_compositionsPath;

#if CHIAKEY_TYPING_LOGS
  TypingRepairStore* m_typingRepairStore = 0;
  TypingRepairCounts m_typingRepairCounts;
  size_t m_typingRepairSyllablesSinceFlush = 0;
  time_t m_typingRepairRetryAt = 0;
  time_t m_sentenceLogRetryAt = 0;
  SentenceLogStore* m_sentenceLogStore = 0;
  vector<SentenceRecord> m_sentenceRecords;
#endif
  // OVSQLiteConnection* m_BPMFDB;

  size_t m_cacheFlushKeyCounter;

  // configurable items
  string m_cfgKeyboardLayout;
  string m_cfgCandidateSelectionKeys;
  string m_cfgUseCharactersSupportedByEncoding;
  bool m_cfgShowCandidateListWithSpace;
  bool m_cfgClearComposingTextWithEsc;
  bool m_cfgCandidateCursorAtEndOfTargetBlock;
  bool m_cfgShiftKeyAlwaysCommitUppercaseCharacters;
  bool m_cfgBacktickPunctuationPrefix = false;
  bool m_cfgToneKeyReplacesPreviousTone = true;
  PunctuationWidth m_cfgPunctuationWidth = kPunctuationWidthLexicon;
  bool m_cfgLearningPaused = false;
#if CHIAKEY_TYPING_LOGS
  bool m_cfgTypingRepairLog = false;
  bool m_cfgTypingSentenceLog = false;
#endif

  size_t m_cfgComposingTextBufferSize;
};
};  // namespace OpenVanilla

#endif
