// [AUTO_HEADER]

#import <Cocoa/Cocoa.h>

#import "CVAboutController.h"
#import "CVHorizontalCandidateController.h"
#import "CVInputMethodToggleWindowController.h"
#import "CVPlainTextCandidateController.h"
#import "CVSearchController.h"
#import "CVSecureInputWarningController.h"
#import "CVSymbolController.h"
#import "CVToolTipController.h"
#import "CVVerticalCandidateController.h"
#import "ChiaKeyInputMethodProcessLifecycle.h"
#import "ChiaKeySecureInputWatch.h"
#import "OpenVanillaLoader.h"

@interface CVApplicationController
    : NSObject <NSApplicationDelegate> {
  CVPlainTextCandidateController *_plainTextCandidateController;
  CVVerticalCandidateController *_verticalCandidateController;
  CVHorizontalCandidateController *_horizontalCandidateController;
  CVSearchController *_searchController;
  CVSymbolController *_symbolController;
  CVToolTipController *_tooltipController;
  CVAboutController *_aboutController;
  CVInputMethodToggleWindowController *_inputMethodToggleWindowController;
  BOOL _controllersInitialized;
  float _candidateTextHeight;

  OpenVanillaLoader *_loader;

  // Phrase Editor coordination (see ChiaKeyUserPhraseCoordination.h)
  NSTimer *_userPhrasePollTimer;
  BOOL _observedEditorSessionActive;
  BOOL _phraseEditorRunning;
  NSDate *_lastSeenUserPhraseDirtyDate;

  // Re-arms the lexicon/application update checks while the IME process
  // stays resident, since applicationDidFinishLaunching only fires once
  // per process launch and this process can stay alive for weeks.
  NSTimer *_autoUpdateCheckTimer;

  // At most one reload runs at a time and none is dropped; a request that
  // cannot start waits for OVLBootDidFinishNotification or for the reload in
  // flight. See ChiaKeyInputMethodProcessLifecycle.h.
  ChiaKeyReloadQueue _reloadQueue;
  // See ChiaKeySecureInputWatch.h.
  ChiaKeySecureInputWatchPhase _secureInputWatchPhase;
  CVSecureInputWarningController *_secureInputWarningController;
  ChiaKeySecureInputLeakWatch _secureInputLeakWatch;

  // <lithoglyph>
  OVSQLiteConnection *_userPhraseDB;
  // </lithoglyph>
}
- (void)setLoader:(OpenVanillaLoader *)aLoader;
- (OpenVanillaLoader *)loader;
#pragma mark User Interface Controllers
- (CVVerticalCandidateController *)verticalCandidateController;
- (CVHorizontalCandidateController *)horizontalCandidateController;
- (CVPlainTextCandidateController *)plainTextCandidateController;
- (CVPlainTextCandidateController *)loadedPlainTextCandidateController;
- (CVVerticalCandidateController *)loadedVerticalCandidateController;
- (CVHorizontalCandidateController *)loadedHorizontalCandidateController;
// Applied to the candidate windows now loaded and to any loaded later.
- (void)setCandidateTextHeight:(float)height;
- (CVSymbolController *)loadedSymbolController;
- (CVToolTipController *)loadedTooltipController;
- (CVSearchController *)loadedSearchController;
- (CVInputMethodToggleWindowController *)loadedInputMethodToggleWindowController;
- (CVSymbolController *)symbolController;
- (CVToolTipController *)tooltipController;
- (CVSearchController *)searchController;
- (CVAboutController *)aboutController;
- (CVInputMethodToggleWindowController *)inputMethodToggleWindowController;

- (IBAction)showAboutWindow:(id)sender;
- (NSArray *)inputMethodsArray;
- (NSString *)primaryInputMethod;
- (NSArray *)dynamicallyLoadedModulePackageInfo;
// One small file read when nothing changed, so activation can afford it.
// A reload that is due waits for the keyboard to go quiet.
- (void)reloadIfLexiconPackageChanged;
// After Smart Mandarin commits text: the first Han text typed on a V2 lexicon
// retires the V1 lexicon an upgrade from 1.x left behind.
- (void)smartMandarinDidCommitText:(NSString *)text;
@end

@interface CVApplicationController (AppDelegate)
- (void)checkSecureInputLeakSoon;
@end
