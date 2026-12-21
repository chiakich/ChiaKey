// [AUTO_HEADER]

#import "OpenVanillaController.h"

#import <AudioToolbox/AudioToolbox.h>
#import <Carbon/Carbon.h>
#import <string.h>

#import "CVApplicationController.h"
#import "CVNotifyController.h"
#import "NSStringExtension.h"
#import "OVCTemporaryEnglishSession.h"

#if (MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_X_VERSION_10_5)
#import "CVKeyboardHelper.h"
#endif

#import "LFUtilities.h"

static OpenVanillaController *OVCActiveContext = nil;
static id OVCActiveContextSender = nil;
static CFAbsoluteTime OVCLastKeyEventTime = 0;
// IMK can deactivate a controller and keep sending it keys with no activation,
// which leaves OVCActiveContext nil while a composition is open.
static OpenVanillaController *OVCLastKeyedContext = nil;
static OVCTemporaryEnglishSession OVCTemporaryEnglish;

static void OVCUpdateEnglishSessionInputSource() {
  TISInputSourceRef source = TISCopyCurrentKeyboardInputSource();
  if (!source) return;
  NSString *sourceID =
      (NSString *)TISGetInputSourceProperty(source, kTISPropertyInputSourceID);
  OVCTemporaryEnglish.updateInputSource([sourceID UTF8String]);
  CFRelease(source);
}

@interface OpenVanillaController ()
- (void)_setTemporaryEnglishMode:(BOOL)enabled reason:(const char *)reason;
- (BOOL)ensureContextAttached;
- (BOOL)contextIsUsable;
- (void)_activateLoadedContextForClient:(id)sender
                  clientBundleIdentifier:(NSString *)clientBundleIdentifier;
#if CHIAKEY_DEV_LOGGING
- (void)_logShiftTapForEvent:(NSEvent *)event client:(id)sender;
#endif
@end

// Measured on macOS 26: a successful Caps Lock language switch surfaces as
// deactivateServer: 110-200ms after the key; a keystroke landing before that
// makes macOS abandon the switch outright. These bound how long we wait for a
// keystroke to prove the switch was abandoned, and how long we keep bridging
// before giving up on deactivateServer: ever arriving.
static const NSTimeInterval OVCCapsTapTakeoverWindow = 0.3;
static const NSTimeInterval OVCCapsBridgeMaxDuration = 1.5;
// The Caps Lock event that completes an incoming switch reaches us ~10ms after
// activateServer:; ignore that whole neighbourhood so we never "finish" a
// switch that was already delivered.
static const NSTimeInterval OVCCapsPostActivationGuard = 0.3;
static const unsigned short OVCVirtualKeyCodeCapsLock = 0x39;
static const unsigned short OVCVirtualKeyCodeSpace = 0x31;
// Measured 2026-08-10: after a focus change macOS resynchronises modifier state
// and delivers Shift down and up 1ms apart, which used to read as a deliberate
// tap and silently switched the user to English. The fastest a hand can tap
// Shift is tens of milliseconds, so anything shorter is the system talking.
static const NSTimeInterval OVCShiftTapMinimumDuration = 0.02;

static BOOL OVCIsSecureInputActive() { return IsSecureEventInputEnabled(); }

// Defaults to on: the toggle predates this preference, so only an explicit
// "false" turns it off.
static BOOL OVCShiftTogglesTemporaryEnglish() {
  OVKeyValueMap kvm = [OpenVanillaLoader sharedLoader]->configKeyValueMap();
  return kvm.stringValueForKey("ShiftTogglesTemporaryEnglish") != "false";
}

// Defaults to on, as on Windows; only an explicit "false" turns it off.
static BOOL OVCShiftSpaceTogglesFullWidth() {
  OVKeyValueMap kvm = [OpenVanillaLoader sharedLoader]->configKeyValueMap();
  return kvm.stringValueForKey("ShiftSpaceTogglesFullWidth") != "false";
}

static BOOL OVCResetTemporaryEnglishOnApplicationSwitch() {
  OVKeyValueMap kvm = [OpenVanillaLoader sharedLoader]->configKeyValueMap();
  return kvm.stringValueForKey("ResetTemporaryEnglishOnApplicationSwitch") !=
         "false";
}

static UniChar OVCAsciiDigitForVirtualKeyCode(unsigned short virtualKeyCode) {
  switch (virtualKeyCode) {
    case 0x12:
      return '1';
    case 0x13:
      return '2';
    case 0x14:
      return '3';
    case 0x15:
      return '4';
    case 0x17:
      return '5';
    case 0x16:
      return '6';
    case 0x1a:
      return '7';
    case 0x1c:
      return '8';
    case 0x19:
      return '9';
    case 0x1d:
      return '0';
    default:
      return 0;
  }
}

class OVCSecureInputModeScope {
 public:
  OVCSecureInputModeScope(PVLoaderService *loaderService, bool enabled)
      : m_loaderService(loaderService) {
    m_loaderService->setSecureInputMode(enabled);
  }

  ~OVCSecureInputModeScope() { m_loaderService->setSecureInputMode(false); }

 private:
  PVLoaderService *m_loaderService;
};

static BOOL OVCEventHasCommandControlOrOption(NSEvent *event) {
  NSEventModifierFlags modifiers = [event modifierFlags];
  return (modifiers & NSEventModifierFlagCommand) ||
         (modifiers & NSEventModifierFlagControl) ||
         (modifiers & NSEventModifierFlagOption);
}

static BOOL OVCEventIsShiftPressed(NSEvent *event) {
  return ([event modifierFlags] & NSEventModifierFlagShift) != 0;
}

static BOOL OVCIsFullWidthToggleEvent(NSEvent *event) {
  return [event keyCode] == OVCVirtualKeyCodeSpace &&
         OVCEventIsShiftPressed(event) &&
         !OVCEventHasCommandControlOrOption(event) &&
         OVCShiftSpaceTogglesFullWidth();
}

static NSString *OVCTextForTemporaryEnglishMode(NSEvent *event) {
  NSString *text = [event characters];
  if (![text length] || OVCEventHasCommandControlOrOption(event)) return nil;

  for (NSUInteger index = 0; index < [text length]; index++) {
    unichar c = [text characterAtIndex:index];
    if (c < 32 || c == 127 || (c >= 0xF700 && c <= 0xF8FF)) return nil;
  }

  // Decide the case from Shift alone; -characters already folds in Caps Lock,
  // which would otherwise force uppercase no matter how the user typed.
  return OVCEventIsShiftPressed(event) ? [text uppercaseString]
                                       : [text lowercaseString];
}

@implementation OpenVanillaController
+ (void)initialize {
  if (self != [OpenVanillaController class]) return;

  // Observe for the lifetime of the input method, including periods with no
  // active text client (e.g. switching away and back through a non-text app).
  [[[NSWorkspace sharedWorkspace] notificationCenter]
      addObserver:self selector:@selector(_applicationDeactivated:)
      name:NSWorkspaceDidDeactivateApplicationNotification object:nil];
  [[NSDistributedNotificationCenter defaultCenter]
      addObserver:self selector:@selector(_inputSourceChanged:)
      name:(NSString *)kTISNotifySelectedKeyboardInputSourceChanged object:nil
      suspensionBehavior:NSNotificationSuspensionBehaviorDeliverImmediately];
  OVCUpdateEnglishSessionInputSource();
}

+ (void)_applicationDeactivated:(NSNotification *)notification {
  // Controllers now outlive loader boot (see initWithServer:), and this
  // fires on workspace deactivations, so it can arrive while boot still
  // owns the loader -- both helpers below dereference it. Skipping is
  // harmless: boot itself reads the same config before it finishes.
  if (![OpenVanillaLoader waitForLoaderReadyWithTimeout:0]) return;

  NSRunningApplication *application =
      [[notification userInfo] objectForKey:NSWorkspaceApplicationKey];
  [OpenVanillaLoader sharedLoader]->syncLoaderConfig();
  OVCTemporaryEnglish.deactivateApplication(
      [application processIdentifier],
      OVCResetTemporaryEnglishOnApplicationSwitch());
}

+ (void)_inputSourceChanged:(NSNotification *)notification {
  OVCUpdateEnglishSessionInputSource();
}

- (void)dealloc {
  if (OVCActiveContext == self) {
    [OpenVanillaController setActiveContext:nil sender:nil];
  }
  if (OVCLastKeyedContext == self) OVCLastKeyedContext = nil;

  // Handed over rather than deleted here: ~PVLoaderContext unregisters itself
  // from the loader's context set, which a reload on another thread may be
  // walking at this very moment. The controller is done with it either way, so
  // when the delete happens does not matter.
  [OpenVanillaLoader deleteContextWhenLoaderIsIdle:_context];
  _context = 0;
  [_composingBuffer release];
  [super dealloc];
}

