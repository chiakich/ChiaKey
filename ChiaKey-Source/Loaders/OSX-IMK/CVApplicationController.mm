// [AUTO_HEADER]

#import "CVApplicationController.h"

#import "CVNotifyController.h"
#import "ChiaKeyServiceCoordination.h"
#import "ChiaKeyUserPhraseCoordination.h"
#import "OpenVanillaController.h"
#import "OpenVanillaLoader.h"

#include <libproc.h>

static const NSTimeInterval kChiaKeyUserPhrasePollInterval = 5.0;

static NSString *const ChiaKeyGlobalPreferencesFilename =
    @"com.chiakey.ChiaKey.plist";
static NSString *const ChiaKeyLexiconAutoUpdateEnabledPreferenceKey =
    @"ShouldAutoUpdateLexicon";

static NSString *const ChiaKeyApplicationAutoUpdateLastCheckDefaultsKey =
    @"ChiaKeyApplicationAutoUpdateLastCheck";
static NSString *const ChiaKeyApplicationAutoUpdateEnabledPreferenceKey =
    @"ShouldAutoUpdateApplication";
static const NSTimeInterval kChiaKeyApplicationAutoUpdateCheckInterval =
    24.0 * 60.0 * 60.0;

// LexiconPackageTool's own throttle, kept in update-state/ under the V2 root,
// so release and dev builds together still check once a day. 20 h, not 24, so
// the hourly timer does not push the check a little later every day.
static NSString *const kChiaKeyLexiconPackageMinimumInterval = @"72000";
static const uint32_t kChiaKeyLexiconPackageMaximumDelay = 3600;
// LexiconPackageTool update --due-only: nothing was requested, a check is due
static const int kChiaKeyLexiconPackageCheckIsDue = 5;
static NSString *const ChiaKeyLexiconPackageUpdateLastResultDefaultsKey =
    @"ChiaKeyLexiconPackageUpdateLastResult";
// main thread only: one tool at a time, however often the timer fires
static BOOL s_lexiconPackageToolRunning = NO;
static BOOL s_lexiconPackageCheckScheduled = NO;

// Re-check cadence while the process stays resident, not the check
// interval itself: the 24h throttles above still gate actual work. A
// shorter re-arm keeps the wait after sleep/wake or a missed cycle bounded
// to about an hour instead of however long this process happens to run.
static const NSTimeInterval kChiaKeyAutoUpdateCheckTimerInterval =
    60.0 * 60.0;

static BOOL CVCodePointIsAllowedPhraseCharacter(unsigned int codePoint) {
  return (codePoint >= 0x2E80 && codePoint < 0xFF00) ||
         (codePoint >= 0x20000 && codePoint <= 0x323AF);
}

// Defined further down; the reload completion above them calls both.
@interface CVApplicationController (ReloadPrivate)
- (void)requestReload;
- (void)_reloadDidFinish;
@end

@implementation CVApplicationController

- (void)_initializeControllerIfNeeded {
  if (_controllersInitialized) return;
  _controllersInitialized = YES;

  _loader = nil;

  // Registered here rather than at launch: this runs before the loader boot
  // thread exists, so a reload deferred mid-boot can never miss its wakeup.
  [[NSNotificationCenter defaultCenter]
      addObserver:self
         selector:@selector(_loaderDidFinishBoot:)
             name:OVLBootDidFinishNotification
           object:nil];

  // Every window loads on first use: loading them all up front held about
  // 5 MB of a process that stays resident all session, mostly for windows
  // (symbols, About, the candidate style not in use) never opened.

}

- (id)init {
  self = [super init];
  if (self) {
    [self _initializeControllerIfNeeded];
  }
  return self;
}

- (void)dealloc {
  [_verticalCandidateController release];
  [_horizontalCandidateController release];
  [_plainTextCandidateController release];
  [_searchController release];
  [_symbolController release];
  [_tooltipController release];
  [_aboutController release];
  [_inputMethodToggleWindowController release];
  [[NSDistributedNotificationCenter defaultCenter] removeObserver:self];
  [[NSNotificationCenter defaultCenter] removeObserver:self];
  [[[NSWorkspace sharedWorkspace] notificationCenter] removeObserver:self];
  [NSObject cancelPreviousPerformRequestsWithTarget:self];
  [_secureInputWarningController release];
  [_userPhrasePollTimer invalidate];
  [_userPhrasePollTimer release];
  [_autoUpdateCheckTimer invalidate];
  [_autoUpdateCheckTimer release];
  [_lastSeenUserPhraseDirtyDate release];
  [super dealloc];
}
- (void)setLoader:(OpenVanillaLoader *)aLoader {
  OpenVanillaLoader *tmp = _loader;

  //	NSLog(@"if this instance's _loader is clean? %p", tmp);
  //
  //	NSLog(@"loader instance: %p", aLoader);
  //	NSLog(@"loader desc: %@", aLoader);

  _loader = [aLoader retain];
  if (tmp) {
    [tmp release];
  }

  //	NSLog(@"finished retaining loader %@", _loader);
}
- (OpenVanillaLoader *)loader {
  return _loader;
}

#pragma mark User Interface Controllers

