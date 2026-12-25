/*
Copyright (c) 2012, Yahoo! Inc.  All rights reserved.
Copyrights licensed under the New BSD License. See the accompanying LICENSE
file for terms.
*/
// [AUTO_HEADER]

#import "TakaoUpdate.h"

#include <unistd.h>

#import "ChiaKeyUpdateService.h"
#import "TakaoHelper.h"

static NSString *const ChiaKeyApplicationLatestReleaseURLDefaultsKey =
    @"ChiaKeyLatestApplicationReleaseURL";
static NSString *const ChiaKeyApplicationLatestPackageNameDefaultsKey =
    @"ChiaKeyLatestApplicationPackageName";
static NSString *const ChiaKeyApplicationLatestPackageSHA256DefaultsKey =
    @"ChiaKeyLatestApplicationPackageSHA256";
static NSString *const ChiaKeyApplicationLatestPackageURLDefaultsKey =
    @"ChiaKeyLatestApplicationPackageURL";
static NSString *const ChiaKeyLatestApplicationDefaultsKey =
    @"ChiaKeyLatestApplicationVersion";
static NSString *const ChiaKeyLatestApplicationCheckDefaultsKey =
    @"ChiaKeyLatestApplicationCheck";

static NSString *const ChiaKeyLexiconAutoUpdateEnabledPreferenceKey =
    @"ShouldAutoUpdateLexicon";
static NSString *const ChiaKeyApplicationAutoUpdateEnabledPreferenceKey =
    @"ShouldAutoUpdateApplication";

@implementation TakaoUpdate

- (void)dealloc {
  [_availableApplicationRelease release];
  [_updateService release];
  [super dealloc];
}

- (ChiaKeyUpdateService *)_updateService {
  if (!_updateService) _updateService = [[ChiaKeyUpdateService alloc] init];
  return _updateService;
}

- (ChiaKeyUpdateRelease *)_availableRelease {
  return (ChiaKeyUpdateRelease *)_availableApplicationRelease;
}

- (NSString *)_lexiconPackageRoot {
  NSArray *paths = NSSearchPathForDirectoriesInDomains(
      NSApplicationSupportDirectory, NSUserDomainMask, YES);
  NSString *basePath =
      ([paths count] > 0) ? [paths objectAtIndex:0] : NSTemporaryDirectory();
  return [basePath stringByAppendingPathComponent:@"ChiaKey/LexiconV2"];
}

- (NSString *)_runningDatabaseVersion {
  // The status file may be stale when the IME is not running; only trust it
  // as the "running" version while the process exists.
  if (!ChiaKeyIMEIsRunning()) return nil;

  NSString *version = [ChiaKeyReadServiceStatus()
      objectForKey:ChiaKeyStatusDatabaseVersionKey];
  return [version length] ? version : nil;
}

// First capture of the pattern in what the tool's status command prints.
- (NSString *)_capture:(NSString *)pattern in:(NSString *)output {
  NSRegularExpression *expression = [NSRegularExpression
      regularExpressionWithPattern:pattern
                           options:NSRegularExpressionAnchorsMatchLines
                             error:NULL];
  NSTextCheckingResult *match =
      [expression firstMatchInString:output
                             options:0
                               range:NSMakeRange(0, [output length])];
  return match ? [output substringWithRange:[match rangeAtIndex:1]] : nil;
}

- (NSString *)_lexiconPackageStatus {
  NSString *tool = [self _lexiconPackageToolPath];
  if (!tool) return @"";
  NSTask *task = [[[NSTask alloc] init] autorelease];
  NSPipe *pipe = [NSPipe pipe];
  [task setLaunchPath:tool];
  [task setArguments:@[ @"status", @"--root", [self _lexiconPackageRoot] ]];
  [task setStandardOutput:pipe];
  [task setStandardError:[NSFileHandle fileHandleWithNullDevice]];
  @try {
    [task launch];
  } @catch (NSException *exception) {
    return @"";
  }
  NSData *data = [[pipe fileHandleForReading] readDataToEndOfFile];
  [task waitUntilExit];
  NSString *output =
      [[[NSString alloc] initWithData:data
                             encoding:NSUTF8StringEncoding] autorelease];
  return output ? output : @"";
}

- (NSString *)_currentApplicationVersion {
  return [ChiaKeyUpdateService releaseVersionOfBundle:[NSBundle mainBundle]];
}

