/*
Copyright (c) 2012, Yahoo! Inc.  All rights reserved.
Copyrights licensed under the New BSD License. See the accompanying LICENSE
file for terms.
*/

#include "BPMFUserPhraseHelper.h"

#include <cstdio>
#include <cstdlib>

#ifdef WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#endif

#include "Mandarin.h"
#include "StringVectorHelper.h"
#include "UserPhraseArchive.h"

//#ifdef OVIMSMARTMANDARIN_USE_SQLITE_CRYPTO
// using namespace std;
// pair<char*, size_t> ObtenirUserDonneCle();
// int sqlite3_rekey(sqlite3 *db, const void *pKey, int nKey);
//#endif

namespace Senshu {

using namespace Formosa::Mandarin;

namespace {

string QstringFromReading(const string& reading) {
  return BPMFUserPhraseHelper::QString(reading).first;
}

string ReadingFromQstring(const string& qstring) {
  return BPMFUserPhraseHelper::BPMFString(qstring);
}

const UserPhraseArchive::ReadingCodec kReadingCodec = {QstringFromReading,
                                                       ReadingFromQstring};

// Through a temporary file, so a failed export leaves an earlier backup alone.
bool WriteExport(const string& filename, const string& contents) {
  string target = filename;
  bool replace = true;
#ifndef WIN32
  struct stat info;
  if (stat(filename.c_str(), &info) == 0) {
    // A pipe or /dev/stdout cannot be swapped out.
    replace = S_ISREG(info.st_mode);
    // Replace what a symlink points at, not the link.
    char* resolved = replace ? realpath(filename.c_str(), NULL) : NULL;
    if (resolved) target = resolved;
    free(resolved);
  }
#endif

  const string written = replace ? target + ".tmp" : target;
  FILE* f = OVFileHelper::OpenStream(written, "wb");
  if (!f) return false;
  bool ok = fwrite(contents.data(), 1, contents.size(), f) == contents.size();
  if (fclose(f) != 0) ok = false;
  if (!replace) return ok;

#ifdef WIN32
  if (ok)
    ok = MoveFileExW(OVUTF16::FromUTF8(written).c_str(),
                     OVUTF16::FromUTF8(target).c_str(),
                     MOVEFILE_REPLACE_EXISTING) != 0;
#else
  if (ok) ok = rename(written.c_str(), target.c_str()) == 0;
#endif
  if (!ok) OVPathHelper::RemoveEverythingAtPath(written);
  return ok;
}

}  // namespace

const pair<string, size_t> BPMFUserPhraseHelper::QString(
    const string& bpmfString) {
  size_t size = 0;
  string result;

  vector<string> bpmfs = OVStringHelper::Split(bpmfString, ',');
  for (vector<string>::const_iterator biter = bpmfs.begin();
       biter != bpmfs.end(); ++biter) {
    BPMF b = BPMF::FromComposedString(*biter);
    if (b.isEmpty()) continue;

    result += b.absoluteOrderString();
    ++size;
  }

  return pair<string, size_t>(result, size);
}

const string BPMFUserPhraseHelper::BPMFString(const string& absString) {
  vector<string> result;
  size_t len = absString.size();
  if (len % 2) return string();

  for (size_t i = 0; i < len; i += 2) {
    string as = absString.substr(i, 2);
    BPMF bpmf = BPMF::FromAbsoluteOrderString(as);
    result.push_back(bpmf.composedString());
  }

  return SVH::Join(result, ",");
}

bool BPMFUserPhraseHelper::Import(OVSQLiteConnection* db,
                                  const string& filename) {
  if (!db) return false;
  // The archive works on the raw handle, which cannot end a read batch.
  db->endReadBatch();

  UserPhraseArchive::ImportOptions options;
  options.codec = kReadingCodec;
  options.temporaryPath = OVDirectoryHelper::GenerateTempFilename();
  // What every V2 lexicon stores, and no other kind is loaded any more.
  options.userPhrasePrior = [] { return kFallbackUserPhrasePrior; };

  const UserPhraseArchive::ImportResult result =
      UserPhraseArchive::ImportFile(db->connection(), filename, options);
  if (!result.error.empty())
    cerr << "Importing " << filename << ": " << result.error << endl;
  // The phrases are committed either way; this reports the learning data.
  return result.imported && result.learningRestored;
}

bool BPMFUserPhraseHelper::Export(OVSQLiteConnection* db,
                                  const string& filename) {
  if (!db) return false;
  db->endReadBatch();

  string contents;
  return UserPhraseArchive::Export(db->connection(), kReadingCodec,
                                   OVDirectoryHelper::GenerateTempFilename(),
                                   &contents) &&
         WriteExport(filename, contents);
}

OVSQLiteConnection* BPMFUserPhraseHelper::OpenUserPhraseDB(
    OVPathInfo* pathInfo, OVLoaderService* loaderService) {
  OVDirectoryHelper::CheckDirectory(pathInfo->writablePath);

  string filename =
      OVPathHelper::PathCat(pathInfo->writablePath, "SmartMandarinUserData.db");
  loaderService->logger("BPMFUserPhraseHelper")
      << "attempting to open " << filename << endl;
  OVSQLiteConnection* userDB = OVSQLiteConnection::Open(filename);
  if (userDB) {
    // WAL is persistent but must be enabled by the IME as well as by the
    // Phrase Editor: the editor may not have opened a newly created DB yet.
    userDB->execute("PRAGMA journal_mode=WAL");
  }

  //	#ifdef OVIMSMARTMANDARIN_USE_SQLITE_CRYPTO
  //    pair<char*, size_t> cle = ObtenirUserDonneCle();
  //    if (cle.first) {
  //        sqlite3_key(userDB->connection(), cle.first, (int)cle.second);
  //        free(cle.first);
  //    }
  //	#endif

  return userDB;
}

};  // namespace Senshu