- (CVVerticalCandidateController *)verticalCandidateController {
  if (!_verticalCandidateController) {
    _verticalCandidateController = [CVVerticalCandidateController new];
    if (_candidateTextHeight > 0)
      [_verticalCandidateController setCandidateTextHeight:_candidateTextHeight];
  }
  return _verticalCandidateController;
}
- (CVHorizontalCandidateController *)horizontalCandidateController {
  if (!_horizontalCandidateController) {
    _horizontalCandidateController = [CVHorizontalCandidateController new];
    if (_candidateTextHeight > 0)
      [_horizontalCandidateController
          setCandidateTextHeight:_candidateTextHeight];
  }
  return _horizontalCandidateController;
}
- (void)setCandidateTextHeight:(float)height {
  _candidateTextHeight = height;
  [_verticalCandidateController setCandidateTextHeight:height];
  [_horizontalCandidateController setCandidateTextHeight:height];
}
- (CVVerticalCandidateController *)loadedVerticalCandidateController {
  return _verticalCandidateController;
}
- (CVHorizontalCandidateController *)loadedHorizontalCandidateController {
  return _horizontalCandidateController;
}
- (CVPlainTextCandidateController *)plainTextCandidateController {
  if (!_plainTextCandidateController)
    _plainTextCandidateController = [CVPlainTextCandidateController new];
  return _plainTextCandidateController;
}
- (CVSymbolController *)symbolController {
  if (!_symbolController) _symbolController = [CVSymbolController new];
  return _symbolController;
}
- (CVToolTipController *)tooltipController {
  if (!_tooltipController) _tooltipController = [CVToolTipController new];
  return _tooltipController;
}
- (CVSearchController *)searchController {
  if (!_searchController) _searchController = [CVSearchController new];
  return _searchController;
}
- (CVAboutController *)aboutController {
  if (!_aboutController) _aboutController = [CVAboutController new];
  return _aboutController;
}
- (CVInputMethodToggleWindowController *)inputMethodToggleWindowController {
  if (!_inputMethodToggleWindowController)
    _inputMethodToggleWindowController =
        [CVInputMethodToggleWindowController new];
  return _inputMethodToggleWindowController;
}
// Nil until first shown, so hiding never loads a window just to hide it.
- (CVPlainTextCandidateController *)loadedPlainTextCandidateController {
  return _plainTextCandidateController;
}
- (CVSymbolController *)loadedSymbolController {
  return _symbolController;
}
- (CVToolTipController *)loadedTooltipController {
  return _tooltipController;
}
- (CVSearchController *)loadedSearchController {
  return _searchController;
}
- (CVInputMethodToggleWindowController *)loadedInputMethodToggleWindowController {
  return _inputMethodToggleWindowController;
}

#pragma mark To initialize the Application Controller

- (void)awakeFromNib {
  [self _initializeControllerIfNeeded];
}

- (IBAction)showAboutWindow:(id)sender {
  [[self aboutController] showWindow:sender];
}

- (NSDictionary *)_dictionaryWithIdentifier:(string)identifier
                              localizedName:(NSString *)localizedName {
  NSString *identifierString =
      [NSString stringWithUTF8String:identifier.c_str()];
  NSDictionary *d = [NSDictionary
      dictionaryWithObjectsAndKeys:identifierString, @"identifier",
                                   localizedName, @"localizedName", nil];
  return d;
}
- (NSArray *)inputMethodsArray {
  NSMutableArray *a = [NSMutableArray array];

  NSMutableSet *excludeSet = [NSMutableSet set];

  PVPlistValue *configDict =
      [OpenVanillaLoader sharedLoader]->configRootDictionary();
  PVPlistValue *suppressSetting =
      configDict->valueForKey("ModulesSuppressedFromUI");
  if (suppressSetting) {
    if (suppressSetting->type() == PVPlistValue::Array) {
      size_t c = suppressSetting->arraySize();
      for (size_t i = 0; i < c; i++) {
        [excludeSet
            addObject:[NSString
                          stringWithUTF8String:suppressSetting
                                                   ->arrayElementAtIndex(i)
                                                   ->stringValue()
                                                   .c_str()]];
      }
    }
  }

  if (![excludeSet containsObject:@"SmartMandarin"])
    [a addObject:[self _dictionaryWithIdentifier:("SmartMandarin")
                                   localizedName:LFLSTR(@"Smart Phonetic")]];
  if (![excludeSet containsObject:@"TraditionalMandarin"])
    [a addObject:[self _dictionaryWithIdentifier:("TraditionalMandarin")
                                   localizedName:LFLSTR(
                                                     @"Traditional Phonetic")]];
  if (![excludeSet containsObject:@"Generic-cj-cin"])
    [a addObject:[self _dictionaryWithIdentifier:("Generic-cj-cin")
                                   localizedName:LFLSTR(@"Cangjie")]];
  if (![excludeSet containsObject:@"Generic-simplex-cin"])
    [a addObject:[self _dictionaryWithIdentifier:("Generic-simplex-cin")
                                   localizedName:LFLSTR(@"Simplex")]];

  [excludeSet addObject:@"SmartMandarin"];
  [excludeSet addObject:@"TraditionalMandarin"];
  [excludeSet addObject:@"Generic-cj-cin"];
  [excludeSet addObject:@"Generic-simplex-cin"];

  vector<pair<string, string> >::iterator iter;
  vector<pair<string, string> > idNamePairs =
      [OpenVanillaLoader sharedLoader]->allInputMethodIdentifiersAndNames();

  for (iter = idNamePairs.begin(); iter != idNamePairs.end(); ++iter) {
    pair<string, string> idNamePair = *iter;
    string identifier = idNamePair.first;
    string localizedName = idNamePair.second;

    if (![excludeSet
            containsObject:[NSString
                               stringWithUTF8String:identifier.c_str()]]) {
      [a addObject:[self
                       _dictionaryWithIdentifier:identifier
                                   localizedName:[NSString stringWithUTF8String:
                                                               localizedName
                                                                   .c_str()]]];
    }
  }

  if (![a count]) {
    [a addObject:[self _dictionaryWithIdentifier:("SmartMandarin")
                                   localizedName:LFLSTR(@"Smart Phonetic")]];
  }

  return a;
}

