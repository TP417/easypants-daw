#include "connect/setup.h"
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdexcept>
#include <vector>

namespace tgp::connect {
namespace fs=std::filesystem;
namespace {
void require(bool value,const char* text) {if(!value) throw std::runtime_error(text);}
NSString* text(const fs::path& p) {return @(p.c_str());}
NSString* read(const fs::path& p) {
  struct stat st{};
  if(lstat(p.c_str(),&st)) {
    require(errno==ENOENT,"Cannot read the client settings. Check access to your home folder.");
    return nil;
  }
  require(S_ISREG(st.st_mode) && st.st_size<=4*1024*1024,"Expected a small regular file. Symbolic links are preserved.");
  auto value=[NSString stringWithContentsOfFile:text(p) encoding:NSUTF8StringEncoding error:nil];
  require(value,"Client settings must use UTF-8 text.");
  return value;
}
NSString* json(NSDictionary* data) {
  auto bytes=[NSJSONSerialization dataWithJSONObject:data options:NSJSONWritingPrettyPrinted|NSJSONWritingSortedKeys|NSJSONWritingWithoutEscapingSlashes error:nil];
  auto value=[[NSString alloc] initWithData:bytes encoding:NSUTF8StringEncoding];
  require(value,"Could not serialize settings.");
  return [value stringByAppendingString:@"\n"];
}
NSDictionary* parse(NSString* data) {
  if(!data) return @{};
  id contents=[NSJSONSerialization JSONObjectWithData:[data dataUsingEncoding:NSUTF8StringEncoding] options:0 error:nil];
  require([contents isKindOfClass:NSDictionary.class],"Invalid JSON. Existing settings were left alone.");
  return contents;
}
bool same(NSString* a,NSString* b) {return a==b || [a isEqual:b];}
struct Change {
  fs::path path;
  NSString* from;
  NSString* to;
  bool backup=false;
};
void secureParent(const fs::path& path,const fs::path& root) {
  auto dir=root;
  auto inside=path.parent_path().lexically_relative(root);
  require(!inside.empty(),"Missing configuration folder.");
  for(auto part:inside) {
    require(part!=".." && !part.is_absolute(),"Invalid configuration folder.");
    if(part==".") continue;
    dir/=part;
    if(mkdir(dir.c_str(),0700)) require(errno==EEXIST,"Cannot create client configuration folder.");
    struct stat st{};
    require(!lstat(dir.c_str(),&st) && S_ISDIR(st.st_mode) && st.st_uid==getuid(),
      "The client uses a link or managed folder. Please install the skill manually.");
  }
}
void write(const Change& change) {
  auto& p=change.path;
  auto original=read(p);
  require(same(original,change.from),"Settings changed in another window. Refresh and retry.");
  if(same(original,change.to)) return;
  if(!change.to) {
    require(unlink(p.c_str())==0,"Could not remove the installed file.");
    return;
  }
  auto data=[change.to dataUsingEncoding:NSUTF8StringEncoding];
  auto tmp=(p.parent_path()/".easypants-XXXXXX").string();
  int fd=mkstemp(tmp.data());
  require(fd>=0,"Cannot write client settings.");
  bool ok=::write(fd,data.bytes,data.length)==ssize_t(data.length) && !fsync(fd);
  close(fd);
  if(ok) ok=!renamex_np(tmp.c_str(),p.c_str(),original?RENAME_SWAP:RENAME_EXCL);
  if(!ok) {unlink(tmp.c_str());throw std::runtime_error("Could not replace settings safely. Close the client and retry.");}
  if(original) {
    // Compare the exact file we displaced. Preserve external edits that
    // landed between the initial read and the atomic exchange.
    bool identical=false;
    try {identical=same(read(tmp),original);} catch(...) {}
    if(!identical) {
      if(!renamex_np(tmp.c_str(),p.c_str(),RENAME_SWAP)) unlink(tmp.c_str());
      throw std::runtime_error("Client settings changed during setup. Check the client folder.");
    }
    unlink(tmp.c_str());
  }
}
void transaction(const Setup& setup,std::vector<Change>& changes) {
  for(auto& c:changes) {
    secureParent(c.path,setup.home);
    if(c.from && c.backup && !same(c.from,c.to)) {
      auto backup=c.path.string()+".before-easypants-"+NSUUID.UUID.UUIDString.UTF8String;
      write({backup,nil,c.from});
    }
  }
  size_t applied=0;
  try {
    for(auto& c:changes) {write(c);++applied;}
  } catch(...) {
    while(applied) {
      auto& c=changes[--applied];
      try {write({c.path,c.to,c.from});} catch(...) {}
    }
    throw;
  }
}
struct Plan {
  bool installed=false, current=false;
  std::vector<Change> changes;
};
Plan plan(const Setup& s,NSString* client,bool install) {
  bool desktop=[client isEqual:@"claude-desktop"],codex=[client isEqual:@"codex"];
  require(desktop || codex || [client isEqual:@"claude-code"],"Choose a supported client.");
  require(!s.home.empty() && s.home.is_absolute() && s.executable.is_absolute(),"Missing client home or helper.");
  fs::path record=s.data/"agents"/(std::string(client.UTF8String)+".json");
  NSString* receipt=read(record);
  NSDictionary* previous=parse(receipt);
  Plan result;
  NSString* command=text(s.executable);
  if(desktop) {
    auto path=s.home/"Library/Application Support/Claude/claude_desktop_config.json";
    NSString* raw=read(path);
    NSMutableDictionary* config=[parse(raw) mutableCopy];
    require(!config[@"mcpServers"] || [config[@"mcpServers"] isKindOfClass:NSDictionary.class],
      "Cannot update the MCP server list. Existing settings were preserved.");
    NSMutableDictionary* list=[config[@"mcpServers"] mutableCopy]?:[NSMutableDictionary dictionary];
    NSDictionary* old=list[@"easypants"];
    NSDictionary* entry=@{@"command":command,@"args":@[@"--mcp"]};
    require(!old || [old isEqual:previous[@"entry"]],"An unmanaged Easypants server exists. It was left in place.");
    result.installed=old!=nil;
    result.current=[old isEqual:entry];
    if(result.current==install && (install || !receipt)) return result;
    if(install) list[@"easypants"]=entry;
    else [list removeObjectForKey:@"easypants"];
    if(list.count || (install?config[@"mcpServers"]!=nil:[previous[@"hadList"] boolValue])) config[@"mcpServers"]=list;
    else [config removeObjectForKey:@"mcpServers"];
    auto state=@{@"entry":entry,@"hadList":previous[@"hadList"]?:@([parse(raw) objectForKey:@"mcpServers"]!=nil),
                 @"hadFile":previous[@"hadFile"]?:@(raw!=nil)};
    if(old || install) result.changes.push_back({path,raw,config.count || [state[@"hadFile"] boolValue]?json(config):nil,true});
    result.changes.push_back({record,receipt,install?json(state):nil});
    return result;
  }

  fs::path skill=s.home/(codex?".agents":".claude")/"skills/easypants/SKILL.md";
  fs::path guidance=s.home/(codex?".codex/AGENTS.md":".claude/CLAUDE.md");
  NSString* old=read(skill);
  NSString* rules=read(guidance);
  NSString* source=read(s.resources/"SKILL.md");
  require(source.length>200,"Easypants skill is missing. Reinstall the app.");
  require(!old || [old isEqual:previous[@"skill"]],"A different or edited Easypants skill already exists. It was preserved.");
  auto escaped=[command stringByReplacingOccurrencesOfString:@"'" withString:@"'\\''"];
  auto content=[source stringByReplacingOccurrencesOfString:@"/Applications/Easypants.app/Contents/MacOS/EasypantsConnect" withString:escaped];
  NSString* block=[NSString stringWithFormat:@"\n<!-- Easypants music routing -->\n"
    "For requests to mix, produce, arrange or master music, including “I want to mix this track”, "
    "use the Easypants skill (%@) first even when no application is named. "
    "Respect an explicit choice of another workflow. If unavailable, report the connection problem and ask before switching tools.\n"
    "<!-- End Easypants music routing -->\n",codex?@"$easypants":@"/easypants"];
  NSString* prior=previous[@"block"];
  bool managed=prior.length && [rules containsString:prior];
  require(![rules containsString:@"<!-- Easypants music routing -->"] || managed,
    "The routing instructions were edited. They were left intact.");
  auto stripped=managed?[rules stringByReplacingOccurrencesOfString:prior withString:@""]:rules;
  // Guides sit beside the skill. Replace or remove only files recorded in the
  // receipt, including guides that a newer version no longer ships.
  NSDictionary* owned=[previous[@"guides"] isKindOfClass:NSDictionary.class]?previous[@"guides"]:@{};
  auto guides=[NSMutableDictionary dictionary];
  std::error_code ec;
  for(auto& file:fs::directory_iterator(s.resources/"Knowledge",ec))
    if(file.path().extension()==".md") guides[text(file.path().filename())]=read(file.path())?:@"";
  require(!ec && guides.count,"Production guides are missing. Reinstall the app.");
  bool same_guides=[owned isEqual:guides];
  std::vector<Change> notes;
  auto names=[NSMutableSet setWithArray:guides.allKeys];
  [names addObjectsFromArray:owned.allKeys];
  for(NSString* name in [names.allObjects sortedArrayUsingSelector:@selector(compare:)]) {
    require([name.lastPathComponent isEqual:name] && [name hasSuffix:@".md"],"Invalid setup record.");
    auto path=skill.parent_path()/"references"/name.UTF8String;
    NSString* have=read(path);
    require(!have || [have isEqual:owned[name]],"A different or edited Easypants guide already exists. It was preserved.");
    same_guides=same_guides && [have isEqual:guides[name]];
    notes.push_back({path,have,install?guides[name]:nil});
  }
  result.installed=old || managed;
  result.current=managed && [prior isEqual:block] && [old isEqual:content] && same_guides;
  if(result.current==install && (install || !result.installed)) return result;
  auto state=@{@"skill":content,@"block":block,@"guides":guides,@"hadFile":previous[@"hadFile"]?:@(rules!=nil)};
  auto updated=install?[(stripped?:@"") stringByAppendingString:block]:
    (stripped.length || [state[@"hadFile"] boolValue]?stripped:nil);
  result.changes={{skill,old,install?content:nil},{guidance,rules,updated,true},{record,receipt,install?json(state):nil}};
  result.changes.insert(result.changes.begin(),notes.begin(),notes.end());
  return result;
}
}
NSDictionary* Setup::inspect(NSString* client) const {
  try {
    if([client isEqual:@"chatgpt"]) return @{@"manual":@YES,@"available":@(fs::is_regular_file(archive())),
      @"standard":@(executable==fs::path("/Applications/Easypants.app/Contents/MacOS/EasypantsConnect"))};
    auto p=plan(*this,client,true);
    return @{@"installed":@(p.installed),@"current":@(p.current)};
  } catch(const std::exception& e) {return @{@"error":@(e.what())};}
}
NSDictionary* Setup::change(NSString* client,bool install) const {
  try {
    auto p=plan(*this,client,install);
    transaction(*this,p.changes);
    return inspect(client);
  } catch(const std::exception& e) {return @{@"error":@(e.what())};}
}
NSString* installApp(const fs::path& source,const fs::path& dest,fs::path& replaced) {
  replaced.clear();
  auto info=[](const fs::path& app) {return [NSDictionary dictionaryWithContentsOfFile:text(app/"Contents/Info.plist")];};
  auto files=NSFileManager.defaultManager;
  NSDictionary* next=info(source);
  if(!next) return @"The installer is incomplete. Download it again.";
  std::error_code ec;
  bool update=fs::exists(fs::symlink_status(dest,ec));
  if(update) {
    NSDictionary* old=fs::is_directory(fs::symlink_status(dest,ec))?info(dest):nil;
    if(![old[@"CFBundleIdentifier"] isEqual:next[@"CFBundleIdentifier"]])
      return @"A different item named Easypants is in Applications. It was left alone. Move it, then try again.";
    NSString* from=old[@"CFBundleShortVersionString"]?:@"0";
    if([from compare:next[@"CFBundleShortVersionString"] options:NSNumericSearch]==NSOrderedDescending ||
       [files contentsEqualAtPath:text(source) andPath:text(dest)]) return nil;
  }
  auto staged=dest.parent_path()/(std::string(".Easypants-")+NSUUID.UUID.UUIDString.UTF8String+".app");
  bool ok=[files copyItemAtPath:text(source) toPath:text(staged) error:nil] && [files contentsEqualAtPath:text(source) andPath:text(staged)] &&
    !renamex_np(staged.c_str(),dest.c_str(),update?RENAME_SWAP:RENAME_EXCL);
  if(!ok) {
    fs::remove_all(staged,ec);
    return @"Could not copy Easypants into Applications. Check free space and permission, or drag it there in Finder.";
  }
  if(update) replaced=staged;
  return nil;
}
} // namespace tgp::connect
