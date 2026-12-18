#ifdef __APPLE__
#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>
#endif
#include <reaper_plugin.h>

#include <algorithm>
#include <cctype>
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
constexpr unsigned retry_button=4;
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
  std::string value;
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
  std::string lower_title=title;
  std::transform(lower_title.begin(),lower_title.end(),lower_title.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
  if (lower_title.find("customiz")!=std::string::npos && lower_title.find("menu")!=std::string::npos) {
    std::vector<std::string> choices;
    EnumChildWindows(window,[](HWND child,LPARAM context)->BOOL {
      char kind[32]{};
      GetClassName(child,kind,sizeof(kind));
      if (std::strcmp(kind,"combobox") && std::strcmp(kind,"ComboBox") && std::strcmp(kind,"COMBOBOX")) return TRUE;
      auto& choices=*reinterpret_cast<std::vector<std::string>*>(context);
      const int count=static_cast<int>(SendMessage(child,CB_GETCOUNT,0,0));
      for (int i=0;i<count && i<512;++i) {
        char label[1024]{};
#ifdef __APPLE__
        SWELL_CB_GetItemText(GetParent(child),GetWindowLong(child,GWL_ID),i,label,sizeof(label));
#else
        const auto length=SendMessage(child,CB_GETLBTEXTLEN,i,0);
        if (length>0 && length<static_cast<LRESULT>(sizeof(label)))
          SendMessage(child,CB_GETLBTEXT,i,reinterpret_cast<LPARAM>(label));
#endif
        if (label[0]) choices.emplace_back(label);
      }
      return TRUE;
    },reinterpret_cast<LPARAM>(&choices));
    std::fputs(",\"menuChoices\":",file);
    strings(file,choices);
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
      (command==0 || command==IDOK || command==IDCANCEL || command==retry_button ||
       command==IDYES || command==IDNO || command==VK_ESCAPE)) {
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

NSTextField* find_edit(NSView* view) {
  if ([view isKindOfClass:[NSTextField class]] && [(NSTextField*)view isEditable]) return (NSTextField*)view;
  for (NSView* child in view.subviews)
    if (NSTextField* field=find_edit(child)) return field;
  return nil;
}

#endif

void answer(HWND window, unsigned command, const std::string& value) {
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
  if (!value.empty()) {
    if (command==IDOK && value.rfind("file:",0)==0 && [native_window.title isEqualToString:@"Save Project"]) {
      if (![native_window isKindOfClass:[NSSavePanel class]]) {
        std::fprintf(stderr,"SDK Save Project uses window class %s\n",NSStringFromClass(native_window.class).UTF8String);
        return;
      }
      auto* panel=(NSSavePanel*)native_window;
      NSString* path=[NSString stringWithUTF8String:value.c_str()+5];
      if (!path.isAbsolutePath) return;
      NSURL* folder=[NSURL fileURLWithPath:path.stringByDeletingLastPathComponent isDirectory:YES];
      if (![panel.directoryURL.path.stringByStandardizingPath isEqualToString:folder.path.stringByStandardizingPath])
        panel.directoryURL=folder;
      panel.nameFieldStringValue=path.lastPathComponent;
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW,250*NSEC_PER_MSEC),dispatch_get_main_queue(),^{
        if (!panel.isVisible) return;
        if (NSButton* save=find_button(panel.contentView,@"Save")) {
          [save performClick:nil];
          return;
        }
        NSButtonCell* cell=panel.defaultButtonCell;
        if (cell.isEnabled && [cell.title isEqualToString:@"Save"]) {
          [cell performClick:cell.controlView];
          return;
        }
        std::fprintf(stderr,"SDK Save Project has no enabled Save control\n");
      });
      return;
    }
    if (command!=IDOK || text(window)!="Save project as (ReaWebAPI)") return;
    NSTextField* field=find_edit(view);
    if (!field) return;
    [native_window makeFirstResponder:nil];
    field.stringValue=[NSString stringWithUTF8String:value.c_str()];
  }
  if (!command) {
    [native_window performClose:nil];
    return;
  }
  if (native_window==NSApp.modalWindow) {
    const auto contents=visible_text(window);
    const auto has=[&](const char* label) {
      return std::find(contents.begin(),contents.end(),label)!=contents.end();
    };
    if (command==IDOK && has("API test") && has("Hello, world!")) {
      [NSApp stopModalWithCode:NSModalResponseOK];
      return;
    }
    if (has("ReaWebAPI project save") && ((command==IDOK && has("OK")) || (command==IDNO && has("No")))) {
      [NSApp stopModalWithCode:command==IDOK ? NSAlertDefaultReturn : NSAlertAlternateReturn];
      return;
    }
  }
  NSString* title=command==IDYES ? @"Yes" : command==IDNO ? @"No" : command==IDCANCEL ? @"Cancel" :
                  command==retry_button ? @"Retry" : @"OK";
  if (NSButton* button=find_button(view,title)) {
    [button performClick:nil];
    return;
  }
  if (command==IDCANCEL && [native_window isKindOfClass:[NSSavePanel class]]) {
    [(NSSavePanel*)native_window cancel:nil];
    return;
  }
#else
#ifdef __linux__
  if (command==IDOK && (value.rfind("file:",0)==0 || value.rfind("file-multiple:",0)==0)) {
    HWND edit=nullptr;
    if (text(window)=="Save project as (ReaWebAPI)") {
      EnumChildWindows(window,[](HWND child,LPARAM data)->BOOL {
        char name[32]{};
        if (!GetClassName(child,name,sizeof(name)) || std::strcmp(name,"Edit")) return TRUE;
        *reinterpret_cast<HWND*>(data)=child;
        return FALSE;
      },reinterpret_cast<LPARAM>(&edit));
    } else edit=GetDlgItem(window,0x100);
    if (!edit) return;
    if (value.rfind("file-multiple:",0)==0) {
      const auto list=GetDlgItem(window,0x104);
      if (!list) return;
      const auto names=value.substr(14);
      const auto separator=names.find('|');
      if (separator==std::string::npos) return;
      const auto first=names.substr(0,separator), second=names.substr(separator+1);
      for (int i=0;i<ListView_GetItemCount(list);++i) {
        char name[256]{};
        ListView_GetItemText(list,i,0,name,sizeof(name));
        const bool select=first==name || second==name;
        ListView_SetItemState(list,i,select ? LVIS_SELECTED : 0,LVIS_SELECTED);
      }
      if (ListView_GetSelectedCount(list)!=2) return;
      SetWindowText(edit,"");
    } else SetWindowText(edit,value.c_str()+5);
  }
#endif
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
    if (std::fgets(line,sizeof(line),request) && line!=last_action) {
      snapshot.action=line;
      char value[4096]{};
      if (std::fgets(value,sizeof(value),request)) snapshot.value.assign(value,std::strcspn(value,"\r\n"));
    }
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
    answer(snapshot.target,snapshot.command,snapshot.value);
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

std::string sdk_clef_menu(HWND editor,int y,int choice) {
  if (!editor) return "no editor";
  HWND score=nullptr;
  EnumChildWindows(editor,[](HWND child,LPARAM data)->BOOL {
    if (!IsWindowVisible(child)) return TRUE;
    char kind[128]{};
    GetClassName(child,kind,sizeof(kind));
    // Cocoa SWELL can expose the notation view by control ID without a class name.
    if (std::strcmp(kind,"MIDIScoreWindow") && (kind[0] || GetWindowLong(child,GWL_ID)!=1002)) return TRUE;
    *reinterpret_cast<HWND*>(data)=child;
    return FALSE;
  },reinterpret_cast<LPARAM>(&score));
  if (!score) return "no score";
  RECT r{};
  GetClientRect(score,&r);
  if (y<0 || y>=r.bottom) return "outside";
  __block int checked=0;
  __block bool found=false;
  __block std::string labels;
  NSNotificationCenter* center=[NSNotificationCenter defaultCenter];
  id token=[center addObserverForName:NSMenuDidBeginTrackingNotification object:nil queue:nil
    usingBlock:^(NSNotification* notification) {
      NSMenu* menu=notification.object;
      if (![menu isKindOfClass:[NSMenu class]]) return;
      NSMenu* options=nil;
      NSMenuItem* bass=nil;
      NSMenuItem* grand=nil;
      for (NSMenuItem* item in menu.itemArray) {
        if (labels.size()<210 && item.title.length) labels+=std::string(item.title.UTF8String)+"|";
        if (item.submenu && [item.title.lowercaseString containsString:@"clef"]) {
          options=item.submenu;
          for (NSMenuItem* leaf in options.itemArray) {
            NSString* name=[leaf.title.lowercaseString stringByReplacingOccurrencesOfString:@" " withString:@""];
            if ([name isEqualToString:@"bass"]) bass=leaf;
            if ([name isEqualToString:@"treble+bass"]) grand=leaf;
          }
          if (bass && grand) break;
        }
      }
      if (bass && grand) {
        found=true;
        checked=bass.state ? 1 : grand.state ? 2 : 0;
      }
      [[NSRunLoop currentRunLoop] performInModes:@[NSEventTrackingRunLoopMode,NSDefaultRunLoopMode] block:^{
        if (bass && grand && choice>0)
          [options performActionForItemAtIndex:[options indexOfItem:choice==1 ? bass : grand]];
        [menu cancelTracking];
      }];
    }];
  const auto point=MAKELPARAM(45,y);
  SendMessage(score,WM_MOUSEMOVE,0,point);
  SendMessage(score,WM_RBUTTONDOWN,MK_RBUTTON,point);
  SendMessage(score,WM_RBUTTONUP,0,point);
  [center removeObserver:token];
  return found ? std::to_string(checked) : "menu "+labels;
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

bool click_sdk_window(HWND window,int x,int y) {
  id object=(id)window;
  NSView* view=[object isKindOfClass:[NSWindow class]] ? [(NSWindow*)object contentView] : (NSView*)object;
  NSWindow* native_window=view.window;
  if (!native_window || !native_window.isVisible) return false;
  const NSPoint point=[native_window convertPointFromScreen:NSMakePoint(x,y)];
  const NSPoint local=[native_window.contentView convertPoint:point fromView:nil];
  if (!NSPointInRect(local,native_window.contentView.bounds)) return false;
  focus_sdk_window(window);
  const auto now=NSProcessInfo.processInfo.systemUptime;
  for (NSEventType type:{NSEventTypeLeftMouseDown,NSEventTypeLeftMouseUp}) {
    NSEvent* event=[NSEvent mouseEventWithType:type location:point modifierFlags:0 timestamp:now
      windowNumber:native_window.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1];
    [native_window sendEvent:event];
  }
  return true;
}

bool sdk_is_separate_key_window(HWND target,HWND main) {
  const auto get_window=[](HWND window) -> NSWindow* {
    id obj=(id)window;
    return [obj isKindOfClass:[NSWindow class]] ? (NSWindow*)obj : [(NSView*)obj window];
  };
  auto* native_window=get_window(target);
  return native_window && native_window!=get_window(main) && native_window==NSApp.keyWindow;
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

#ifdef __APPLE__
bool drag_sdk_item(HWND window,int x,int y,int destination,bool release) {
  id obj=(id)window;
  NSWindow* host=[obj isKindOfClass:[NSWindow class]]?(NSWindow*)obj:[(NSView*)obj window];
  if (!host || !host.isVisible) return false;
  const auto post=[&](NSEventType type,int column) {
    const auto point=[host convertPointFromScreen:NSMakePoint(column,y)];
    auto* event=[NSEvent mouseEventWithType:type location:point modifierFlags:0
      timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:host.windowNumber
      context:nil eventNumber:0 clickCount:1 pressure:type==NSEventTypeLeftMouseUp?0:1];
    [host sendEvent:event];
  };
  if (release) post(NSEventTypeLeftMouseUp,destination);
  else {
    focus_sdk_window(window);
    post(NSEventTypeMouseMoved,x);
    post(NSEventTypeLeftMouseDown,x);
    for(int i=1;i<=8;++i)post(NSEventTypeLeftMouseDragged,x+(destination-x)*i/8);
  }
  return true;
}
#endif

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
