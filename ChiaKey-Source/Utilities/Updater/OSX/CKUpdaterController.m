//
//  CKUpdaterController.m
//

#import "CKUpdaterController.h"

#import "ChiaKeyUpdateService.h"

static const NSInteger kCKUpdateSoakPeriodDays = 3;

// A window that covers an entire display, menu bar included, means the user is
// in full screen or presenting. Interrupting that with a modal update prompt
// is worse than waiting for the next check.
static BOOL CKFrontmostApplicationIsFullScreen(void) {
  NSRunningApplication *frontmost =
      [[NSWorkspace sharedWorkspace] frontmostApplication];
  if (!frontmost) return NO;

  pid_t frontmostPID = [frontmost processIdentifier];
  CFArrayRef windows = CGWindowListCopyWindowInfo(
      kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
      kCGNullWindowID);
  if (!windows) return NO;

  BOOL fullScreen = NO;
  for (NSDictionary *window in (NSArray *)windows) {
    if ([[window objectForKey:(NSString *)kCGWindowOwnerPID] intValue] !=
        frontmostPID)
      continue;
    if ([[window objectForKey:(NSString *)kCGWindowLayer] intValue] != 0)
      continue;

    CGRect bounds = CGRectZero;
    if (!CGRectMakeWithDictionaryRepresentation(
            (CFDictionaryRef)[window objectForKey:(NSString *)kCGWindowBounds],
            &bounds))
      continue;

    for (NSScreen *screen in [NSScreen screens]) {
      NSSize screenSize = [screen frame].size;
      if (fabs(bounds.size.width - screenSize.width) < 1.0 &&
          fabs(bounds.size.height - screenSize.height) < 1.0) {
        fullScreen = YES;
        break;
      }
    }
    if (fullScreen) break;
  }

  CFRelease(windows);
  return fullScreen;
}

@implementation CKUpdaterController

@synthesize userRequested = _userRequested;
@synthesize removesLeftoverCopies = _removesLeftoverCopies;

- (void)dealloc {
  [_service release];
  [_release release];
  [_progressWindow release];
  [super dealloc];
}

- (void)_quit {
  [NSApp terminate:nil];
}

- (void)_showErrorWithMessage:(NSString *)message {
  [NSApp activateIgnoringOtherApps:YES];

  NSAlert *alert = [[[NSAlert alloc] init] autorelease];
  [alert setAlertStyle:NSAlertStyleWarning];
  [alert setMessageText:NSLocalizedString(@"Update failed", nil)];
  [alert setInformativeText:[message length]
                                ? message
                                : NSLocalizedString(
                                      @"Please try again later, or download "
                                      @"the update manually.",
                                      nil)];
  [alert addButtonWithTitle:NSLocalizedString(@"OK", nil)];
  [alert runModal];
  [self _quit];
}

- (void)_showUpdatedAlert {
  [NSApp activateIgnoringOtherApps:YES];

  // Preferences may have installed a newer one meanwhile
  NSString *installed = [ChiaKeyUpdateService installedApplicationVersion];
  NSAlert *alert = [[[NSAlert alloc] init] autorelease];
  [alert setMessageText:[NSString
                            stringWithFormat:NSLocalizedString(
                                                 @"ChiaKey has been updated to %@.",
                                                 nil),
                                             [installed length]
                                                 ? installed
                                                 : [_release tag]]];
  [alert addButtonWithTitle:NSLocalizedString(@"OK", nil)];
  [alert runModal];
  [self _quit];
}

#pragma mark Leftover copies

- (void)_finishRemovingLeftoverCopiesWithError:(NSError *)error {
  // cancelling the password prompt is an answer, not a failure
  if ([error code] == -128) {
    [self _quit];
    return;
  }

  [NSApp activateIgnoringOtherApps:YES];
  NSAlert *alert = [[[NSAlert alloc] init] autorelease];
  if (error) {
    [alert setAlertStyle:NSAlertStyleWarning];
    [alert setMessageText:NSLocalizedString(
                              @"The other copy could not be removed", nil)];
    [alert setInformativeText:NSLocalizedString(
                                  @"Delete ChiaKey from /Library/Input Methods "
                                  @"in Finder, then log out and log back in.",
                                  nil)];
  } else {
    [alert setMessageText:NSLocalizedString(
                              @"The other copy has been removed", nil)];
    [alert setInformativeText:NSLocalizedString(
                                  @"Log out and log back in to finish. The "
                                  @"repeated entries in the input menu go away "
                                  @"after that.",
                                  nil)];
  }
  [alert addButtonWithTitle:NSLocalizedString(@"OK", nil)];
  [alert runModal];
  [self _quit];
}