- (id)initWithServer:(IMKServer *)server
            delegate:(id)delegate
              client:(id)inputClient {
  if (self = [super initWithServer:server
                          delegate:delegate
                            client:inputClient]) {
    // NSLog(@"New controller (delegate %08x, client %08x)", delegate,
    // inputClient);

    _doNotClearContextStateEvenWithForcedCommit = NO;
    _updateCommitStringBeforeCommit = NO;
    _activationPending = NO;
    _commitFromOurselves = NO;
    _shiftKeyPressedForTemporaryEnglish = NO;
    _shiftKeyTapCanceled = NO;
    _shiftKeyPressedAt = 0;
#if CHIAKEY_DEV_LOGGING
    _shiftKeyPressedMouseButtons = 0;
    _shiftKeyPressedMouseLocation = NSZeroPoint;
    _shiftKeyDownsDuringHold = 0;
    _lastKeyDownVirtualKeyCode = 0;
    _lastKeyDownModifiers = 0;
#endif
    _pendingCapsTapTime = 0;
    _bridgeStartedAt = 0;
    _lastActivationTime = 0;
    _bridgingToASCIISource = NO;
    _composingBuffer = [NSMutableString new];

    // The loader boots on a background thread, and IMK builds this controller
    // on the thread that services its IPC. Blocking that thread on the boot --
    // which holds the shared lock for the whole dictionary load -- is how a
    // slow cold disk used to turn the input method into a minutes-long
    // unresponsive process that macOS greyed out of the input menu for good.
    // So init spends only a small bounded budget trying to have a context
    // right away (the warm-start common case): a wait for the boot, then a
    // short bid for the lock. When boot outlasts the budget the controller
    // stays alive with a nil context, the client's keys pass through as raw
    // ASCII, and the first IMK callback after boot finishes attaches a context
    // (ensureContextAttached) with no user action required.
    static const NSTimeInterval kLoaderBootWait = 2.0;
    static const NSTimeInterval kLoaderLockBid = 0.5;
    // The lock is bid for only once the loader reports usable: a reload holds
    // it for its whole length, so bidding then buys a timeout and nothing
    // else.
    if ([OpenVanillaLoader waitForLoaderReadyWithTimeout:kLoaderBootWait] &&
        [[OpenVanillaLoader sharedLock]
            lockBeforeDate:[NSDate
                               dateWithTimeIntervalSinceNow:kLoaderLockBid]]) {
      PVLoader *loader = [OpenVanillaLoader sharedLoader];
      _context = loader ? loader->createContext() : 0;
      [[OpenVanillaLoader sharedLock] unlock];
    }

    if (!_context) {
      // Not an error: see the policy note above.
      NSLog(@"ChiaKey: loader still booting; this client's keys pass through "
            @"until its context attaches");
    }
  }

  return self;
}

// Attaches the loader context on the first IMK callback that arrives after the
// loader becomes usable again. Costs one condition check per callback while
// pending. The lock below is only ever reached when the check above says the
// loader is idle, and a reload can only be started from this same thread (the
// one IMK calls in on), so nothing can take the lock between the two -- the
// lock/unlock pair cannot stall the event path. Returns without activating;
// the caller decides whether activation-time setup is needed (activateServer:
// runs its own, handleEvent: compares against the context it had).
- (BOOL)ensureContextAttached {
  // Asked before the _context shortcut, because a reload answers no here with
  // a context already in hand: it deletes the sandwich behind every context
  // (prepareReload) from another thread, and entering one meanwhile is a
  // use-after-free. Both windows get the same treatment -- the client's keys
  // pass through -- and both end without the user doing anything.
  if (![OpenVanillaLoader waitForLoaderReadyWithTimeout:0]) return NO;
  if (_context) return YES;

  [[OpenVanillaLoader sharedLock] lock];
  PVLoader *loader = [OpenVanillaLoader sharedLoader];
  _context = loader ? loader->createContext() : 0;
  [[OpenVanillaLoader sharedLock] unlock];

  if (_context) {
    NSLog(@"ChiaKey: context attached after a slow boot; this client's input "
          @"is back");
  }
  return _context != NULL;
}

// For the paths that only want to know whether the context in hand can be
// entered, without attaching one: no during boot (there is none) and no during
// a reload (see ensureContextAttached).
- (BOOL)contextIsUsable {
  return _context && [OpenVanillaLoader waitForLoaderReadyWithTimeout:0];
}

- (BOOL)_hasUncommittedText {
  if ([_composingBuffer length]) return YES;
  if (![self contextIsUsable]) return NO;
  return !_context->composingText()->isEmpty() ||
         !_context->readingText()->isEmpty();
}

+ (BOOL)compositionInProgress {
  return [OVCActiveContext _hasUncommittedText] ||
         [OVCLastKeyedContext _hasUncommittedText];
}

+ (NSTimeInterval)secondsSinceLastKeyEvent {
  return CFAbsoluteTimeGetCurrent() - OVCLastKeyEventTime;
}

// The complete activation sequence, factored out of activateServer: so a
// late-attached context (a client whose controller was built while boot still
// owned the loader) runs the same setup a real activation does: the
// keyboard-layout override, the temporary-English application bookkeeping and
// the per-client workarounds would otherwise be missing until the user
// reactivated the input method, and a non-default keyboard layout would show
// through every keystroke in between.
- (void)_activateLoadedContextForClient:(id)sender
                  clientBundleIdentifier:(NSString *)clientBundleIdentifier {
  // Apply preference changes before deciding whether to reset Shift English.
  [OpenVanillaLoader sharedLoader]->syncLoaderConfig();
  OVCTemporaryEnglish.activateApplication(
      [[[NSWorkspace sharedWorkspace] frontmostApplication] processIdentifier],
      [clientBundleIdentifier UTF8String],
      OVCResetTemporaryEnglishOnApplicationSwitch());

#if (MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_X_VERSION_10_5)
  if ([clientBundleIdentifier isEqualToString:@"com.apple.Terminal"]) {
    // NSLog(@"applying app-specific fix for Terminal.app");
    _doNotClearContextStateEvenWithForcedCommit = YES;
  }
#endif

  if ([clientBundleIdentifier isEqualToString:@"com.microsoft.Powerpoint"]) {
    // NSLog(@"applying app-specific fix for PowerPoint (2008)");
    _updateCommitStringBeforeCommit = YES;
  }

  [[OpenVanillaLoader sharedInstance] syncUserCannedMessages];
  OVKeyValueMap kvm = [OpenVanillaLoader sharedLoader]->configKeyValueMap();
  string style = kvm.stringValueForKey("OneDimensionalCandidatePanelStyle");
  if (OVWildcard::Match(style, "horizontal")) {
    _context->candidateService()->setOneDimensionalPanelVertical(false);
  } else {
    _context->candidateService()->setOneDimensionalPanelVertical(true);
  }
  _context->candidateService()->setCandidatePanelExpansionEnabled(
      kvm.stringValueForKey("ExpandableCandidatePanel") != "false");

  if (kvm.hasKey("CandidateTextFontHeight")) {
    float fontHeight =
        atof(kvm.stringValueForKey("CandidateTextFontHeight").c_str());
    if (fontHeight < 16.0 || fontHeight > 96.0) {
      fontHeight = 18.0;
    }

    CVApplicationController *applicationController =
        (CVApplicationController *)[NSApp delegate];
    [applicationController setCandidateTextHeight:fontHeight];
  }

  // NSLog(@"activateServer (client %08x)", sender);
#if (MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_X_VERSION_10_5)
  // NSLog(@"current keyboard: %@", [self currentKeyboardLayout]);
  [sender overrideKeyboardWithKeyboardNamed:[self currentKeyboardLayout]];
#else
  [sender overrideKeyboardWithKeyboardNamed:@"com.apple.keylayout.US"];
#endif
  [_composingBuffer setString:@""];

  _context->activate();

  // Must precede restoreWindowStatus: the symbol window asks the active context
  // for the caret to place itself, and would otherwise read the outgoing client.
  [OpenVanillaController setActiveContext:self sender:sender];
  [[(CVApplicationController *)[NSApp delegate] loadedSymbolController]
      restoreWindowStatus];
}

+ (void)setActiveContext:(OpenVanillaController *)context sender:(id)sender {
  OVCActiveContext = context;

  id tmp = OVCActiveContextSender;
  OVCActiveContextSender = [sender retain];
  [tmp release];
}

+ (NSRect)currentCaretLineRect {
  if (!OVCActiveContextSender) return NSZeroRect;

  NSRect lineHeightRect = NSZeroRect;
  [OVCActiveContextSender attributesForCharacterIndex:0
                                  lineHeightRectangle:&lineHeightRect];
  return lineHeightRect;
}

#pragma mark Send string to client

+ (void)sendComposedStringToCurrentlyActiveContext:(NSString *)text {
  if (OVCActiveContext && OVCActiveContextSender) {
    // NSLog(@"sending direct text: %@", text);
    [OVCActiveContext sendComposedStringToClient:text
                                          sender:OVCActiveContextSender];
  } else {
    // NSLog(@"send text: no active context found");
  }
}
- (void)sendComposedStringToClient:(NSString *)text sender:(id)sender {
  // Only the symbol/smiley panels reach this through the active context, and
  // a nil-context controller never becomes one; the guard keeps that promise
  // from being load-bearing. A reload answers no here too, and dropping the
  // symbol is the right answer then -- there is nothing to compose it into.
  if (![self contextIsUsable]) return;

  // Commit the pending composition ahead of the symbol instead of replacing it;
  // a prompt's composition is its query, which deactivation also drops.
  NSString *pending = @"";
  PVLoaderService *promptService = [OpenVanillaLoader sharedLoaderService];
  if (!(promptService && promptService->prompt().size())) {
    PVCombinedUTF16TextBuffer combinedBuffer(*(_context->composingText()),
                                             *(_context->readingText()));
    string pendingText = combinedBuffer.composedText();
    if (pendingText.size()) {
      pendingText = _context->applyOutputFilters(pendingText);
      pending = [NSString stringWithUTF8String:pendingText.c_str()];
    }
  }
  [_composingBuffer setString:[pending stringByAppendingString:text]];

  // same as deactivate, but we can't hide the dictionary panel
  // (because this is exactly called by dictionary itself)

  // force commit
  _commitFromOurselves = YES;
  [self commitComposition:sender];

  _context->clear();
  _context->deactivate();
  CVApplicationController *applicationController =
      (CVApplicationController *)[NSApp delegate];
  [[applicationController loadedVerticalCandidateController]
      updateContent:_context->candidateService()->accessVerticalCandidatePanel()
            atPoint:NSMakePoint(0., 0.)];
  [[applicationController loadedHorizontalCandidateController]
      updateContent:_context->candidateService()
                        ->accessHorizontalCandidatePanel()
            atPoint:NSMakePoint(0., 0.)];

  _context->candidateService()->accessVerticalCandidatePanel()->finishUpdate();
  _context->candidateService()
      ->accessHorizontalCandidatePanel()
      ->finishUpdate();

  [[applicationController loadedTooltipController] hide];
  [[applicationController loadedSearchController] hide];

  PVLoaderService *loaderService = [OpenVanillaLoader sharedLoaderService];
  loaderService->setPrompt("");
  loaderService->setPromptDescription("");
  loaderService->setLog("");
  _context->activate();
}

