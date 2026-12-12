//  OpenVanillaController.h

#import <Cocoa/Cocoa.h>
#import <InputMethodKit/InputMethodKit.h>

#import "OpenVanillaConfig.h"
#import "ChiaKeyDevLog.h"
#import "OpenVanillaLoader.h"

using namespace OpenVanilla;

@interface OpenVanillaController : IMKInputController {
  PVLoaderContext* _context;
  NSMutableString* _composingBuffer;
  BOOL _commitFromOurselves;
  BOOL _shiftKeyPressedForTemporaryEnglish;
  BOOL _shiftKeyTapCanceled;

  // Timed so a down/up pair too short to be a hand can be told apart from a tap.
  NSTimeInterval _shiftKeyPressedAt;

#if CHIAKEY_DEV_LOGGING
  // Sampled when Shift goes down, reported when a tap toggles English, so a
  // report can say what the gesture actually was.
  NSUInteger _shiftKeyPressedMouseButtons;
  NSPoint _shiftKeyPressedMouseLocation;
  NSUInteger _shiftKeyDownsDuringHold;
  unsigned short _lastKeyDownVirtualKeyCode;
  NSEventModifierFlags _lastKeyDownModifiers;
#endif

  // macOS aborts its own Caps Lock language switch when a key lands inside its
  // decision window; these let us finish the switch on its behalf.
  NSTimeInterval _pendingCapsTapTime;
  NSTimeInterval _bridgeStartedAt;
  NSTimeInterval _lastActivationTime;
  BOOL _bridgingToASCIISource;

  // An activateServer: that found no usable loader behind it; the next IMK
  // callback runs the activation setup it had to skip.
  BOOL _activationPending;

  // application-specific fixes
  BOOL _doNotClearContextStateEvenWithForcedCommit;
  BOOL _updateCommitStringBeforeCommit;
}
+ (void)setActiveContext:(OpenVanillaController*)context sender:(id)sender;
// YES while the active client has text a reload would drop.
+ (BOOL)compositionInProgress;
+ (NSTimeInterval)secondsSinceLastKeyEvent;
// Screen rect of the line being typed on, or NSZeroRect when unavailable.
+ (NSRect)currentCaretLineRect;
#pragma mark Send string to client.
+ (void)sendComposedStringToCurrentlyActiveContext:(NSString*)text;
- (void)sendComposedStringToClient:(NSString*)text sender:(id)sender;

- (void)_resetUI;

@end
