#import <Cocoa/Cocoa.h>
#include "ui/ui.h"
#include "ui/agents.h"
#include "connect/setup.h"
#include "connect/endpoint.h"
#include "io/paths.h"
#include <filesystem>

namespace fs=std::filesystem;
namespace tgp::ui {
namespace {
bool consent(NSString* title,NSString* body,NSString* button) {
  auto dialog=[NSAlert new];
  dialog.messageText=title;
  dialog.informativeText=body;
  [dialog addButtonWithTitle:@"Cancel"].keyEquivalent=@"\e";
  [dialog addButtonWithTitle:button];
  return [dialog runModal]==NSAlertSecondButtonReturn;
}
NSDictionary* clients() {
  return @{@"claude-desktop":@"Claude Desktop",@"claude-code":@"Claude Code",@"codex":@"Codex",@"chatgpt":@"ChatGPT Desktop"};
}
NSDictionary* manage(State& s,const connect::Setup& setup,NSString* action,NSString* client) {
  if([action isEqual:@"status"]) {
    NSMutableDictionary* info=[NSMutableDictionary dictionary];
    for(NSString* key in clients()) info[key]=setup.inspect(key);
    return @{@"enabled":@(agentsRunning() && connect::enabled()),@"clients":info};
  }
  if(s.checking) return @{@"error":@"Client settings are locked during diagnostics."};
  if([action isEqual:@"enable"]) {
    if(!consent(@"Allow local assistants to use Easypants?",
      @"Apps running as you on this Mac can inspect track names, plug-in details, mix settings and relevant Wisdom. They can propose or make supported edits, import music, render and save new files. A connected AI service may receive the returned information. No audio is sent by this bridge.\n\nEasypants can run without windows when a client uses it. You can turn this off here at any time.",@"Enable local access"))
      return @{@"cancelled":@YES};
    if(!connect::setEnabled(true) || !startAgents(s)) {
      connect::setEnabled(false);
      return @{@"error":@"Could not open the private connection. Check access to Application Support."};
    }
    return @{@"message":@"Ready to connect. Choose your assistant below."};
  }
  if([action isEqual:@"disable"]) {
    if(!connect::setEnabled(false)) return @{@"error":@"Could not change local connection settings."};
    stopAgents();
    return @{@"message":@"Local access is off. Use Remove to take out installed settings."};
  }
  NSString* name=clients()[client];
  if(!name) return @{@"error":@"Choose an assistant."};
  if([client isEqual:@"chatgpt"] && [action isEqual:@"export"]) {
    auto panel=[NSSavePanel savePanel];
    panel.title=@"Save ChatGPT plug-in";
    panel.nameFieldStringValue=@"Easypants-ChatGPT.zip";
    if([panel runModal]!=NSModalResponseOK) return @{@"cancelled":@YES};
    if(![panel.URL.pathExtension.lowercaseString isEqual:@"zip"] ||
       ![NSFileManager.defaultManager copyItemAtPath:@(setup.archive().c_str()) toPath:panel.URL.path error:nil])
      return @{@"error":@"Choose a new ZIP filename in a writable folder."};
    [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[panel.URL]];
    return @{@"message":@"ZIP saved. Import it from Plugins in ChatGPT where available. Use it in a local desktop thread."};
  }
  bool install=[action isEqual:@"install"];
  if((!install && ![action isEqual:@"remove"]) || [client isEqual:@"chatgpt"])
    return @{@"error":@"Choose a supported setup action."};
  if(install && !connect::enabled()) return @{@"error":@"Enable local access first."};
  NSString* body;
  if([client isEqual:@"claude-desktop"]) {
    body=@"This changes the Easypants entry in claude_desktop_config.json. Other MCP servers are preserved. Fully quit Claude before continuing, then reopen it.";
  } else {
    auto files=[client isEqual:@"codex"]?@"~/.agents/skills/easypants and ~/.codex/AGENTS.md":@"~/.claude/skills/easypants and ~/.claude/CLAUDE.md";
    body=[NSString stringWithFormat:@"This installs the Easypants production handbook and changes the personal skill and default music instructions in %@. Other instructions are preserved. Start a new chat afterwards.",files];
  }
  if(!consent([NSString stringWithFormat:@"%@ %@?",install?@"Set up":@"Disconnect",name],
      [body stringByAppendingString:@"\n\nBefore editing existing settings, Easypants saves a private backup beside the file. It can contain client secrets. Keep it private."],
      install?@"Set up":@"Remove")) return @{@"cancelled":@YES};
  auto result=setup.change(client,install);
  if(result[@"error"]) return result;
  return @{@"message":install?@"Settings installed. Restart your client and try “I want to mix this track.”":@"Easypants settings removed. Restart your client."};
}
}

void connectorDialog(State& s,NSDictionary* input,void (^reply)(id,NSString*)) {
  NSString* action=input[@"action"],*client=input[@"client"];
  if(![action isKindOfClass:NSString.class] || ![client isKindOfClass:NSString.class]) {
    reply(@{@"error":@"Invalid connection request."},nil);return;
  }
  auto dir=fs::path(executablePath()).parent_path();
  auto home=fs::path(getenv("HOME")?: "");
  if(s.checking) home=fs::path(dataDir()).parent_path()/"Test clients";
  connect::Setup setup{home,dataDir(),dir/"EasypantsConnect",dir.parent_path()/"Resources"};
  if(![action isEqual:@"test"]) {reply(manage(s,setup,action,client),nil);return;}
  auto installed=setup.inspect(client);
  if(!connect::enabled() || !agentsRunning()) {reply(@{@"error":@"Enable local access before testing."},nil);return;}
  // Keep the app thread pumping the session. Blocking on a subprocess here
  // would prevent that very subprocess from connecting.
  auto executable=setup.executable.string();
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{
    @autoreleasepool {
      std::string output;
      int code=runProcess({executable,"--probe"},output,10.);
      auto data=[NSData dataWithBytes:output.data() length:output.size()];
      NSDictionary* result=[NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
      bool passed=!code && [result isKindOfClass:NSDictionary.class] && [result[@"connected"] boolValue];
      NSString* message=[installed[@"current"] boolValue]?@"Local test passed. Settings match. Verify routing in a new chat.":
        @"Local test passed. Your client still needs setup or a manual check.";
      dispatch_async(dispatch_get_main_queue(),^{
        reply(passed?@{@"message":message}:@{@"error":@"No reply from EasypantsConnect. Check the installed app and permissions."},nil);
      });
    }
  });
}
} // namespace tgp::ui