- (void)sendTemporaryEnglishStringToClient:(NSString *)text
                          useOutputFilters:(BOOL)useOutputFilters
                                    sender:(id)sender {
  if (![text length]) return;

  // Without a usable context (loader still booting, or a reload taking it
  // apart) there is no pending composition to settle and no filter to apply;
  // deliver the text exactly as typed.
  if (![self contextIsUsable]) {
    [sender insertText:text
        replacementRange:NSMakeRange(NSNotFound, NSNotFound)];
    return;
  }

  PVCombinedUTF16TextBuffer combinedBuffer(*(_context->composingText()),
                                           *(_context->readingText()));
  string pendingText = combinedBuffer.composedText();
  if (pendingText.size()) {
    pendingText = _context->applyOutputFilters(pendingText);
    [_composingBuffer setString:[NSString stringWithUTF8String:pendingText.c_str()]];
    _commitFromOurselves = YES;
    [self commitComposition:sender];
    _context->clear();
    [self _resetUI];
  }

  // We commit this text ourselves instead of running it through the sandwich,
  // so the output filters -- the full-width one above all -- have to be
  // applied here or they would silently not apply to temporary English.
  if (useOutputFilters) {
    string filteredText =
        _context->applyOutputFilters(string([text UTF8String]));
    text = [NSString stringWithUTF8String:filteredText.c_str()];
    if (![text length]) return;
  }

  [sender insertText:text replacementRange:NSMakeRange(NSNotFound, NSNotFound)];
}

#pragma mark Fix cursor position

// To fix the curson position in some applications such as WOW
- (BOOL)_fixCursorPosition:(NSPoint)cursorPosition {
  NSRect frame = [[NSScreen mainScreen] frame];
  BOOL hasFocus = NO;

  NSArray *screens = [NSScreen screens];
  NSEnumerator *enumerator = [screens objectEnumerator];
  NSScreen *screen;
  while (screen = [enumerator nextObject]) {
    NSRect screenFrame = [screen frame];

    if (!hasFocus && cursorPosition.x >= NSMinX(screenFrame) &&
        cursorPosition.x <= NSMaxX(screenFrame) &&
        cursorPosition.y >= NSMinY(screenFrame) &&
        cursorPosition.y <= NSMaxY(screenFrame)) {
      frame = screenFrame;
      hasFocus = YES;
      break;
    }
  }

  if (hasFocus) {
    return YES;
  }

  return NO;
}

#pragma mark -
#pragma mark Input Method Kit methods

- (void)_updateClient:(id)client
       cursorPosition:(int)position
         segmentPairs:
             (const PVCombinedUTF16TextBuffer::SegmentPairVector &)pairs {
  NSMutableAttributedString *attrString = [[[NSMutableAttributedString alloc]
      initWithString:_composingBuffer
          attributes:[NSDictionary dictionary]] autorelease];

  // selectionRange means "cursor position"
  NSRange selectionRange = NSMakeRange(position, 0);

  // NSLog(@"marker");
  for (PVCombinedUTF16TextBuffer::SegmentPairVector::const_iterator iter =
           pairs.begin();
       iter != pairs.end(); ++iter) {
    OVTextBuffer::RangePair range = (*iter).first;
    PVCombinedUTF16TextBuffer::SegmentType type = (*iter).second;

    NSRange markerRange = NSMakeRange(range.first, range.second);
    int markerStyle;

    switch (type) {
      case PVCombinedUTF16TextBuffer::Highlight:
        markerStyle = NSUnderlineStyleThick;
        break;
      default:
        markerStyle = NSUnderlineStyleSingle;
        break;
    }

    int sectionNumber = (int)(iter - pairs.begin());

    // NSLog(@"segment %d (%d, %d), type %d", sectionNumber, range.first,
    // range.second,  type);

#if (MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_X_VERSION_10_5)
    NSDictionary *attrDict = [NSDictionary
        dictionaryWithObjectsAndKeys:[NSNumber numberWithInt:markerStyle],
                                     NSUnderlineStyleAttributeName,
                                     [NSNumber numberWithInt:sectionNumber],
                                     NSMarkedClauseSegmentAttributeName, nil];
#else
    NSDictionary *attrDict = [NSDictionary
        dictionaryWithObjectsAndKeys:[NSNumber numberWithInt:markerStyle],
                                     @"UnderlineStyleAttribute",
                                     [NSNumber numberWithInt:sectionNumber],
                                     @"MarkedClauseSegmentAttribute", nil];
#endif

    [attrString setAttributes:attrDict range:markerRange];
  }

  [client setMarkedText:attrString
         selectionRange:selectionRange
       replacementRange:NSMakeRange(NSNotFound, NSNotFound)];
  // NSLog(@"updating string: %@", attrString);
}

- (NSUInteger)recognizedEvents:(id)sender {
  //	NSLog(@"recognizedEvents (client %08x)", sender);
  return NSEventMaskKeyDown | NSEventMaskKeyUp | NSEventMaskFlagsChanged |
         NSEventMaskMouseEntered | NSEventMaskLeftMouseDown |
         NSEventMaskLeftMouseDragged;
}
#if (MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_X_VERSION_10_5)
- (NSString *)currentKeyboardLayout {
  PVPlistValue *dict = [OpenVanillaLoader sharedLoader]->configRootDictionary();
  if (dict) {
    PVPlistValue *layoutValue = dict->valueForKey("KeyboardLayout");
    if (layoutValue) {
      string layoutString = layoutValue->stringValue();
      NSString *layout = [NSString stringWithUTF8String:layoutString.c_str()];
      if ([[CVKeyboardHelper sharedSendKey] validateKeyboardLayout:layout]) {
        return layout;
      }
    }
  }
  return @"com.apple.keylayout.US";
}
#endif

#if CHIAKEY_DEV_LOGGING
- (void)_logShiftTapForEvent:(NSEvent *)event client:(id)sender {
  NSPoint releasedAt = [NSEvent mouseLocation];
  CGFloat dx = releasedAt.x - _shiftKeyPressedMouseLocation.x;
  CGFloat dy = releasedAt.y - _shiftKeyPressedMouseLocation.y;
  NSString *clientBundleIdentifier = @"?";
  if ([sender respondsToSelector:@selector(bundleIdentifier)]) {
    clientBundleIdentifier = [sender bundleIdentifier] ?: @"?";
  }

  CHIAKEY_DEV_LOG("Shift tap toggling English: held=%.0fms sinceActivation=%.0fms "
         "keyDowns=%lu lastKey=0x%02x lastMods=0x%lx mouseButtons=%lu->%lu "
         "mouseMoved=%.0fpt composing=%lu client=%{public}@",
         ([event timestamp] - _shiftKeyPressedAt) * 1000.0,
         ([event timestamp] - _lastActivationTime) * 1000.0,
         (unsigned long)_shiftKeyDownsDuringHold, _lastKeyDownVirtualKeyCode,
         (unsigned long)_lastKeyDownModifiers,
         (unsigned long)_shiftKeyPressedMouseButtons,
         (unsigned long)[NSEvent pressedMouseButtons], hypot(dx, dy),
         (unsigned long)[_composingBuffer length], clientBundleIdentifier);
}
#endif

- (void)_setTemporaryEnglishMode:(BOOL)enabled reason:(const char *)reason {
  if (OVCTemporaryEnglish.enabled() == enabled) {
    return;
  }
  OVCTemporaryEnglish.setEnabled(enabled);
  CHIAKEY_DEV_LOG("temporary English mode %{public}s (%{public}s)",
         enabled ? "on" : "off", reason);
}

// Completes the input source switch macOS abandoned. Returns NO when the
// switch could not be started, in which case the caller falls back to the
// in-process English mode so the user still gets Latin letters.
- (BOOL)_switchToASCIICapableInputSource {
  TISInputSourceRef asciiSource = TISCopyCurrentASCIICapableKeyboardInputSource();
  if (!asciiSource) return NO;

  OSStatus status = TISSelectInputSource(asciiSource);
  CFRelease(asciiSource);
  return status == noErr;
}

