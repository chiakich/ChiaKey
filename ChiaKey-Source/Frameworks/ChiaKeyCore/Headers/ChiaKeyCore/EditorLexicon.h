//
// EditorLexicon.h
//
// The lexicon a phrase editor reads, picked by the engine's own rule
// (Docs/LexiconV2Contract.md): a usable V2 package, else the first V1
// database that opens. Header-only so every editor shares one copy.
//

#ifndef ChiaKeyCore_EditorLexicon_h
#define ChiaKeyCore_EditorLexicon_h

#include <sqlite3.h>

#include <memory>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <OpenVanilla/OVSQLiteDatabaseService.h>
#else
#include "OVSQLiteDatabaseService.h"
#endif

#include "LexiconPackage.h"
#include "MJSRLexiconPairing.h"

namespace ChiaKey {

class EditorLexicon {
 public:
  // Null when nothing opens. packageRoot is the LexiconV2 directory and may be
  // empty; v1Candidates are tried in order.
  static std::unique_ptr<EditorLexicon> Open(
      const std::string& packageRoot,
      const std::vector<std::string>& v1Candidates) {
    std::unique_ptr<EditorLexicon> lexicon(new EditorLexicon);
    if (!packageRoot.empty() && lexicon->openPackage(packageRoot))
      return lexicon;
    for (size_t i = 0; i < v1Candidates.size(); ++i)
      if (lexicon->openV1(v1Candidates[i])) return lexicon;
    return nullptr;
  }

  // read-only
  sqlite3* connection() const { return connection_->connection(); }
  const std::string& path() const { return path_; }
  bool isPackage() const { return package_ != nullptr; }

 private:
  EditorLexicon() {}

  bool openPackage(const std::string& root) {
    using namespace LexiconV2;
    std::unique_ptr<ActivePackage> candidate =
        ActivePackage::Open(root, SupportedFormats());
    if (!candidate) return false;
    const std::string path = candidate->pathForRole(kRoleLexiconDatabase);
    std::unique_ptr<OpenVanilla::OVSQLiteConnection> connection(
        OpenVanilla::OVSQLiteConnection::OpenReadOnly(path));
    // the engine refuses a package on the same three counts
    if (!connection ||
        !OpenVanilla::ValidateChiaKeyPackageDatabase(connection.get()) ||
        !Manjusri::CheckPairedBigramStore(connection->connection(), path))
      return false;
    package_ = std::move(candidate);
    connection_ = std::move(connection);
    path_ = path;
    return true;
  }

  bool openV1(const std::string& path) {
    std::unique_ptr<OpenVanilla::OVSQLiteConnection> connection(
        OpenVanilla::OVSQLiteConnection::OpenReadOnly(path));
    // Only unigrams is asked for: an editor reads nothing else. A V2
    // lexicon.db left at a V1 path is skipped because the engine rejects it.
    if (!connection || !connection->hasTable("unigrams") ||
        connection->hasTable("parameters"))
      return false;
    connection_ = std::move(connection);
    path_ = path;
    return true;
  }

  // Declared first so it goes last: the in-use lock outlives the connection.
  std::unique_ptr<LexiconV2::ActivePackage> package_;
  std::unique_ptr<OpenVanilla::OVSQLiteConnection> connection_;
  std::string path_;
};

}  // namespace ChiaKey

#endif