// These are local UI/notification helpers, not exported IPC entry points.
// The one way a reload is asked for.
- (void)requestReload {
  // Boot owns the shared lock for the whole load, so a reload arriving while
  // it runs would park the IMK thread on that lock until boot finishes --
  // exactly the unresponsive-input-method state this class must never create.
  // Dropping it outright is not an option either: whatever changed on disk
  // (a lexicon install, a module blacklist) may postdate what boot already
  // read, so the reload is deferred to OVLBootDidFinishNotification instead.
  if (![OpenVanillaLoader waitForLoaderReadyWithTimeout:0]) {
    ChiaKeyReloadQueueDefer(&_reloadQueue);
    NSLog(@"ChiaKey: reload deferred; the loader is not ready yet");
    return;
  }

  if (!ChiaKeyReloadQueueRequest(&_reloadQueue)) {
    NSLog(@"ChiaKey: reload folded into the one already running");
    return;
  }

  // Off this thread: the reload unloads every module bundle, rescans and
  // reopens the databases, and the thread IMK talks to cannot be gone for
  // that long without the input method looking hung -- which costs this login
  // session one of the few input-method restarts it allows.
  NSLog(@"Reloading OpenVanilla");
  [[OpenVanillaLoader sharedInstance] reloadInBackgroundWithCompletion:^{
    NSLog(@"Finished reloading OpenVanilla");
    [self _reloadDidFinish];
  }];
}

// Back on the main thread with a rebuilt loader; only now may the next
// request run.
- (void)_reloadDidFinish {
  ChiaKeyReloadQueueDidFinish(&_reloadQueue);
  if (ChiaKeyReloadQueueTakePending(&_reloadQueue)) [self requestReload];
}

// A reload that could not run during boot runs here. Registered in
// _initializeControllerIfNeeded, which runs before the boot thread exists,
// so no deferral can predate the observer.
- (void)_loaderDidFinishBoot:(NSNotification *)notification {
  if (!ChiaKeyReloadQueueTakePending(&_reloadQueue)) return;
  NSLog(@"ChiaKey: running the reload deferred while boot was in progress");
  [self requestReload];
}

// Keys typed during a reload reach the client as raw ASCII, so a package
// switch waits until the keyboard has been quiet this long.
static const NSTimeInterval kLexiconPackageReloadIdleSeconds = 5.0;

- (void)reloadIfLexiconPackageChanged {
  [NSObject cancelPreviousPerformRequestsWithTarget:self
                                           selector:_cmd
                                             object:nil];
  BOOL ready = [OpenVanillaLoader waitForLoaderReadyWithTimeout:0];
  if (ready && ![[OpenVanillaLoader sharedInstance] lexiconPackageChanged])
    return;

  if (!ready || [OpenVanillaController compositionInProgress] ||
      [OpenVanillaController secondsSinceLastKeyEvent] <
          kLexiconPackageReloadIdleSeconds) {
    // asks again only while a switch is pending
    [self performSelector:_cmd
               withObject:nil
               afterDelay:kLexiconPackageReloadIdleSeconds];
    return;
  }

  NSLog(@"ChiaKey: the lexicon package changed; reloading");
  [self requestReload];
}

- (NSString *)primaryInputMethod {
  return [NSString
      stringWithUTF8String:[OpenVanillaLoader sharedLoader]
                               ->primaryInputMethod()
                               .c_str()];
}

- (NSArray *)dynamicallyLoadedModulePackageInfo {
  return [_loader dynamicallyLoadedModulePackageInfo];
}

@end

#pragma mark -

@implementation CVApplicationController (AppDelegate)

- (NSString *)_validatedString:(NSString *)originalString {
  NSString *string = [originalString
      stringByTrimmingCharactersInSet:[NSCharacterSet
                                          whitespaceAndNewlineCharacterSet]];

  if (![string length]) return nil;

  std::vector<std::string> codepoints =
      OVUTF8Helper::SplitStringByCodePoint([string UTF8String]);
  std::string validatedString;
  for (std::vector<std::string>::const_iterator iter = codepoints.begin();
       iter != codepoints.end(); ++iter) {
    unsigned int codePoint = OVUTF8Helper::CodePointFromSingleUTF8String(*iter);
    if (CVCodePointIsAllowedPhraseCharacter(codePoint)) {
      validatedString += *iter;
    }
  }

  return [NSString stringWithUTF8String:validatedString.c_str()];
}

- (NSUInteger)_codePointCountOfString:(NSString *)string {
  if (![string length]) return 0;

  return OVUTF8Helper::SplitStringByCodePoint([string UTF8String]).size();
}

- (BOOL)_confirmAddPhrase:(NSString *)phrase {
  NSAlert *alert = [[[NSAlert alloc] init] autorelease];
  [alert setMessageText:LFLSTR(@"Confirm Add Phrase")];
  [alert setInformativeText:[NSString
                                stringWithFormat:
                                    LFLSTR(@"Allow ChiaKey to add \"%@\" to "
                                           @"your user dictionary?"),
                                    phrase]];
  [alert addButtonWithTitle:LFLSTR(@"Add Phrase")];
  [alert addButtonWithTitle:LFLSTR(@"Cancel")];
  return [alert runModal] == NSAlertFirstButtonReturn;
}