- (NSString *)_displayString:(NSString *)string fallback:(NSString *)fallback {
  return [string length] ? string : fallback;
}

- (NSString *)_formatDate:(NSDate *)date {
  NSDateFormatter *formatter = [[[NSDateFormatter alloc] init] autorelease];
  [formatter setDateFormat:@"yyyy-MM-dd HH:mm"];
  return [formatter stringFromDate:date];
}

- (NSComparisonResult)_compareVersion:(NSString *)lhs toVersion:(NSString *)rhs {
  return [ChiaKeyUpdateService compareVersion:lhs toVersion:rhs];
}

- (BOOL)_isApplicationBusy {
  return ![_applicationProgressIndicator isHidden];
}

- (BOOL)_isLexiconBusy {
  return ![_lexiconProgressIndicator isHidden];
}

- (void)_refreshApplicationInstallButton {
  ChiaKeyUpdateRelease *release = [self _availableRelease];
  BOOL hasAvailablePackage =
      [[release tag] length] > 0 && [[release packageURL] length] > 0;
  [_applicationInstallButton setHidden:!hasAvailablePackage];
  [_applicationInstallButton setEnabled:hasAvailablePackage &&
                                        ![self _isApplicationBusy]];
}

- (void)_setAvailableRelease:(ChiaKeyUpdateRelease *)release {
  if (_availableApplicationRelease != release) {
    [_availableApplicationRelease release];
    _availableApplicationRelease = [release retain];
  }
  [self _refreshApplicationInstallButton];
}

- (void)_setApplicationBusy:(BOOL)busy {
  if (busy) {
    [_applicationProgressIndicator startAnimation:self];
    [_applicationProgressIndicator setHidden:NO];
  } else {
    [_applicationProgressIndicator stopAnimation:self];
    [_applicationProgressIndicator setHidden:YES];
  }

  [_applicationCheckButton setEnabled:!busy];
  [_applicationIncludeBetaCheckBox setEnabled:!busy];
  [_applicationAutoUpdateCheckBox setEnabled:!busy];
  [self _refreshApplicationInstallButton];
}

// A negative fraction means the size is unknown, or nothing is downloading.
- (void)_showDownloadProgress:(double)fraction {
  BOOL known = fraction >= 0.0;
  if (known) {
    [_applicationProgressIndicator stopAnimation:self];
    [_applicationProgressIndicator setIndeterminate:NO];
    [_applicationProgressIndicator setMinValue:0.0];
    [_applicationProgressIndicator setMaxValue:1.0];
    [_applicationProgressIndicator setDoubleValue:fraction];
    [_applicationInstallButton
        setTitle:[NSString stringWithFormat:LFLSTR(@"Downloading %d%%"),
                                            (int)(fraction * 100.0)]];
    return;
  }
  [_applicationProgressIndicator setIndeterminate:YES];
  if ([self _isApplicationBusy])
    [_applicationProgressIndicator startAnimation:self];
  [_applicationInstallButton setTitle:LFLSTR(@"Download & Install")];
}

- (void)_setLexiconBusy:(BOOL)busy {
  if (busy) {
    [_lexiconProgressIndicator startAnimation:self];
    [_lexiconProgressIndicator setHidden:NO];
  } else {
    [_lexiconProgressIndicator stopAnimation:self];
    [_lexiconProgressIndicator setHidden:YES];
  }

  [_lexiconCheckButton setEnabled:!busy];
  [_lexiconAutoUpdateCheckBox setEnabled:!busy];
}

// These live in the shared ChiaKey plist rather than NSUserDefaults because
// the IME reads them from its own process to decide whether to check at all.
- (BOOL)_isGlobalPreferenceEnabled:(NSString *)key {
  NSDictionary *preferences =
      [NSDictionary dictionaryWithContentsOfFile:
                        [TakaoHelper plistFilePath:PLIST_GLOBAL_FILENAME]];
  NSString *value = [preferences objectForKey:key];
  if (![value length]) return YES;

  return [value isEqualToString:@"true"];
}