- (void)activateServer:(id)sender {
  // Also sample here in case the distributed notification arrives after IMK
  // activation. Its later duplicate must not undo a fresh Shift toggle.
  OVCUpdateEnglishSessionInputSource();
  _lastActivationTime = [[NSProcessInfo processInfo] systemUptime];
  _pendingCapsTapTime = 0;
  _bridgingToASCIISource = NO;
  // A Shift still held from the previous session must not count as a tap here.
  // deactivateServer: clears this too, but it does not always run: when a
  // client's connection drops and reconnects, activateServer: arrives with no
  // deactivation at all, and the stale flag turned the trailing Shift release
  // into a silent English toggle.
  _shiftKeyPressedForTemporaryEnglish = NO;
  _shiftKeyTapCanceled = NO;
  // Each -bundleIdentifier is a synchronous round trip to the client, so ask
  // once and reuse it for every app-specific check below.
  NSString *clientBundleIdentifier = [sender bundleIdentifier];

  // covers a missed notification; the reload itself waits for an idle moment
  [(CVApplicationController *)[NSApp delegate] reloadIfLexiconPackageChanged];

  // Nothing from here on is safe (or meaningful) without a usable loader: the
  // config, the canned messages and the context itself all live in it.
  // Returning early hands this client raw keys for now; the activation is
  // remembered so the next IMK callback runs it, which is what keeps a client
  // that activated during a reload from going on without its keyboard
  // override or its place as the active context.
  if (![self ensureContextAttached]) {
    _activationPending = YES;
    return;
  }

  _activationPending = NO;
  [self _activateLoadedContextForClient:sender
                   clientBundleIdentifier:clientBundleIdentifier];
}
- (void)deactivateServer:(id)sender {
  // NSLog(@"deactivateServer (client %08x), identifier: %@", sender, [sender
  // bundleIdentifier]);

  // IMK does not guarantee this arrives before the incoming client's
  // activateServer:. When it does not, everything shared -- the candidate
  // windows, the symbol panel, the prompt -- already belongs to whoever
  // activated after us, and tearing it down here blanks a live composition.
  BOOL stillActiveContext = (OVCActiveContext == self);

  if (!stillActiveContext) {
    CHIAKEY_DEV_LOG("late deactivateServer: for a superseded client; leaving shared UI "
           "to the active context");
  }

  // Keep the shared language mode across text-client deactivation. Workspace
  // and input-source notifications end the temporary English session instead.
  _shiftKeyPressedForTemporaryEnglish = NO;
  _shiftKeyTapCanceled = NO;
  // Either macOS completed its own switch or ours landed; either way the
  // takeover is done and must not leak into the next activation.
  _pendingCapsTapTime = 0;
  _bridgingToASCIISource = NO;
  // This client is leaving; whatever activation it never got is moot.
  _activationPending = NO;

  // Being pushed out by a password field is the only signal Secure Input
  // started; there is no notification for it.
  [(CVApplicationController *)[NSApp delegate]
      performSelectorOnMainThread:@selector(checkSecureInputLeakSoon)
                       withObject:nil
                    waitUntilDone:NO];

  if (stillActiveContext) {
    [OpenVanillaController setActiveContext:nil sender:nil];
  }

  // Our own client and context still need their composition settled, whether or
  // not we are the active context -- both are per-controller state.
  //
  // A prompt (the search/eval panel) parks a placeholder space in the
  // composing buffer for IMK's sake; it is not user text and committing it
  // would write a stray space into the client.
  PVLoaderService *promptService = [OpenVanillaLoader sharedLoaderService];
  if (promptService && promptService->prompt().size() &&
      [_composingBuffer isEqualToString:@" "]) {
    [_composingBuffer setString:@""];
  }
  _commitFromOurselves = YES;
  [self commitComposition:sender];

  // Entering the context is off limits during a reload (see
  // ensureContextAttached), and a controller that never got one has nothing to
  // enter. The shared UI below still has to come down in both cases: this
  // controller may be the one holding it open.
  BOOL contextUsable = [self contextIsUsable];
  if (contextUsable) {
    _context->clear();
    _context->deactivate();
  }

  if (!stillActiveContext) {
    return;
  }

  CVApplicationController *applicationController =
      (CVApplicationController *)[NSApp delegate];
  if (contextUsable) {
    [[applicationController loadedVerticalCandidateController]
        updateContent:_context->candidateService()
                          ->accessVerticalCandidatePanel()
              atPoint:NSMakePoint(0., 0.)];
    [[applicationController loadedHorizontalCandidateController]
        updateContent:_context->candidateService()
                          ->accessHorizontalCandidatePanel()
              atPoint:NSMakePoint(0., 0.)];

    _context->candidateService()
        ->accessVerticalCandidatePanel()
        ->finishUpdate();
    _context->candidateService()
        ->accessHorizontalCandidatePanel()
        ->finishUpdate();
  }

  // NSLog(@"deactivateServer (client %08x)", sender);

  [[applicationController loadedSymbolController] temporaryHide];
  [[applicationController loadedTooltipController] hide];
  [[applicationController loadedSearchController] hide];
  // Outlives a reload (only shutDown deletes it), so this needs no gate.
  PVLoaderService *loaderService = [OpenVanillaLoader sharedLoaderService];
  if (loaderService) {
    loaderService->setPrompt("");
    loaderService->setPromptDescription("");
    loaderService->setLog("");
  }
}
- (void)commitComposition:(id)sender {
  // NSLog(@"commitComposition (client %08x), identifier: %@", sender, [sender
  // bundleIdentifier]);

  // A pre-boot client has no composition state to settle, and one caught by a
  // reload must not be read out of a context being rebuilt -- an uncommitted
  // composition is dropped there, as it is on any input-source switch. The
  // flag is consumed here like the normal exit does, so a forced commit from
  // deactivateServer: leaves no stale YES for the first post-attach commit.
  if (![self contextIsUsable]) {
    [_composingBuffer setString:@""];
    _commitFromOurselves = NO;
    return;
  }

  bool readingBufferEmpty = _context->readingText()->isEmpty();

  if (!_commitFromOurselves) {
    if (_doNotClearContextStateEvenWithForcedCommit) {
      //			[_composingBuffer setString:@""];
    } else {
      string residue = _context->residueComposingTextBeforeDeactivation();
      [_composingBuffer
          setString:[NSString stringWithUTF8String:residue.c_str()]];
      // NSLog(@"residue: %@", [NSString stringWithUTF8String:residue.c_str()]);
    }
  }

  if ([_composingBuffer length]) {
    if (_updateCommitStringBeforeCommit) {
      PVCombinedUTF16TextBuffer::SegmentPairVector emptyPairs;
      [self _updateClient:sender
           cursorPosition:(int)[_composingBuffer length]
             segmentPairs:emptyPairs];
    }

    // NSLog(@"buffer has something: %@", _composingBuffer);

    // instead of commit what's remaining on compsing buffer, we ask for
    // residues
    [sender insertText:_composingBuffer
        replacementRange:NSMakeRange(NSNotFound, NSNotFound)];
    [_composingBuffer setString:@""];
  } else {
    if (!readingBufferEmpty && !_commitFromOurselves) {
      PVCombinedUTF16TextBuffer::SegmentPairVector emptySegs;
      [self _updateClient:sender cursorPosition:0 segmentPairs:emptySegs];
    }

    // NSLog(@"buffer is empty");
  }

  if (!_commitFromOurselves) {
    // NSLog(@"not commit from ourselves, clear context state");

    if (!_doNotClearContextStateEvenWithForcedCommit) _context->clear();
  } else {
    // NSLog(@"commit from ourselves");
    _commitFromOurselves = NO;
  }
  // NSLog(@"commitComposition end");
}
- (BOOL)handleEvent:(NSEvent *)event client:(id)sender {
  OVCLastKeyEventTime = CFAbsoluteTimeGetCurrent();
  OVCLastKeyedContext = self;
  // NSLog(@"handleEvent (client %08x), type = %08x, modifier = %08x, event:
  // %@", sender, [event type], [event modifierFlags], event);

  NSEventType eventType = [event type];

  // A controller with no usable loader behind it (slow cold boot, or a reload
  // rebuilding one) passes every event through: NO leaves the raw key with the
  // client, which beats an unresponsive input method greyed out of the menu.
  // The first event after the loader is back attaches the context here, and
  // the full activation-time setup runs before the event continues into the
  // ordinary paths below.
  BOOL needsActivation = (_context == NULL) || _activationPending;
  if (![self ensureContextAttached]) return NO;
  if (needsActivation) {
    _activationPending = NO;
    [self _activateLoadedContextForClient:sender
                     clientBundleIdentifier:[sender bundleIdentifier]];
  }

  // Fetched only after the gate: a value read before a late attach would be
  // the pre-boot (null) service, and the key path below dereferences it.
  PVLoaderService *loaderService = [OpenVanillaLoader sharedLoaderService];

  // Shift release normally belongs to the host's language-toggle gesture.
  // After cycling completions it instead travels through the ordinary input
  // path, including commit delivery, output filters and candidate-window updates.
  bool completionShiftReleased =
      eventType == NSEventTypeFlagsChanged &&
      ([event keyCode] == 0x38 || [event keyCode] == 0x3c) &&
      !OVCEventIsShiftPressed(event) && _context && _context->wantsShiftRelease();
  if (completionShiftReleased) {
    _shiftKeyPressedForTemporaryEnglish = NO;
    _shiftKeyTapCanceled = NO;
  }

  if (eventType == NSEventTypeFlagsChanged && !completionShiftReleased) {
    // Arm the takeover: if a keystroke reaches us before deactivateServer:
    // does, macOS has abandoned the language switch and we finish it instead.
    // The Caps Lock event trailing our own activation belongs to the switch
    // that just brought us here, so arming on it would bounce straight back.
    if ([event keyCode] == OVCVirtualKeyCodeCapsLock &&
        ([event timestamp] - _lastActivationTime) > OVCCapsPostActivationGuard) {
      _pendingCapsTapTime = [event timestamp];
    }

    // handles caps lock and shift here
    BOOL shiftPressed = OVCEventIsShiftPressed(event);
    if (!OVCShiftTogglesTemporaryEnglish()) {
      _shiftKeyPressedForTemporaryEnglish = NO;
      _shiftKeyTapCanceled = NO;
    } else if (shiftPressed && !_shiftKeyPressedForTemporaryEnglish &&
               !OVCEventHasCommandControlOrOption(event)) {
      _shiftKeyPressedForTemporaryEnglish = YES;
      _shiftKeyTapCanceled = NO;
      _shiftKeyPressedAt = [event timestamp];
#if CHIAKEY_DEV_LOGGING
      _shiftKeyPressedMouseButtons = [NSEvent pressedMouseButtons];
      _shiftKeyPressedMouseLocation = [NSEvent mouseLocation];
      _shiftKeyDownsDuringHold = 0;
      _lastKeyDownVirtualKeyCode = 0;
      _lastKeyDownModifiers = 0;
#endif
    } else if (!shiftPressed && _shiftKeyPressedForTemporaryEnglish) {
      NSTimeInterval held = [event timestamp] - _shiftKeyPressedAt;
      if (!_shiftKeyTapCanceled && held < OVCShiftTapMinimumDuration) {
        _shiftKeyTapCanceled = YES;
        CHIAKEY_DEV_LOG("ignoring a %.0fms Shift down/up pair %.0fms after activation "
               "as a modifier state resync",
               held * 1000.0, ([event timestamp] - _lastActivationTime) * 1000.0);
      }

      if (!_shiftKeyTapCanceled) {
        // Only the toggling taps are reported: a canceled one is an ordinary
        // capital letter and would drown this out. The mouse and activation
        // fields are here to tell a deliberate tap from a shift-click.
#if CHIAKEY_DEV_LOGGING
        [self _logShiftTapForEvent:event client:sender];
#endif
        [self _setTemporaryEnglishMode:!OVCTemporaryEnglish.enabled()
                                reason:"Shift tap"];
      }
      _shiftKeyPressedForTemporaryEnglish = NO;
      _shiftKeyTapCanceled = NO;
    } else if (OVCEventHasCommandControlOrOption(event)) {
      _shiftKeyPressedForTemporaryEnglish = NO;
      _shiftKeyTapCanceled = NO;
    }

#if (MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_X_VERSION_10_5)
    if (!([event modifierFlags] & NSEventModifierFlagControl)) {
      id appDelegate = [NSApp delegate];
      NSWindow *window =
          [[appDelegate loadedInputMethodToggleWindowController] window];
      if ([window isVisible]) {
        [window orderOut:self];
      }
    }
#endif
  } else if (eventType == NSEventTypeKeyDown || completionShiftReleased) {
#if CHIAKEY_DEV_LOGGING
    if (_shiftKeyPressedForTemporaryEnglish) {
      _shiftKeyDownsDuringHold++;
      _lastKeyDownVirtualKeyCode = [event keyCode];
      _lastKeyDownModifiers = [event modifierFlags];
    }
#endif

    // Nothing here refuses the key any more: macOS switches the input source
    // away from a third-party IME when secure input really engages (MEASURED
    // 2026-09-18, within 300ms), so a refusal of our own only ever fired when
    // the field was not in fact protected -- and dropped raw ASCII into it.
    BOOL secureInputComposition = OVCIsSecureInputActive();

    OVCSecureInputModeScope secureInputModeScope(loaderService,
                                                secureInputComposition);
    bool isHandled = false;

    NSString *chars = completionShiftReleased ? @"" : [event characters];
    NSEventModifierFlags cocoaModifiers = [event modifierFlags];
    unsigned short virtualKeyCode = [event keyCode];
    unsigned int vanillaModifiers = 0;

    if (_shiftKeyPressedForTemporaryEnglish &&
        (cocoaModifiers & NSEventModifierFlagShift)) {
      _shiftKeyTapCanceled = YES;
    }

    // This keystroke beat deactivateServer:, which means macOS gave up on the
    // switch. Start it ourselves and carry the keys that arrive in the gap.
    if (_pendingCapsTapTime > 0) {
      NSTimeInterval sinceTap = [event timestamp] - _pendingCapsTapTime;
      _pendingCapsTapTime = 0;
      if (sinceTap >= 0 && sinceTap < OVCCapsTapTakeoverWindow) {
        // Set the flag before switching: TISSelectInputSource may deliver
        // deactivateServer: before it returns, and that clears the bridge.
        _bridgingToASCIISource = YES;
        _bridgeStartedAt = [event timestamp];
        CHIAKEY_DEV_LOG("taking over the abandoned Caps Lock switch (%.0fms after the "
               "tap)",
               sinceTap * 1000.0);
        if (![self _switchToASCIICapableInputSource]) {
          _bridgingToASCIISource = NO;
          // Toggle rather than force on: the switch keeps failing for as long
          // as whatever broke it lasts, so forcing YES here left Caps Lock
          // re-entering English on every press with no way back out.
          CHIAKEY_DEV_LOG_ERROR("ASCII input source switch failed; falling back to the "
                       "in-process English mode");
          [self _setTemporaryEnglishMode:!OVCTemporaryEnglish.enabled()
                                  reason:"Caps Lock fallback"];
        }
      }
    }

    // Stop bridging if deactivateServer: never arrived, so a failed switch
    // cannot strand the client in English.
    if (_bridgingToASCIISource &&
        ([event timestamp] - _bridgeStartedAt) > OVCCapsBridgeMaxDuration) {
      _bridgingToASCIISource = NO;
      CHIAKEY_DEV_LOG_ERROR("deactivateServer: never arrived after the Caps Lock "
                   "takeover; ending the ASCII bridge");
    }

    // Ahead of the English path: full-width English is where the toggle matters.
    // Not while composing: saving the loader config rebuilds the contexts and
    // would drop the composition, so there Shift+Space stays a Space.
    if (!completionShiftReleased && !_bridgingToASCIISource &&
        OVCIsFullWidthToggleEvent(event) && ![self _hasUncommittedText] &&
        ([event isARepeat] || [self _toggleFullWidthOutputFilter])) {
      return YES;
    }

    // Shift stays inside the English path so it capitalises; letting it fall
    // through would hand the key to the Bopomofo passthru, which lowercases.
    if (OVCTemporaryEnglish.enabled() || _bridgingToASCIISource) {
      NSString *temporaryEnglishText = OVCTextForTemporaryEnglishMode(event);
      if (temporaryEnglishText) {
        // The ASCII bridge stands in for the system's ASCII input source,
        // which types half-width, so only the temporary English mode takes
        // the output filters.
        [self sendTemporaryEnglishStringToClient:temporaryEnglishText
                                useOutputFilters:OVCTemporaryEnglish.enabled()
                                          sender:sender];
        return YES;
      }
    }

    if (cocoaModifiers & NSEventModifierFlagCapsLock)
      vanillaModifiers |= OVKeyMask::CapsLock;
    // if (cocoaModifiers & NSNumericPadKeyMask) vanillaModifiers |=
    // OVKeyMask::NumLock;
    if (cocoaModifiers & NSEventModifierFlagShift)
      vanillaModifiers |= OVKeyMask::Shift;
    if (cocoaModifiers & NSEventModifierFlagControl)
      vanillaModifiers |= OVKeyMask::Ctrl;
    if (cocoaModifiers & NSEventModifierFlagOption)
      vanillaModifiers |= OVKeyMask::Opt;
    if (cocoaModifiers & NSEventModifierFlagCommand)
      vanillaModifiers |= OVKeyMask::Command;

    UInt32 numKeys[16] = {
        // 0,1,2,3,4,5
        // 6,7,8,9,.,+,-,*,/,=
        0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
        0x5b, 0x5c, 0x41, 0x45, 0x4e, 0x43, 0x4b, 0x51};

    for (size_t i = 0; i < 16; i++) {
      if (virtualKeyCode == numKeys[i]) {
        vanillaModifiers |=
            OVKeyMask::NumLock;  // only if it's numpad key we put mask back
        break;
      }
    }

    PVKeyImpl *keyImpl;

    bool isPrintable = false;
    UniChar unicharCode = 0;
    if (completionShiftReleased) {
      keyImpl = new PVKeyImpl(OVKeyCode::LeftShift, vanillaModifiers);
    } else if ([chars length] > 0) {
      unicharCode = [chars characterAtIndex:0];

      // translates CTRL-[A-Z] to the correct PVKeyImpl
      if (cocoaModifiers & NSEventModifierFlagControl) {
        UniChar digitCode = OVCAsciiDigitForVirtualKeyCode(virtualKeyCode);
        if (digitCode && unicharCode < 32) {
          unicharCode = digitCode;
        } else if (unicharCode < 27) {
          unicharCode += ('a' - 1);
        } else {
          switch (unicharCode) {
            case 27:
              unicharCode =
                  (cocoaModifiers & NSEventModifierFlagShift) ? '{' : '[';
              break;
            case 28:
              unicharCode =
                  (cocoaModifiers & NSEventModifierFlagShift) ? '|' : '\\';
              break;
            case 29:
              unicharCode =
                  (cocoaModifiers & NSEventModifierFlagShift) ? '}' : ']';
              break;
            case 31:
              unicharCode =
                  (cocoaModifiers & NSEventModifierFlagShift) ? '_' : '-';
              break;
          }
        }
      }

      UniChar remappedNSEventCode = unicharCode;

      // remap; fix 10.6 "bug"
      switch (unicharCode) {
        case NSBackTabCharacter:
          // AppKit reports Shift+Tab as back-tab (0x19), rather than Tab.
          // Preserve Shift in the modifier mask and normalize the key code.
          remappedNSEventCode = (UniChar)OVKeyCode::Tab;
          break;
        case NSEnterCharacter:
          // Keypad Enter arrives as 0x03 instead of Return.
          remappedNSEventCode = (UniChar)OVKeyCode::Return;
          break;
        case NSUpArrowFunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::Up;
          break;
        case NSDownArrowFunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::Down;
          break;
        case NSLeftArrowFunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::Left;
          break;
        case NSRightArrowFunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::Right;
          break;
        case NSDeleteFunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::Delete;
          break;
        case NSHomeFunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::Home;
          break;
        case NSEndFunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::End;
          break;
        case NSPageUpFunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::PageUp;
          break;
        case NSPageDownFunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::PageDown;
          break;
        case NSF1FunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::F1;
          break;
        case NSF2FunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::F2;
          break;
        case NSF3FunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::F3;
          break;
        case NSF4FunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::F4;
          break;
        case NSF5FunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::F5;
          break;
        case NSF6FunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::F6;
          break;
        case NSF7FunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::F7;
          break;
        case NSF8FunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::F8;
          break;
        case NSF9FunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::F9;
          break;
        case NSF10FunctionKey:
          remappedNSEventCode = (UniChar)OVKeyCode::F10;
          break;
      }

      unicharCode = remappedNSEventCode;

      if (unicharCode < 128) {
        //                if (!isprint((char)unicharCode) && (cocoaModifiers &
        //                NSShiftKeyMask)) vanillaModifiers |= OVKeyMask::Shift;
        keyImpl = new PVKeyImpl(unicharCode, vanillaModifiers);
      } else {
        keyImpl = new PVKeyImpl(string([chars UTF8String]), vanillaModifiers);
        isPrintable = true;
      }
    } else {
      //		    if (cocoaModifiers & NSShiftKeyMask)
      // vanillaModifiers |= OVKeyMask::Shift;
      UniChar digitCode =
          (cocoaModifiers & NSEventModifierFlagControl)
              ? OVCAsciiDigitForVirtualKeyCode(virtualKeyCode)
              : 0;
      keyImpl = new PVKeyImpl(digitCode, vanillaModifiers);
    }

    OVKey key(keyImpl);

    id appDelegate = [NSApp delegate];

    // Backslash + Ctrl
#if (MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_X_VERSION_10_5)
    if (key.isCtrlPressed() && key.keyCode() == '\\') {
      OVKeyValueMap kvm = [OpenVanillaLoader sharedLoader]->configKeyValueMap();
      string shouldUseControlBackslahs =
          kvm.stringValueForKey("ToggleInputMethodWithControlBackslash");
      if (shouldUseControlBackslahs == "true") {
        [_composingBuffer setString:[NSString string]];
        [self commitComposition:sender];
        [self _resetUI];

        NSRect lineHeightRect;
        NSDictionary *attribute =
            [sender attributesForCharacterIndex:0
                            lineHeightRectangle:&lineHeightRect];
        NSPoint cursorPosition = lineHeightRect.origin;

        [[appDelegate inputMethodToggleWindowController]
            useScreenOfPoint:cursorPosition];
        [[appDelegate inputMethodToggleWindowController] moveToNextInputMethod];
        return YES;
      }
    }
#endif

    // NSLog(@"hanlding event, code = %d (%d or %x), modifiers = %x, vkeycode =
    // %x", unicharCode, (char)unicharCode, (char)unicharCode, vanillaModifiers,
    // virtualKeyCode);

    isHandled = _context->handleKeyEvent(&key);

    if (_context->composingText()->isCommitted()) {
      [_composingBuffer
          setString:[NSString stringWithUTF8String:_context->composingText()
                                                       ->composedCommittedText()
                                                       .c_str()]];
      // commitComposition: empties the buffer
      NSString *committed = [[_composingBuffer copy] autorelease];
      _commitFromOurselves = YES;
      [self commitComposition:sender];
      _context->composingText()->finishCommit();
      if ([OpenVanillaLoader sharedLoader]->primaryInputMethod() ==
          "SmartMandarin")
        [appDelegate smartMandarinDidCommitText:committed];
    }

    PVCombinedUTF16TextBuffer combinedBuffer(
        *(_context->composingText()),
        *(_context->readingText()) /* , true, true */);
    string promptText = loaderService->prompt();
    PVTextBuffer promptBuffer;

    if (promptText.size()) {
      string logText = loaderService->log();
      promptBuffer.setText(logText);
      promptBuffer.setCursorPosition(
          OVUTF8Helper::SplitStringByCodePoint(logText).size());
      promptBuffer.updateDisplay();

      PVTextBuffer newBuffer;
      newBuffer.setText(combinedBuffer.composedText());
      newBuffer.setCursorPosition(combinedBuffer.cursorPosition());
      newBuffer.updateDisplay();
      combinedBuffer = PVCombinedUTF16TextBuffer(promptBuffer, newBuffer);
      [_composingBuffer setString:@" "];
    } else {
      [_composingBuffer
          setString:[NSString stringWithUTF8String:combinedBuffer.composedText()
                                                       .c_str()]];
    }

    size_t cursorIndex = 0;
    cursorIndex = combinedBuffer.wideCursorPosition();

    // obtain the cursor position; note the cursor index can't be composing
    // buffer's length this part needs to be very careful, outbound index causes
    // crash

    NSRect lineHeightRect;
    NSPoint cursorPosition;
    float fontHeight;

    if (promptText.size()) {
      NSDictionary *attribute =
          [sender attributesForCharacterIndex:0
                          lineHeightRectangle:&lineHeightRect];
      cursorPosition = lineHeightRect.origin;
      //			cursorPosition = [self
      //_fixCursorPosition:cursorPosition];
      float bufferHeight = 0;
      NSFont *currentFont = [attribute objectForKey:NSFontAttributeName];
      if (currentFont != nil) {
        bufferHeight = [currentFont pointSize];
      } else {
        bufferHeight = lineHeightRect.size.height;
      }
      [[appDelegate searchController] setBufferHeight:bufferHeight];
      string promptDescription = loaderService->promptDescription();
      string buffer = combinedBuffer.composedText();
      cursorIndex = combinedBuffer.wideCursorPosition();
      if ([self _fixCursorPosition:cursorPosition])
        [[appDelegate searchController]
               showWithPrompt:[NSString stringWithUTF8String:promptText.c_str()]
            promptDescription:[NSString stringWithUTF8String:promptDescription
                                                                 .c_str()]
                       buffer:[NSString stringWithUTF8String:buffer.c_str()]
                        point:cursorPosition
                  readingFrom:(int)promptBuffer.cursorPosition()
                readingLength:(int)_context->composingText()->codePointCount()
                  cursorIndex:(int)cursorIndex];
      else
        [[appDelegate searchController]
               showWithPrompt:[NSString stringWithUTF8String:promptText.c_str()]
            promptDescription:[NSString stringWithUTF8String:promptDescription
                                                                 .c_str()]
                       buffer:[NSString stringWithUTF8String:buffer.c_str()]
                  readingFrom:(int)promptBuffer.cursorPosition()
                readingLength:(int)_context->composingText()->codePointCount()
                  cursorIndex:(int)cursorIndex];

      cursorPosition = [[appDelegate searchController] cursorPosition];
      fontHeight = [[appDelegate searchController] bufferHeight];
    } else {
      [[appDelegate loadedSearchController] hide];
      if (_context->composingText()->shouldUpdate() ||
          _context->readingText()->shouldUpdate()) {
        if (cursorIndex && cursorIndex >= [_composingBuffer length])
          cursorIndex = [_composingBuffer length];
        [self _updateClient:sender
             cursorPosition:(int)cursorIndex
               segmentPairs:combinedBuffer.wideSegmentPairs()];
        _context->composingText()->finishUpdate();
        _context->readingText()->finishUpdate();
      }
      cursorIndex = combinedBuffer.wideCursorPosition();
      if (cursorIndex && cursorIndex >= [_composingBuffer length]) {
        if ([_composingBuffer length])
          cursorIndex = [_composingBuffer length] - 1;
        else
          cursorIndex = 0;
      }
      [sender attributesForCharacterIndex:cursorIndex
                      lineHeightRectangle:&lineHeightRect];
      cursorPosition = lineHeightRect.origin;
      fontHeight = lineHeightRect.size.height;
    }

    // NSLog(@"cursorPosition: %f, %f", cursorPosition.x, cursorPosition.y);

    // update candiates
    PVHorizontalCandidatePanel *horizontalPanel =
        _context->candidateService()->accessHorizontalCandidatePanel();
    PVVerticalCandidatePanel *verticalPanel =
        _context->candidateService()->accessVerticalCandidatePanel();
    PVOneDimensionalCandidatePanel *oneDimensionalPanel = verticalPanel;
    OVCandidatePanel *lastUsedPanel =
        _context->candidateService()->lastUsedPanel();

    // Core panels can switch between horizontal completion and vertical
    // selection in one event. Explicitly dismiss the previous native window.
    if (lastUsedPanel != horizontalPanel || !horizontalPanel->isVisible())
      [[appDelegate loadedHorizontalCandidateController] hide];
    if (lastUsedPanel != verticalPanel || !verticalPanel->isVisible())
      [[appDelegate loadedVerticalCandidateController] hide];
    if (lastUsedPanel !=
            _context->candidateService()->accessPlainTextCandidatePanel() ||
        !_context->candidateService()->accessPlainTextCandidatePanel()->isVisible())
      [[[appDelegate loadedPlainTextCandidateController] window]
          orderOut:self];

    if (lastUsedPanel == horizontalPanel || lastUsedPanel == verticalPanel) {
      if (lastUsedPanel == verticalPanel) {
        oneDimensionalPanel = verticalPanel;
        [[appDelegate verticalCandidateController] setFontHeight:fontHeight];
        [[appDelegate verticalCandidateController]
            updateContent:verticalPanel
                  atPoint:cursorPosition];
        oneDimensionalPanel->finishUpdate();
      } else {
        oneDimensionalPanel = horizontalPanel;
        [[appDelegate horizontalCandidateController] setFontHeight:fontHeight];
        [[appDelegate horizontalCandidateController]
            updateContent:horizontalPanel
                  atPoint:cursorPosition];
        oneDimensionalPanel->finishUpdate();
      }
    }

    PVPlainTextCandidatePanel *plainTextPanel =
        _context->candidateService()->accessPlainTextCandidatePanel();
    if (lastUsedPanel == plainTextPanel) {
      [[appDelegate plainTextCandidateController] updateContent:plainTextPanel
                                                        atPoint:cursorPosition];
      plainTextPanel->finishUpdate();
    }

    if ((!oneDimensionalPanel->isVisible() && !plainTextPanel->isVisible()) &&
        _context->composingText()->toolTipText().size()) {
      [[appDelegate tooltipController]
          showToolTip:[NSString stringWithUTF8String:_context->composingText()
                                                         ->toolTipText()
                                                         .c_str()]
              atPoint:cursorPosition];
      _context->composingText()->clearToolTip();
    } else {
      [[appDelegate loadedTooltipController] hide];
    }

    if (loaderService->shouldBeep()) {
      OVKeyValueMap kvm = [OpenVanillaLoader sharedLoader]->configKeyValueMap();
      string shouldPlaySound =
          kvm.stringValueForKey("ShouldPlaySoundOnTypingError");
      string soundFilename = kvm.stringValueForKey("SoundFilename");
      if (shouldPlaySound == "true") {
        if (!soundFilename.size() || soundFilename == "Default") {
#if (MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_X_VERSION_10_5)
          AudioServicesPlayAlertSound(kUserPreferredAlert);
#else
          NSBeep();
#endif
        } else {
          NSSound *userSound = [[[NSSound alloc]
              initWithContentsOfFile:[NSString
                                         stringWithUTF8String:soundFilename
                                                                  .c_str()]
                         byReference:YES] autorelease];
          if (userSound) [userSound play];
        }
      }
    }

    if (!secureInputComposition && loaderService->notifyMessage().size()) {
      vector<string> messages = loaderService->notifyMessage();
      for (vector<string>::iterator iter = messages.begin();
           iter != messages.end(); ++iter) {
        string notifymessage = *iter;
        NSString *messgae =
            [NSString stringWithUTF8String:notifymessage.c_str()];
        [CVNotifyController notify:messgae];
      }
    }
    if (!secureInputComposition && loaderService->loaderFeatureKey().length()) {
      string key = loaderService->loaderFeatureKey();
      string value = loaderService->loaderFeatureValue();

      if (key == "LaunchApp") {
        NSString *applicationPath =
            [NSString stringWithUTF8String:value.c_str()];
        if ([applicationPath length]) {
          [[NSWorkspace sharedWorkspace]
              openURL:[NSURL fileURLWithPath:applicationPath]];
        }
      }
    }

    if (!secureInputComposition && loaderService->URLToOpen().size()) {
      [[NSWorkspace sharedWorkspace]
          openURL:[NSURL
                      URLWithString:[NSString
                                        stringWithUTF8String:loaderService
                                                                 ->URLToOpen()
                                                                 .c_str()]]];
    }

    string savedPrompt = loaderService->prompt();
    string savedPromptDescription = loaderService->promptDescription();
    string savedLog = loaderService->log();
    loaderService->resetState();
    loaderService->setPrompt(savedPrompt);
    loaderService->setPromptDescription(savedPromptDescription);
    loaderService->setLog(savedLog);

    return isHandled;
  }

  return NO;
}

