#ifdef __APPLE__
#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>
#endif
#include <reaper_plugin.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace {
using Window = HWND (*)();
using OscInput = void (*)(const char*,const double*);
Window main_window, midi_editor;
OscInput osc_input;
bool osc_sent;
#ifdef __APPLE__
NSTimer* timer;
bool dismissEvaluation;
#else
UINT_PTR timer;
#endif
std::string directory, last_action;

void json_string(FILE* file, std::string_view value) {
  std::fputc('"',file);
  for (const unsigned char letter:value) {
    if (letter=='"' || letter=='\\') std::fputc('\\',file);
    if (letter<32) std::fprintf(file,"\\u%04x",unsigned(letter));
    else std::fputc(letter,file);
  }
  std::fputc('"',file);
}

void strings(FILE* file, const std::vector<std::string>& values) {
  std::fputc('[',file);
  bool first=true;
  for (const auto& value:values) {
    if (!first) std::fputc(',',file);
    json_string(file,value);
    first=false;
  }
  std::fputc(']',file);
}

std::string text(HWND window) {
  char value[4096]{};
  GetWindowText(window,value,sizeof(value));
  return value;
}

std::vector<std::string> visible_text(HWND window) {
  std::vector<std::string> rows;
  EnumChildWindows(window,[](HWND child, LPARAM context) -> BOOL {
    if (IsWindowVisible(child)) {
      auto label=text(child);
      if (!label.empty()) reinterpret_cast<std::vector<std::string>*>(context)->push_back(std::move(label));
    }
    return TRUE;
  },reinterpret_cast<LPARAM>(&rows));
  return rows;
}

std::vector<std::string> menu_labels(HWND window) {
  std::vector<std::string> labels;
  HMENU menu=GetMenu(window);
  if (!menu) return labels;
  for (int pos=0,count=GetMenuItemCount(menu);pos<count;++pos) {
    char label[512]{};
    MENUITEMINFO item{};
    item.cbSize=sizeof(item);
    item.fMask=MIIM_TYPE;
    item.dwTypeData=label;
    item.cch=sizeof(label);
    if (GetMenuItemInfo(menu,pos,TRUE,&item)) labels.emplace_back(label);
  }
  return labels;
}

struct Snapshot {
  FILE* file;
  HWND main;
  std::string action;
  bool first=true;
  HWND target=nullptr;
  unsigned command=0;
  bool shortcut=false;
};

BOOL visit_window(HWND window, LPARAM context) {
  if (!window || !IsWindowVisible(window)) return TRUE;
  auto& snapshot=*reinterpret_cast<Snapshot*>(context);
  auto* file=snapshot.file;
  const auto title=text(window);
  if (title=="Keyboard/MIDI/OSC Input") snapshot.shortcut=true;
  const auto token=reinterpret_cast<std::uintptr_t>(window);
  RECT bounds{};
  GetWindowRect(window,&bounds);
  char kind[128]{};
  GetClassName(window,kind,sizeof(kind));
  if (!snapshot.first) std::fputc(',',file);
  snapshot.first=false;
  std::fprintf(file,"{\"token\":\"%llx\",\"title\":",static_cast<unsigned long long>(token));
  json_string(file,title);
  std::fputs(",\"class\":",file);
  json_string(file,window==snapshot.main ? "REAPERwnd" : kind);
  std::fprintf(file,",\"rect\":[%d,%d,%d,%d],\"texts\":",bounds.left,std::min(bounds.top,bounds.bottom),
               bounds.right,std::max(bounds.top,bounds.bottom));
  const auto contents=visible_text(window);
  strings(file,contents);
  if (window==snapshot.main) {
    std::fputs(",\"menu\":",file);
    strings(file,menu_labels(window));
    std::fputs(",\"help\":",file);
    strings(file,contents);
  }
  if (title=="ReaScript console output" || title.find("Performance Meter")!=std::string::npos) {
    std::string combined;
    for (const auto& label:contents) combined+=label+'\n';
    std::fputs(",\"console\":",file);
    json_string(file,combined);
    std::fputs(",\"disk\":",file);
    strings(file,contents);
  }
  std::fputc('}',file);
  unsigned long long id=0;
  unsigned command=0;
  if (!snapshot.action.empty() && window!=snapshot.main &&
      std::sscanf(snapshot.action.c_str(),"%llx %u",&id,&command)==2 && id==token &&
      (command==0 || command==IDOK || command==IDCANCEL || command==IDYES || command==IDNO || command==VK_ESCAPE)) {
    snapshot.target=window;
    snapshot.command=command;
  }
  return TRUE;
}