- (void)handleIncomingURL:(NSAppleEventDescriptor *)event
           withReplyEvent:(NSAppleEventDescriptor *)replyEvent {
  NSString *url =
      [[[event paramDescriptorForKeyword:keyDirectObject] stringValue]
          stringByRemovingPercentEncoding];
  if ([url hasPrefix:@"chiakey://"]) {
    NSString *string =
        [url substringWithRange:NSMakeRange(10, [url length] - 10)];
    NSArray *a = [string componentsSeparatedByString:@"_"];
    if ([a count] < 2) {
      NSString *phrase = [self _validatedString:string];
      if (![phrase length]) {
        [CVNotifyController
            notify:LFLSTR(@"The phrase you want to add is invalid.")];
        return;
      }
      if (![self _confirmAddPhrase:phrase]) {
        return;
      }
      [_loader userPhraseDBAddNewRow:phrase];
      NSString *msg = [NSString
          stringWithFormat:@"%@%@", LFLSTR(@"Add new phrase: "), phrase];
      [CVNotifyController notify:msg];
    } else if ([a count] == 2) {
      NSString *phrase = [self _validatedString:[a objectAtIndex:0]];
      NSString *reading = [a objectAtIndex:1];
      if ([self _codePointCountOfString:phrase] !=
          [[reading componentsSeparatedByString:@","] count]) {
        [CVNotifyController
            notify:LFLSTR(@"The phrase you want to add is invalid.")];
        return;
      }
      if (![self _confirmAddPhrase:phrase]) {
        return;
      }
      // Insert phrase + reading in one shot by rowid; the old add-then-set-by
      // -position path landed the reading on the wrong row once rowid holes
      // existed, and dropped it entirely during an editor session.
      [_loader userPhraseDBAddNewRow:phrase reading:reading];

      NSString *msg = [NSString
          stringWithFormat:@"%@%@", LFLSTR(@"Add new phrase: "), phrase];
      [CVNotifyController notify:msg];
    }
  }
}

- (NSString *)_globalPreferencesPath {
  NSArray *paths = NSSearchPathForDirectoriesInDomains(
      NSLibraryDirectory, NSUserDomainMask, YES);
  if (![paths count]) return nil;

  return [[[paths objectAtIndex:0] stringByAppendingPathComponent:@"Preferences"]
      stringByAppendingPathComponent:ChiaKeyGlobalPreferencesFilename];
}

// Opt-out, not opt-in: an absent key means the feature is on.
- (BOOL)_isBooleanPreferenceEnabled:(NSString *)key {
  NSDictionary *preferences =
      [NSDictionary dictionaryWithContentsOfFile:[self _globalPreferencesPath]];
  NSString *value = [preferences objectForKey:key];
  if (![value length]) return YES;

  return [value isEqualToString:@"true"];
}

- (BOOL)_isSilentLexiconUpdateEnabled {
  return [self
      _isBooleanPreferenceEnabled:ChiaKeyLexiconAutoUpdateEnabledPreferenceKey];
}

#pragma mark Retiring the V1 lexicon

// Any ChiaKey bundle before 2.0 on this Mac, installed or running, still reads
// Lexicons/; deleting it under a running one also invalidates its SQLite file.
// The input method itself, not the helper apps it ships (PhraseEditor is 1.1.x
// inside 2.0): com.chiakey.inputmethod.<name>, nothing after it.
static BOOL ChiaKeyIsInputMethodBundleID(NSString *identifier) {
  return [identifier hasPrefix:@"com.chiakey.inputmethod."] &&
         [[identifier componentsSeparatedByString:@"."] count] == 4;
}

static BOOL ChiaKeyV1BundlePresent(void) {
  NSMutableArray *bundles = [NSMutableArray array];
  for (NSRunningApplication *app in
       [[NSWorkspace sharedWorkspace] runningApplications]) {
    if (ChiaKeyIsInputMethodBundleID([app bundleIdentifier]) && [app bundleURL])
      [bundles addObject:[app bundleURL]];
  }
  NSFileManager *fm = [NSFileManager defaultManager];
  for (NSString *directory in
       [NSArray arrayWithObjects:[NSHomeDirectory() stringByAppendingPathComponent:
                                                        @"Library/Input Methods"],
                                 @"/Library/Input Methods", nil]) {
    for (NSString *name in [fm contentsOfDirectoryAtPath:directory error:NULL]) {
      if ([[name pathExtension] isEqualToString:@"app"])
        [bundles addObject:[NSURL fileURLWithPath:[directory
                                       stringByAppendingPathComponent:name]]];
    }
  }
  for (NSURL *url in bundles) {
    NSDictionary *info = [[NSBundle bundleWithURL:url] infoDictionary];
    if (!ChiaKeyIsInputMethodBundleID([info objectForKey:@"CFBundleIdentifier"]))
      continue;
    // ChiaKey sets only CFBundleVersion
    NSString *version = [info objectForKey:@"CFBundleVersion"];
    if (![version length])
      version = [info objectForKey:@"CFBundleShortVersionString"];
    if (ChiaKeyBundleVersionReadsV1Lexicon(version)) return YES;
  }
  return NO;
}

- (void)smartMandarinDidCommitText:(NSString *)text {
  static BOOL attempted = NO;
  if (attempted || ![[OpenVanillaLoader sharedInstance] lexiconIsV2] ||
      !ChiaKeyTextHasHanIdeograph(text))
    return;
  attempted = YES;

  NSString *lexicons =
      [ChiaKeyServiceUserDataDirectory() stringByAppendingPathComponent:@"Lexicons"];
  dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_BACKGROUND, 0), ^{
    NSAutoreleasePool *pool = [NSAutoreleasePool new];
    NSFileManager *fm = [NSFileManager defaultManager];
    if (ChiaKeyV1BundlePresent()) {
      NSLog(@"ChiaKey: keeping the V1 lexicon; a 1.x ChiaKey is still here");
    } else {
      NSError *error = nil;
      if ([fm fileExistsAtPath:lexicons]) {
        if ([fm removeItemAtPath:lexicons error:&error])
          NSLog(@"ChiaKey: removed the V1 lexicon now that V2 types");
        else
          NSLog(@"ChiaKey: could not remove the V1 lexicon: %@", error);
      }
      // the V1 updater's own state, now that nothing reads it
      NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
      for (NSString *key in [NSArray
               arrayWithObjects:@"ChiaKeyLexiconAutoUpdateLastCheck",
                                @"ChiaKeyLexiconAutoUpdateLastResult",
                                @"ChiaKeyLexiconAutoUpdateRetryAfter", nil])
        [defaults removeObjectForKey:key];
    }
    [pool drain];
  });
}

