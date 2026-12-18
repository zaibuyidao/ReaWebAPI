#import <Cocoa/Cocoa.h>
#import <ApplicationServices/ApplicationServices.h>
#include <unistd.h>

static id attribute(id element, CFStringRef name) {
  CFTypeRef result = NULL;
  if (!element || AXUIElementCopyAttributeValue((__bridge AXUIElementRef)element, name, &result))
    return nil;
  return CFBridgingRelease(result);
}

static id control(id element, NSString* identifier, int depth) {
  if ([attribute(element, kAXIdentifierAttribute) isEqual:identifier]) return element;
  if (depth && ![attribute(element, kAXRoleAttribute) isEqual:@"AXScrollArea"]) {
    for (id child in attribute(element, kAXChildrenAttribute)) {
      id found = control(child, identifier, depth-1);
      if (found) return found;
    }
  }
  return nil;
}

int main(int argc, char** argv) {
  @autoreleasepool {
    if (argc != 3 || !AXIsProcessTrusted()) return 1;
    const pid_t pid = atoi(argv[1]);
    NSRunningApplication* target = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
    if (![target.executableURL.path hasSuffix:@"/REAPER.app/Contents/MacOS/REAPER"]) return 2;
    NSString* dir = [NSString stringWithUTF8String:argv[2]].stringByResolvingSymlinksInPath;
    NSFileManager* fs = NSFileManager.defaultManager;
    if (![dir.lastPathComponent isEqual:@"App"] ||
        ![fs fileExistsAtPath:[dir stringByAppendingPathComponent:@"sdk-save-ordinary.rpp"]] ||
        [fs fileExistsAtPath:[dir stringByAppendingPathComponent:@"sdk-save-as.rpp"]] ||
        [fs fileExistsAtPath:[dir stringByAppendingPathComponent:@"sdk-save-as"]]) return 3;
    id app = CFBridgingRelease(AXUIElementCreateApplication(pid));
    for (id panel in attribute(app, kAXWindowsAttribute)) {
      if (![attribute(panel, kAXIdentifierAttribute) isEqual:@"save-panel"] ||
          ![attribute(panel, kAXTitleAttribute) isEqual:@"Save Project"]) continue;
      id folder = control(panel, @"where popup", 4);
      id field = control(panel, @"saveAsNameTextField", 4);
      id button = control(panel, @"OKButton", 4);
      if (![attribute(folder, kAXValueAttribute) isEqual:dir.lastPathComponent] ||
          ![attribute(button, kAXTitleAttribute) isEqual:@"Save"]) return 4;
      NSString* current = attribute(field, kAXValueAttribute);
      NSString* name = @"sdk-save-as";
      if ([current isEqual:@"sdk-save-ordinary.rpp"]) name = @"sdk-save-as.rpp";
      else if (![current isEqual:@"sdk-save-ordinary"]) return 5;
      if (AXUIElementSetAttributeValue((__bridge AXUIElementRef)field, kAXValueAttribute,
                                      (__bridge CFStringRef)name)) return 6;
      usleep(200000);
      if (![attribute(field, kAXValueAttribute) isEqual:name] ||
          ![attribute(folder, kAXValueAttribute) isEqual:dir.lastPathComponent]) return 7;
      return AXUIElementPerformAction((__bridge AXUIElementRef)button, kAXPressAction) == kAXErrorSuccess ? 0 : 8;
    }
    return 9;
  }
}