#ifdef __APPLE__
NSButton* find_button(NSView* view, NSString* title) {
  if ([view isKindOfClass:[NSButton class]]) {
    NSButton* button=(NSButton*)view;
    if (button.enabled && [button.title isEqualToString:title]) return button;
  }
  for (NSView* child in view.subviews)
    if (NSButton* button=find_button(child,title)) return button;
  return nil;
}
#endif

void answer(HWND window, unsigned command) {
  if (command==VK_ESCAPE) {
#ifdef __APPLE__
    NSWindow* menu=((NSView*)window).window;
    NSEvent* escape=[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:0
      timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:menu.windowNumber context:nil
      characters:@"\033" charactersIgnoringModifiers:@"\033" isARepeat:NO keyCode:53];
    [NSApp postEvent:escape atStart:YES];
#else
    SendMessage(window,WM_KEYDOWN,VK_ESCAPE,0);
#endif
    return;
  }
#ifdef __APPLE__
  NSView* view=(NSView*)window;
  NSWindow* native_window=view.window;
  if (!command) {
    [native_window performClose:nil];
    return;
  }
  if (command==IDOK && native_window==NSApp.modalWindow) {
    const auto contents=visible_text(window);
    if (std::find(contents.begin(),contents.end(),"API test")!=contents.end() &&
        std::find(contents.begin(),contents.end(),"Hello, world!")!=contents.end()) {
      [NSApp stopModalWithCode:NSModalResponseOK];
      return;
    }
  }
  NSString* title=command==IDYES ? @"Yes" : command==IDNO ? @"No" : command==IDCANCEL ? @"Cancel" : @"OK";
  if (NSButton* button=find_button(view,title)) {
    [button performClick:nil];
    return;
  }
  if (command==IDCANCEL && [native_window isKindOfClass:[NSSavePanel class]]) {
    [(NSSavePanel*)native_window cancel:nil];
    return;
  }
#else
  if (!command) {
    HWND close_button=nullptr;
    EnumChildWindows(window,[](HWND child, LPARAM value) -> BOOL {
      if (IsWindowVisible(child) && text(child)=="Close" && GetWindowLong(child,GWL_ID)>0) {
        *reinterpret_cast<HWND*>(value)=child;
        return FALSE;
      }
      return TRUE;
    },reinterpret_cast<LPARAM>(&close_button));
    if (close_button) {
      SendMessage(window,WM_COMMAND,GetWindowLong(close_button,GWL_ID),reinterpret_cast<LPARAM>(close_button));
      return;
    }
  }
#endif
  if (command) SendMessage(window,WM_COMMAND,command,0);
  else SendMessage(window,WM_CLOSE,0,0);
}

void tick(HWND,UINT,UINT_PTR,DWORD) {
#ifdef __APPLE__
  static bool check_activation=true;
  if (check_activation) {
    check_activation=false;
    if (auto activate=std::fopen((directory+"/sdk-activate-fixture.txt").c_str(),"r")) {
      std::fclose(activate);
      [NSApp activateIgnoringOtherApps:YES];
    }
  }
  if (dismissEvaluation) {
    for (NSWindow* window in NSApp.windows) {
      if (!window.isVisible || ![window.title hasPrefix:@"About REAPER"]) continue;
      for (NSString* title in @[@"Still Evaluating",@"Still evaluating"]) {
        if (NSButton* button=find_button(window.contentView,title)) {
          [button performClick:nil];
          dismissEvaluation=false;
          break;
        }
      }
      break;
    }
  }
#endif
  const auto output=directory+"/sdk-swell-ui.json";
  const auto temporary=output+".tmp";
  FILE* file=std::fopen(temporary.c_str(),"w");
  if (!file) return;
  Snapshot snapshot{file,main_window ? main_window() : nullptr,{}};
  if (auto request=std::fopen((directory+"/sdk-swell-action.txt").c_str(),"r")) {
    char line[128]{};
    if (std::fgets(line,sizeof(line),request) && line!=last_action) snapshot.action=line;
    std::fclose(request);
  }
  POINT cursor{};
  GetCursorPos(&cursor);
  const HWND midi=midi_editor ? midi_editor() : nullptr;
  std::fprintf(file,"{\"cursor\":[%d,%d],\"windowColor\":%d,\"midiEditorVisible\":%s,\"windows\":[",
               cursor.x,cursor.y,GetSysColor(5),midi && IsWindowVisible(midi) ? "true" : "false");
  EnumWindows(visit_window,reinterpret_cast<LPARAM>(&snapshot));
  std::fputs("]}\n",file);
  std::fclose(file);
  std::rename(temporary.c_str(),output.c_str());
  if (snapshot.shortcut && osc_input && !osc_sent) {
    if (auto request=std::fopen((directory+"/sdk-osc-learn.txt").c_str(),"r")) {
      std::fclose(request);
      osc_sent=true;
      const double value=1.0;
      osc_input("/reaweb-sdk/test-action",&value);
    }
  }
  if (snapshot.target) {
    last_action=snapshot.action;
    answer(snapshot.target,snapshot.command);
  }
}
}