- (void)_setGlobalPreference:(NSString *)key enabled:(BOOL)enabled {
  NSString *path = [TakaoHelper plistFilePath:PLIST_GLOBAL_FILENAME];
  NSMutableDictionary *preferences =
      [NSMutableDictionary dictionaryWithContentsOfFile:path];
  if (!preferences) preferences = [NSMutableDictionary dictionary];

  [preferences setObject:(enabled ? @"true" : @"false") forKey:key];
  [preferences writeToFile:path atomically:YES];
}

- (BOOL)_isAutomaticLexiconUpdateEnabled {
  return [self
      _isGlobalPreferenceEnabled:ChiaKeyLexiconAutoUpdateEnabledPreferenceKey];
}

- (void)_setAutomaticLexiconUpdateEnabled:(BOOL)enabled {
  [self _setGlobalPreference:ChiaKeyLexiconAutoUpdateEnabledPreferenceKey
                     enabled:enabled];
}

- (void)_getApplicationVersionInfo {
  NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
  NSString *currentVersion = [self _currentApplicationVersion];
  NSString *latestVersion =
      [defaults stringForKey:ChiaKeyLatestApplicationDefaultsKey];
  NSString *latestCheck =
      [defaults stringForKey:ChiaKeyLatestApplicationCheckDefaultsKey];

  [_applicationCurrentVersionTextField
      setStringValue:[self _displayString:currentVersion
                                  fallback:LFLSTR(@"Unknown")]];
  [_applicationLatestVersionTextField
      setStringValue:[self _displayString:latestVersion
                                  fallback:LFLSTR(@"Not checked yet")]];
  [_applicationLatestCheckTextField
      setStringValue:[self _displayString:latestCheck
                                  fallback:LFLSTR(@"Not checked yet")]];
}

- (void)_getLexiconVersionInfo {
  NSString *status = [self _lexiconPackageStatus];
  // the running input method takes a while to load a package just installed
  NSString *currentVersion =
      [self _capture:@"\\(version ([^)]+)\\)" in:status];
  if (!currentVersion) currentVersion = [self _runningDatabaseVersion];
  NSString *checked = [self _capture:@"^checked (\\d+)" in:status];
  NSString *latestCheck =
      checked ? [self _formatDate:[NSDate dateWithTimeIntervalSince1970:
                                              [checked doubleValue]]]
              : nil;
  NSString *latestVersion = [self _capture:@"^latest (\\S+)" in:status];

  [_lexiconCurrentVersionTextField
      setStringValue:[self _displayString:currentVersion
                                  fallback:LFLSTR(@"No lexicon installed")]];
  [_lexiconLatestVersionTextField
      setStringValue:[self _displayString:latestVersion
                                  fallback:LFLSTR(@"Not checked yet")]];
  [_lexiconLatestCheckTextField
      setStringValue:[self _displayString:latestCheck
                                  fallback:LFLSTR(@"Not checked yet")]];
}

- (void)_getVersionInfo {
  [self _getApplicationVersionInfo];
  [self _getLexiconVersionInfo];
}

- (void)awakeFromNib {
  [_applicationProgressIndicator setHidden:YES];
  [_lexiconProgressIndicator setHidden:YES];
  [_applicationIncludeBetaCheckBox setIntValue:[self _includeBetaReleases]];
  [_applicationAutoUpdateCheckBox
      setIntValue:[self _isGlobalPreferenceEnabled:
                            ChiaKeyApplicationAutoUpdateEnabledPreferenceKey]];
  [_lexiconAutoUpdateCheckBox
      setIntValue:[self _isAutomaticLexiconUpdateEnabled]];
  [self _setAvailableRelease:nil];
  [self _getVersionInfo];
  [self _setApplicationBusy:NO];
  [self _setLexiconBusy:NO];
}

- (NSString *)_bundledScriptNamed:(NSString *)name {
  NSString *preferencesPath = [[NSBundle mainBundle] bundlePath];
  NSString *sharedSupportPath =
      [preferencesPath stringByDeletingLastPathComponent];
  NSString *contentsPath = [sharedSupportPath stringByDeletingLastPathComponent];
  NSString *resourcesPath =
      [contentsPath stringByAppendingPathComponent:@"Resources"];

  NSString *scriptPath = [[resourcesPath
      stringByAppendingPathComponent:@"Scripts"]
      stringByAppendingPathComponent:name];
  if ([[NSFileManager defaultManager] fileExistsAtPath:scriptPath])
    return scriptPath;

  scriptPath = [resourcesPath stringByAppendingPathComponent:name];
  if ([[NSFileManager defaultManager] fileExistsAtPath:scriptPath])
    return scriptPath;

  return nil;
}