#pragma mark V2 lexicon packages

// Only builds that ship a V2 package carry the tool next to the IME binary.
- (NSString *)_lexiconPackageToolPath {
  NSString *tool =
      [[NSBundle mainBundle] pathForAuxiliaryExecutable:@"LexiconPackageTool"];
  if (![tool length] ||
      ![[NSFileManager defaultManager] isExecutableFileAtPath:tool])
    return nil;
  return tool;
}

- (NSString *)_bundledLexiconPackagePath {
  NSString *bundled =
      [[[NSBundle mainBundle] resourcePath] stringByAppendingPathComponent:@"LexiconV2"];
  return [[NSFileManager defaultManager]
             fileExistsAtPath:[bundled stringByAppendingPathComponent:
                                           @"manifest.json"]]
             ? bundled
             : nil;
}

// Runs every hour and at launch; the tool decides whether a check is due. The
// random delay before one is spent here, not in a sleeping tool that would
// hold its own memory for up to an hour. The tool, not this process, does the
// work: probes need a process with no engine in it, and nothing on the input
// path may wait on the network.
- (void)_runLexiconPackageToolIfNeeded {
  if (s_lexiconPackageCheckScheduled) return;
  [self _runLexiconPackageToolDueOnly:YES];
}

- (void)_runScheduledLexiconPackageCheck {
  s_lexiconPackageCheckScheduled = NO;
  [self _runLexiconPackageToolDueOnly:NO];
}

- (void)_runLexiconPackageToolDueOnly:(BOOL)dueOnly {
  NSString *tool = [self _lexiconPackageToolPath];
  if (!tool || s_lexiconPackageToolRunning) return;

  NSString *root = [ChiaKeyServiceUserDataDirectory()
      stringByAppendingPathComponent:@"LexiconV2"];
  NSString *resources = [[NSBundle mainBundle] resourcePath];
  NSString *scratch = [NSTemporaryDirectory()
      stringByAppendingPathComponent:@"ChiaKeyLexiconProbes"];
  [[NSFileManager defaultManager] createDirectoryAtPath:scratch
                            withIntermediateDirectories:YES
                                             attributes:nil
                                                  error:NULL];
  NSString *bundled = [self _bundledLexiconPackagePath];
  NSString *version = [[[NSBundle mainBundle] infoDictionary]
      objectForKey:@"CFBundleVersion"];

  NSMutableArray *arguments = [NSMutableArray array];
  if ([self _isSilentLexiconUpdateEnabled]) {
    [arguments addObjectsFromArray:@[
      @"update", @"--root", root, @"--resources", resources, @"--scratch",
      scratch, @"--min-interval", kChiaKeyLexiconPackageMinimumInterval
    ]];
    if (dueOnly) [arguments addObject:@"--due-only"];
    if ([version length])
      [arguments addObjectsFromArray:@[ @"--app-version", version ]];
    if (bundled) [arguments addObjectsFromArray:@[ @"--bundled", bundled ]];
  } else if (bundled) {
    // the opt-out is about the network; the shipped package needs none
    [arguments addObjectsFromArray:@[
      @"install-bundled", @"--root", root, @"--from", bundled, @"--resources",
      resources, @"--scratch", scratch
    ]];
  } else {
    return;
  }

  s_lexiconPackageToolRunning = YES;
  dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_BACKGROUND, 0), ^{
    NSAutoreleasePool *pool = [NSAutoreleasePool new];
    NSTask *task = [[NSTask alloc] init];
    NSPipe *pipe = [NSPipe pipe];
    [task setLaunchPath:tool];
    [task setArguments:arguments];
    [task setStandardOutput:pipe];
    [task setStandardError:pipe];
    int status = -1;
    NSString *output = @"";
    @try {
      [task launch];
      // read before waiting: a full pipe would block the tool
      NSData *data = [[pipe fileHandleForReading] readDataToEndOfFile];
      [task waitUntilExit];
      status = [task terminationStatus];
      output = [[[NSString alloc] initWithData:data
                                      encoding:NSUTF8StringEncoding] autorelease];
    } @catch (NSException *exception) {
      output = [exception description];
    }
    [task release];
    // the tool posts LexiconPackageDidChange itself after an install
    NSString *result = [NSString
        stringWithFormat:@"%@  status=%d\n%@", [NSDate date], status,
                         output ? output : @""];
    if (status != 3) NSLog(@"ChiaKey lexicon package tool: %@", result);
    dispatch_async(dispatch_get_main_queue(), ^{
      s_lexiconPackageToolRunning = NO;
      if (status == kChiaKeyLexiconPackageCheckIsDue) {
        s_lexiconPackageCheckScheduled = YES;
        [self performSelector:@selector(_runScheduledLexiconPackageCheck)
                   withObject:nil
                   afterDelay:arc4random_uniform(
                                  kChiaKeyLexiconPackageMaximumDelay + 1)];
        return;
      }
      NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
      [defaults setObject:result
                   forKey:ChiaKeyLexiconPackageUpdateLastResultDefaultsKey];
    });
    [pool drain];
  });
}

#pragma mark Application update check

// The IME's whole role in updating itself is deciding "it is time to look" and
// spawning the Updater app. Fetching, prompting and installing all happen in
// that separate process: an IMK bundle can be torn down at any input-source
// switch, and nothing on the input path may block on the network or a modal.

- (NSURL *)_bundledUpdaterURL {
  NSString *sharedSupportPath = [[NSBundle mainBundle] sharedSupportPath];
  if (![sharedSupportPath length]) return nil;

  NSString *updaterPath =
      [sharedSupportPath stringByAppendingPathComponent:@"Updater.app"];
  if (![[NSFileManager defaultManager] fileExistsAtPath:updaterPath])
    return nil;

  return [NSURL fileURLWithPath:updaterPath];
}