#ifdef __APPLE__
namespace {
std::vector<HWND> dockViews;
using SetNeedsDisplay=void(*)(id,SEL,BOOL);
using DrawMetal=void(*)(id,SEL,const RECT*);
SetNeedsDisplay originalSetNeedsDisplay=nullptr;
DrawMetal originalDrawMetal=nullptr;
Method dockMetalMethod=nullptr;
unsigned dockInvalidations=0;
unsigned dockMetalDraws=0;

bool isDockView(id view) {
  return std::find(dockViews.begin(),dockViews.end(),(HWND)view)!=dockViews.end();
}

void observeNeedsDisplay(id view,SEL command,BOOL needed) {
  originalSetNeedsDisplay(view,command,needed);
  if (needed && isDockView(view)) ++dockInvalidations;
}

void observeMetalDraw(id view,SEL command,const RECT* bounds) {
  originalDrawMetal(view,command,bounds);
  if (bounds && bounds->right>bounds->left && bounds->bottom>bounds->top && isDockView(view)) ++dockMetalDraws;
}
}

void stop_dock_invalidations() {
  if (originalSetNeedsDisplay) {
    const auto method=class_getInstanceMethod([NSView class],@selector(setNeedsDisplay:));
    method_setImplementation(method,reinterpret_cast<IMP>(originalSetNeedsDisplay));
    originalSetNeedsDisplay=nullptr;
  }
  if (originalDrawMetal) {
    method_setImplementation(dockMetalMethod,reinterpret_cast<IMP>(originalDrawMetal));
    originalDrawMetal=nullptr;
    dockMetalMethod=nullptr;
  }
  dockViews.clear();
}

bool observe_dock_invalidations(const std::vector<HWND>& views) {
  stop_dock_invalidations();
  if (views.empty()) return false;
  const auto method=class_getInstanceMethod([NSView class],@selector(setNeedsDisplay:));
  if (!method) return false;
  dockViews=views;
  dockInvalidations=0;
  dockMetalDraws=0;
  originalSetNeedsDisplay=reinterpret_cast<SetNeedsDisplay>(method_setImplementation(method,reinterpret_cast<IMP>(observeNeedsDisplay)));
  const auto selector=sel_registerName("swellDrawMetal:");
  for (const auto view:views) {
    if (const auto method=class_getInstanceMethod(object_getClass((id)view),selector)) {
      dockMetalMethod=method;
      originalDrawMetal=reinterpret_cast<DrawMetal>(method_setImplementation(method,reinterpret_cast<IMP>(observeMetalDraw)));
      break;
    }
  }
  return originalSetNeedsDisplay!=nullptr;
}

unsigned dock_invalidation_count() { return dockInvalidations; }
unsigned dock_metal_draw_count() { return dockMetalDraws; }

void focus_sdk_window(HWND window) {
  id object=(id)window;
  NSView* view=[object isKindOfClass:[NSWindow class]] ? [(NSWindow*)object contentView] : (NSView*)object;
  NSWindow* native_window=view.window;
  if (!native_window) return;
  [NSApp activateIgnoringOtherApps:YES];
  [native_window makeKeyAndOrderFront:nil];
  [native_window makeFirstResponder:view];
}
#endif

void start_sdk_ui_observer(const char* app, Window main, Window midi, OscInput osc) {
  directory=app;
  if (auto flag=std::fopen((directory+"/sdk-swell-observe.txt").c_str(),"r")) {
    std::fclose(flag);
    main_window=main;
    midi_editor=midi;
    osc_input=osc;
#ifdef __APPLE__
    const auto evaluation=directory+"/sdk-dismiss-evaluation.txt";
    if (auto flag=std::fopen(evaluation.c_str(),"r")) {
      std::fclose(flag);
      dismissEvaluation=true;
    }
    timer=[NSTimer timerWithTimeInterval:.12 repeats:YES block:^(NSTimer*) { tick(nullptr,0,0,0); }];
    for (NSString* mode in @[NSRunLoopCommonModes,NSModalPanelRunLoopMode,NSEventTrackingRunLoopMode])
      [[NSRunLoop mainRunLoop] addTimer:timer forMode:mode];
#else
    timer=SetTimer(nullptr,0,120,tick);
#endif
  }
}

void stop_sdk_ui_observer() {
#ifdef __APPLE__
  [timer invalidate];
  dismissEvaluation=false;
#else
  if (timer) KillTimer(nullptr,timer);
#endif
  timer=0;
  last_action.clear();
  osc_sent=false;
}