// Missing only from a broken or hand-assembled app bundle.
- (NSString *)_lexiconPackageToolPath {
  NSString *contentsPath = [[[[NSBundle mainBundle] bundlePath]
      stringByDeletingLastPathComponent] stringByDeletingLastPathComponent];
  NSString *tool =
      [contentsPath stringByAppendingPathComponent:@"MacOS/LexiconPackageTool"];
  return [[NSFileManager defaultManager] isExecutableFileAtPath:tool] ? tool
                                                                      : nil;
}

// A button press checks now; the automatic check on showing the pane keeps
// the tool's daily throttle. Either way the tool installs what it finds and
// tells the input method to reload.
- (void)_runLexiconPackageToolShowingAlerts:(BOOL)showAlerts {
  NSString *tool = [self _lexiconPackageToolPath];
  NSString *contentsPath = [[tool stringByDeletingLastPathComponent]
      stringByDeletingLastPathComponent];
  NSString *resources =
      [contentsPath stringByAppendingPathComponent:@"Resources"];
  NSString *bundled = [resources stringByAppendingPathComponent:@"LexiconV2"];
  NSString *root = [self _lexiconPackageRoot];
  NSString *scratch = [NSTemporaryDirectory()
      stringByAppendingPathComponent:@"ChiaKeyLexiconProbes"];
  [[NSFileManager defaultManager] createDirectoryAtPath:scratch
                            withIntermediateDirectories:YES
                                             attributes:nil
                                                  error:NULL];
  BOOL hasBundle = [[NSFileManager defaultManager]
      fileExistsAtPath:[bundled stringByAppendingPathComponent:@"manifest.json"]];
  NSMutableArray *arguments;
  if (!showAlerts && ![self _isAutomaticLexiconUpdateEnabled]) {
    // opening the pane must not download for a user who turned updates off
    if (!hasBundle) return;
    arguments = [NSMutableArray arrayWithArray:@[
      @"install-bundled", @"--root", root, @"--from", bundled, @"--resources",
      resources, @"--scratch", scratch
    ]];
  } else {
    arguments = [NSMutableArray arrayWithArray:@[
      @"update", @"--root", root, @"--resources", resources, @"--scratch",
      scratch, @"--min-interval", showAlerts ? @"0" : @"72000",
      @"--max-delay", @"0"
    ]];
    // the same number the input method's own checks send
    NSString *version =
        [[NSBundle mainBundle] objectForInfoDictionaryKey:@"CFBundleVersion"];
    if ([version length])
      [arguments addObjectsFromArray:@[ @"--app-version", version ]];
    if (hasBundle) [arguments addObjectsFromArray:@[ @"--bundled", bundled ]];
  }
  [self _setLexiconBusy:YES];
  dispatch_async(dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
    NSTask *task = [[[NSTask alloc] init] autorelease];
    NSPipe *pipe = [NSPipe pipe];
    [task setLaunchPath:tool];
    [task setArguments:arguments];
    [task setStandardOutput:pipe];
    [task setStandardError:pipe];
    int status = -1;
    NSString *output = nil;
    @try {
      [task launch];
      NSData *data = [[pipe fileHandleForReading] readDataToEndOfFile];
      [task waitUntilExit];
      status = [task terminationStatus];
      output = [[[NSString alloc] initWithData:data
                                      encoding:NSUTF8StringEncoding] autorelease];
    } @catch (NSException *exception) {
      output = [exception description];
    }
    NSString *message = [output copy];
    dispatch_async(dispatch_get_main_queue(), ^{
      [self _setLexiconBusy:NO];
      if (showAlerts) {
        // also after the bundled package was installed, which exits 0
        if (message &&
            [message rangeOfString:@"is not old enough yet"].location !=
                NSNotFound) {
          [self _showAlertWithTitle:LFLSTR(@"A newer lexicon is waiting")
                            message:LFLSTR(@"It was released less than three days ago and installs after that.")];
        } else if (status == 0) {
          [self _showAlertWithTitle:LFLSTR(@"Lexicon updated")
                            message:[self _displayString:message fallback:@""]];
        } else if (status == 3) {
          [self _showAlertWithTitle:LFLSTR(@"You are now using the newest version.")
                            message:LFLSTR(@"You need not to update your lexicon")];
        } else {
          [self _showAlertWithTitle:LFLSTR(@"Lexicon update failed")
                            message:[self _displayString:message
                                                fallback:LFLSTR(@"Unknown errors happened, please try again.")]];
        }
      }
      [self _getVersionInfo];
      [message release];
    });
  });
}