- (BOOL)_shouldRunApplicationUpdateCheck {
  // This fork never follows upstream's application releases; see
  // CHIAKEY_APPLICATION_UPDATES in ChiaKeyUpdateService.h.
  return NO;

  if (![self _isBooleanPreferenceEnabled:
                 ChiaKeyApplicationAutoUpdateEnabledPreferenceKey]) {
    return NO;
  }

  NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
  NSDate *lastCheck =
      [defaults objectForKey:ChiaKeyApplicationAutoUpdateLastCheckDefaultsKey];
  if ([lastCheck isKindOfClass:[NSDate class]] &&
      [[NSDate date] timeIntervalSinceDate:lastCheck] <
          kChiaKeyApplicationAutoUpdateCheckInterval) {
    return NO;
  }

  // Stamp before launching, not after: a check that crashes or is declined
  // must still cost a full day, otherwise every restart re-prompts.
  [defaults setObject:[NSDate date]
               forKey:ChiaKeyApplicationAutoUpdateLastCheckDefaultsKey];
  [defaults synchronize];
  return YES;
}

- (void)_runApplicationUpdateCheckIfNeeded {
  if (![self _shouldRunApplicationUpdateCheck]) return;

  NSURL *updaterURL = [self _bundledUpdaterURL];
  if (!updaterURL) {
    NSLog(@"ChiaKey application update check skipped: Updater.app not found.");
    return;
  }

  if (@available(macOS 10.15, *)) {
    NSWorkspaceOpenConfiguration *configuration =
        [NSWorkspaceOpenConfiguration configuration];
    [configuration setActivates:NO];
    [configuration setAddsToRecentItems:NO];

    [[NSWorkspace sharedWorkspace]
        openApplicationAtURL:updaterURL
               configuration:configuration
           completionHandler:^(NSRunningApplication *application,
                               NSError *error) {
             if (error) {
               NSLog(@"ChiaKey application update check failed to launch: %@",
                     error);
             }
           }];
  } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    NSError *error = nil;
    if (![[NSWorkspace sharedWorkspace]
            launchApplicationAtURL:updaterURL
                           options:NSWorkspaceLaunchWithoutActivation
                     configuration:@{}
                             error:&error]) {
      NSLog(@"ChiaKey application update check failed to launch: %@", error);
    }
#pragma clang diagnostic pop
  }
}

- (void)_runAutoUpdateChecks:(NSTimer *)timer {
  [self _runLexiconPackageToolIfNeeded];
  [self _runApplicationUpdateCheckIfNeeded];
}

- (void)_startAutoUpdateCheckTimer {
  _autoUpdateCheckTimer = [[NSTimer
      scheduledTimerWithTimeInterval:kChiaKeyAutoUpdateCheckTimerInterval
                              target:self
                            selector:@selector(_runAutoUpdateChecks:)
                            userInfo:nil
                             repeats:YES] retain];
  // Coalesce with other system wakeups instead of demanding an exact fire
  // time; the 24h throttles make a few extra minutes of slack irrelevant.
  [_autoUpdateCheckTimer
      setTolerance:kChiaKeyAutoUpdateCheckTimerInterval * 0.1];
}

#pragma mark Phrase Editor coordination

// The distributed notifications give immediacy; the poll timer below is the
// authoritative fallback (missed notifications, editor crash, IME started
// mid-session), driven by the lock/dirty files next to the user DB. It only
// runs while something can be writing those files -- the Phrase Editor is
// open or a session's lock is live -- so an idle IME is not woken every 5 s.

- (void)_phraseEditorSessionDidBegin:(NSNotification *)notification {
  if (!_observedEditorSessionActive) {
    _observedEditorSessionActive = YES;
    [_loader userPhraseEditingSessionDidBegin];
  }
  [self _updateUserPhrasePollTimer];
}

- (void)_phraseEditorSessionDidEnd:(NSNotification *)notification {
  if (_observedEditorSessionActive) {
    _observedEditorSessionActive = NO;
    [_loader userPhraseEditingSessionDidEnd];
  }
  // "ChiaKey import" touches the dirty flag without a change notification.
  [self _pollUserPhraseCoordinationFiles:nil];
}

- (void)_userPhraseDidChange:(NSNotification *)notification {
  [_loader userPhraseDBDidChangeExternally];
}

- (void)_pollUserPhraseCoordinationFiles:(NSTimer *)timer {
  if (!_loader) return;

  NSString *dir = [_loader userDataDirectory];

  BOOL lockActive = ChiaKeyUserPhraseEditingLockIsActive(dir);
  if (lockActive != _observedEditorSessionActive) {
    _observedEditorSessionActive = lockActive;
    if (lockActive) {
      [_loader userPhraseEditingSessionDidBegin];
    } else {
      [_loader userPhraseEditingSessionDidEnd];
    }
  }

  NSDate *dirtyDate =
      ChiaKeyCoordinationFileDate(ChiaKeyUserPhraseDirtyFlagPath(dir));
  if (dirtyDate &&
      (!_lastSeenUserPhraseDirtyDate ||
       [dirtyDate compare:_lastSeenUserPhraseDirtyDate] ==
           NSOrderedDescending)) {
    [_lastSeenUserPhraseDirtyDate release];
    _lastSeenUserPhraseDirtyDate = [dirtyDate retain];
    // Also fires on the first sighting: an editor commit between DB load and
    // the first poll must not be folded into the baseline (the notification
    // for it may have been dropped). Costs one spurious cache flush at
    // startup, which is cheap.
    [_loader userPhraseDBDidChangeExternally];
  }

  [self _updateUserPhrasePollTimer];
}

