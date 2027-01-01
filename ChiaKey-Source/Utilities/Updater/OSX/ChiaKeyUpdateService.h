//
//  ChiaKeyUpdateService.h
//
//  Headless half of the application updater: release lookup, version policy,
//  download and package validation. Deliberately free of IBOutlets and of any
//  UI so the standalone Updater app and the Preferences pane can share it.
//
//  The IME never links this: it only decides "it is time to check" and spawns
//  the Updater app. Nothing here may run inside the input path.
//

#import <Foundation/Foundation.h>

// Off in this fork: application updates would install upstream's release over
// it. Lexicon updates are signed data and are not affected.
#ifndef CHIAKEY_APPLICATION_UPDATES
#define CHIAKEY_APPLICATION_UPDATES 0
#endif

extern NSString *const ChiaKeyUpdateErrorDomain;

// Preferences shared between the Preferences app, the Updater app and this
// service. Anything both sides must see goes through this suite, not through
// either app's own standardUserDefaults.
extern NSString *const ChiaKeyUpdateSharedDefaultsSuiteName;
extern NSString *const ChiaKeyIncludeBetaReleasesDefaultsKey;

@interface ChiaKeyUpdateRelease : NSObject {
  NSString *_tag;
  NSString *_releaseURL;
  NSString *_packageURL;
  NSString *_packageName;
  NSString *_packageSHA256;
  NSString *_notesURL;
  NSDate *_publishedAt;
  BOOL _prerelease;
}

@property(nonatomic, copy) NSString *tag;
@property(nonatomic, copy) NSString *releaseURL;
@property(nonatomic, copy) NSString *packageURL;
@property(nonatomic, copy) NSString *packageName;
@property(nonatomic, copy) NSString *packageSHA256;
@property(nonatomic, copy) NSString *notesURL;
@property(nonatomic, retain) NSDate *publishedAt;
@property(nonatomic, assign) BOOL prerelease;

@end

@interface ChiaKeyUpdateService : NSObject {
  NSURLSession *_downloadSession;
  void (^_progressHandler)(double);
  void (^_downloadCompletionHandler)(NSString *, NSError *);
  NSString *_downloadDestinationPath;
  NSString *_downloadTag;
  NSString *_expectedSHA256;
  NSString *_downloadURL;
  // both keyed by URL: each source resumes from its own partial file
  NSMutableDictionary *_resumeData;
  NSMutableDictionary *_downloadedBytes;
  int64_t _taskBytes;
  NSUInteger _downloadAttempts;
  NSUInteger _stalledAttempts;
  NSUInteger _wrongDownloads;
  int _installLockDescriptor;
}

// Filesystem path of the installed input method bundle, or nil. Used to decide
// the install domain (a path under the home directory is a per-user install).
+ (NSString *)installedApplicationBundlePath;

// Version of the installed input method, not of whatever bundle is running
// this code (the Updater lives inside the IME bundle's SharedSupport).
+ (NSString *)installedApplicationVersion;
+ (NSString *)releaseVersionOfBundle:(NSBundle *)bundle;

+ (NSComparisonResult)compareVersion:(NSString *)lhs
                           toVersion:(NSString *)rhs;

- (void)fetchLatestReleaseIncludingBeta:(BOOL)includeBeta
                             completion:(void (^)(ChiaKeyUpdateRelease *release,
                                                  NSError *error))completion;

// The soak period: a release younger than this is ignored entirely, leaving
// room to pull a compromised build before clients act on it. Re-evaluated on
// every check against freshly fetched metadata, never against a cached tag.
- (BOOL)release:(ChiaKeyUpdateRelease *)release
    hasSettledForDays:(NSInteger)days;

// Yields nil on any failure; completion runs on an arbitrary queue.
- (void)fetchReleaseNotesForRelease:(ChiaKeyUpdateRelease *)release
                         completion:(void (^)(NSString *notes))completion;

// Drops the raw-commit <details> block meant for GitHub readers.
+ (NSString *)displayTextForReleaseNotes:(NSString *)markdown;

- (BOOL)isVersionSkipped:(NSString *)tag;
- (void)skipVersion:(NSString *)tag;

// Fast User Switching leaves one IME (and one Updater) per logged-in user, but
// the package installs machine-wide behind a single admin prompt. Only the
// session holding this lock may prompt; it is released when the process exits.
- (BOOL)acquireInstallLock;

- (void)downloadPackageForRelease:(ChiaKeyUpdateRelease *)release
                         progress:(void (^)(double fraction))progress
                       completion:(void (^)(NSString *path,
                                            NSError *error))completion;

// Install a downloaded package to the domain the current install lives in: a
// per-user install (bundle under the home directory) runs as the current user
// with no prompt; a legacy system-domain install raises one admin authorization
// prompt. Blocks until installer exits, so call it off the main thread. Returns
// NO and fills *error on cancellation (code -128) or installer failure. Does
// nothing and returns YES if a newer version is already in place.
- (BOOL)installDownloadedPackageAtPath:(NSString *)path error:(NSError **)error;

// Copies in the system domain that a per-user install could not delete. Empty
// unless this code runs from a per-user copy.
+ (NSArray *)leftoverSystemCopies;

// Blocks behind one admin prompt; reports errors as the install above does.
- (BOOL)removeSystemCopies:(NSArray *)paths error:(NSError **)error;

@end