- (void)_promptToRemoveLeftoverCopies {
  NSArray *copies = [ChiaKeyUpdateService leftoverSystemCopies];
  if (![copies count]) {
    [self _quit];
    return;
  }

  [NSApp activateIgnoringOtherApps:YES];
  NSAlert *alert = [[[NSAlert alloc] init] autorelease];
  [alert setMessageText:NSLocalizedString(
                            @"Another copy of ChiaKey is installed", nil)];
  [alert setInformativeText:
             NSLocalizedString(
                 @"There is another copy in /Library/Input Methods. With two "
                 @"copies, ChiaKey can appear many times in the input menu. "
                 @"Removing that copy needs an administrator password; your "
                 @"phrases and settings are kept. Other accounts on this Mac "
                 @"that use it will have to install ChiaKey themselves.",
                 nil)];
  [alert addButtonWithTitle:NSLocalizedString(@"Remove", nil)];
  [alert addButtonWithTitle:NSLocalizedString(@"Later", nil)];
  if ([alert runModal] != NSAlertFirstButtonReturn) {
    [self _quit];
    return;
  }

  dispatch_async(
      dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        NSError *error = nil;
        [_service removeSystemCopies:copies error:&error];
        [error retain];
        dispatch_async(dispatch_get_main_queue(), ^{
          [self _finishRemovingLeftoverCopiesWithError:[error autorelease]];
        });
      });
}

#pragma mark Progress window

- (NSString *)_downloadingText {
  return [NSString
      stringWithFormat:NSLocalizedString(@"Downloading ChiaKey %@…", nil),
                       [_release tag]];
}

- (void)_showProgressWindow {
  NSRect frame = NSMakeRect(0.0, 0.0, 380.0, 96.0);
  _progressWindow =
      [[NSWindow alloc] initWithContentRect:frame
                                  styleMask:NSWindowStyleMaskTitled
                                    backing:NSBackingStoreBuffered
                                      defer:NO];
  [_progressWindow setTitle:NSLocalizedString(@"ChiaKey Update", nil)];
  [_progressWindow center];

  NSView *contentView = [_progressWindow contentView];

  _progressLabel = [[[NSTextField alloc]
      initWithFrame:NSMakeRect(20.0, 56.0, 340.0, 20.0)] autorelease];
  [_progressLabel setBezeled:NO];
  [_progressLabel setDrawsBackground:NO];
  [_progressLabel setEditable:NO];
  [_progressLabel setSelectable:NO];
  [_progressLabel setStringValue:[self _downloadingText]];
  [contentView addSubview:_progressLabel];

  _progressIndicator = [[[NSProgressIndicator alloc]
      initWithFrame:NSMakeRect(20.0, 28.0, 340.0, 20.0)] autorelease];
  [_progressIndicator setStyle:NSProgressIndicatorStyleBar];
  [_progressIndicator setIndeterminate:YES];
  [_progressIndicator startAnimation:nil];
  [contentView addSubview:_progressIndicator];

  [NSApp activateIgnoringOtherApps:YES];
  [_progressWindow makeKeyAndOrderFront:nil];
}

- (void)_updateProgress:(double)fraction {
  if (fraction < 0.0) {
    [_progressIndicator setIndeterminate:YES];
    [_progressIndicator startAnimation:nil];
    [_progressLabel setStringValue:[self _downloadingText]];
    return;
  }

  if ([_progressIndicator isIndeterminate]) {
    [_progressIndicator stopAnimation:nil];
    [_progressIndicator setIndeterminate:NO];
    [_progressIndicator setMinValue:0.0];
    [_progressIndicator setMaxValue:1.0];
  }
  [_progressIndicator setDoubleValue:fraction];
  [_progressLabel
      setStringValue:[NSString stringWithFormat:@"%@ %d%%",
                                                [self _downloadingText],
                                                (int)(fraction * 100.0)]];
}

#pragma mark Install

