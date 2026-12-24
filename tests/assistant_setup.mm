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
    {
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
    }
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
    size_t guides=0;
    for(auto& file:fs::directory_iterator(manager.resources/"Knowledge")) {
      auto name=file.path().filename();
      check(readText(file.path()).size()>1000 && readText(file.path())==readText(skill.parent_path()/"references"/name) &&
        readText(file.path())==readText(home/".claude/skills/easypants/references"/name),name.c_str());
      check(original.find("`"+name.stem().string()+"`")!=std::string::npos,"skill index names this guide");
      ++guides;
    }
    check(guides>=7,"production guides installed for both clients");
    if(argc==3) return 0;
    auto ask=[&](NSString* topic) {return tgp::connect::guide(@(manager.resources.c_str()),topic);};
    check([ask(nil)[@"topics"] count]>60,"guide lists every topic");
    for(NSString* topic in ask(nil)[@"topics"])
      check([ask([topic substringToIndex:std::min<NSUInteger>(80,topic.length)])[@"topic"] isEqual:topic] && topic.length<=80,"every listed topic opens itself");
    const std::pair<NSString*,NSString*> lookups[]={{@"mastering",@"Mastering"},{@"boomy bass",@"kick"},{@"limiter distortion",@"peak"},
      {@"Lessons from real mixes",@"working rounds"},{@"noise reduction",@"hiss"},{@"warmer",@"low mid"},{@"UAD",@"Apollo"},{@"static loop",@"phrase"}};
    for(auto [topic,expected]:lookups) check([[[ask(topic) description] lowercaseString] containsString:[expected lowercaseString]],topic.UTF8String);
    check(ask(@"zzzqqq")[@"message"] && ask(@"zzzqqq")[@"topics"],"unknown topic offers the list");
    // An update replaces owned guides, retires dropped ones and keeps edits.
    const auto bundled=manager.resources;
    const auto notes=skill.parent_path()/"references";
    manager.resources=home/"Next";
    fs::create_directories(manager.resources/"Knowledge");
    fs::copy_file(bundled/"SKILL.md",manager.resources/"SKILL.md");
    put(manager.resources/"Knowledge/lessons.md","New lessons");
    put(manager.resources/"Knowledge/added.md","Added");
    check(!current(@"codex") && [manager.change(@"codex",true)[@"current"] boolValue] && readText(notes/"lessons.md")=="New lessons" &&
      readText(notes/"added.md")=="Added" && !fs::exists(notes/"mixing.md"),"update replaces and retires owned guides");
    put(notes/"added.md","My notes");
    check(manager.change(@"codex",true)[@"error"] && manager.change(@"codex",false)[@"error"] && readText(notes/"added.md")=="My notes","edited guide preserved");
    put(notes/"added.md","Added");
    // Receipts from earlier releases have no guide list.
    auto receipt=data/"agents/codex.json";
    manager.resources=bundled;
    check([manager.change(@"codex",false)[@"installed"] isEqual:@NO] && !fs::exists(notes/"lessons.md"),"guides removed with the skill");
    check([manager.change(@"codex",true)[@"current"] boolValue],"guides reinstalled");
    {
      NSMutableDictionary* saved=[[NSJSONSerialization JSONObjectWithData:[NSData dataWithContentsOfFile:@(receipt.c_str())] options:0 error:nil] mutableCopy];
      [saved removeObjectForKey:@"guides"];
      [[NSJSONSerialization dataWithJSONObject:saved options:0 error:nil] writeToFile:@(receipt.c_str()) atomically:YES];
      fs::remove_all(notes);
    }
    check(!current(@"codex") && [manager.change(@"codex",true)[@"current"] boolValue] && fs::exists(notes/"lessons.md"),"earlier install gains the guides");
    put(notes/"mine.md","Mine");
    auto exe=manager.executable;
    manager.executable=home/"Moved App/EasypantsConnect";
    for(NSString* client in clients)
      check(!current(client) && [manager.change(client,true)[@"current"] boolValue],"repair after app moved");
    manager.executable=exe;
    put(codex,readText(codex)+"New personal instructions\n");
    for(NSString* client in clients)
      check(!manager.change(client,false)[@"error"] && ![manager.inspect(client)[@"installed"] boolValue],"uninstall only owned items");
    check(readText(notes/"mine.md")=="Mine" && !fs::exists(notes/"lessons.md"),"personal files beside the guides kept");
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
    auto apps=home/"Applications",from=home/"Payload/Easypants.app",to=apps/"Easypants.app";
    fs::create_directories(apps);
    auto release=[&](const char* version,const char* body) {
      put(from/"Contents/Info.plist",std::string("<?xml version=\"1.0\"?><plist version=\"1.0\"><dict><key>CFBundleIdentifier</key>"
        "<string>test.easypants</string><key>CFBundleShortVersionString</key><string>")+version+"</string></dict></plist>");
      put(from/"Contents/MacOS/Easypants",body);
    };
    auto installed=[&] {return readText(to/"Contents/MacOS/Easypants");};
    auto items=[&] {return std::distance(fs::directory_iterator(apps),fs::directory_iterator{});};
    fs::path old;
    release("0.9.0","first");
    check(!tgp::connect::installApp(from,to,old) && old.empty() && installed()=="first" && items()==1,"fresh app install");
    check(!tgp::connect::installApp(from,to,old) && old.empty() && items()==1,"identical app kept");
    release("0.10.0","second");
    check(!tgp::connect::installApp(from,to,old) && installed()=="second" && readText(old/"Contents/MacOS/Easypants")=="first","update returns the previous app");
    fs::remove_all(old);
    release("0.9.5","older");
    check(!tgp::connect::installApp(from,to,old) && old.empty() && installed()=="second","newer installed app kept");
    release("0.11.0","third");
    fs::permissions(apps,fs::perms::owner_read|fs::perms::owner_exec);
    check(tgp::connect::installApp(from,to,old) && old.empty() && installed()=="second","failed update keeps the working app");
    fs::permissions(apps,fs::perms::owner_all);
    check(items()==1,"no partial copy left");
    fs::remove_all(to);put(to/"Contents/Info.plist","something else");
    check(tgp::connect::installApp(from,to,old) && readText(to/"Contents/Info.plist")=="something else","unrelated item preserved");
    fs::remove_all(home);
  }
}