- (BOOL)_reloadOpenVanillaServer {
  if (!ChiaKeyIMEIsRunning()) return NO;
  ChiaKeyPostServiceNotification(ChiaKeyReloadRequestedNotification);
  return YES;
}

- (void)_showAlertWithTitle:(NSString *)title message:(NSString *)message {
  NSAlert *alert = [[[NSAlert alloc] init] autorelease];
  [alert setMessageText:title ? title : @""];
  [alert setInformativeText:message ? message : @""];
  [alert addButtonWithTitle:LFLSTR(@"OK")];
  [alert beginSheetModalForWindow:_window completionHandler:nil];
}

- (void)_storeOrClear:(NSString *)value forKey:(NSString *)key {
  NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
  if ([value length]) {
    [defaults setObject:value forKey:key];
  } else {
    [defaults removeObjectForKey:key];
  }
}

- (void)_handleLatestRelease:(ChiaKeyUpdateRelease *)release
                       error:(NSError *)error
                  showAlerts:(BOOL)showAlerts {
  NSString *checkTime = [self _formatDate:[NSDate date]];
  NSString *latestTag = [release tag];

  if ([latestTag length]) {
    NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
    [defaults setObject:latestTag forKey:ChiaKeyLatestApplicationDefaultsKey];
    [defaults setObject:checkTime
                 forKey:ChiaKeyLatestApplicationCheckDefaultsKey];
    if ([[release releaseURL] length]) {
      [defaults setObject:[release releaseURL]
                   forKey:ChiaKeyApplicationLatestReleaseURLDefaultsKey];
    }
    [self _storeOrClear:[release packageURL]
                 forKey:ChiaKeyApplicationLatestPackageURLDefaultsKey];
    [self _storeOrClear:[release packageName]
                 forKey:ChiaKeyApplicationLatestPackageNameDefaultsKey];
    [self _storeOrClear:[release packageSHA256]
                 forKey:ChiaKeyApplicationLatestPackageSHA256DefaultsKey];
    [defaults synchronize];
  }

  [self _setApplicationBusy:NO];

  if (![latestTag length]) {
    [self _setAvailableRelease:nil];
    if (showAlerts) {
      [self _showAlertWithTitle:LFLSTR(@"Unable to check for update via the Internet.")
                        message:[self _displayString:[error localizedDescription]
                                            fallback:LFLSTR(@"Please check your Internet connection and try again.")]];
    }
    [self _getVersionInfo];
    return;
  }

  NSString *currentVersion = [self _currentApplicationVersion];
  if ([currentVersion length] &&
      [self _compareVersion:currentVersion toVersion:latestTag] !=
          NSOrderedAscending) {
    [self _setAvailableRelease:nil];
    if (showAlerts) {
      [self _showAlertWithTitle:LFLSTR(@"You are now using the newest version.")
                        message:LFLSTR(@"You need not to update your software")];
    }
    [self _getVersionInfo];
    return;
  }

  [self _setAvailableRelease:release];
  [_applicationLatestVersionTextField setStringValue:latestTag];
  [_applicationLatestCheckTextField setStringValue:checkTime];

  if (!showAlerts) return;

  NSString *message = [NSString
      stringWithFormat:LFLSTR(@"Latest input method version: %@"), latestTag];
  if ([release prerelease]) {
    message = [message stringByAppendingFormat:@"\n%@",
                                           LFLSTR(@"This is a beta release.")];
  }
  if (![[release packageURL] length]) {
    message = [message stringByAppendingFormat:@"\n%@",
                                           LFLSTR(@"Input method package was not found in the release.")];
  }
  if ([[release releaseURL] length]) {
    message = [message stringByAppendingFormat:@"\n%@", [release releaseURL]];
  }

  [self _showAlertWithTitle:LFLSTR(@"A newer version is available.")
                    message:message];
  [self _getVersionInfo];
}