- (void)_updateUserPhrasePollTimer {
  BOOL wanted = _phraseEditorRunning || _observedEditorSessionActive;
  if (wanted && !_userPhrasePollTimer) {
    _userPhrasePollTimer = [[NSTimer
        scheduledTimerWithTimeInterval:kChiaKeyUserPhrasePollInterval
                                target:self
                              selector:@selector(
                                           _pollUserPhraseCoordinationFiles:)
                              userInfo:nil
                               repeats:YES] retain];
    [_userPhrasePollTimer setTolerance:kChiaKeyUserPhrasePollInterval * 0.2];
  } else if (!wanted && _userPhrasePollTimer) {
    [_userPhrasePollTimer invalidate];
    [_userPhrasePollTimer release];
    _userPhrasePollTimer = nil;
  }
}

// Same derivation as dev-install-local.sh, so a dev IME tracks its dev editor.
- (NSString *)_phraseEditorBundleIdentifier {
  return [[[NSBundle mainBundle] bundleIdentifier]
      stringByAppendingString:@".PhraseEditor"];
}

- (BOOL)_isPhraseEditorNotification:(NSNotification *)notification {
  NSRunningApplication *app =
      [[notification userInfo] objectForKey:NSWorkspaceApplicationKey];
  return [[app bundleIdentifier]
      isEqualToString:[self _phraseEditorBundleIdentifier]];
}

- (void)_phraseEditorDidLaunch:(NSNotification *)notification {
  if (![self _isPhraseEditorNotification:notification]) return;
  _phraseEditorRunning = YES;
  [self _updateUserPhrasePollTimer];
}

- (void)_phraseEditorDidTerminate:(NSNotification *)notification {
  if (![self _isPhraseEditorNotification:notification]) return;
  _phraseEditorRunning = NO;
  // Picks up its last commit and lock release; a lock left by a crash keeps
  // the timer going until it turns stale.
  [self _pollUserPhraseCoordinationFiles:nil];
}

- (void)_startObservingPhraseEditor {
  NSDistributedNotificationCenter *center =
      [NSDistributedNotificationCenter defaultCenter];
  [center addObserver:self
             selector:@selector(_phraseEditorSessionDidBegin:)
                 name:ChiaKeyPhraseEditorDidBeginEditingNotification
               object:nil];
  [center addObserver:self
             selector:@selector(_phraseEditorSessionDidEnd:)
                 name:ChiaKeyPhraseEditorDidEndEditingNotification
               object:nil];
  [center addObserver:self
             selector:@selector(_userPhraseDidChange:)
                 name:ChiaKeyUserPhraseDidChangeNotification
               object:nil];

  NSNotificationCenter *workspaceCenter =
      [[NSWorkspace sharedWorkspace] notificationCenter];
  [workspaceCenter addObserver:self
                      selector:@selector(_phraseEditorDidLaunch:)
                          name:NSWorkspaceDidLaunchApplicationNotification
                        object:nil];
  [workspaceCenter addObserver:self
                      selector:@selector(_phraseEditorDidTerminate:)
                          name:NSWorkspaceDidTerminateApplicationNotification
                        object:nil];
  _phraseEditorRunning =
      [[NSRunningApplication runningApplicationsWithBundleIdentifier:
                                 [self _phraseEditorBundleIdentifier]] count] > 0;

  // Always armed at launch: the first poll sets the dirty-flag baseline, and
  // stops the timer again if nothing is editing.
  _userPhrasePollTimer = [[NSTimer
      scheduledTimerWithTimeInterval:kChiaKeyUserPhrasePollInterval
                              target:self
                            selector:@selector(
                                         _pollUserPhraseCoordinationFiles:)
                            userInfo:nil
                             repeats:YES] retain];
  [_userPhrasePollTimer setTolerance:kChiaKeyUserPhrasePollInterval * 0.2];
}

#pragma mark Preferences app requests (see ChiaKeyServiceCoordination.h)

- (void)_reloadRequested:(NSNotification *)notification {
  [self requestReload];
}

- (void)_moduleBlacklistDidChange:(NSNotification *)notification {
  // No apply step here any more: the reload does it under the lock it already
  // holds, which is the only place left where touching a loader being rebuilt
  // on another thread is safe. One handler still, so there is no delivery
  // order to depend on.
  [self requestReload];
}

- (void)_lexiconPackageDidChange:(NSNotification *)notification {
  [self reloadIfLexiconPackageChanged];
}

- (void)_startObservingPreferencesRequests {
  NSDistributedNotificationCenter *center =
      [NSDistributedNotificationCenter defaultCenter];
  [center addObserver:self
             selector:@selector(_reloadRequested:)
                 name:ChiaKeyReloadRequestedNotification
               object:nil];
  [center addObserver:self
             selector:@selector(_moduleBlacklistDidChange:)
                 name:ChiaKeyModuleBlacklistDidChangeNotification
               object:nil];
  [center addObserver:self
             selector:@selector(_lexiconPackageDidChange:)
                 name:ChiaKeyLexiconPackageDidChangeNotification
               object:nil];
}

#pragma mark Secure Input left on by loginwindow (see ChiaKeySecureInputWatch.h)

static NSString *CVExecutablePathForPID(pid_t pid) {
  char path[PROC_PIDPATHINFO_MAXSIZE];
  if (proc_pidpath(pid, path, sizeof(path)) <= 0) return nil;
  return [NSString stringWithUTF8String:path];
}

- (void)_scheduleSecureInputCheckAfterDelay:(NSTimeInterval)delay {
  [NSObject cancelPreviousPerformRequestsWithTarget:self
                                           selector:@selector(_checkSecureInput)
                                             object:nil];
  [self performSelector:@selector(_checkSecureInput)
             withObject:nil
             afterDelay:delay];
}