- (void)_installPackageAtPath:(NSString *)path {
  [_progressLabel
      setStringValue:NSLocalizedString(@"Installing the update…", nil)];
  [_progressIndicator setIndeterminate:YES];
  [_progressIndicator startAnimation:nil];

  // The shared service installs to the domain the current install lives in
  // (per-user with no prompt, system-domain behind one admin prompt) and
  // returns an error carrying only a code; localize the message off that code.
  dispatch_async(
      dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        NSError *error = nil;
        BOOL installed = [_service installDownloadedPackageAtPath:path
                                                            error:&error];
        dispatch_async(dispatch_get_main_queue(), ^{
          if (!installed) {
            NSString *message =
                ([error code] == -128)
                    ? NSLocalizedString(@"Update cancelled.", nil)
                    : NSLocalizedString(
                          @"The installer could not complete the update. "
                          @"Please try again later, or download the update "
                          @"manually.",
                          nil);
            [_progressWindow orderOut:nil];
            [self _showErrorWithMessage:message];
            return;
          }
          // The progress window just vanishing left people unsure it worked.
          [_progressWindow orderOut:nil];
          [self _showUpdatedAlert];
        });
      });
}

- (void)_downloadAndInstall {
  [self _showProgressWindow];

  [_service downloadPackageForRelease:_release
      progress:^(double fraction) {
        [self _updateProgress:fraction];
      }
      completion:^(NSString *path, NSError *error) {
        if (error || ![path length]) {
          [_progressWindow orderOut:nil];
          [self _showErrorWithMessage:[error localizedDescription]];
          return;
        }
        [self _installPackageAtPath:path];
      }];
}

#pragma mark Prompt

static const CGFloat kCKPromptTextWidth = 420.0;

static void CKPinSize(NSView *view, CGFloat width, CGFloat height) {
  [view setTranslatesAutoresizingMaskIntoConstraints:NO];
  [[[view widthAnchor] constraintEqualToConstant:width] setActive:YES];
  if (height > 0.0)
    [[[view heightAnchor] constraintEqualToConstant:height] setActive:YES];
}

- (NSView *)_releaseNotesViewWithText:(NSString *)notes {
  const CGFloat notesHeight = 180.0;
  const CGFloat labelHeight = 22.0;
  NSView *container = [[[NSView alloc]
      initWithFrame:NSMakeRect(0.0, 0.0, kCKPromptTextWidth,
                               notesHeight + labelHeight)] autorelease];

  NSTextField *label = [NSTextField
      labelWithString:NSLocalizedString(@"What's New", nil)];
  [label setFont:[NSFont boldSystemFontOfSize:[NSFont smallSystemFontSize]]];
  // Labels inset text by 2pt; pull back to line up with the box.
  [label setFrame:NSMakeRect(-2.0, notesHeight + 4.0, kCKPromptTextWidth,
                             labelHeight - 4.0)];
  [container addSubview:label];

  NSScrollView *scrollView = [[[NSScrollView alloc]
      initWithFrame:NSMakeRect(0.0, 0.0, kCKPromptTextWidth, notesHeight)]
      autorelease];
  [scrollView setHasVerticalScroller:YES];
  [scrollView setBorderType:NSBezelBorder];
  [scrollView setAutohidesScrollers:YES];

  NSSize contentSize = [scrollView contentSize];
  NSTextView *textView = [[[NSTextView alloc]
      initWithFrame:NSMakeRect(0.0, 0.0, contentSize.width,
                               contentSize.height)] autorelease];
  [textView setEditable:NO];
  [textView setSelectable:YES];
  [textView setRichText:NO];
  [textView setTextContainerInset:NSMakeSize(4.0, 6.0)];
  [textView setFont:[NSFont systemFontOfSize:[NSFont smallSystemFontSize]]];
  [textView setTextColor:[NSColor textColor]];
  [textView setVerticallyResizable:YES];
  [textView setHorizontallyResizable:NO];
  [textView setAutoresizingMask:NSViewWidthSizable];
  [[textView textContainer] setWidthTracksTextView:YES];
  [textView setString:notes];

  [scrollView setDocumentView:textView];
  [container addSubview:scrollView];
  CKPinSize(container, kCKPromptTextWidth, notesHeight + labelHeight);
  return container;
}

// Without fetched notes, still offer a way to read them before updating.
- (NSView *)_releaseLinkViewWithURL:(NSString *)releaseURL {
  NSURL *url = [releaseURL length] ? [NSURL URLWithString:releaseURL] : nil;
  if (!url) return nil;

  // NSTextView follows links on the first click; NSTextField needs focus first.
  NSTextView *link = [[[NSTextView alloc]
      initWithFrame:NSMakeRect(0.0, 0.0, kCKPromptTextWidth, 18.0)]
      autorelease];
  [link setEditable:NO];
  [link setSelectable:YES];
  [link setDrawsBackground:NO];
  [link setTextContainerInset:NSZeroSize];
  [[link textContainer] setLineFragmentPadding:0.0];
  NSDictionary *attributes = [NSDictionary dictionaryWithObjectsAndKeys:
      url, NSLinkAttributeName,
      [NSFont systemFontOfSize:[NSFont smallSystemFontSize]],
      NSFontAttributeName, nil];
  [[link textStorage]
      setAttributedString:[[[NSAttributedString alloc]
                              initWithString:NSLocalizedString(
                                                 @"View release notes", nil)
                                  attributes:attributes] autorelease]];
  CKPinSize(link, kCKPromptTextWidth, 18.0);
  return link;
}