- (void)_checkApplicationUpdateShowingAlerts:(BOOL)showAlerts {
  if ([self _isApplicationBusy]) return;

  [self _setAvailableRelease:nil];
  [self _setApplicationBusy:YES];
  BOOL includeBeta = [_applicationIncludeBetaCheckBox intValue] == 1;

  [[self _updateService]
      fetchLatestReleaseIncludingBeta:includeBeta
                           completion:^(ChiaKeyUpdateRelease *release,
                                        NSError *error) {
                             dispatch_async(dispatch_get_main_queue(), ^{
                               [self _handleLatestRelease:release
                                                    error:error
                                               showAlerts:showAlerts];
                             });
                           }];
}

- (void)_checkLexiconUpdateShowingAlerts:(BOOL)showAlerts {
  if ([self _isLexiconBusy] || ![self _lexiconPackageToolPath]) return;
  [self _runLexiconPackageToolShowingAlerts:showAlerts];
}

- (void)_launchUninstallerPurging:(BOOL)purge {
  NSString *scriptPath = [self _bundledScriptNamed:@"uninstall.sh"];
  if (![scriptPath length]) {
    [self _showAlertWithTitle:LFLSTR(@"Unable to uninstall ChiaKey.")
                      message:LFLSTR(@"The uninstaller script was not found.")];
    return;
  }

  // The script deletes the bundle it ships in, so run a copy from a
  // temporary location and let it wait for this app to exit.
  NSString *tempPath = [NSTemporaryDirectory()
      stringByAppendingPathComponent:
          [NSString stringWithFormat:@"ChiaKey-uninstall-%d.sh",
                                     (int)getpid()]];
  NSFileManager *fileManager = [NSFileManager defaultManager];
  [fileManager removeItemAtPath:tempPath error:NULL];
  if (![fileManager copyItemAtPath:scriptPath toPath:tempPath error:NULL]) {
    [self _showAlertWithTitle:LFLSTR(@"Unable to uninstall ChiaKey.")
                      message:LFLSTR(@"The uninstaller script was not found.")];
    return;
  }

  NSMutableArray *arguments = [NSMutableArray
      arrayWithObjects:tempPath, @"--wait-pid",
                       [NSString stringWithFormat:@"%d", (int)getpid()],
                       @"--show-completion-alert", nil];
  if (purge) [arguments addObject:@"--purge"];

  NSTask *task = [[[NSTask alloc] init] autorelease];
  [task setLaunchPath:@"/bin/bash"];
  [task setArguments:arguments];
  @try {
    [task launch];
  } @catch (NSException *exception) {
    [self _showAlertWithTitle:LFLSTR(@"Unable to uninstall ChiaKey.")
                      message:[exception reason]];
    return;
  }

  [NSApp terminate:self];
}

- (IBAction)uninstallChiaKey:(id)sender {
  NSButton *purgeCheckbox = [[[NSButton alloc]
      initWithFrame:NSMakeRect(0, 0, 300, 18)] autorelease];
  [purgeCheckbox setButtonType:NSButtonTypeSwitch];
  [purgeCheckbox setTitle:LFLSTR(@"Also delete user phrases and settings")];
  [purgeCheckbox sizeToFit];

  NSAlert *alert = [[[NSAlert alloc] init] autorelease];
  [alert setAlertStyle:NSAlertStyleWarning];
  [alert setMessageText:LFLSTR(@"Uninstall ChiaKey?")];
  [alert setInformativeText:
             LFLSTR(@"ChiaKey will be removed from Input Sources and deleted. "
                    @"This window will close. Log out and back in to finish "
                    @"the removal.")];
  [alert setAccessoryView:purgeCheckbox];
  [alert addButtonWithTitle:LFLSTR(@"Uninstall")];
  [alert addButtonWithTitle:LFLSTR(@"Cancel")];

  [alert beginSheetModalForWindow:_window
                completionHandler:^(NSModalResponse response) {
                  if (response != NSAlertFirstButtonReturn) return;
                  BOOL purge =
                      [purgeCheckbox state] == NSControlStateValueOn;
                  [self _launchUninstallerPurging:purge];
                }];
}

- (void)updatePaneDidBecomeActive {
  if (_didAutoCheckOnShow) return;
  _didAutoCheckOnShow = YES;
  [self _checkApplicationUpdateShowingAlerts:NO];
  [self _checkLexiconUpdateShowingAlerts:NO];
}