#pragma mark -
#pragma mark Input Menu actions

- (void)_resetUI {
  PVLoaderService *loaderService = [OpenVanillaLoader sharedLoaderService];
  CVApplicationController *applicationController =
      (CVApplicationController *)[NSApp delegate];
  // Null before boot has built one; the windows below still want hiding.
  if (loaderService) loaderService->resetState();
  [[applicationController loadedVerticalCandidateController] hide];
  [[applicationController loadedHorizontalCandidateController] hide];
  //	[[[NSApp delegate] plainTextCandidateController] hideTextWindow];
  [[applicationController loadedTooltipController] hide];
  [[applicationController loadedSearchController] hide];
}
- (void)switchInputMethodAction:(id)sender {
  // The menu is built from loader state and is empty while the loader is
  // unusable (see -menu), but a menu opened a moment earlier can still be
  // clicked into a reload. Dropping the click is the honest answer: the reload
  // re-reads this very config as it finishes.
  if (![OpenVanillaLoader waitForLoaderReadyWithTimeout:0]) return;

  NSMenuItem *menuItem = [sender objectForKey:@"IMKCommandMenuItem"];
  [OpenVanillaLoader sharedLoader]->setPrimaryInputMethod(
      [[menuItem representedObject] UTF8String]);
  [[OpenVanillaLoader sharedInstance] noteUserExplicitlySelectedInputMethod];
  [OpenVanillaLoader sharedLoader]->syncSandwichConfig();

  [self _resetUI];
  NSString *msg =
      [NSString stringWithFormat:@"%@%@", LFLSTR(@"Current Input Method:"),
                                 [menuItem title]];
  [CVNotifyController notify:msg];
}
- (void)toggleOutputFilterAction:(id)sender {
  // Same reason as switchInputMethodAction: above.
  if (![OpenVanillaLoader waitForLoaderReadyWithTimeout:0]) return;

  NSMenuItem *menuItem = [sender objectForKey:@"IMKCommandMenuItem"];
  string identifier = [[menuItem representedObject] UTF8String];
  [OpenVanillaLoader sharedLoader]->toggleOutputFilter(identifier);
  [self _resetUI];
  [self _notifyOutputFilter:identifier title:[menuItem title]];
}