- (void)_checkSecureInput {
  NSDictionary *session =
      [(NSDictionary *)CGSessionCopyCurrentDictionary() autorelease];
  ChiaKeySecureInputSession state =
      ChiaKeySecureInputSessionFromDictionary(session);
  NSString *holderPath =
      state.holderPID > 0 ? CVExecutablePathForPID(state.holderPID) : nil;
  BOOL stuck = ChiaKeySecureInputIsStuck(state, holderPath);

  switch (ChiaKeySecureInputWatchAdvance(&_secureInputWatchPhase, stuck)) {
    case ChiaKeySecureInputWatchScheduleConfirm:
      [self _scheduleSecureInputCheckAfterDelay:kChiaKeySecureInputConfirmDelay];
      break;
    case ChiaKeySecureInputWatchShowWarning:
      NSLog(@"ChiaKey: loginwindow (pid %d) kept Secure Input on after the "
            @"session unlocked; asking the user to log out",
            state.holderPID);
      if (!_secureInputWarningController)
        _secureInputWarningController = [CVSecureInputWarningController new];
      [_secureInputWarningController showWarning];
      break;
    case ChiaKeySecureInputWatchHideWarning:
      [_secureInputWarningController hideWarning];
      break;
    case ChiaKeySecureInputWatchNone:
      break;
  }
}

- (void)_scheduleSecureInputLeakCheckAfterDelay:(NSTimeInterval)delay {
  [NSObject cancelPreviousPerformRequestsWithTarget:self
                                           selector:@selector(_checkSecureInputLeak)
                                             object:nil];
  [self performSelector:@selector(_checkSecureInputLeak)
             withObject:nil
             afterDelay:delay];
}

- (void)checkSecureInputLeakSoon {
  [self _scheduleSecureInputLeakCheckAfterDelay:
            kChiaKeySecureInputLeakFirstCheckDelay];
}

- (void)_notifySecureInputLeak {
  NSString *appName = [[NSRunningApplication
      runningApplicationWithProcessIdentifier:_secureInputLeakWatch.originPID]
      localizedName];
  // No name means the app has quit, which releases the hold anyway.
  if (![appName length]) return;
  [CVNotifyController
      notifyAndStay:[NSString
                        stringWithFormat:
                            LFLSTR(@"%@ is in secure password entry mode, so "
                                   @"macOS has locked third-party input "
                                   @"methods. Leave the password field on "
                                   @"that page to unlock."),
                            appName]];
}

// Polls only while a hold is live, so an idle session pays nothing.
- (void)_checkSecureInputLeak {
  NSDictionary *session =
      [(NSDictionary *)CGSessionCopyCurrentDictionary() autorelease];
  ChiaKeySecureInputSession state =
      ChiaKeySecureInputSessionFromDictionary(session);
  NSString *holderPath =
      state.holderPID > 0 ? CVExecutablePathForPID(state.holderPID) : nil;
  pid_t frontPID =
      [[[NSWorkspace sharedWorkspace] frontmostApplication] processIdentifier];

  // Key events themselves are hidden during a hold; only their age is not.
  NSTimeInterval lastKeyDownAt =
      [[NSProcessInfo processInfo] systemUptime] -
      CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateHIDSystemState,
                                             kCGEventKeyDown);

  ChiaKeySecureInputLeakAction action = ChiaKeySecureInputLeakAdvance(
      &_secureInputLeakWatch,
      ChiaKeySecureInputIsHeldByApp(state, holderPath), frontPID,
      lastKeyDownAt);
  if (action == ChiaKeySecureInputLeakStop) return;
  if (action == ChiaKeySecureInputLeakNotify) [self _notifySecureInputLeak];
  [self _scheduleSecureInputLeakCheckAfterDelay:
            kChiaKeySecureInputLeakPollInterval];
}

- (void)_sessionDidUnlock:(NSNotification *)notification {
  ChiaKeySecureInputWatchRestart(&_secureInputWatchPhase);
  [self _scheduleSecureInputCheckAfterDelay:kChiaKeySecureInputFirstCheckDelay];
}

- (void)_sessionDidLock:(NSNotification *)notification {
  [NSObject cancelPreviousPerformRequestsWithTarget:self
                                           selector:@selector(_checkSecureInput)
                                             object:nil];
  ChiaKeySecureInputWatchRestart(&_secureInputWatchPhase);
}

// Checks run only after login and unlock, never on a timer, so an idle
// session pays nothing for this.
- (void)_startWatchingSecureInput {
  NSDistributedNotificationCenter *center =
      [NSDistributedNotificationCenter defaultCenter];
  [center addObserver:self
             selector:@selector(_sessionDidUnlock:)
                 name:@"com.apple.screenIsUnlocked"
               object:nil];
  [center addObserver:self
             selector:@selector(_sessionDidLock:)
                 name:@"com.apple.screenIsLocked"
               object:nil];

  NSNotificationCenter *workspaceCenter =
      [[NSWorkspace sharedWorkspace] notificationCenter];
  [workspaceCenter addObserver:self
                      selector:@selector(_sessionDidUnlock:)
                          name:NSWorkspaceSessionDidBecomeActiveNotification
                        object:nil];
  [workspaceCenter addObserver:self
                      selector:@selector(_sessionDidLock:)
                          name:NSWorkspaceSessionDidResignActiveNotification
                        object:nil];

  // Launch stands in for login: this process starts with the session when it
  // is the selected input source.
  [self _scheduleSecureInputCheckAfterDelay:kChiaKeySecureInputFirstCheckDelay];
}

- (void)applicationDidFinishLaunching:(NSNotification *)aNotification {
  [[NSAppleEventManager sharedAppleEventManager]
      setEventHandler:self
          andSelector:@selector(handleIncomingURL:withReplyEvent:)
        forEventClass:kInternetEventClass
           andEventID:kAEGetURL];

  [self _startObservingPhraseEditor];
  [self _startObservingPreferencesRequests];
  [self _runLexiconPackageToolIfNeeded];
  [self _runApplicationUpdateCheckIfNeeded];
  [self _startAutoUpdateCheckTimer];
  [self _startWatchingSecureInput];
}

@end
