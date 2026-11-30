#import <Cocoa/Cocoa.h>
#define SWELL_PROVIDED_BY_APP
#include <reaper_plugin.h>

static NSTimer* timer;
static bool hasText(NSView* view, NSString* text) {
  if ([view isKindOfClass:[NSTextField class]] && [[(NSTextField*)view stringValue] isEqualToString:text]) return true;
  for (NSView* child in view.subviews) if (hasText(child,text)) return true;
  return false;
}
static NSButton* button(NSView* view, bool cancel) {
  if ([view isKindOfClass:[NSButton class]]) {
    NSButton* b=(NSButton*)view;
    if (b.enabled && ([b.keyEquivalent isEqualToString:cancel ? @"\033" : @"\r"] ||
        [b.title isEqualToString:cancel ? @"Cancel" : @"OK"])) return b;
  }
  for (NSView* child in view.subviews) if (auto found=button(child,cancel)) return found;
  return nil;
}
extern "C" REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(REAPER_PLUGIN_HINSTANCE, reaper_plugin_info_t* host) {
  if (!host) { [timer invalidate]; timer=nil; return 0; }
  auto path=reinterpret_cast<const char*(*)()>(host->GetFunc("GetResourcePath"));
  if (!path) return 0;
  NSString* profile=[NSString stringWithUTF8String:path()];
  NSString* prefix=profile.lastPathComponent;
  if (![prefix hasPrefix:@"native-"]) return 0;
  NSArray* cases=@[@"message",@"inputs",@"cancel"];
  __block NSUInteger index=0;
  timer=[NSTimer timerWithTimeInterval:0.20 repeats:YES block:^(NSTimer*) {
    if (index==cases.count) return;
    NSString* title=[NSString stringWithFormat:@"%@-%@",prefix,cases[index]];
    for (NSWindow* w in NSApp.windows) {
      if (!w.visible || (! [w.title isEqualToString:title] && !hasText(w.contentView,title))) continue;
      bool cancel=index==2;
      NSButton* b=button(w.contentView,cancel);
      if (!b && !cancel) b=(NSButton*)w.defaultButtonCell.controlView;
      if (![b isKindOfClass:[NSButton class]]) continue;
      ++index;
      [b performClick:nil];
      return;
    }
  }];
  for (NSString* mode in @[NSRunLoopCommonModes,NSModalPanelRunLoopMode])
    [[NSRunLoop mainRunLoop] addTimer:timer forMode:mode];
  return 1;
}