- (void)_notifyOutputFilter:(const string &)identifier title:(NSString *)title {
  NSString *msg;
  if ([OpenVanillaLoader sharedLoader]->isOutputFilterActivated(identifier)) {
    msg = [NSString stringWithFormat:@"%@%@", LFLSTR(@"Enable "), title];
  } else {
    msg = [NSString stringWithFormat:@"%@%@", LFLSTR(@"Disable "), title];
  }
  [CVNotifyController notify:msg];
}

// NO when the filter is unavailable, so the key keeps its ordinary meaning.
- (BOOL)_toggleFullWidthOutputFilter {
  const string identifier = "OVOFFullWidthCharacter";
  PVLoader *loader = [OpenVanillaLoader sharedLoader];
  if (loader->isFailedModule(identifier)) return NO;
  // excluded modules are not loaded, so they are missing from this list
  string name;
  vector<pair<string, string> > pairs = loader->allOutputFilterIdentifiersAndNames();
  for (vector<pair<string, string> >::iterator i = pairs.begin(); i != pairs.end(); ++i)
    if (i->first == identifier) name = i->second;
  if (name.empty()) return NO;
  loader->toggleOutputFilter(identifier);
  [self _notifyOutputFilter:identifier title:[NSString stringWithUTF8String:name.c_str()]];
  return YES;
}
- (void)toggleAroundFilterAction:(id)sender {
  // Same reason as switchInputMethodAction: above.
  if (![OpenVanillaLoader waitForLoaderReadyWithTimeout:0]) return;

  NSMenuItem *menuItem = [sender objectForKey:@"IMKCommandMenuItem"];
  string identifier = [[menuItem representedObject] UTF8String];
  [OpenVanillaLoader sharedLoader]->toggleAroundFilter(identifier);
  // A filter that was off missed any setting changed meanwhile.
  [OpenVanillaLoader sharedLoader]->syncSandwichConfig();
  [self _resetUI];

  NSString *msg;
  if ([OpenVanillaLoader sharedLoader]->isAroundFilterActivated(identifier)) {
    msg = [NSString
        stringWithFormat:@"%@%@", LFLSTR(@"Enable "), [menuItem title]];
  } else {
    msg = [NSString
        stringWithFormat:@"%@%@", LFLSTR(@"Disable "), [menuItem title]];
  }
  [CVNotifyController notify:msg];
}
- (void)symbolAction:(id)sender {
  CVSymbolController *symbolController =
      [(CVApplicationController *)[NSApp delegate] symbolController];
  if ([[symbolController window] isVisible]) {
    [symbolController hide:self];
  } else {
    [symbolController show:self];
  }
}
- (void)helpAction:(id)sender {
  NSString *urlString = @"https://github.com/chiakich/ChiaKey";
  NSURL *url = [NSURL URLWithString:urlString];
  [[NSWorkspace sharedWorkspace] openURL:url];
  [self _resetUI];
}

