// A small dev package installed through the real Installer, for tests of
// whatever reads the active package. Probes are stubbed: no engine is needed.
#ifndef ChiaKeyCore_LexiconPackageFixture_h
#define ChiaKeyCore_LexiconPackageFixture_h

#include <sqlite3.h>

#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>

#include "BigramStoreWriter.h"
#include "LexiconPackageInternal.h"
#include "MJSRBigramStoreFromLexicon.h"

namespace LexiconPackageFixture {

inline std::string ReadAll(const std::string& path) {
  std::ifstream in(path.c_str(), std::ios::binary);
  std::ostringstream bytes;
  bytes << in.rdbuf();
  return bytes.str();
}

// Installed package files are read-only; tests that damage one undo that.
inline void MakeWritable(const std::string& path) {
  std::error_code ec;
  std::filesystem::permissions(std::filesystem::u8path(path),
                               std::filesystem::perms::owner_write,
                               std::filesystem::perm_options::add, ec);
}

// remove_all for trees holding installed packages, which Windows refuses
inline void RemoveAll(const std::filesystem::path& root) {
  std::error_code ec;
  for (std::filesystem::recursive_directory_iterator it(root, ec), end;
       !ec && it != end; it.increment(ec)) {
    std::error_code ignored;
    if (it->is_regular_file(ignored))
      std::filesystem::permissions(it->path(), std::filesystem::perms::owner_write,
                                   std::filesystem::perm_options::add, ignored);
  }
  std::filesystem::remove_all(root, ec);
}

inline bool WriteAll(const std::string& path, const std::string& bytes) {
  std::ofstream out(path.c_str(), std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), (std::streamsize)bytes.size());
  out.close();
  return out.good();
}

class PassingProbes : public ChiaKey::LexiconV2::ProbeRunner {
 public:
  bool run(const std::string&, const ChiaKey::LexiconV2::Manifest&,
           std::string*) override {
    return true;
  }
};

// A dev package made from a V1 lexicon, for tests whose expectations were
// written against V1 content: what Scripts/make-dev-lexicon-v2.sh makes, without
// a shell or the sqlite3 tool. Returns directory, or "" on failure.
inline std::string MakeFromV1(const std::string& sourceLexicon,
                              const std::string& directory) {
  std::error_code ignored;
  std::filesystem::remove_all(directory, ignored);
  std::filesystem::create_directories(directory);
  const std::string lexicon = directory + "/lexicon.db";
  const std::string store = directory + "/bigrams.ckb";
  if (!WriteAll(lexicon, ReadAll(sourceLexicon))) return std::string();

  std::string pairing(Manjusri::BigramStore::c_pairingIDSize, '\0');
  std::random_device random;
  for (char& c : pairing) c = (char)(random() & 0xff);
  const std::string pairingHex = ChiaKey::LexiconV2::ToHex(pairing);

  sqlite3* db = nullptr;
  if (sqlite3_open(lexicon.c_str(), &db) != SQLITE_OK) {
    sqlite3_close(db);
    return std::string();
  }
  Manjusri::BigramStoreWriter writer(-12, 0);
  std::string error;
  bool made = Manjusri::AddBigramsFromLexicon(db, writer, nullptr) &&
              writer.write(store, pairing, &error);
  const std::string sql =
      "DROP TABLE IF EXISTS bigrams;"
      "CREATE TABLE parameters (key TEXT PRIMARY KEY, value TEXT NOT NULL);"
      "DELETE FROM chiaki_db_metadata WHERE key IN"
      " ('schema_version', 'pairing_id', 'bigram_count');"
      "INSERT INTO chiaki_db_metadata VALUES('schema_version', '2');"
      "INSERT INTO chiaki_db_metadata VALUES('pairing_id', '" +
      pairingHex + "');VACUUM;";
  made = made && sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) ==
                     SQLITE_OK;
  sqlite3_close(db);
  if (!made) return std::string();

  std::ostringstream manifest;
  manifest << "{\n  \"format\": 2,\n  \"version\": \"dev\",\n"
           << "  \"published_at\": \"2026-01-01T00:00:00Z\",\n"
           << "  \"key_id\": \"dev\",\n  \"files\": [\n";
  const char* const roles[][2] = {{"lexicon-db", "lexicon.db"},
                                  {"bigram-store", "bigrams.ckb"}};
  for (int i = 0; i < 2; ++i) {
    const std::string path = directory + "/" + roles[i][1];
    manifest << "    {\"role\": \"" << roles[i][0] << "\", \"name\": \""
             << roles[i][1]
             << "\", \"size\": " << std::filesystem::file_size(path)
             << ", \"sha256\": \""
             << ChiaKey::LexiconV2::SHA256Hex(ReadAll(path)) << "\"}"
             << (i ? "\n" : ",\n");
  }
  manifest << "  ],\n  \"probes\": [\n    {\"layout\": \"Standard\", "
              "\"keys\": \"su3cl3\", \"expect\": \"你好\"}\n  ]\n}\n";
  if (!WriteAll(directory + "/manifest.json", manifest.str()))
    return std::string();
  return directory;
}

