#import <Foundation/Foundation.h>
#include "connect/setup.h"
#include "connect/tools.h"
#include "ui/mix_effects.h"
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>

namespace fs=std::filesystem;
static void check(bool condition, const char* label) {
  if(!condition) {fprintf(stderr,"FAIL %s\n",label); exit(1);}
  printf("PASS %s\n",label);
}
static std::string readText(const fs::path& path) {
  std::ifstream stream(path);
  return {std::istreambuf_iterator<char>(stream),{}};
}
static void put(const fs::path& p,const std::string& text) {
  fs::create_directories(p.parent_path());
  std::ofstream(p)<<text;
}
int main(int argc,char** argv) {
  @autoreleasepool {
    using namespace tgp::ui;
    tgp::PluginInfo eq;
    eq.format="AU";eq.name="AUNBandEQ";eq.category="effect";
    eq.auManufacturer=kAudioUnitManufacturer_Apple;eq.auType=kAudioUnitType_Effect;eq.auSubType=kAudioUnitSubType_NBandEQ;
    auto stock=mixChoices({eq},nil);
    check(mixEffect(eq) && [stock[@"default"] isEqual:@"apple"] && [stock[@"apple"] containsObject:@"AUNBandEQ"],"stock default");
    auto other=eq;
    other.auSubType=kAudioUnitSubType_NetSend;
    check(!mixEffect(other),"exclude non-mixing Apple units");
    other.format="VST3";other.name="Example EQ";other.path="/private/Example.vst3";
    auto choice=mixChoices({eq,other},@"Mix this track");
    check([choice[@"default"] isEqual:@"ask"] && ![choice[@"named"] count],"invite a favourite without disclosing inventory");
    choice=mixChoices({eq,other},@"Use example EQ please");
    check([choice[@"default"] isEqual:@"named"] && [choice[@"named"] isEqual:@[@"Example EQ"]] && ![choice.description containsString:@"private"],"honour named effect without paths");
    check([mixChoices({eq,other},@"Apple only please")[@"default"] isEqual:@"apple"],"stock override");
    other.category="instrument";
    check(!mixEffect(other) && [mixChoices({},nil)[@"default"] isEqual:@"none"],"no invented effect or instrument fallback");
    auto args=@{@"session":@"test",@"revision":@0,@"trackId":@1,@"name":@"AUNBandEQ",@"approved":@NO};
    check(tgp::connect::validate(@"easypants_add_effect",args)!=nil,"require approval to insert");
    if(argc!=2 && argc!=3) return 64;
    auto bundle=fs::canonical(argv[1])/"Contents";
    std::string tmp=(fs::temp_directory_path()/"ep-setup-XXXXXX").string();
    if(!mkdtemp(tmp.data())) return 1;
    auto home=fs::path(tmp);
    if(argc==3) {
      // Harness can request a fresh fixture child for a real CLI discovery
      // check. Never target an existing directory or personal configuration.
      home=fs::absolute(argv[2])/"Fixture home";
      if(!fs::create_directory(home)) return 1;
      fs::remove(tmp);
    }
    auto data=home/"Library/Application Support/Easypants";
    tgp::connect::Setup manager{home,data,bundle/"MacOS/EasypantsConnect",bundle/"Resources"};
    const std::string existing="# Existing instructions\n\nKeep my work.\n";
    const auto codex=home/".codex/AGENTS.md";
    const auto claude=home/".claude/CLAUDE.md";
    const auto desktop=home/"Library/Application Support/Claude/claude_desktop_config.json";
    const auto skill=home/".agents/skills/easypants/SKILL.md";
    auto current=[&](NSString* client) {return [manager.inspect(client)[@"current"] boolValue];};
    check([manager.inspect(@"chatgpt")[@"available"] boolValue],"ChatGPT package present");
    put(codex,existing);
    put(desktop,R"({"mcpServers":{"keep":{"command":"/bin/false"}},"preferences":{"zoom":2}})");
    auto clients=@[@"codex",@"claude-code",@"claude-desktop"];
    for(NSString* client in clients) {
      check(!current(client) && [manager.change(client,true)[@"current"] boolValue],"new client configured");
      check(current(client) && !manager.change(client,true)[@"error"],"idempotent client setup");
    }
    auto original=readText(skill);
    check(original.find("I want to mix this track")!=std::string::npos && original.find(manager.executable.string())!=std::string::npos &&
      original==readText(home/".claude/skills/easypants/SKILL.md"),"both personal skills target the same executable");
    check(readText(codex).starts_with(existing) && readText(codex).find("$easypants")!=std::string::npos &&
      readText(claude).find("/easypants")!=std::string::npos,"existing guidance and default routes");
    check(readText(desktop).find("/bin/false")!=std::string::npos && readText(desktop).find("--mcp")!=std::string::npos,
      "retain unrelated MCP servers");
    if(argc==3) return 0;
    auto exe=manager.executable;
    manager.executable=home/"Moved App/EasypantsConnect";
    for(NSString* client in clients)
      check(!current(client) && [manager.change(client,true)[@"current"] boolValue],"repair after app moved");
    manager.executable=exe;
    put(codex,readText(codex)+"New personal instructions\n");
    for(NSString* client in clients)
      check(!manager.change(client,false)[@"error"] && ![manager.inspect(client)[@"installed"] boolValue],"uninstall only owned items");
    check(!fs::exists(skill) && !fs::exists(claude) && readText(codex)==existing+"New personal instructions\n" &&
      readText(desktop).find("zoom")!=std::string::npos && readText(desktop).find("easypants")==std::string::npos,"guidance restored");
    put(skill,"Custom");
    check(manager.change(@"codex",true)[@"error"] && readText(skill)=="Custom","protect unmanaged skills");
    fs::remove(skill);
    fs::create_symlink(codex,skill);
    check(manager.change(@"codex",true)[@"error"] && fs::is_symlink(skill),"reject symbolic link destinations");
    put(desktop,"{unparseable");
    check(manager.change(@"claude-desktop",true)[@"error"] && readText(desktop)=="{unparseable","leave malformed config unchanged");
    put(desktop,R"({"mcpServers":{"easypants":{"command":"keep"}}})");
    check(manager.change(@"claude-desktop",true)[@"error"] && readText(desktop).find("keep")!=std::string::npos,
      "refuse to hijack a server");
    size_t backups=0;
    for(auto& file:fs::recursive_directory_iterator(home)) if(file.path().string().find(".before-easypants-")!=std::string::npos) {
      struct stat st{};
      if(lstat(file.path().c_str(),&st) || st.st_mode&077) return 1;
      ++backups;
    }
    check(backups>0,"settings backups are private");
    fs::remove_all(home);
  }
}