- (void)preferenceAction:(id)sender {
  NSString *sharedSupprtPath = [[NSBundle mainBundle] sharedSupportPath];

#if (MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_X_VERSION_10_5)
  NSString *preferencePath =
      [sharedSupprtPath stringByAppendingPathComponent:@"Preferences.app"];
#else
  NSString *preferencePath =
      [sharedSupprtPath stringByAppendingPathComponent:@"PreferencesTiger.app"];
#endif

  NSURL *preferenceURL = [NSURL fileURLWithPath:preferencePath];
  if (![[NSWorkspace sharedWorkspace] openURL:preferenceURL]) {
    if (@available(macOS 10.15, *)) {
      // Derived from our own identifier rather than hard-coded: a dev install
      // renames both bundles, and looking up the release id from there would
      // open the release preferences instead.
      NSString *preferencesIdentifier = [[[NSBundle mainBundle] bundleIdentifier]
          stringByAppendingString:@".Preferences"];
      NSURL *applicationURL = [[NSWorkspace sharedWorkspace]
          URLForApplicationWithBundleIdentifier:preferencesIdentifier];
      if (applicationURL) {
        [[NSWorkspace sharedWorkspace]
            openApplicationAtURL:applicationURL
                    configuration:[NSWorkspaceOpenConfiguration configuration]
                completionHandler:nil];
      }
    }
  }
  [self _resetUI];
}