// unigramSQL fills lexicon.db's unigrams (qstring, current, probability,
// backoff). Returns the installed lexicon.db, or "" with *error set.
inline std::string Install(const std::string& root,
                           const std::string& unigramSQL, std::string* error) {
  using namespace ChiaKey::LexiconV2;
  static const std::string pairing = "0123456789abcdef";
  static const char digits[] = "0123456789abcdef";
  std::string pairingHex;
  for (size_t i = 0; i < pairing.size(); ++i) {
    pairingHex += digits[((unsigned char)pairing[i]) >> 4];
    pairingHex += digits[((unsigned char)pairing[i]) & 15];
  }

  PassingProbes probes;
  InstallerOptions options;
  options.root = root;
  options.probes = &probes;
  std::unique_ptr<Installer> installer = Installer::Acquire(options, error);
  if (!installer) return std::string();
  const std::string staging = installer->createStagingDirectory(2, error);
  if (staging.empty()) return std::string();

  sqlite3* db = 0;
  const std::string sql =
      "CREATE TABLE cooked_information (key, value);"
      "CREATE TABLE prepopulated_service_data (key, value);"
      "CREATE TABLE unigrams (qstring, current, probability, backoff);"
      "CREATE TABLE chiaki_db_metadata (key, value);"
      "CREATE TABLE parameters (key, value);"
      "INSERT INTO chiaki_db_metadata VALUES ('schema_version', '2');"
      "INSERT INTO chiaki_db_metadata VALUES ('pairing_id', '" + pairingHex +
      "');" + unigramSQL;
  const bool wrote =
      sqlite3_open((staging + "/lexicon.db").c_str(), &db) == SQLITE_OK &&
      sqlite3_exec(db, sql.c_str(), 0, 0, 0) == SQLITE_OK;
  sqlite3_close(db);
  if (!wrote) {
    *error = "cannot write the fixture lexicon.db";
    return std::string();
  }

  Manjusri::BigramStoreWriter writer;
  writer.addEntry("!", "");
  writer.addEntry("a", "x");
  if (!writer.addRow("!", "", "a", "x", -1.5) ||
      !writer.write(staging + "/bigrams.ckb", pairing, error))
    return std::string();

  const std::string database = ReadAll(staging + "/lexicon.db");
  const std::string store = ReadAll(staging + "/bigrams.ckb");
  std::ostringstream manifest;
  manifest
      << "{\n  \"format\": 2,\n  \"version\": \"dev\",\n"
      << "  \"published_at\": \"2027-01-12T03:00:00Z\",\n"
      << "  \"key_id\": \"dev\",\n  \"files\": [\n"
      << "    {\"role\": \"lexicon-db\", \"name\": \"lexicon.db\", \"size\": "
      << database.size() << ", \"sha256\": \"" << SHA256Hex(database)
      << "\"},\n"
      << "    {\"role\": \"bigram-store\", \"name\": \"bigrams.ckb\", "
      << "\"size\": " << store.size() << ", \"sha256\": \"" << SHA256Hex(store)
      << "\"}\n  ],\n  \"probes\": [\n"
      << "    {\"layout\": \"Standard\", \"keys\": \"a\", \"expect\": \"x\"}\n"
      << "  ]\n}\n";
  if (!WriteAll(staging + "/manifest.json", manifest.str())) {
    *error = "cannot write the fixture manifest";
    return std::string();
  }

  if (installer->installDev(staging, error) != InstallStatus::Installed)
    return std::string();
  installer.reset();
  std::unique_ptr<ActivePackage> installed =
      ActivePackage::Open(root, SupportedFormats(), error);
  return installed ? installed->pathForRole(kRoleLexiconDatabase)
                   : std::string();
}

}  // namespace LexiconPackageFixture

#endif
