#include "wisdom/store.h"
#include <fstream>
#include <chrono>
#include <thread>
using namespace tgp::wisdom;
namespace {
int count=0;
void check(bool pass,const char* label) {
  if(!pass) throw std::runtime_error(label);
  ++count;printf("PASS %s\n",label);fflush(stdout);
}
template<class F> bool fails(F&& work) {
  try {work();} catch(const std::exception&) {return true;}
  return false;
}
Context song(std::string name,std::string root={}) {
  return {name,root.empty()?name:root,"bass","drop","3"};
}
NSDictionary* run(Service& service,const Context& project,NSDictionary* cmd) {
  auto result=service.request(project,cmd);
  if(result[@"error"]) throw std::runtime_error([result[@"error"] UTF8String]);
  return result;
}
NSArray* notes(Service& service,const Context& where,NSString* question=@"") {
  return run(service,where,@{@"op":@"recall",@"question":question})[@"lessons"];
}
NSDictionary* state(Service& service,const Context& context) {
  return run(service,context,@{@"op":@"list"});
}
void personal(const fs::path& root) {
  auto a=song("one"),b=song("two");
  auto setup=@{@"op":@"settings",@"genre":@"house",@"voice":@"instrumental"};
  auto direction=@{@"op":@"remember",@"body":@"Leave space around the groove.",@"part":@"drop",@"event":@"teach1"};
  auto db=root/"Local";
  Service s;
  s.setPrivate(true);s.configure(db.string());
  check(!fs::exists(db) && !notes(s,a).count && s.request(a,direction)[@"error"],"private launch neither opens nor writes a profile");
  s.setPrivate(false);
  run(s,a,setup);
  id key=run(s,a,direction)[@"lesson"];
  check([run(s,a,direction)[@"duplicate"] boolValue] && [state(s,a)[@"events"] intValue]==1,"feedback counted once across clients");
  run(s,a,@{@"op":@"remember",@"scope":@"project",@"body":@"Keep this lead up front."});
  auto lead=a;lead.role="lead";
  check(notes(s,lead).count==2 && notes(s,a).count==1 && !notes(s,b).count,"separate named part and untagged project");
  run(s,a,@{@"op":@"pin",@"lesson":key});
  s.close();s.configure(db.string());
  run(s,b,setup);
  check(notes(s,b).count==1 && [notes(s,b)[0][@"pin"] boolValue],"pinned scoped preference survives restart on a held-out project");
  check(!notes(s,b,@"Use a dense melodic drop.").count,"current instruction wins over pinned preference");
  run(s,b,@{@"op":@"settings",@"brief":@"Use a dense drop."});
  check(!notes(s,b).count,"brief takes precedence");
  run(s,b,@{@"op":@"settings",@"brief":@"",@"voice":@"vocal"});
  check(!notes(s,b).count,"instrumental guidance does not leak to vocal material");
  run(s,b,@{@"op":@"settings",@"voice":@"instrumental",@"genre":@"jazz"});
  check(!notes(s,b).count,"different genre stays separate");
  run(s,b,setup);run(s,b,@{@"op":@"settings",@"isolated":@YES});
  check(!notes(s,b).count && ![state(s,b)[@"lessons"] count],"client project isolates preferences");
  run(s,b,@{@"op":@"settings",@"isolated":@NO});
  run(s,b,@{@"op":@"correct",@"lesson":key,@"part":@"drop",@"body":@"Leave space only for instrumental house."});
  check([notes(s,b)[0][@"body"] containsString:@"instrumental"],"explicit correction appears immediately");
  run(s,b,@{@"op":@"revert",@"lesson":key});
  check([notes(s,b)[0][@"body"] isEqual:direction[@"body"]],"reverse a correction from revision history");
  id before=state(s,b)[@"events"];
  s.setPrivate(true);
  s.observe(b,{"hidden","manual","level","",-1,-2});
  check(!notes(s,b).count && s.request(b,direction)[@"error"],"private session blocks recall and feedback");
  s.setPrivate(false);
  check([state(s,b)[@"events"] isEqual:before],"no queued private edits");
  run(s,b,@{@"op":@"forget",@"lesson":key});
  s.close();s.configure(db.string());
  check(!notes(s,b).count && [run(s,a,direction)[@"duplicate"] boolValue] && !notes(s,b).count,
        "forget survives restart and replay");
  check(![run(s,b,@{@"op":@"evidence",@"query":@"groove"})[@"evidence"] count],"search purges forgotten words");
  run(s,b,@{@"op":@"remember",@"body":@"Keep bass quieter.",@"scope":@"all"});
  run(s,b,@{@"op":@"remember",@"body":@"Push up the bass.",@"scope":@"all"});
  check(notes(s,b).count==1 && [notes(s,b)[0][@"direction"] intValue]==1 &&
    [state(s,b)[@"lessons"][0][@"conflict"] boolValue],"new instruction changes direction and exposes the conflict");
  check(s.request(a,@{@"op":@"remember",@"body":@"~/private/audio.wav"})[@"error"],"reject path as a preference");
}
void contextAndQuiet(const fs::path& root) {
  Service s;
  auto dir=root/"Quiet";
  s.configure(dir.string());
  auto a=song("source"),copy=song("variation","source"),other=song("another");
  auto hats=a;hats.role="hats";hats.track="2";
  run(s,a,@{@"op":@"remember",@"body":@"Keep the bass quieter."});
  run(s,a,@{@"op":@"remember",@"body":@"keep the bass quieter!"});
  check(notes(s,a).count==1 && !notes(s,hats).count,"auto-scope bass, merge punctuation and exclude hats");
  NSString* key=notes(s,a)[0][@"id"];
  run(s,a,@{@"op":@"settings",@"brief":@"Keep the bass softer."});
  auto response=run(s,a,@{@"op":@"recall",@"question":@"Bring up the bass."});
  check([response[@"levelBias"] intValue]==1 && ![response[@"lessons"] count] &&
        ![run(s,hats,@{@"op":@"recall",@"question":@"Play the breakdown."})[@"levelBias"] intValue],
        "current direction wins, with no bleed into another instrument or the word breakdown");
  response=run(s,a,@{@"op":@"recall",@"question":@"Don’t make the bass quieter."});
  check([response[@"holdLevel"] boolValue] && ![response[@"levelBias"] intValue] && ![response[@"lessons"] count],
    "explicit refusal blocks both the project brief and level suggestions");
  check(!levelDirection(@"Pitch the bass down an octave.",@"bass") &&
    !levelDirection(@"Raise the tempo.",@"bass") && levelDirection(@"Turn the bass up.",@"bass")==1 &&
    !protectLevel(@"Leave the hats alone.",@"bass"),"pitch and tempo are not fader instructions");
  run(s,a,@{@"op":@"settings",@"genre":@"house",@"voice":@"instrumental",@"isolated":@YES});
  run(s,a,@{@"op":@"remember",@"body":@"Leave space at drops."});
  run(s,a,@{@"op":@"remember",@"body":@"This version only.",@"scope":@"project"});
  s.copyProjectContext(a,copy);
  NSDictionary* prefs=state(s,copy)[@"settings"];
  check([prefs[@"isolated"] boolValue] && [prefs[@"genre"] isEqual:@"house"] && [prefs[@"voice"] isEqual:@"instrumental"]
        && [prefs[@"brief"] containsString:@"bass"] && notes(s,copy).count==1 &&
        ![notes(s,copy)[0][@"id"] isEqual:key],"Save As inherits isolation and brief without project-only lessons");
  auto verse=copy;verse.section="verse";
  check(!notes(s,verse).count && notes(s,other).count==1,"typed drop preference scoped to the isolated drop");
  s.setPrivate(true);
  response=run(s,a,@{@"op":@"recall",@"question":@"Bring up the bass."});
  check([response[@"levelBias"] intValue]==1 && ![response[@"prompt"] length],"private mode honours current direction alone");
  s.setPrivate(false);
  auto reference=song("quiet-check");reference.role="kick";
  for(int n=1;n<=3;++n) {
    auto event=std::to_string(n);
    auto test=reference;test.project=test.lineage="quiet-"+event;
    s.observe(test,{"gesture"+event,"manual","level","",-1,-2});
  }
  check(!notes(s,reference).count && [state(s,reference)[@"pending"] intValue]>=3,"quiet worker waits until the gesture sequence ends");
  for(int n=0;n<60 && !notes(s,reference).count;++n) std::this_thread::sleep_for(std::chrono::milliseconds(100));
  check(notes(s,reference).count==1 && [state(s,reference)[@"pending"] intValue]==0,"autonomous quiet-period reflection without finish or provider");
}
void reflect(const fs::path& root) {
  auto held=song("held");
  Service s;s.configure((root/"Reflection").string());
  auto vote=[&](Context p,std::string id) {
    s.observe(p,{id+"-plan","propose","level","",-1,-2});
    s.observe(p,{id,"keep","level",id+"-plan",-1,-2});
  };
  s.copyProjectContext(song("a"),song("version","a"));
  s.copyProjectContext(song("version"),song("copy","version"));
  vote(song("a"),"a");vote(song("b"),"b");vote(song("copy"),"copy");
  vote(song("b"),"b");
  run(s,held,@{@"op":@"reflect"});
  check(!notes(s,held).count && [state(s,held)[@"events"] intValue]==6,"copies and duplicate Keep receipts do not inflate the threshold");
  vote(song("c"),"c");
  s.close();
  s.configure((root/"Reflection").string());
  check(notes(s,held).count==1 && [notes(s,held)[0][@"why"] containsString:@"3 independent"],"resume pending work and promote tentative preference after three independent projects");
  id key=notes(s,held)[0][@"id"];
  run(s,held,@{@"op":@"reflect"});run(s,held,@{@"op":@"reflect"});
  check(notes(s,held).count==1 && [state(s,held)[@"lessons"][0][@"edits"] intValue]==0,"empty reflection is idempotent");
  s.observe(song("c"),{"u","undo","level","c"});run(s,held,@{@"op":@"reflect"});
  check(!notes(s,held).count,"undo withdraws the third vote");
  s.observe(song("c"),{"r","redo","level","c"});run(s,held,@{@"op":@"reflect"});
  check(notes(s,held).count==1,"redo restores evidence once");
  check([state(s,song("c"))[@"summary"][@"rejected"] intValue]==0,"redo clears withdrawn rejection in the project summary");
  s.observe(song("c"),{"correct","manual","level","",1,2});run(s,held,@{@"op":@"reflect"});
  check(!notes(s,held).count,"manual correction supersedes Keep");
  run(s,held,@{@"op":@"forget",@"lesson":key});
  run(s,held,@{@"op":@"reflect"});vote(song("c"),"c");
  check(!notes(s,held).count && [state(s,held)[@"events"] intValue]==0,"forget removes inference votes, undo links and queued learning");
  s.observe(held,{"open","propose","level","",-1,-1});
  s.observe(held,{"no","dismiss","level","open",-1,-1});
  s.observe(held,{"wait","propose","level","",1,1});
  auto finish=@{@"op":@"finish",@"event":@"finish-once"};
  run(s,held,finish);
  id checkpoints=state(s,held)[@"reflections"];
  check([run(s,held,finish)[@"duplicate"] boolValue] && [state(s,held)[@"reflections"] isEqual:checkpoints],
    "finish receipt is idempotent");
  id summary=state(s,held)[@"summary"];
  check([summary[@"rejected"] intValue]==1 && [summary[@"unresolved"] intValue]==1 &&
    [summary[@"worked"] intValue]==0,"finish summarises dismissals and silence without preference");
  check([summary[@"details"] count]==2 && [summary[@"details"][0][@"kind"] isEqual:@"propose"] &&
    [summary[@"details"][1][@"kind"] isEqual:@"dismiss"] && [summary[@"details"][1][@"part"] isEqual:@"drop"],
    "recent project summary describes outcomes without duplicating resolved proposals");
  check([run(s,held,@{@"op":@"evidence",@"query":@"dismiss"})[@"evidence"] count]==1,"structured evidence is independently searchable");
  for(int n=0;n<3;++n) {
    auto project="velocity-"+std::to_string(n);
    s.observe(song(project),{project,"manual","velocity","",-1,-7});
  }
  run(s,held,@{@"op":@"reflect"});
  NSDictionary* lesson=notes(s,held).firstObject;
  check(lesson && [lesson[@"topic"] isEqual:@"velocity"],"three families support tentative MIDI preference");
  auto confirm=@{@"op":@"confirm",@"lesson":lesson[@"id"],@"event":@"confirm-once"};
  run(s,held,confirm);
  NSDictionary* accepted=[state(s,held)[@"lessons"] firstObject];
  check([accepted[@"status"] isEqual:@"confirmed"] && [accepted[@"source"] isEqual:@"artist"] &&
    [accepted[@"support"] intValue]==3 && [run(s,held,confirm)[@"duplicate"] boolValue],"only direct confirmation promotes a tentative lesson and preserves its support");
  auto different=held;different.section="verse";
  check(!notes(s,different).count,"confirm does not broaden section scope");
  run(s,held,@{@"op":@"revert",@"lesson":lesson[@"id"]});
  check([state(s,held)[@"lessons"][0][@"status"] isEqual:@"tentative"],"undo confirmation restores tentative status");
  auto narrow=run(s,held,@{@"op":@"remember",@"body":@"Keep this take dry.",@"scope":@"track",@"part":@"drop"});
  run(s,held,@{@"op":@"correct",@"lesson":narrow[@"lesson"],@"body":@"Make it wetter."});
  auto elsewhere=held;elsewhere.track="9";
  check(notes(s,held).count==2 && notes(s,elsewhere).count==1 && !notes(s,different).count,
    "a text-only correction preserves track and section");
}
void legacy(const fs::path& root) {
  auto p=root/"memory.json";
  auto original=@{@"observations":@[
    @{@"id":@"o1",@"source":@"delivered",@"role":@"bass",@"project":@"client red",@"kind":@"level",@"delta":@(-2),@"status":@"observed",@"track":@"secret track"},
    @{@"id":@"o2",@"source":@"session",@"role":@"bass",@"project":@"client blue",@"kind":@"level",@"delta":@(-2)},
    @{@"id":@"o3",@"source":@"session",@"role":@"bass",@"project":@"client purple",@"kind":@"level",@"delta":@(-2)},
    @{@"id":@"o4",@"source":@"blind listening",@"listener":@"model",@"role":@"bass",@"kind":@"listening",@"status":@"confirmed"},
    @{@"id":@"o5",@"source":@"session",@"role":@"bass",@"kind":@"level",@"delta":@1,@"status":@"confirmed",@"scope":@{@"level":@"style",@"value":@"house"}},
    @{@"id":@"o6",@"status":@"forgotten"}]};
  auto bytes=[NSJSONSerialization dataWithJSONObject:original options:0 error:nil];
  [bytes writeToFile:ns(p.string()) atomically:YES];
  auto dir=root/"Legacy";
  for(int i=0;i<2;i++) {
    Service s;s.configure(dir.string(),p.string());auto a=song("a");
    run(s,a,@{@"op":@"settings",@"genre":@"jazz"});
    check(!notes(s,a).count && [state(s,a)[@"events"] intValue]==5,"import once without promoting observation or model opinion");
    run(s,a,@{@"op":@"settings",@"genre":@"house"});
    check(notes(s,a).count==1 && [notes(s,a)[0][@"direction"] intValue]==1,"retain historical confirmation at original style scope");
  }
  auto file=[NSData dataWithContentsOfFile:ns((dir/"Wisdom.sqlite3").string())];
  check([[NSData dataWithContentsOfFile:ns(p.string())] isEqual:bytes] &&
      [file rangeOfData:[@"client red" dataUsingEncoding:NSUTF8StringEncoding] options:0 range:NSMakeRange(0,file.length)].location==NSNotFound,
      "original file preserved and client name absent from database");
}
struct FakeKeys : SecretStore {
  NSMutableDictionary* values=[NSMutableDictionary dictionary];
  void save(NSString* name,NSString* secret) override {values[name]=secret;}
  NSString* read(NSString* name) override {return values[name];}
  void remove(NSString* name) override {if(name)[values removeObjectForKey:name];}
};
void portable(const fs::path& root) {
  Store a(root/"Source",{}),b(root/"Restored",{});
  a.start();b.start();
  auto context=song("session");
  auto note=@"Keep space for the groove.";
  id k=a.request(context,@{@"op":@"remember",@"body":note,@"scope":@"matching",@"genre":@"house",@"part":@"drop"})[@"lesson"];
  a.request(context,@{@"op":@"pin",@"lesson":k});
  auto path=root/"Copy.epwisdom";
  auto pass=uid();
  auto preview=@{@"op":@"previewRestore",@"secret":pass,@"path":ns(path.string())};
  a.request(context,@{@"op":@"backup",@"secret":pass,@"path":ns(path.string())});
  auto bytes=[NSData dataWithContentsOfFile:ns(path.string())];
  check(bytes.length && [bytes rangeOfData:[note dataUsingEncoding:NSUTF8StringEncoding] options:0 range:NSMakeRange(0,bytes.length)].location==NSNotFound,
        "encrypted archive conceals preference");
  b.request(context,@{@"op":@"remember",@"body":@"This is the current profile."});
  check(fails([&]{b.request(context,@{@"op":@"previewRestore",@"secret":uid(),@"path":ns(path.string())});}),"wrong secret rejected");
  NSMutableData* corrupt=[bytes mutableCopy];((unsigned char*)corrupt.mutableBytes)[47]^=1;
  [corrupt writeToFile:ns(path.string()) atomically:YES];
  check(fails([&]{b.request(context,preview);}),"tampered archive rejected");
  [bytes writeToFile:ns(path.string()) atomically:YES];
  auto info=b.request(context,preview);
  check([info[@"pinned"] intValue]==1 && [info[@"lessons"] intValue]==1,"preview counts before restore");
  auto restore=@{@"op":@"restore",@"path":ns(path.string()),@"secret":pass,@"snapshot":info[@"snapshot"]};
  b.beforeReplace=[](){throw std::runtime_error("interruption");};
  check(fails([&]{b.request(context,restore);}) && [b.recall(context,@"")[@"profile"] containsString:@"current"],"interrupted restore preserves current database");
  b.beforeReplace={};
  id previous=b.request(context,restore)[@"previous"];
  check(fs::is_regular_file(asText(previous).UTF8String) && [b.request(context,@{@"op":@"previewRestore",@"secret":pass,@"path":previous})[@"lessons"] intValue]==1,"existing profile backed up before successful restore");
  b.request(context,@{@"op":@"settings",@"genre":@"house"});
  id fresh=b.recall(context,@"")[@"lessons"];
  check([fresh count]==1 && [fresh[0][@"pin"] boolValue] && [fresh[0][@"id"] isEqual:k],"portable restore keeps lesson identity, scope and pin");
  b.request(context,@{@"op":@"forget",@"lesson":k});
  check(![b.recall(context,@"")[@"lessons"] count],"deletion removes lesson");
  b.request(context,restore);
  check([b.request(context,@{@"op":@"list"})[@"lessons"] count]==1,"older snapshot recovers accidental deletion");
  id output=b.request(context,@{@"op":@"export",@"path":ns(root.string())})[@"file"];
  auto readable=[NSData dataWithContentsOfFile:[output stringByAppendingPathComponent:@"Wisdom.json"]];
  auto md=[NSString stringWithContentsOfFile:[output stringByAppendingPathComponent:@"Profile.md"] encoding:NSUTF8StringEncoding error:nil];
  check([md containsString:note] && [[NSJSONSerialization JSONObjectWithData:readable options:0 error:nil][@"lessons"][0][@"body"] isEqual:note],
        "readable Markdown and versioned JSON contain the actual lesson");
  FakeKeys keys;b.secrets=&keys;
  id v1=b.request(context,@{@"op":@"automatic",@"secret":pass,@"path":ns(root.string())})[@"file"];
  id v2=b.request(context,@{@"op":@"backupNow"})[@"file"];
  check(![v1 isEqual:v2] && keys.values.count==1 && fs::is_regular_file(asText(v1).UTF8String) &&
    fs::is_regular_file(asText(v2).UTF8String),"automatic backup adapter rotates unique encrypted files with test key storage");
  auto config=b.directory/"Automatic.plist";
  NSMutableDictionary* due=[NSMutableDictionary dictionaryWithContentsOfFile:ns(config.string())];
  due[@"last"]=@0;
  [due writeToFile:ns(config.string()) atomically:YES];
  b.autoBackup();
  check(![[NSDictionary dictionaryWithContentsOfFile:ns(config.string())][@"last"] doubleValue],"skip unchanged daily snapshots");
  b.request(context,@{@"op":@"remember",@"body":@"New change before restarting."});
  b.db.close();b.modified=false;b.start();b.autoBackup();
  check([[NSDictionary dictionaryWithContentsOfFile:ns(config.string())][@"last"] doubleValue]>0,
        "pending automatic backup survives a process restart");
  b.request(context,@{@"op":@"stopAutomatic"});
  check(!keys.values.count && !fs::exists(b.directory/"Automatic.plist"),"disable automatic backup removes configuration and secret");
}
void library(const fs::path& root) {
  Service s;s.configure((root/"Library").string());
  auto a=song("tags");
  auto b=song("instrumental");
  run(s,a,@{@"op":@"remember",@"body":@"Leave space for the groove in vocal-free house drops."});
  run(s,b,@{@"op":@"settings",@"genre":@"house",@"voice":@"instrumental"});
  check(notes(s,b).count==1 && [state(s,b)[@"lessons"][0][@"role"] isEqual:@""],"vocal-free describes the version, not a vocal part");
  run(s,b,@{@"op":@"settings",@"voice":@"vocal"});
  check(!notes(s,b).count,"vocal-free preference stays off vocal versions");
  for(int i=0;i<135;++i)
    run(s,a,@{@"op":@"remember",@"body":[NSString stringWithFormat:@"Detail %d.",i]});
  NSMutableSet* seen=[NSMutableSet set];
  for(int offset=0;offset<136;offset+=32) {
    NSDictionary* page=run(s,a,@{@"op":@"list",@"offset":@(offset)});
    check([page[@"lessons"] count]<=32 && [page[@"more"] boolValue]==(offset+32<136),"bounded preference page");
    [seen addObjectsFromArray:[page[@"lessons"] valueForKey:@"id"]];
  }
  check(seen.count==136 && s.request(a,@{@"op":@"list",@"offset":@(-1)})[@"error"],"all older preferences remain reachable");
}
void scale(const fs::path& root) {
  Store db(root/"Scale",{});db.start();
  auto c=song("many");
  auto start=std::chrono::steady_clock::now();
  {
    Transaction tx(db.db);
    for(int i=0;i<10000;i++) @autoreleasepool {
      db.observe(c,{std::to_string(i),"manual","level","",-1,-1});
    }
    tx.commit();
  }
  for(int i=0;i<15;i++) db.request(c,@{@"op":@"remember",@"body":[NSString stringWithFormat:@"Start with the pocket %d.",i]});
  auto recalled=db.recall(c,@"pocket");
  check([recalled[@"lessons"] count]==5 && [recalled[@"prompt"] lengthOfBytesUsingEncoding:NSUTF8StringEncoding]<=1440,
    "10,000 edits yield at most five lessons and a 1,440 byte prompt");
  db.reflect();
  check([db.request(c,@{@"op":@"list"})[@"rolled"] intValue]>9500,"repeated movements compact into counts");
  printf("10k ingest + recall + reflection %.3f seconds\n",std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count());
}
}
int main() { @autoreleasepool {
  auto root=fs::temp_directory_path()/uid().UTF8String;
  int result=0;
  try {
    secureFolder(root);personal(root);contextAndQuiet(root);reflect(root);legacy(root);portable(root);library(root);scale(root);
    printf("%d Wisdom checks passed\n",count);
  } catch(const std::exception& e) {fprintf(stderr,"FAIL %s\n",e.what());result=1;}
  fs::remove_all(root);
  return result;
} }
