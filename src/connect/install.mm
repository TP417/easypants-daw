// Optional DMG installer. The DAW and connector never grant themselves access.
#import <Cocoa/Cocoa.h>
#include "connect/setup.h"
#include "connect/endpoint.h"
#include "io/paths.h"
#include <filesystem>
namespace fs=std::filesystem;
namespace local=tgp::connect;
static void prompt(NSString* title,NSString* body) {
  auto alert=[NSAlert new];
  alert.messageText=title;alert.informativeText=body;
  [alert addButtonWithTitle:@"OK"];
  [alert runModal];
}
static bool found(const fs::path& p) {std::error_code ec;return fs::exists(p,ec);}
int main() {
  @autoreleasepool {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    [NSApp activateIgnoringOtherApps:YES];
    try {
      auto home=fs::path(NSHomeDirectory().fileSystemRepresentation);
      struct {NSString* id; NSString* name; bool found;} clients[]={
        {@"codex",@"Codex",found(home/".codex")},
        {@"claude-code",@"Claude Code",found(home/".claude")},
        {@"claude-desktop",@"Claude Desktop",found("/Applications/Claude.app")}};
      auto alert=[NSAlert new];
      alert.messageText=@"Install Easypants?";
      alert.informativeText=@"Installs or updates Easypants in Applications. Each assistant you tick gets the music skill and a managed music instruction, or a local server entry for Claude Desktop. Your existing instructions are kept.\n\nThis lets apps running as you use the local engine. They can read mix settings, track names, plug-in information and relevant Wisdom, edit audio projects and write new files. Your assistant may send this context to its provider. Easypants keeps audio local. Revoke access in Window → Connect Assistants.\n\nChecking plug-ins opens each new VST3 and CLAP in a separate process. Some may show a licence window.";
      auto view=[[NSView alloc] initWithFrame:NSMakeRect(0,0,280,104)];
      auto add=[&](NSString* title,int y,bool on) {
        auto box=[NSButton checkboxWithTitle:title target:nil action:nil];
        box.frame=NSMakeRect(0,y,280,20);
        box.state=on?NSControlStateValueOn:NSControlStateValueOff;
        [view addSubview:box];
        return box;
      };
      auto boxes=[NSMutableArray<NSButton*> array];
      for(int i=0;i<3;++i) [boxes addObject:add(clients[i].name,84-24*i,clients[i].found)];
      auto scan=add(@"Check my installed plug-ins",0,true);
      alert.accessoryView=view;
      [alert addButtonWithTitle:@"Cancel"].keyEquivalent=@"\e";
      [alert addButtonWithTitle:@"Install and allow local access"];
      if([alert runModal]!=NSAlertSecondButtonReturn) return 0;

      auto src=fs::path(NSBundle.mainBundle.resourcePath.fileSystemRepresentation)/"Easypants.app";
      fs::path dest="/Applications/Easypants.app",old;
      NSString* identifier=[NSBundle bundleWithPath:@(src.c_str())].bundleIdentifier;
      // The owner check also covers a session running without a window.
      if(local::owner()>0 || (identifier && [NSRunningApplication runningApplicationsWithBundleIdentifier:identifier].count)) {
        prompt(@"Quit Easypants first",@"Save your work and quit Easypants, or ask your assistant to close its session. Then open this installer again.");return 1;
      }
      if(NSString* why=local::installApp(src,dest,old)) {prompt(@"Easypants was not installed",why);return 1;}
      if(!old.empty()) [NSFileManager.defaultManager trashItemAtURL:[NSURL fileURLWithPath:@(old.c_str())] resultingItemURL:nil error:nil];

      auto contents=dest/"Contents";
      local::Setup setup{home,tgp::dataDir(),contents/"MacOS/EasypantsConnect",contents/"Resources"};
      auto ready=[NSMutableArray array],notes=[NSMutableArray array];
      for(int i=0;i<3;++i) {
        if(boxes[i].state!=NSControlStateValueOn) continue;
        auto result=setup.change(clients[i].id,true);
        if([result[@"current"] boolValue]) [ready addObject:clients[i].name];
        else [notes addObject:[NSString stringWithFormat:@"%@: %@",clients[i].name,result[@"error"]?:@"Not set up."]];
      }
      if(!local::setEnabled(true)) [notes addObject:@"Local access is still off."];
      else if(!local::setScanConsent(scan.state==NSControlStateValueOn)) [notes addObject:@"Plug-in checking was not saved."];
      if(notes.count) {
        prompt(@"App installed. One step needs a look.",[[notes componentsJoinedByString:@"\n"]
          stringByAppendingString:@"\n\nOpen Easypants and choose Window → Connect Assistants."]);return 1;
      }
      if(!ready.count) {
        prompt(@"Easypants is installed",@"No assistant was ticked. Add one any time in Window → Connect Assistants.");return 0;
      }
      prompt(@"Ready for your first mix",[NSString stringWithFormat:@"Set up for %@. Start a new chat. If you use Claude Desktop, quit and reopen it first. Drop in a song or project and ask “Mix and master this track.” The engine starts in the background. Ask to see Studio when you want a window.",
        [ready componentsJoinedByString:@", "]]);
      return 0;
    } catch(const std::exception&) {
      prompt(@"Installation interrupted",@"Check Applications and Window → Connect Assistants before trying again.");return 1;
    }
  }
}