#pragma mark Interface Builder actions

- (IBAction)checkApplicationUpdateNow:(id)sender {
  [self _checkApplicationUpdateShowingAlerts:YES];
}

- (IBAction)checkLexiconUpdateNow:(id)sender {
  [self _checkLexiconUpdateShowingAlerts:YES];
}

- (IBAction)installApplicationUpdate:(id)sender {
  if ([self _isApplicationBusy]) return;

  ChiaKeyUpdateRelease *release =
      [[[self _availableRelease] retain] autorelease];
  if (![[release packageURL] length]) {
    [self _showAlertWithTitle:LFLSTR(@"No input method update selected")
                      message:LFLSTR(@"Please check for input method updates first.")];
    return;
  }

  [self _setApplicationBusy:YES];
  [[self _updateService] downloadPackageForRelease:release
      progress:^(double fraction) {
        [self _showDownloadProgress:fraction];
      }
      completion:^(NSString *path, NSError *error) {
        [self _showDownloadProgress:-1.0];
        if (error || ![path length]) {
          [self _setApplicationBusy:NO];
          [self _showAlertWithTitle:LFLSTR(@"Unable to download input method update.")
                            message:[self _displayString:[error localizedDescription]
                                                fallback:LFLSTR(@"Please check your Internet connection and try again.")]];
          return;
        }

        // Install to the domain the current install lives in — same target
        // logic as the background updater — rather than handing the package to
        // Installer.app, whose per-user-only GUI would leave a legacy
        // system-domain install behind as a duplicate.
        dispatch_async(
            dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
              NSError *installError = nil;
              BOOL installed =
                  [[self _updateService] installDownloadedPackageAtPath:path
                                                                  error:&installError];
              NSInteger code = [installError code];
              dispatch_async(dispatch_get_main_queue(), ^{
                [self _setApplicationBusy:NO];
                if (installed) {
                  [self _setAvailableRelease:nil];
                  [self _showAlertWithTitle:LFLSTR(@"Input method updated")
                                    message:LFLSTR(@"ChiaKey has been updated.")];
                  [self _getVersionInfo];
                  return;
                }
                // -128 is a user-cancelled admin prompt: no error to report.
                if (code == -128) return;
                [self _showAlertWithTitle:LFLSTR(@"Input method update failed")
                                  message:LFLSTR(@"Unknown errors happened, please try again.")];
              });
            });
      }];
}

- (IBAction)toggleAutomaticApplicationUpdates:(id)sender {
  [self _setGlobalPreference:ChiaKeyApplicationAutoUpdateEnabledPreferenceKey
                     enabled:([_applicationAutoUpdateCheckBox intValue] == 1)];
}

// Through the shared suite: the background Updater reads this too, and a
// value written to this app's own defaults would never reach it.
- (NSUserDefaults *)_updateSharedDefaults {
  return [[[NSUserDefaults alloc]
      initWithSuiteName:ChiaKeyUpdateSharedDefaultsSuiteName] autorelease];
}

- (BOOL)_includeBetaReleases {
  NSUserDefaults *shared = [self _updateSharedDefaults];
  id value = [shared objectForKey:ChiaKeyIncludeBetaReleasesDefaultsKey];
  if (value) return [value boolValue];

  // The toggle used to live in this app's own defaults; carry an opt-in over.
  BOOL legacy = [[NSUserDefaults standardUserDefaults]
      boolForKey:ChiaKeyIncludeBetaReleasesDefaultsKey];
  if (legacy) {
    [shared setBool:YES forKey:ChiaKeyIncludeBetaReleasesDefaultsKey];
    [shared synchronize];
  }
  return legacy;
}

- (IBAction)toggleIncludeBetaReleases:(id)sender {
  NSUserDefaults *defaults = [self _updateSharedDefaults];
  [defaults setBool:([_applicationIncludeBetaCheckBox intValue] == 1)
             forKey:ChiaKeyIncludeBetaReleasesDefaultsKey];
  [defaults synchronize];
  [self _setAvailableRelease:nil];
  _didAutoCheckOnShow = NO;
}

- (IBAction)toggleAutomaticLexiconUpdates:(id)sender {
  [self _setAutomaticLexiconUpdateEnabled:
            ([_lexiconAutoUpdateCheckBox intValue] == 1)];
}

@end