- (void)_promptButtonPressed:(NSButton *)sender {
  [NSApp stopModalWithCode:[sender tag]];
}

- (NSButton *)_promptButtonWithTitle:(NSString *)title
                                 tag:(NSModalResponse)tag {
  NSButton *button = [NSButton buttonWithTitle:title
                                        target:self
                                        action:@selector(_promptButtonPressed:)];
  [button setTag:tag];
  return button;
}

// NSAlert stacks three buttons vertically on current macOS; mirror Sparkle.
- (NSWindow *)_promptWindowWithNotes:(NSString *)notes {
  NSTextField *title = [NSTextField
      labelWithString:[NSString
                          stringWithFormat:NSLocalizedString(
                                               @"ChiaKey %@ is available", nil),
                                           [_release tag]]];
  [title setFont:[NSFont boldSystemFontOfSize:[NSFont systemFontSize]]];

  NSTextField *info = [NSTextField
      wrappingLabelWithString:
          [NSString
              stringWithFormat:
                  NSLocalizedString(
                      @"You are using %@. Updating restarts the input "
                      @"method, so finish what you are typing first.",
                      nil),
                  [ChiaKeyUpdateService installedApplicationVersion]]];
  [info setFont:[NSFont systemFontOfSize:[NSFont smallSystemFontSize]]];
  [info setPreferredMaxLayoutWidth:kCKPromptTextWidth];
  CKPinSize(info, kCKPromptTextWidth, 0.0);

  NSButton *update =
      [self _promptButtonWithTitle:NSLocalizedString(@"Update", nil)
                               tag:NSAlertFirstButtonReturn];
  [update setKeyEquivalent:@"\r"];
  NSButton *skip =
      [self _promptButtonWithTitle:NSLocalizedString(@"Skip This Version", nil)
                               tag:NSAlertSecondButtonReturn];
  NSButton *later =
      [self _promptButtonWithTitle:NSLocalizedString(@"Later", nil)
                               tag:NSAlertThirdButtonReturn];
  [later setKeyEquivalent:@"\033"];

  NSStackView *buttons = [[[NSStackView alloc] init] autorelease];
  [buttons addView:skip inGravity:NSStackViewGravityLeading];
  [buttons addView:later inGravity:NSStackViewGravityTrailing];
  [buttons addView:update inGravity:NSStackViewGravityTrailing];
  CKPinSize(buttons, kCKPromptTextWidth, 0.0);

  NSMutableArray *rows =
      [NSMutableArray arrayWithObjects:title, info, nil];
  NSView *notesView = [notes length]
                          ? [self _releaseNotesViewWithText:notes]
                          : [self _releaseLinkViewWithURL:[_release releaseURL]];
  if (notesView) [rows addObject:notesView];
  [rows addObject:buttons];

  NSStackView *column = [NSStackView stackViewWithViews:rows];
  [column setOrientation:NSUserInterfaceLayoutOrientationVertical];
  [column setAlignment:NSLayoutAttributeLeading];
  [column setSpacing:6.0];
  [column setCustomSpacing:12.0 afterView:info];
  if (notesView) [column setCustomSpacing:18.0 afterView:notesView];

  NSImageView *icon = [NSImageView
      imageViewWithImage:[NSApp applicationIconImage]];
  CKPinSize(icon, 64.0, 64.0);

  // A top-aligned stack's bottom inset is not enforced, so pin edges directly.
  NSView *root = [[[NSView alloc] initWithFrame:NSZeroRect] autorelease];
  [column setTranslatesAutoresizingMaskIntoConstraints:NO];
  [root addSubview:icon];
  [root addSubview:column];
  [NSLayoutConstraint activateConstraints:[NSArray arrayWithObjects:
      [[icon leadingAnchor] constraintEqualToAnchor:[root leadingAnchor]
                                           constant:20.0],
      [[icon topAnchor] constraintEqualToAnchor:[root topAnchor] constant:20.0],
      [[column leadingAnchor] constraintEqualToAnchor:[icon trailingAnchor]
                                             constant:16.0],
      [[column topAnchor] constraintEqualToAnchor:[root topAnchor]
                                         constant:20.0],
      [[root trailingAnchor] constraintEqualToAnchor:[column trailingAnchor]
                                            constant:20.0],
      [[root bottomAnchor] constraintEqualToAnchor:[column bottomAnchor]
                                          constant:20.0],
      nil]];

  NSWindow *window =
      [[[NSWindow alloc] initWithContentRect:NSZeroRect
                                   styleMask:NSWindowStyleMaskTitled
                                     backing:NSBackingStoreBuffered
                                       defer:NO] autorelease];
  [window setReleasedWhenClosed:NO];
  [window setTitle:NSLocalizedString(@"ChiaKey Update", nil)];
  [window setContentView:root];
  [window setContentSize:[root fittingSize]];

  [window setDefaultButtonCell:[update cell]];
  [window center];
  return window;
}

