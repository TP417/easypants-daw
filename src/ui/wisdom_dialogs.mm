// Secrets and destinations stay on the native side of the WebKit boundary.
#import <AppKit/AppKit.h>
#include "ui/bridge.h"
#include "ui/dialogs.h"

namespace tgp::ui {
namespace {
NSString* recoveryPhrase(bool create,bool automatic) {
  NSAlert* prompt=[NSAlert new];
  prompt.messageText=create?@"Protect your Wisdom":@"Unlock this backup";
  prompt.informativeText=create?
    @"Choose a recovery phrase of at least 12 characters. Save it in your password manager. Losing the phrase prevents recovery.":
    @"Enter the phrase used to create this backup. You’ll see what it contains before anything changes.";
  if(automatic) prompt.informativeText=[prompt.informativeText stringByAppendingString:
    @" For automatic backups the phrase is also kept in this Mac’s Keychain."];
  NSSecureTextField* text=[[NSSecureTextField alloc] initWithFrame:NSMakeRect(0,create?35:0,310,26)];
  text.placeholderString=@"Recovery phrase";
  NSSecureTextField* again=[[NSSecureTextField alloc] initWithFrame:NSMakeRect(0,0,310,26)];
  again.placeholderString=@"Repeat recovery phrase";
  NSView* content=[[NSView alloc] initWithFrame:NSMakeRect(0,0,310,create?63:30)];
  [content addSubview:text];
  if(create) {[content addSubview:again];text.nextKeyView=again;}
  prompt.accessoryView=content;
  prompt.window.initialFirstResponder=text;
  [prompt addButtonWithTitle:create?@"Back Up":@"Preview"];
  [prompt addButtonWithTitle:@"Cancel"];
  if([prompt runModal]!=NSAlertFirstButtonReturn) return nil;
  if(create && (text.stringValue.length<12 || ![text.stringValue isEqual:again.stringValue])) {
    alertFailure("Check your recovery phrase","Use at least 12 characters and enter the same phrase twice.");
    return nil;
  }
  return text.stringValue;
}
NSString* chooseFolder(NSString* title) {
  NSOpenPanel* panel=NSOpenPanel.openPanel;
  panel.title=title;panel.prompt=@"Choose Folder";
  panel.canChooseDirectories=YES;panel.canChooseFiles=NO;
  panel.canCreateDirectories=YES;panel.allowsMultipleSelection=NO;
  return [panel runModal]==NSModalResponseOK?panel.URL.path:nil;
}
bool confirm(NSString* title,NSString* body,NSString* action) {
  auto alert=[NSAlert new];alert.alertStyle=NSAlertStyleWarning;
  alert.messageText=title;alert.informativeText=body;
  [alert addButtonWithTitle:@"Cancel"];[alert addButtonWithTitle:action];
  return [alert runModal]==NSAlertSecondButtonReturn;
}
}
NSDictionary* wisdomDialog(State& s,NSString* op) {
  if(!s.wisdom.enabled()) return @{@"error":@"Wisdom is disabled in this session."};
  auto context=s.context(s.selTrack);
  NSDictionary* cancelled=@{@"cancelled":@YES};
  NSDictionary* result=nil;
  if([op isEqual:@"export"]) {
    if(!confirm(@"Export a readable profile?",@"Anyone with access to these files can read your preferences, scopes and project aliases. This export is unencrypted. Review it before sharing.",@"Export")) return cancelled;
    auto folder=chooseFolder(@"Export readable profile");
    if(!folder) return cancelled;
    result=s.wisdom.request(context,@{@"op":op,@"path":folder});
  } else if([op isEqual:@"backup"] || [op isEqual:@"automatic"]) {
    bool automatic=[op isEqual:@"automatic"];
    NSString* path;
    if(automatic) path=chooseFolder(@"Choose a folder for versioned Wisdom backups");
    else {
      NSString* name=[NSString stringWithFormat:@"Wisdom-%lld.epwisdom",(long long)NSDate.date.timeIntervalSince1970];
      auto dest=saveFileDialog("Back up Wisdom",name.UTF8String);
      if(!dest.empty() && !dest.ends_with(".epwisdom")) dest+=".epwisdom";
      path=stringOf(dest);
    }
    if(!path.length) return cancelled;
    auto secret=recoveryPhrase(true,automatic);
    if(!secret) return cancelled;
    result=s.wisdom.request(context,@{@"op":op,@"path":path,@"secret":secret});
  } else if([op isEqual:@"restore"]) {
    auto path=openFileDialog("Restore Wisdom",{"epwisdom"});
    if(path.empty()) return cancelled;
    auto secret=recoveryPhrase(false,false);
    if(!secret) return cancelled;
    auto preview=s.wisdom.request(context,@{@"op":@"previewRestore",@"path":stringOf(path),@"secret":secret});
    if(preview[@"error"]) return preview;
    NSString* message=[NSString stringWithFormat:@"This backup contains %@ lessons, %@ pins and %@ pieces of evidence. It replaces your current %@ lessons. An older backup can restore forgotten information.\n\nYour current profile will be backed up using the phrase you just entered. Your music stays unchanged.",
        preview[@"lessons"],preview[@"pinned"],preview[@"evidence"],preview[@"current"]];
    if(!confirm(@"Replace this Wisdom profile?",message,@"Restore Wisdom")) return cancelled;
    result=s.wisdom.request(context,@{@"op":op,@"path":stringOf(path),@"secret":secret,@"snapshot":preview[@"snapshot"]});
    if(result[@"ok"]) ++s.wisdomEpoch;
  } else if([op isEqual:@"stopAutomatic"] || [op isEqual:@"backupNow"]) {
    result=s.wisdom.request(context,@{@"op":op});
  } else return @{@"error":@"Unknown backup action."};
  if(result[@"error"]) return result;
  NSString* path=result[@"file"]?:result[@"previous"];
  if(path.length) revealInFinder(path.UTF8String);
  return @{@"ok":@YES};
}
} // namespace tgp::ui