- (void)reportInputMethodIssueAction:(id)sender {
  NSString *urlString = @"https://github.com/chiakich/ChiaKey/issues/new/choose";
  NSURL *url = [NSURL URLWithString:urlString];
  [[NSWorkspace sharedWorkspace] openURL:url];
  [self _resetUI];
}

- (void)reportCandidateIssueAction:(id)sender {
  NSString *urlString =
      @"https://github.com/chiakich/ChiaKey-Lexicon/issues/new/choose";
  NSURL *url = [NSURL URLWithString:urlString];
  [[NSWorkspace sharedWorkspace] openURL:url];
  [self _resetUI];
}

- (void)aboutAction:(id)sender {
  [(CVApplicationController *)[NSApp delegate] showAboutWindow:sender];
  [self _resetUI];
}

#pragma mark The Input Menu

- (NSMenuItem *)_createMenuItemWithIndentifer:(string)identifier
                                localizedName:(NSString *)localizedName
                                keyEquivalent:(NSString *)key {
  NSMenuItem *menuItem = [[[NSMenuItem alloc] init] autorelease];
  if ([OpenVanillaLoader sharedLoader]->isFailedModule(identifier)) {
    [menuItem setEnabled:NO];
  } else {
    if ([OpenVanillaLoader sharedLoader]->primaryInputMethod() == identifier)
      [menuItem setState:NSControlStateValueOn];

    [menuItem setTarget:self];
    [menuItem setAction:@selector(switchInputMethodAction:)];
    [menuItem
        setRepresentedObject:[NSString
                                 stringWithUTF8String:identifier.c_str()]];
  }
  [menuItem setTitle:localizedName];
  if (key && [key length] > 0) {
    [menuItem setKeyEquivalent:key];
    [menuItem setKeyEquivalentModifierMask:NSEventModifierFlagCommand |
                                           NSEventModifierFlagControl];
  }
  return menuItem;
}

- (NSMenu *)menu {
  NSMenu *menu = [[[NSMenu alloc] init] autorelease];

  // Every item below is loader state, and each query would dereference a
  // null loader while boot is still loading on a cold disk. An empty menu is
  // the honest answer until then; the next menu open offers the real one.
  if (![OpenVanillaLoader waitForLoaderReadyWithTimeout:0]) return menu;

  NSArray *a = [(CVApplicationController *)[NSApp delegate] inputMethodsArray];
  NSEnumerator *e = [a objectEnumerator];
  NSDictionary *d = nil;
  while (d = [e nextObject]) {
    NSString *identifier = [d valueForKey:@"identifier"];
    NSString *localizedName = [d valueForKey:@"localizedName"];
    [menu
        addItem:[self _createMenuItemWithIndentifer:string(
                                                        [identifier UTF8String])
                                      localizedName:localizedName
                                      keyEquivalent:nil]];
  }

  vector<pair<string, string> >::iterator iter;
  vector<pair<string, string> > idNamePairs;

  [menu addItem:[NSMenuItem separatorItem]];

  idNamePairs =
      [OpenVanillaLoader sharedLoader]->allAroundFilterIdentifiersAndNames();
  for (iter = idNamePairs.begin(); iter != idNamePairs.end(); ++iter) {
    pair<string, string> idNamePair = *iter;
    string identifier = idNamePair.first;
    string localizedName = idNamePair.second;

    if (OVWildcard::Match(identifier, "ReverseLookup-*")) {
      continue;
    }

    if (identifier == "Evaluator") {
      if (![OpenVanillaLoader sharedLoader]->isAroundFilterActivated(
              identifier)) {
        [OpenVanillaLoader sharedLoader]->toggleAroundFilter(identifier);
      }
      continue;
    }
    NSMenuItem *menuItem = [[[NSMenuItem alloc] init] autorelease];

    if ([OpenVanillaLoader sharedLoader]->isFailedModule(identifier)) {
      [menuItem setEnabled:NO];
    } else {
      if ([OpenVanillaLoader sharedLoader]->isAroundFilterActivated(identifier))
        [menuItem setState:NSControlStateValueOn];

      [menuItem setTarget:self];
      [menuItem setAction:@selector(toggleAroundFilterAction:)];
      [menuItem
          setRepresentedObject:[NSString
                                   stringWithUTF8String:identifier.c_str()]];
    }
    [menuItem setTitle:[NSString stringWithUTF8String:localizedName.c_str()]];
    [menu addItem:menuItem];
  }

  [menu addItem:[NSMenuItem separatorItem]];

  idNamePairs =
      [OpenVanillaLoader sharedLoader]->allOutputFilterIdentifiersAndNames();
  for (iter = idNamePairs.begin(); iter != idNamePairs.end(); ++iter) {
    pair<string, string> idNamePair = *iter;
    string identifier = idNamePair.first;
    string localizedName = idNamePair.second;

    if (identifier == "OVOFHanConvert-SC2TC") continue;

    NSMenuItem *menuItem = [[[NSMenuItem alloc] init] autorelease];

    if ([OpenVanillaLoader sharedLoader]->isFailedModule(identifier))
      [menuItem setEnabled:NO];

    if ([OpenVanillaLoader sharedLoader]->isOutputFilterActivated(identifier))
      [menuItem setState:NSControlStateValueOn];

    if (identifier == "OVOFFullWidthCharacter") {
      [menuItem setKeyEquivalent:@" "];
      [menuItem setKeyEquivalentModifierMask:NSEventModifierFlagCommand |
                                             NSEventModifierFlagShift];
    }

    if (identifier == "OVOFHanConvert-TC2SC") {
      [menuItem setKeyEquivalent:@"g"];
      [menuItem
          setKeyEquivalentModifierMask:NSEventModifierFlagCommand |
                                       NSEventModifierFlagControl];
    }

    [menuItem setTarget:self];
    [menuItem setAction:@selector(toggleOutputFilterAction:)];
    [menuItem
        setRepresentedObject:[NSString
                                 stringWithUTF8String:identifier.c_str()]];
    [menuItem setTitle:[NSString stringWithUTF8String:localizedName.c_str()]];
    [menu addItem:menuItem];
  }

  [menu addItem:[NSMenuItem separatorItem]];

  NSMenuItem *symbolMenuItem = [[[NSMenuItem alloc] init] autorelease];
  [symbolMenuItem setTarget:self];
  [symbolMenuItem setAction:@selector(symbolAction:)];
  [symbolMenuItem setTitle:LFLSTR(@"Symbols")];
  [symbolMenuItem setKeyEquivalent:@"."];
  [symbolMenuItem
      setKeyEquivalentModifierMask:NSEventModifierFlagCommand |
                                   NSEventModifierFlagControl];
  [menu addItem:symbolMenuItem];

  NSMenuItem *helpMenuItem = [[[NSMenuItem alloc] init] autorelease];
  [helpMenuItem setTarget:self];
  [helpMenuItem setAction:@selector(helpAction:)];
  [helpMenuItem setTitle:LFLSTR(@"Help")];
  [menu addItem:helpMenuItem];

  NSMenuItem *prefMenuItem = [[[NSMenuItem alloc] init] autorelease];
  [prefMenuItem setTarget:self];
  [prefMenuItem setAction:@selector(preferenceAction:)];
  [prefMenuItem setTitle:LFLSTR(@"Preferences...")];
  [menu addItem:prefMenuItem];

  NSMenuItem *reportInputMethodIssueMenuItem =
      [[[NSMenuItem alloc] init] autorelease];
  [reportInputMethodIssueMenuItem setTarget:self];
  [reportInputMethodIssueMenuItem
      setAction:@selector(reportInputMethodIssueAction:)];
  [reportInputMethodIssueMenuItem setTitle:LFLSTR(@"Report Input Method Issue")];
  [menu addItem:reportInputMethodIssueMenuItem];

  NSMenuItem *reportCandidateIssueMenuItem =
      [[[NSMenuItem alloc] init] autorelease];
  [reportCandidateIssueMenuItem setTarget:self];
  [reportCandidateIssueMenuItem
      setAction:@selector(reportCandidateIssueAction:)];
  [reportCandidateIssueMenuItem setTitle:LFLSTR(@"Report Candidate Issue")];
  [menu addItem:reportCandidateIssueMenuItem];

  NSMenuItem *aboutMenuItem = [[[NSMenuItem alloc] init] autorelease];
  [aboutMenuItem setTarget:self];
  [aboutMenuItem setAction:@selector(aboutAction:)];
  [aboutMenuItem setTitle:LFLSTR(@"About ChiaKey")];
  [menu addItem:aboutMenuItem];

  return menu;
}
@end