- (void)_promptForReleaseWithNotes:(NSString *)notes {
  [NSApp activateIgnoringOtherApps:YES];

  NSWindow *window = [self _promptWindowWithNotes:notes];
  [window makeKeyAndOrderFront:nil];
  // Otherwise the notes text view takes focus and swallows Return.
  [window makeFirstResponder:nil];
  NSModalResponse response = [NSApp runModalForWindow:window];
  [window orderOut:nil];

  if (response == NSAlertFirstButtonReturn) {
    [self _downloadAndInstall];
    return;
  }
  if (response == NSAlertSecondButtonReturn) {
    [_service skipVersion:[_release tag]];
  }

  [self _quit];
}

#pragma mark NSApplicationDelegate

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
  _service = [[ChiaKeyUpdateService alloc] init];

  if (_removesLeftoverCopies) {
    [self _promptToRemoveLeftoverCopies];
    return;
  }

  // From the shared suite: the toggle is set by the Preferences app, whose
  // own defaults domain this background app cannot see.
  BOOL includeBeta = [[[[[NSUserDefaults alloc]
      initWithSuiteName:ChiaKeyUpdateSharedDefaultsSuiteName] autorelease]
      objectForKey:ChiaKeyIncludeBetaReleasesDefaultsKey] boolValue];

  [_service fetchLatestReleaseIncludingBeta:includeBeta
                                 completion:^(ChiaKeyUpdateRelease *release,
                                              NSError *error) {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (error || !release) {
        // An automatic run stays silent: a failed check is not the user's
        // problem, and the next one is at most a day away.
        if (_userRequested) {
          [self _showErrorWithMessage:[error localizedDescription]];
          return;
        }
        [self _quit];
        return;
      }

      // Without a known installed version there is nothing to compare against,
      // and prompting anyway would offer "updates" to people already ahead.
      NSString *installed = [ChiaKeyUpdateService installedApplicationVersion];
      if (![installed length]) {
        if (_userRequested) {
          [self _showErrorWithMessage:
                    NSLocalizedString(@"Unable to determine the installed "
                                      @"ChiaKey version.",
                                      nil)];
          return;
        }
        [self _quit];
        return;
      }
      if ([ChiaKeyUpdateService compareVersion:installed
                                     toVersion:[release tag]] !=
          NSOrderedAscending) {
        [self _quit];
        return;
      }
      if (![[release packageURL] length]) {
        [self _quit];
        return;
      }

      if (!_userRequested) {
        if ([_service isVersionSkipped:[release tag]]) {
          [self _quit];
          return;
        }
        if (![_service release:release hasSettledForDays:kCKUpdateSoakPeriodDays]) {
          [self _quit];
          return;
        }
        if (CKFrontmostApplicationIsFullScreen()) {
          [self _quit];
          return;
        }
        // Another logged-in user is already handling this update; two admin
        // prompts for the same machine-wide install helps nobody.
        if (![_service acquireInstallLock]) {
          [self _quit];
          return;
        }
      }

      _release = [release retain];
      [_service fetchReleaseNotesForRelease:release
                                 completion:^(NSString *notes) {
        dispatch_async(dispatch_get_main_queue(), ^{
          // The notes fetch can take seconds; a presentation may have started meanwhile.
          if (!_userRequested && CKFrontmostApplicationIsFullScreen()) {
            [self _quit];
            return;
          }
          [self _promptForReleaseWithNotes:notes];
        });
      }];
    });
  }];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
  // the password prompt belongs to osascript, so no window of ours is open
  return !_removesLeftoverCopies;
}

@end
