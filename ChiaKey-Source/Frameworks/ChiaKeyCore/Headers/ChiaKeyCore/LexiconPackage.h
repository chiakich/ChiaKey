//
// LexiconPackage.h
//
// V2 lexicon packages on disk, shared by macOS and Windows. An engine reads
// the active one through ActivePackage; an installer process verifies,
// installs and cleans up through Installer. Rules: Docs/LexiconV2Contract.md.
// Nothing here downloads: a caller fills a staging directory and installs it.
//

#ifndef ChiaKeyCore_LexiconPackage_h
#define ChiaKeyCore_LexiconPackage_h

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ChiaKey {
namespace LexiconV2 {

extern const char* const kRoleLexiconDatabase;  // lexicon-db
extern const char* const kRoleBigramStore;      // bigram-store
// format 3 only
extern const char* const kRoleCharPairStore;    // char-pair-store
extern const char* const kRoleTrigramStore;     // trigram-store

struct ManifestFile {
  std::string role;
  std::string name;
  std::uint64_t size = 0;
  std::string sha256;
};

struct ManifestProbe {
  std::string layout;
  std::string keys;
  std::string expect;
};

struct Manifest {
  int format = 0;
  // YYYY.MM.N, or "dev" for a local build
  std::string version;
  // seconds since 1970-01-01T00:00:00Z
  std::int64_t publishedAtEpoch = 0;
  std::string keyID;
  std::vector<ManifestFile> files;
  std::vector<ManifestProbe> probes;

  bool isDev() const;
  // null when the role is absent
  const ManifestFile* fileForRole(const std::string& role) const;
};

// The package formats this build reads.
std::vector<int> SupportedFormats();

// The top-level "format" of a manifest, or 0 when there is none to read. Not
// a validation: install parses the manifest in full.
int ManifestFormat(const std::string& bytes);

// --- reading -----------------------------------------------------------------

// What an engine loads. Holds the package's shared in-use lock for as long as
// it lives, which is what keeps a cleanup from deleting the files.
class ActivePackage {
 public:
  // Open's error when nothing was ever installed, which is no failure
  static const char* const kNoneInstalled;

  // Highest supported format with a usable package; null when there is none.
  // Writes nothing, so it is safe in hosts with no write access to root.
  static std::unique_ptr<ActivePackage> Open(
      const std::string& root, const std::vector<int>& supportedFormats,
      std::string* error = nullptr);

  ~ActivePackage();

  ActivePackage(const ActivePackage&) = delete;
  ActivePackage& operator=(const ActivePackage&) = delete;

  // the directory under packages/: <version>-<manifest hash prefix>
  const std::string& name() const;
  const Manifest& manifest() const;
  // empty when the role is absent
  std::string pathForRole(const std::string& role) const;

 private:
  class Impl;
  explicit ActivePackage(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

// What every supported format's current.json names, as one opaque string. An
// engine compares it with an earlier one to notice that it should reload;
// takes no lock and checks nothing.
std::string CurrentPackageState(const std::string& root,
                                const std::vector<int>& supportedFormats);

// --- installing --------------------------------------------------------------

struct PublicKey {
  std::string keyID;
  // uncompressed P-256 point, 04 || X || Y, as 130 hex characters
  std::string pointHex;
};

struct TrustStore {
  std::vector<PublicKey> keys;
  std::vector<std::string> revokedKeyIDs;

  bool isRevoked(const std::string& keyID) const;
};

// The keys this build ships with.
const TrustStore& BuiltInTrustStore();

// ECDSA P-256 over a SHA-256 digest. point is 65 bytes; digest, r and s are
// 32 bytes each, big-endian.
typedef bool (*SignatureCheck)(const std::string& point,
                               const std::string& digest, const std::string& r,
                               const std::string& s);

// Loads a staged package with the real engine and runs manifest.probes.
class ProbeRunner {
 public:
  virtual ~ProbeRunner() {}
  virtual bool run(const std::string& packageDirectory,
                   const Manifest& manifest, std::string* error) = 0;
};

struct InstallerOptions {
  // .../LexiconV2
  std::string root;
  std::vector<int> supportedFormats = SupportedFormats();
  // required to install
  ProbeRunner* probes = nullptr;
  // null: BuiltInTrustStore()
  const TrustStore* trust = nullptr;
  // null: the platform's ECDSA. Tests substitute their own.
  SignatureCheck verifySignature = nullptr;
  // seconds since the epoch; 0 reads the clock
  std::int64_t now = 0;
};

struct UpdatePolicy {
  // the manifest must have been published at least this long ago
  std::int64_t minimumAgeSeconds = 3 * 24 * 60 * 60;
  // a local dev package is left alone unless this is set
  bool replaceDevPackage = false;
};

enum class ManifestDecision {
  Install,
  NotNewer,   // valid, but no newer than what this machine has had
  TooRecent,  // valid, but younger than the policy allows
  Rejected    // signature, format or content
};

enum class InstallStatus { Installed, AlreadyInstalled, Rejected, Failed };

struct CleanupReport {
  std::vector<std::string> removed;
  // still locked by an engine; left for the next round
  std::vector<std::string> inUse;
};

// Holds install.lock from Acquire() to destruction. Only installer processes
// create one: the input method and Preferences on macOS, the background
// updater on Windows.
class Installer {
 public:
  // Null when another installer holds the lock; give this round up.
  static std::unique_ptr<Installer> Acquire(const InstallerOptions& options,
                                            std::string* error = nullptr);

  ~Installer();

  Installer(const Installer&) = delete;
  Installer& operator=(const Installer&) = delete;

  // Empty when there is no usable package. The caller then skips its daily
  // throttle and checks with minimumAgeSeconds = 0.
  std::string installedVersion() const;

  // For a manifest just fetched, before any data file is downloaded.
  ManifestDecision checkManifest(const std::string& manifestBytes,
                                 const std::string& signatureText,
                                 const UpdatePolicy& policy,
                                 Manifest* manifest = nullptr,
                                 std::string* error = nullptr);

  // A fresh directory for one install. The caller writes manifest.json,
  // manifest.json.sig and the data files into it, then passes it back.
  std::string createStagingDirectory(int format, std::string* error = nullptr);

  // Verifies everything from the files in the staging directory, the
  // signature included, activates the package, then cleans up. The directory
  // is gone afterwards either way.
  InstallStatus install(const std::string& stagingDirectory,
                        std::string* error = nullptr);

  // The signed package shipped inside the app: install() without the rollback
  // floor, for when nothing installed is usable. Leaves high-water.json alone
  // when the package is older than it.
  InstallStatus installBundled(const std::string& stagingDirectory,
                               std::string* error = nullptr);

  // A local build: its manifest must be version "dev". No signature and no
  // rollback check; every other check is the same.
  InstallStatus installDev(const std::string& stagingDirectory,
                           std::string* error = nullptr);

  // Removes every package that is not current and not in use, stale staging
  // leftovers, and format directories unused for 30 days.
  void cleanup(CleanupReport* report = nullptr);

 private:
  class Impl;
  explicit Installer(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

}  // namespace LexiconV2
}  // namespace ChiaKey

#endif
