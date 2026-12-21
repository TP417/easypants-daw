// Single privileged document, loaded from the app bundle. No server, file
// picker, Web Audio, network navigation or general scripting API.
#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>
#include "ui/chat.h"
#include "ui/dialogs.h"
#include "io/paths.h"
#include <filesystem>
#include "ui/constellation.h"

using namespace tgp::ui;
namespace tgp::ui {NSDictionary* wisdomDialog(State&,NSString*);}
namespace tgp::ui {void connectorDialog(State&,NSDictionary*,void (^)(id,NSString*));}

@interface EPWindow : NSObject <WKScriptMessageHandlerWithReply, NSWindowDelegate, WKNavigationDelegate>
@property (strong) NSWindow* window;
@property (strong) NSMenuItem* editMenu;
@property (strong) WKWebView* web;
@property (strong) EPCommands* commands;
@property (strong) EPChat* chat;
@property (copy) NSString* chatSession;
@property (strong) NSMutableArray* queue;
@property (strong) NSURL* url;
@property (assign) State* state;
@property (assign) BOOL ready;
@property (copy) NSString* checkAction;
- (void)drain;
@end

static EPWindow* current;

@implementation EPWindow
- (instancetype)initWithState:(State*)s {
  if ((self = [super init])) {
    self.state = s;
    self.url = [NSBundle.mainBundle URLForResource:@"Constellation" withExtension:@"html"];
    if (!self.url) return nil;
    self.queue = [NSMutableArray array];
    self.chat = [EPChat new];
    self.commands = [[EPCommands alloc] initWithState:s];
    WKWebViewConfiguration* config = [WKWebViewConfiguration new];
    config.websiteDataStore = WKWebsiteDataStore.nonPersistentDataStore;
    config.preferences.javaScriptCanOpenWindowsAutomatically = NO;
    [config.userContentController addScriptMessageHandlerWithReply:self contentWorld:WKContentWorld.pageWorld name:@"studio"];
    if (s->checking)
      [config.userContentController addScriptMessageHandlerWithReply:self contentWorld:WKContentWorld.pageWorld name:@"check"];
    NSRect screen = NSScreen.mainScreen.visibleFrame;
    NSRect frame = NSMakeRect(0,0, MIN(1280,screen.size.width-48), MIN(820,screen.size.height-64));
    self.web = [[WKWebView alloc] initWithFrame:frame configuration:config];
    self.web.navigationDelegate = self;
    self.web.underPageBackgroundColor = [NSColor colorWithRed:.02 green:.04 blue:.11 alpha:1];
    self.window = [[NSWindow alloc] initWithContentRect:frame styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
          NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable backing:NSBackingStoreBuffered defer:NO];
    self.window.releasedWhenClosed = NO;
    self.window.delegate = self;
    self.window.contentMinSize = NSMakeSize(760, 640);
    self.window.title = @"Easypants  ·  Constellation";
    self.window.contentView = self.web;
    [self.window center];
    [self.web loadFileURL:self.url allowingReadAccessToURL:self.url];
  }
  return self;
}
- (void)webView:(WKWebView*)view decidePolicyForNavigationAction:(WKNavigationAction*)a decisionHandler:(void(^)(WKNavigationActionPolicy))reply {
  reply(!self.ready && a.targetFrame.mainFrame && [a.request.URL isEqual:self.url] ?
        WKNavigationActionPolicyAllow : WKNavigationActionPolicyCancel);
}
- (void)webView:(WKWebView*)view didFinishNavigation:(WKNavigation*)navigation { self.ready = YES; }
- (void)webViewWebContentProcessDidTerminate:(WKWebView*)view {
  [self invalidate];
  self.ready = NO;
  [self.web loadFileURL:self.url allowingReadAccessToURL:self.url];
}
- (void)userContentController:(WKUserContentController*)c didReceiveScriptMessage:(WKScriptMessage*)m
                replyHandler:(void (^)(id, NSString*))reply {
  if (self != current || !m.frameInfo.mainFrame || ![m.webView.URL isEqual:self.url] || self.queue.count >= 64) {
    reply(nil, @"Disconnected or busy");
    return;
  }
  if ([m.name isEqual:@"check"] && self.state->checking) {
    if([m.body isEqual:@"checking preview"]) {reply(@(self.state->previewCheck),nil);return;}
    if ([m.body isEqual:@"check clients"]) { reply(@(getenv("EASYPANTS_CHECK_CLIENTS")!=nullptr),nil);return; }
    if ([m.body isKindOfClass:NSString.class]) {
      fprintf(stderr,"CONSTELLATION %s\n", [m.body UTF8String]);
      self.checkAction = m.body;
    }
    reply(@YES, nil);
    return;
  }
  // Avoid mutating ImGui iterators even if Cocoa runs a nested event loop.
  [self.queue addObject:@[m.body ?: @{}, [reply copy]]];
}
- (void)invalidate {
  [self.chat reset];
  [self.commands disconnect];
  for (NSArray* item in self.queue) {
    void (^reply)(id, NSString*) = item[1];
    reply(nil, @"Window closed");
  }
  [self.queue removeAllObjects];
}
// Give WebKit a native text-editing responder chain. Classic handles its
// own region and note shortcuts, so leave its key equivalents alone.
- (void)windowDidBecomeKey:(NSNotification*)note {
  if(self.editMenu.menu) return;
  NSMenu* edit=[[NSMenu alloc] initWithTitle:@"Edit"];
  self.editMenu=[NSApp.mainMenu insertItemWithTitle:@"Edit" action:NULL keyEquivalent:@"" atIndex:2];
  self.editMenu.submenu=edit;
  [edit addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
  [edit addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
  [edit addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
  [edit addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
}
- (void)windowDidResignKey:(NSNotification*)note {
  [self.editMenu.menu removeItem:self.editMenu];
}
- (void)windowWillClose:(NSNotification*)note {
  [self.editMenu.menu removeItem:self.editMenu];
  [self invalidate];
  self.web.navigationDelegate = nil;
  [self.web.configuration.userContentController removeAllScriptMessageHandlers];
  [self.web stopLoading];
  if (current == self) current = nil;
}
- (void)drain {
  NSString* sid = stringOf(self.state->session.id());
  if (![self.chatSession isEqual:sid]) { [self.chat reset]; self.chatSession=sid; }
  [self.chat syncWisdom:self.state->wisdomEpoch];
  while (self.queue.count) {
    NSArray* item = self.queue.firstObject;
    [self.queue removeObjectAtIndex:0];
    void (^reply)(id, NSString*) = item[1];
    NSDictionary* m = item[0];
    NSString* op = [m isKindOfClass:NSDictionary.class] ? m[@"type"] : nil;
    if ([@[@"chat",@"chat.connect",@"chat.login",@"chat.setup",@"chat.disconnect"] containsObject:op]) [self.chat send:m state:self.state reply:reply];
    else if ([op isEqual:@"chat.cancel"]) { [self.chat cancel]; reply(@YES,nil); }
    else if ([op isEqual:@"assistants"] && [m[@"session"] isEqual:sid]) connectorDialog(*self.state,m,reply);
    else if ([op isEqual:@"wisdom.file"] && [m[@"session"] isEqual:sid] && [m[@"action"] isKindOfClass:NSString.class]) {
      reply(wisdomDialog(*self.state,m[@"action"]),nil);
    }
    else reply([self.commands send:m], nil);
  }
}
@end

// GLFW owns the main window delegate. Keep its normal application termination
// path (including Cmd-Q), and treat closing just one workspace separately.
@interface EPWorkspaces : NSObject
@property (weak) NSWindow* classic;
@property (assign) State* state;
@property (assign) BOOL hasShownClassic;
@end
static EPWorkspaces* spaces;
@implementation EPWorkspaces
- (void)classicWindow:(id)sender {
  self.hasShownClassic=YES;
  if (self.classic.miniaturized) [self.classic deminiaturize:nil];
  [self.classic makeKeyAndOrderFront:nil];
}
- (void)studioWindow:(id)sender { self.state->openConstellation = true; }
- (void)connections:(id)sender { self.state->connectAI(); }
- (void)assistants:(id)sender { self.state->openConstellation=self.state->openAssistants=true; }
- (void)wisdom:(id)sender { self.state->openConstellation=self.state->openWisdom=true; }
- (void)newProject:(id)sender { self.state->requestBlank=true; }
- (void)demo:(id)sender { self.state->requestDemo=true; }
- (void)recover:(id)sender { self.state->recoverDialog=true; }
- (void)importAudio:(id)sender { self.state->importAt=self.state->engine.beat(); }
- (void)exportSong:(id)sender { self.state->exportLoop=false;self.state->exportDialog=true; }
- (void)exportLoop:(id)sender { self.state->exportLoop=self.state->exportDialog=true; }
- (void)saveAs:(id)sender { self.state->saveAs=self.state->saveDialog=true; }
- (void)openProject:(id)sender { self.state->openDialog = true; }
- (void)saveProject:(id)sender { self.state->saveDialog = true; }
- (void)guide:(NSMenuItem*)sender {
  NSURL* url=[NSBundle.mainBundle URLForResource:sender.representedObject withExtension:@"txt"];
  if(url) [NSWorkspace.sharedWorkspace openURL:url];
}
- (void)closeWindow:(id)sender {
  NSWindow* key = NSApp.keyWindow;
  if (key == self.classic && current) {
    [self.classic orderOut:nil];
    if (current.window.miniaturized) [current.window deminiaturize:nil];
    [current.window makeKeyAndOrderFront:nil];
  } else [key performClose:nil];
}
- (void)closeClassic:(id)sender {
  if (current) {
    [self.classic orderOut:nil];
    if (current.window.miniaturized) [current.window deminiaturize:nil];
    [current.window makeKeyAndOrderFront:nil];
  } else [self.classic performClose:nil];
}
@end

namespace tgp::ui {
// GLFW normally supplies the application and Window menus at launch. Finder
// can also reveal a process which finished launching without creating windows.
static void ensureMenuBar() {
  if(!NSApp.mainMenu.numberOfItems) {
    NSApp.mainMenu=[NSMenu new];
    NSMenu* application=[[NSMenu alloc] initWithTitle:@"Easypants"];
    [NSApp.mainMenu addItemWithTitle:@"Easypants" action:NULL keyEquivalent:@""].submenu=application;
    [application addItemWithTitle:@"About Easypants" action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
    [application addItem:NSMenuItem.separatorItem];
    [application addItemWithTitle:@"Hide Easypants" action:@selector(hide:) keyEquivalent:@"h"];
    [application addItemWithTitle:@"Hide Others" action:@selector(hideOtherApplications:) keyEquivalent:@"h"].keyEquivalentModifierMask=NSEventModifierFlagCommand|NSEventModifierFlagOption;
    [application addItemWithTitle:@"Show All" action:@selector(unhideAllApplications:) keyEquivalent:@""];
    [application addItem:NSMenuItem.separatorItem];
    [application addItemWithTitle:@"Quit Easypants" action:@selector(terminate:) keyEquivalent:@"q"];
  }
  if(!NSApp.windowsMenu) {
    NSMenu* windows=[[NSMenu alloc] initWithTitle:@"Window"];
    [NSApp.mainMenu addItemWithTitle:@"Window" action:NULL keyEquivalent:@""].submenu=windows;
    [windows addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [windows addItemWithTitle:@"Zoom" action:@selector(performZoom:) keyEquivalent:@""];
    NSApp.windowsMenu=windows;
  }
}
void setupWindows(State& s, void* window) {
  ensureMenuBar();
  spaces = [EPWorkspaces new];
  spaces.classic = (__bridge NSWindow*)window;
  spaces.state = &s;
  spaces.hasShownClassic = !s.openConstellation;
  NSButton* close = [spaces.classic standardWindowButton:NSWindowCloseButton];
  close.target = spaces;
  close.action = @selector(closeClassic:);
  auto item = [](NSMenu* menu, NSString* name, SEL selector, NSString* key, NSInteger at) {
    auto button = [menu insertItemWithTitle:name action:selector keyEquivalent:key atIndex:at];
    button.target = spaces;
  };
  NSMenu* menu = NSApp.windowsMenu;
  [menu insertItem:NSMenuItem.separatorItem atIndex:0];
  item(menu,@"Connect AI…",@selector(connections:),@"",0);
  item(menu,@"Connect Assistants…",@selector(assistants:),@"",0);
  item(menu,@"Wisdom…",@selector(wisdom:),@"3",0);
  [menu itemAtIndex:0].keyEquivalentModifierMask=NSEventModifierFlagOption|NSEventModifierFlagCommand;
  item(menu,@"Constellation",@selector(studioWindow:),@"2",0);
  item(menu,@"Classic",@selector(classicWindow:),@"1",0);
  NSMenu* file = [[NSMenu alloc] initWithTitle:@"File"];
  [NSApp.mainMenu insertItemWithTitle:@"File" action:NULL keyEquivalent:@"" atIndex:1].submenu = file;
  item(file,@"New Project",@selector(newProject:),@"n",file.numberOfItems);
  item(file,@"Open Night Ferry Demo",@selector(demo:),@"",file.numberOfItems);
  item(file,@"Open Project or Live Set…",@selector(openProject:),@"o",file.numberOfItems);
  item(file,@"Recover Draft…",@selector(recover:),@"",file.numberOfItems);
  [file addItem:NSMenuItem.separatorItem];
  item(file,@"Save",@selector(saveProject:),@"s",file.numberOfItems);
  item(file,@"Save As…",@selector(saveAs:),@"S",file.numberOfItems);
  [file addItem:NSMenuItem.separatorItem];
  item(file,@"Import Audio…",@selector(importAudio:),@"i",file.numberOfItems);
  item(file,@"Export Song as WAV…",@selector(exportSong:),@"R",file.numberOfItems);
  item(file,@"Export Loop as WAV…",@selector(exportLoop:),@"",file.numberOfItems);
  [file addItem:NSMenuItem.separatorItem];
  item(file,@"Close Window",@selector(closeWindow:),@"w",file.numberOfItems);
  NSMenu* help = [[NSMenu alloc] initWithTitle:@"Help"];
  [NSApp.mainMenu addItemWithTitle:@"Help" action:NULL keyEquivalent:@""].submenu = help;
  NSApp.helpMenu=help;
  for(NSString* name in @[@"Quick Start",@"Third Party Notices"]) {
    auto button=[help addItemWithTitle:name action:@selector(guide:) keyEquivalent:@""];
    button.target=spaces;
    button.representedObject=name;
  }
}
bool confirmDiscard(State& s) {
  if (!s.dirty || s.checking) return true;
  NSAlert* alert = [NSAlert new];
  alert.messageText = [NSString stringWithFormat:@"Save changes to “%@”?",stringOf(s.title())];
  alert.informativeText = s.set && s.set->nativeProject ? @"Your edits will be lost if you don’t save." : @"Your original Live Set is protected. Save edits to a new file.";
  [alert addButtonWithTitle:@"Save"];
  [alert addButtonWithTitle:@"Cancel"].keyEquivalent=@"\e";
  [alert addButtonWithTitle:@"Discard Changes"];
  auto choice=[alert runModal];
  return choice==NSAlertThirdButtonReturn || (choice==NSAlertFirstButtonReturn && saveCurrent(s));
}
void showConstellation(State& s) {
  if (!current) current = [[EPWindow alloc] initWithState:&s];
  if (!current) { s.message("Constellation resources unavailable — rebuild Easypants"); return; }
  if (current.window.miniaturized) [current.window deminiaturize:nil];
  [current.window makeKeyAndOrderFront:nil];
  if(!spaces.hasShownClassic) [spaces.classic orderOut:nil];
}
void closeConstellation() { [current.window close]; }
bool studioVisible() {return current.ready && current.window.visible && !current.window.miniaturized;}
bool classicVisible() {return spaces.classic.visible && !spaces.classic.miniaturized;}
void pumpConstellation(State& s) {
  [current drain];
  if(s.set) {
    NSString* name=stringOf(s.title());
    if(![spaces.classic.representedFilename isEqual:stringOf(s.setPath)])
      spaces.classic.representedFilename=stringOf(s.setPath);
    NSString* title=[name stringByAppendingString:@"  ·  Easypants Classic"];
    if(![spaces.classic.title isEqual:title]) spaces.classic.title=title;
    NSString* studio=[name stringByAppendingString:@"  ·  Easypants Constellation"];
    if(current && ![current.window.title isEqual:studio]) current.window.title=studio;
    spaces.classic.documentEdited=s.dirty;
    current.window.documentEdited=s.dirty;
  }
  if (s.openChat && current.ready) {
    s.openChat=false;
    [current.web evaluateJavaScript:@"window.dispatchEvent(new Event('easy-pants-chat'))" completionHandler:nil];
  }
  if (s.openConnections && current.ready) {
    s.openConnections=false;
    [current.web evaluateJavaScript:@"window.dispatchEvent(new Event('easy-pants-connect'))" completionHandler:nil];
  }
  if(s.openWisdom && current.ready) {
    s.openWisdom=false;
    [current.web evaluateJavaScript:@"window.dispatchEvent(new Event('easypants-wisdom'))" completionHandler:nil];
  }
  if(s.openAssistants && current.ready) {
    s.openAssistants=false;
    [current.web evaluateJavaScript:@"window.dispatchEvent(new Event('easypants-assistants'))" completionHandler:nil];
  }
  if (s.openClassic || (!current && !s.openConstellation && !spaces.classic.visible && !spaces.classic.miniaturized)) {
    s.openClassic = false;
    [spaces classicWindow:nil];
  }
  if (!s.checking || !current.checkAction) return;
  NSString* action = current.checkAction;
  current.checkAction = nil;
  if ([action isEqual:@"connect menu"]) {
    [spaces connections:nil];
    return;
  }
  if(s.previewCheck && ([action isEqual:@"draft demo"] || [action isEqual:@"save demo"] ||
                        [action isEqual:@"update demo"] || [action isEqual:@"import sound"])) {
    const char* output=getenv("EP_PREVIEW_TEST_DIR");
    if(!output || !s.demo) {s.checkDone=true;return;}
    auto root=std::filesystem::path(output);
    if(root/"Data"!=std::filesystem::path(dataDir())) {s.checkDone=true;return;}
    if([action isEqual:@"draft demo"]) {
      try {
        recoveryTick(s,100);
        recoveryTick(s,119);
        if(!s.recovery.path.empty()) throw std::runtime_error("Early draft");
        recoveryTick(s,121);
        tgp::ProjectFile file;
        auto copy=tgp::openProject(s.recovery.path,file);
        if(!s.dirty || !s.setPath.empty() || copy->songEnd!=64 || copy->tracks.size()!=8 ||
           copy->tracks.at(3)->midiClips.size()!=4 || file.media.empty()) throw std::runtime_error("Incorrect draft");
        fprintf(stderr,"CONSTELLATION PASS recovery draft reopened\n");
      } catch(const std::exception& e) {
        fprintf(stderr,"CONSTELLATION FAIL recovery %s\n",e.what());s.checkDone=true;
      }
      return;
    }
    if([action isEqual:@"import sound"]) {importSound(s,resourceFile("Sand","wav"),0.);return;}
    if(!saveNative(s,(root/"Saved mix.easypants").string()) ||
       ([action isEqual:@"update demo"] && !exportCurrent(s,(root/"Export.wav").string(),true))) {
      fprintf(stderr,"CONSTELLATION FAIL %s\n",s.status.c_str());s.checkDone=true;
    }
    return;
  }
  if ([action hasPrefix:@"view "]) {
    const char* folder = getenv("TGP_CONSTELLATION_SHOTS");
    if (!folder) return;
    NSString* name = [action substringFromIndex:5];
    if (![@[@"galaxy",@"space",@"flat",@"audio",@"connect",@"review",@"wisdom",@"assistants"] containsObject:name]) return;
    auto config = [WKSnapshotConfiguration new];
    config.snapshotWidth = s.previewCheck ? @1280 : @560;
    NSString* path = [@(folder) stringByAppendingPathComponent:[name stringByAppendingString:@".png"]];
    [current.web takeSnapshotWithConfiguration:config completionHandler:^(NSImage* image, NSError* error) {
      if (!image) return;
      NSBitmapImageRep* rep = [NSBitmapImageRep imageRepWithData:image.TIFFRepresentation];
      NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
      [png writeToFile:path options:NSDataWritingWithoutOverwriting error:nil];
    }];
  } else if ([action isEqual:@"classic round trip"]) {
    auto fail = [&](const char* where) { fprintf(stderr,"CONSTELLATION FAIL Classic window round trip at %s (active=%d, key=%d, visible=%d)\n",
            where,NSApp.active,spaces.classic.keyWindow,spaces.classic.visible); s.checkDone = true; };
    // Tests can run while the musician is typing in a different app. A
    // background app has no key window. It still has a frontmost workspace.
    if (!spaces.classic.visible || !spaces.hasShownClassic ||
        (NSApp.active ? !spaces.classic.keyWindow :
        [NSApp.orderedWindows indexOfObject:spaces.classic] >= [NSApp.orderedWindows indexOfObject:current.window])) {
      fail("show");return;
    }
    [spaces closeClassic:nil];
    if (spaces.classic.visible || !current.window.visible) {fail("hide");return;}
    [spaces classicWindow:nil];
    if (!spaces.classic.visible) {fail("reopen");return;}
    showConstellation(s);
    fprintf(stderr,"CONSTELLATION PASS Classic hide and reopen\n");
  } else if ([action isEqual:@"reopen"]) {
    closeConstellation();
    showConstellation(s);
  } else if ([action isEqual:@"switch"]) {
    s.pendingOpen = s.checkNext.empty() ? s.setPath : s.checkNext;
  } else if ([action isEqual:@"native"]) {
    auto t = s.track(s.selTrack);
    if (t && t->id == 15) s.session.apply(s.selTrack, {{t->mixer.volume.get(), tgp::dbToAmp(-8.25)}});
  } else if ([action isEqual:@"PASS"] || [action hasPrefix:@"FAIL"]) {
    s.checkDone = true;
  }
}
} // namespace tgp::ui
