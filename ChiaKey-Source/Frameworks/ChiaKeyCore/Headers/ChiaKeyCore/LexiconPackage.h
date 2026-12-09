//
// LexiconPackage.h
//
// V2 lexicon packages: manifest, signature, verification, and the on-disk
// store shared by macOS and Windows. Rules: Docs/LexiconV2Contract.md.
// Nothing here downloads; a caller fills a staging directory and installs it.
//

#ifndef ChiaKeyCore_LexiconPackage_h
#define ChiaKeyCore_LexiconPackage_h

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ChiaKey {
namespace LexiconV2 {

extern const char* const kManifestName;        // manifest.json
extern const char* const kSignatureName;       // manifest.json.sig
extern const char* const kInUseLockName;       // in-use.lock
extern const char* const kRoleLexiconDatabase; // lexicon-db
extern const char* const kRoleBigramStore;     // bigram-store

// --- manifest ----------------------------------------------------------------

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
  std::string version;
  std::string publishedAt;
  // seconds since 1970-01-01T00:00:00Z
  std::int64_t publishedAtEpoch = 0;
  std::string keyID;
  std::vector<ManifestFile> files;
  std::vector<ManifestProbe> probes;

  bool isDev() const;
  // null when the role is absent
  const ManifestFile* fileForRole(const std::string& role) const;
};

enum class ManifestOrigin {
  Remote,     // "dev" is rejected
  LocalDev,   // only "dev" is accepted
  Installed   // either; for reading a package already on disk
};

std::vector<int> SupportedFormats();

bool ParseManifest(const std::string& bytes, ManifestOrigin origin,
                   const std::vector<int>& supportedFormats, Manifest* manifest,
                   std::string* error = nullptr);

// YYYY.MM.N compared number by number. False when either is not a release
// version, "dev" included.
bool CompareVersions(const std::string& left, const std::string& right,
                     int* order);

// <version>-<first 12 hex of the manifest's SHA-256>
std::string PackageDirectoryName(const Manifest& manifest,
                                 const std::string& manifestBytes);

// --- hashing and signature ---------------------------------------------------

class SHA256 {
 public:
  SHA256();
  void update(const void* data, std::size_t length);
  // 32 bytes; the object is spent afterwards
  std::string finish();

  static std::string Hex(const std::string& bytes);
  static std::string HexOfDigest(const std::string& digest);

 private:
  void compress(const unsigned char* block);
  std::uint32_t state_[8];
  std::uint64_t length_;
  unsigned char buffer_[64];
  std::size_t buffered_;
};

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

// The curve arithmetic, which is the platform's. Everything around it (DER,
// base64, key selection) is shared so both platforms accept the same inputs.
class SignatureVerifier {
 public:
  virtual ~SignatureVerifier() {}
  // point: 65 bytes; digest, r, s: 32 bytes each, big-endian
  virtual bool verify(const std::string& point, const std::string& digest,
                      const std::string& r, const std::string& s) = 0;
};

SignatureVerifier& PlatformSignatureVerifier();

bool DecodeBase64(const std::string& text, std::string* bytes);
bool DecodeHex(const std::string& hex, std::string* bytes);
// Strict DER: one minimal encoding per signature.
bool ParseSignatureDER(const std::string& der, std::string* r, std::string* s);
std::string EncodeSignatureDER(const std::string& r, const std::string& s);

// Tries every key that is not revoked and reports the one that verified, so
// the manifest is not parsed before its signature holds.
bool VerifyManifestSignature(const std::string& manifestBytes,
                             const std::string& signatureText,
                             const TrustStore& trust, std::string* keyID,
                             std::string* error = nullptr,
                             SignatureVerifier* verifier = nullptr);

// --- package verification ----------------------------------------------------

// Loads a staged package with the real engine and runs manifest.probes.
class ProbeRunner {
 public:
  virtual ~ProbeRunner() {}
  virtual bool run(const std::string& packageDirectory,
                   const Manifest& manifest, std::string* error) = 0;
};

// Sizes and hashes of every listed file, and nothing else in the directory.
bool VerifyPackageFiles(const std::string& directory, const Manifest& manifest,
                        std::string* error = nullptr);

// bigrams.ckb in full, the SQLite sanity checks, and the pairing between them.
bool VerifyPackageStructure(const std::string& directory,
                            const Manifest& manifest,
                            std::string* error = nullptr);

// --- reading the active package ----------------------------------------------

// What an engine loads. Holds the package's shared in-use lock for as long as
// it lives, which is what keeps a cleanup from deleting the files.
class ActivePackage {
 public:
  // Highest supported format with a usable package; null when there is none.
  // Read-only: safe for hosts that may not write under root.
  static std::unique_ptr<ActivePackage> Open(
      const std::string& root, const std::vector<int>& supportedFormats,
      std::string* error = nullptr);

  ~ActivePackage();

  ActivePackage(const ActivePackage&) = delete;
  ActivePackage& operator=(const ActivePackage&) = delete;

  int format() const;
  const std::string& name() const;
  const std::string& directory() const;
  const Manifest& manifest() const;
  // empty when the role is absent
  std::string pathForRole(const std::string& role) const;

 private:
  class Impl;
  explicit ActivePackage(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

// --- installing --------------------------------------------------------------

struct InstallerOptions {
  // .../LexiconV2
  std::string root;
  std::vector<int> supportedFormats = SupportedFormats();
  // null: BuiltInTrustStore()
  const TrustStore* trust = nullptr;
  // null: PlatformSignatureVerifier()
  SignatureVerifier* verifier = nullptr;
  // required to install
  ProbeRunner* probes = nullptr;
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
  NotNewer,   // valid, and what is installed is as new
  TooRecent,  // valid, but younger than the policy allows
  Rejected    // signature, format, content or rollback
};

enum class InstallStatus { Installed, AlreadyInstalled, Rejected, Failed };

struct CleanupReport {
  std::vector<std::string> removed;
  // still locked by an engine; left for the next round
  std::vector<std::string> inUse;
};

// Holds install.lock from Acquire() to destruction. Only installer processes
// create one: the input method and Preferences on macOS, the background
// updater on Windows. Hosts that load the engine use ActivePackage instead.
class Installer {
 public:
  // Null when another installer holds the lock; give this round up.
  static std::unique_ptr<Installer> Acquire(const InstallerOptions& options,
                                            std::string* error = nullptr);

  ~Installer();

  Installer(const Installer&) = delete;
  Installer& operator=(const Installer&) = delete;

  // No usable package: the caller skips its daily throttle and passes a
  // policy with minimumAgeSeconds = 0.
  bool hasUsablePackage() const;
  // empty when nothing is installed
  std::string installedVersion() const;

  // For a manifest just fetched, before any data file is downloaded.
  ManifestDecision checkManifest(const std::string& manifestBytes,
                                 const std::string& signatureText,
                                 const UpdatePolicy& policy,
                                 Manifest* manifest = nullptr,
                                 std::string* error = nullptr);

  // A fresh directory under f<format>/staging for one install. The caller
  // writes manifest.json, manifest.json.sig and the data files into it.
  std::string createStagingDirectory(int format, std::string* error = nullptr);

  // Verifies everything again from the files in stagingDirectory, activates
  // the package, then cleans up. The directory is gone afterwards either way.
  InstallStatus install(const std::string& stagingDirectory,
                        ManifestOrigin origin, std::string* error = nullptr);

  // Removes every package that is not current and not in use, stale staging
  // leftovers, and format directories no engine has used for 30 days.
  void cleanup(CleanupReport* report = nullptr);

 private:
  class Impl;
  explicit Installer(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

}  // namespace LexiconV2
}  // namespace ChiaKey

#endif
