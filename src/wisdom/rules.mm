#include "wisdom/store.h"
#include <cmath>
#include <set>

namespace tgp::wisdom {
namespace {
NSNumber* now() {return @((long long)NSDate.date.timeIntervalSince1970);}
NSString* clean(NSString* s) {
  return [[s stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet] precomposedStringWithCanonicalMapping];
}
NSString* validTag(id x,NSArray* allowed) {
  NSString* s=clean(asText(x)).lowercaseString;
  require(!s.length || [allowed containsObject:s],"Choose one of the musical tags.");
  return s;
}
NSArray* genres() {return @[@"house",@"techno",@"pop",@"rock",@"electronic",@"hip-hop",@"ambient",@"acoustic",@"disco",@"soul",@"jazz",@"other"];}
NSArray* roles() {return @[@"bass",@"drums",@"kick",@"snare",@"hats",@"percussion",@"vocal",@"guitar",@"keys",@"lead",@"pad",@"strings",@"fx",@"master",@"return",@"other",@"song"];}
NSArray* parts() {return @[@"intro",@"verse",@"chorus",@"break",@"build",@"drop",@"bridge",@"outro"];}
bool contains(NSString* text,NSArray* terms) {
  for(NSString* term in terms) if([text containsString:term]) return true;
  return false;
}
// Infer a tag only from whole words with a single musical meaning here.
// Explicit form fields (including “any”) always take precedence.
NSString* mentioned(NSString* note,NSArray* allowed,NSDictionary* aliases=@{}) {
  NSString* found=@"";
  for(NSString* part in [note.lowercaseString componentsSeparatedByCharactersInSet:NSCharacterSet.alphanumericCharacterSet.invertedSet]) {
    NSString* word=aliases[part]?:part;
    if(![allowed containsObject:word]) continue;
    if(found.length && ![found isEqual:word]) return @"";
    found=word;
  }
  return found;
}
NSString* mentionedRole(NSString* text) {
  NSString* music=text.lowercaseString;
  for(NSString* phrase in @[@"vocal-free",@"vocal free",@"without vocals",@"with vocals",@"vocal version",@"vocal tracks"])
    music=[music stringByReplacingOccurrencesOfString:phrase withString:@" "];
  return mentioned(music,@[@"bass",@"drums",@"kick",@"snare",@"hats",@"percussion",@"vocal",@"guitar",@"keys",@"lead",@"pad",@"strings",@"fx",@"master"],
    @{@"vocals":@"vocal",@"vox":@"vocal",@"kicks":@"kick",@"snares":@"snare",@"hat":@"hats",@"drum":@"drums",@"guitars":@"guitar",
      @"pads":@"pad",@"piano":@"keys",@"leads":@"lead",@"effects":@"fx",@"shaker":@"percussion"});
}
struct Intent {NSString* topic=@"";int direction=0;};
Intent intent(NSString* note) {
  auto s=[NSString stringWithFormat:@" %@ ",[[note.lowercaseString componentsSeparatedByCharactersInSet:
    NSCharacterSet.alphanumericCharacterSet.invertedSet] componentsJoinedByString:@" "]];
  // Ambiguous and negative requests aren't instructions to try the opposite.
  // Keep the exact preference available to chat without guessing a fader move.
  bool hold=contains(s,@[@" untouched ",@" unchanged ",@" alone ",@" as is ",@" same level "]);
  bool negative=contains(s,@[@" don t ",@" dont ",@" not ",@" never ",@" avoid ",@" shouldn t "]);
  if(hold || negative) {
    if(hold || contains(s,@[@" level ",@" louder ",@" quieter ",@" softer ",@" lower ",@" raise ",@" higher ",
        @" down ",@" up ",@" volume ",@" fader ",@" turn ",@" boost ",@" touch ",@" change "])) return {@"hold",0};
    return {};
  }
  if(contains(s,@[@" space ",@" sparse ",@"strip back",@"strip the",@"less busy",@"room around",@"less dense"])) return {@"density",-1};
  if(contains(s,@[@" dense ",@"busier",@"fuller",@"more layers"])) return {@"density",1};
  if(contains(s,@[@"softer note",@"weaker note",@"lower velocity"])) return {@"velocity",-1};
  if(contains(s,@[@"stronger note",@"higher velocity"])) return {@"velocity",1};
  if(contains(s,@[@"looser groove"])) return {@"timing",1};
  if(contains(s,@[@"tighter groove"])) return {@"timing",-1};
  if(contains(s,@[@" pan ",@" moving "]) && [s containsString:@" left "]) return {@"pan",-1};
  if(contains(s,@[@" pan ",@" moving "]) && [s containsString:@" right "]) return {@"pan",1};
  if(contains(s,@[@" pitch ",@" octave ",@" semitone ",@" transpose ",@" frequency ",@" key ",@" tempo ",@" bpm "])) return {};
  bool down=contains(s,@[@" quieter ",@" softer ",@" down ",@" lower ",@"less loud",@" tuck ",@"pull back"]);
  bool up=contains(s,@[@" louder ",@"up front",@"push up",@"bring up",@" raise ",@"turn up",@"more level",@" higher "]) ||
    (contains(s,@[@" turn ",@" bring ",@" push "]) && [s containsString:@" up "]);
  if(up && down) return {@"hold",0};
  if(up || down) return {@"level",up?1:-1};
  if(contains(s,@[@"drier",@" dry",@"less reverb"])) return {@"space",-1};
  if(contains(s,@[@"wetter",@"more reverb"])) return {@"space",1};
  if(contains(s,@[@"wider",@"spread"])) return {@"width",1};
  if(contains(s,@[@"narrower",@"mono"])) return {@"width",-1};
  return {};
}
NSString* directionText(NSString* topic,int sign,NSString* role) {
  auto target=role.length?role:@"track";
  if([topic isEqual:@"level"]) return [NSString stringWithFormat:@"Try a %@ %@ level.",sign>0?@"higher":@"lower",target];
  if([topic isEqual:@"density"]) return sign>0?@"Try a fuller arrangement.":@"Leave more space around the groove.";
  if([topic isEqual:@"pan"]) return [NSString stringWithFormat:@"Try moving the %@ a little %@.",target,sign>0?@"right":@"left"];
  if([topic isEqual:@"timing"]) return sign>0?@"Try a looser groove.":@"Try a tighter groove.";
  if([topic isEqual:@"velocity"]) return sign>0?@"Try stronger note attacks.":@"Try softer note attacks.";
  return @"Review this change in context.";
}
NSString* json(id obj) {
  auto d=[NSJSONSerialization dataWithJSONObject:obj options:NSJSONWritingSortedKeys error:nil];
  require(d,"Could not encode Wisdom data.");
  return [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding];
}
NSString* signature(NSDictionary* scope,NSString* key) {
  NSString* normalized=[key.lowercaseString stringByTrimmingCharactersInSet:
    [NSCharacterSet characterSetWithCharactersInString:@" .!?"]];
  return token(json(@[scope[@"project"]?:@"",scope[@"room"],scope[@"genre"],scope[@"voice"],scope[@"role"],
                       scope[@"part"],scope[@"track"]?:@"",normalized]));
}
NSString* sourceLabel(NSDictionary* row) {
  NSString* kind=[row[@"status"] isEqual:@"review"]?@"Needs review":[row[@"source"] isEqual:@"inferred"] ?
    [NSString stringWithFormat:@"Tentative · %@ independent projects",row[@"support"]] :
    [row[@"source"] isEqual:@"legacy"]?@"Confirmed in earlier learning":@"You asked to remember this";
  NSMutableArray* pieces=[NSMutableArray arrayWithObject:kind];
  if([row[@"project"] length]) [pieces addObject:@"this project"];
  if([row[@"track"] length]) [pieces addObject:@"this track"];
  for(NSString* key in @[@"genre",@"voice",@"role",@"part"]) if([row[key] length]) [pieces addObject:row[key]];
  if([row[@"conflict"] boolValue]) [pieces addObject:@"conflicting feedback"];
  return [pieces componentsJoinedByString:@" · "];
}
void addIndex(DB& db,NSString* key,NSString* type,NSString* words) {
  db.run("INSERT INTO search(words,item,kind) VALUES(?,?,?)",@[words,key,type]);
}
NSString* queryWords(NSString* text) {
  NSMutableArray* keys=[NSMutableArray array];
  for(NSString* part in [text.lowercaseString componentsSeparatedByCharactersInSet:NSCharacterSet.alphanumericCharacterSet.invertedSet]) {
    if(part.length>2 && part.length<=48) [keys addObject:[NSString stringWithFormat:@"\"%@\"",part]];
    if(keys.count==8) break;
  }
  return [keys componentsJoinedByString:@" OR "];
}
NSString* contextWords(NSDictionary* scope) {
  return [@[scope[@"genre"],scope[@"voice"],scope[@"role"],scope[@"part"]] componentsJoinedByString:@" "];
}
NSArray* tags(NSDictionary* scope) {return @[scope[@"room"],scope[@"genre"],scope[@"voice"],scope[@"role"],scope[@"part"],scope[@"topic"]];}
bool registered(DB& db,NSString* key) {
  if(!key.length) return false;
  db.run("INSERT OR IGNORE INTO receipts(id) VALUES(?)",@[token(key)]);
  return sqlite3_changes(db.handle)==0;
}
}

NSString* checkedNote(id input) {
  NSString* note=clean(asText(input));
  require(note.length && note.length<=240 && ![note containsString:@"://"] && ![note containsString:@"~/"] &&
      ![note hasPrefix:@"/"] && ![note containsString:@" /"] && ![note containsString:@"@"] &&
      [note rangeOfCharacterFromSet:NSCharacterSet.controlCharacterSet].location==NSNotFound,
      "Write one musical preference, up to 240 characters. Leave out paths, addresses and client names.");
  return note;
}
int levelDirection(NSString* instruction,NSString* role) {
  auto hasRole=mentionedRole(instruction);
  auto rule=intent(instruction);
  return (!hasRole.length || [hasRole isEqual:role]) && [rule.topic isEqual:@"level"]?rule.direction:0;
}
bool protectLevel(NSString* instruction,NSString* role) {
  auto named=mentionedRole(instruction);
  return (!named.length || [named isEqual:role]) && [intent(instruction).topic isEqual:@"hold"];
}

NSDictionary* Store::preferences(const Context& c) {
  NSDictionary* row=db.rows("SELECT * FROM projects WHERE id=?",@[ns(c.project)]).firstObject;
  return row?:@{@"id":ns(c.project),@"lineage":ns(c.lineage),@"room":@"",@"genre":@"",@"voice":@"",@"brief":@"",@"finished":@0};
}

void Store::revise(NSDictionary* lesson,NSString* reason) {
  db.run("INSERT INTO revisions(lesson,reason,snapshot,stamp) VALUES(?,?,?,?)",
    @[lesson[@"id"],reason,json(lesson),now()]);
}
void Store::reindex(NSString* lesson) {
  db.run("DELETE FROM search WHERE item=? AND kind='lesson'",@[lesson]);
  auto row=db.rows("SELECT * FROM lessons WHERE id=?",@[lesson]).firstObject;
  if(row) addIndex(db,lesson,@"lesson",[NSString stringWithFormat:@"%@ %@",row[@"body"],contextWords(row)]);
}

NSDictionary* Store::teach(const Context& c,NSDictionary* cmd) {
  NSString* body=checkedNote(cmd[@"body"]);
  NSString* key=asText(cmd[@"lesson"]);
  bool correction=[cmd[@"op"] isEqual:@"correct"];
  auto project=preferences(c);
  NSDictionary* old=nil;
  if(correction) {
    old=db.rows("SELECT * FROM lessons WHERE id=? AND room=? AND (project='' OR project=?) AND (track='' OR track=?)",
                @[key,project[@"room"],ns(c.project),ns(c.track)]).firstObject;
    require(old,"This lesson has changed or was forgotten.");
  }
  NSString* priorScope=[old[@"track"] length]?@"track":[old[@"project"] length]?@"project":@"matching";
  NSString* scope=validTag(cmd[@"scope"]?:priorScope,@[@"all",@"matching",@"project",@"track"]);
  require(scope.length,"Choose a scope.");
  bool all=[scope isEqual:@"all"],track=[scope isEqual:@"track"],local=[scope isEqual:@"project"]||track;
  bool match=[scope isEqual:@"matching"];
  require(!track || !c.track.empty(),"Select a track first.");
  auto inferredGenre=mentioned(body,genres());
  auto inferredVoice=mentioned(body,@[@"instrumental"]);
  if(contains(body.lowercaseString,@[@"vocal-free",@"vocal free",@"without vocals"])) inferredVoice=@"instrumental";
  else if(contains(body.lowercaseString,@[@"vocal version",@"vocal tracks",@"with vocals"])) inferredVoice=@"vocal";
  auto inferredRole=mentionedRole(body);
  auto inferredPart=mentioned(body,parts(),@{@"drops":@"drop",@"choruses":@"chorus",@"verses":@"verse",@"breakdown":@"break"});
  NSMutableDictionary* fields=[@{
    @"project":local?ns(c.project):@"",@"track":track?ns(c.track):@"",@"room":project[@"room"],
    @"genre":match?validTag(cmd[@"genre"]?:(inferredGenre.length?inferredGenre:old[@"genre"]?:project[@"genre"]),genres()):@"",
    @"voice":match?validTag(cmd[@"voice"]?:(inferredVoice.length?inferredVoice:old[@"voice"]?:project[@"voice"]),@[@"instrumental",@"vocal"]):@"",
    @"role":track?@"":validTag(cmd[@"role"]?:(inferredRole.length?inferredRole:old[@"role"]?:@""),roles()),
    @"part":all?@"":validTag(cmd[@"part"]?:(inferredPart.length?inferredPart:old[@"part"]?:@""),parts())
  } mutableCopy];
  auto parsed=intent(body);
  NSString* signatureKey=signature(fields,body);
  if(!correction) old=db.rows("SELECT * FROM lessons WHERE signature=?",@[signatureKey]).firstObject;
  if(old) key=old[@"id"];else key=uid();
  if(correction) {
    require(!db.scalar("SELECT id FROM lessons WHERE signature=? AND id<>?",@[signatureKey,key]),
            "That preference already exists. Keep one copy.");
    revise(old,@"correct");
    // Retain the vote history, but prevent it from immediately undoing the correction.
    db.run("UPDATE evidence SET vote=0 WHERE lesson=?",@[key]);
  }
  if(parsed.direction) {
    auto prior=db.rows("SELECT * FROM lessons WHERE room=? AND genre=? AND voice=? AND role=? AND part=? AND topic=? "
      "AND project=? AND track=? AND direction=? AND id<>? AND status<>'review'",
      @[fields[@"room"],fields[@"genre"],fields[@"voice"],fields[@"role"],fields[@"part"],parsed.topic,
        fields[@"project"],fields[@"track"],@(-parsed.direction),key]);
    for(NSDictionary* row in prior) {
      revise(row,@"conflict");
      db.run("UPDATE lessons SET conflict=1,against=against+1,status='review',modified=? WHERE id=?",@[now(),row[@"id"]]);
    }
  }
  auto stamp=now();
  db.run("INSERT INTO lessons(id,signature,project,room,genre,voice,role,part,track,body,status,source,topic,direction,reinforced,modified) "
         "VALUES(?,?,?,?,?,?,?,?,?,?,'confirmed','artist',?,?,?,?) ON CONFLICT(id) DO UPDATE SET "
         "signature=excluded.signature,project=excluded.project,genre=excluded.genre,voice=excluded.voice,role=excluded.role,"
         "part=excluded.part,track=excluded.track,body=excluded.body,status='confirmed',source='artist',topic=excluded.topic,"
         "direction=excluded.direction,reinforced=excluded.reinforced,modified=excluded.modified,conflict=0,against=0,"
         "support=CASE WHEN signature=excluded.signature THEN support+1 ELSE 1 END",
         @[key,signatureKey,fields[@"project"],fields[@"room"],fields[@"genre"],fields[@"voice"],fields[@"role"],fields[@"part"],
           fields[@"track"],body,parsed.topic,@(parsed.direction),stamp,stamp]);
  db.run("INSERT INTO evidence(eid,project,lineage,room,genre,voice,role,part,track,source,kind,topic,direction,stamp,scope,status,lesson) "
         "VALUES(?,?,?,?,?,?,?,?,?,'artist',?,?,?,?,?,'confirmed',?)",@[uid(),ns(c.project),project[@"lineage"],project[@"room"],
          fields[@"genre"],fields[@"voice"],fields[@"role"],fields[@"part"],fields[@"track"],correction?@"correct":@"remember",
          parsed.topic,@(parsed.direction),stamp,scope,key]);
  reindex(key);
  return @{@"ok":@YES,@"lesson":key};
}

NSDictionary* Store::recall(const Context& c,NSString* question) {
  auto p=preferences(c);
  NSString* words=queryWords(question);
  auto requested=intent(question);
  auto brief=intent(p[@"brief"]);
  if([requested.topic isEqual:@"level"] && !levelDirection(question,ns(c.role))) requested={};
  if([brief.topic isEqual:@"level"] && !levelDirection(p[@"brief"],ns(c.role))) brief={};
  bool current=[requested.topic isEqual:@"level"];
  bool held=protectLevel(question,ns(c.role)) || (!current && protectLevel(p[@"brief"],ns(c.role)));
  bool decided=held || current || [brief.topic isEqual:@"level"];
  // Current instructions outrank the brief. The brief outranks lessons.
  NSString* sql=@"SELECT *, (project<>'')*16+(track<>'')*8+(genre<>'')*4+(voice<>'')*4+(role<>'')*2+(part<>'')*2 AS fit "
    "FROM lessons WHERE room=? AND (project='' OR project=?) AND (genre='' OR genre=?) AND (voice='' OR voice=?) "
    "AND (role='' OR role=?) AND (part='' OR part=?) AND (track='' OR track=?) AND status<>'review' "
    "AND (status='confirmed' OR pin OR reinforced>strftime('%s','now')-15552000) ORDER BY fit DESC, "
    "status='confirmed' DESC, pin DESC, ";
  NSMutableArray* args=[@[p[@"room"],ns(c.project),p[@"genre"],p[@"voice"],ns(c.role),ns(c.section),ns(c.track)] mutableCopy];
  if(words.length) {
    sql=[sql stringByAppendingString:@"id IN (SELECT item FROM search WHERE kind='lesson' AND search MATCH ?) DESC, "];
    [args addObject:words];
  }
  sql=[sql stringByAppendingString:@"support-against DESC,reinforced DESC,rowid DESC LIMIT 48"];
  NSMutableArray *items=[NSMutableArray array],*lines=[NSMutableArray array];
  NSMutableDictionary* directions=[NSMutableDictionary dictionary];
  NSMutableString* summary=[NSMutableString string];
  NSString* briefText=p[@"brief"];
  if(briefText.length) [summary appendFormat:@"Project brief · %@\n",briefText];
  for(NSDictionary* row in db.rows(sql.UTF8String,args)) {
    NSString* topic=row[@"topic"];
    int sign=[row[@"direction"] intValue];
    bool level=[topic isEqual:@"level"], hold=[topic isEqual:@"hold"];
    if((level && held) || (hold && decided && !held)) continue;
    int override=[requested.topic isEqual:topic]?requested.direction:[brief.topic isEqual:topic]?brief.direction:0;
    if(sign && ((override && override!=sign) || (directions[topic] && [directions[topic] intValue]!=sign))) continue;
    auto why=sourceLabel(row);
    NSString* line=[NSString stringWithFormat:@"%@ · %@\n",row[@"body"],why];
    if([summary lengthOfBytesUsingEncoding:NSUTF8StringEncoding]+[line lengthOfBytesUsingEncoding:NSUTF8StringEncoding]>1440) continue;
    [summary appendString:line];
    if(level || hold) {decided=true;held=hold;}
    [lines addObject:row[@"body"]];
    if(sign) directions[topic]=@(sign);
    [items addObject:@{@"id":row[@"id"],@"body":row[@"body"],@"why":why,@"topic":topic,@"direction":row[@"direction"],@"pin":row[@"pin"]}];
    if(items.count>=5) break;
  }
  return @{@"lessons":items,@"profile":[lines componentsJoinedByString:@" "],@"prompt":summary,@"brief":briefText,
           @"current":@(current),@"holdLevel":@(held),
           @"levelBias":@(held?0:current?requested.direction:[brief.topic isEqual:@"level"]?brief.direction:0)};
}

void Store::observe(const Context& c,const Event& e) {
  require(!c.project.empty() && !c.lineage.empty() && !e.id.empty(),"Missing project or edit identity.");
  if(registered(db,ns(e.id))) return;
  NSString* kind=validTag(ns(e.kind),@[@"propose",@"keep",@"dismiss",@"manual",@"undo",@"redo",@"reject"]);
  NSString* topic=validTag(ns(e.topic),@[@"level",@"pan",@"density",@"timing",@"velocity",@"device",@"notes",@"region",@"balance"]);
  require(kind.length && std::isfinite(e.amount) && std::abs(e.amount)<1e6 && e.direction>=-1 && e.direction<=1,"Invalid edit metadata.");
  auto p=preferences(c);
  NSString *key=token(ns(e.id)),*target=e.target.empty()?@"":token(ns(e.target));
  NSString* role=validTag(ns(c.role),roles()),*part=validTag(ns(c.section),parts());
  int vote=0, direction=e.direction;
  bool ai=[kind isEqual:@"propose"];
  if([kind isEqual:@"undo"] || [kind isEqual:@"redo"]) {
    auto original=db.rows("SELECT * FROM evidence WHERE eid=? AND lineage=? AND room=? AND kind IN ('manual','keep')",
                          @[target,p[@"lineage"],p[@"room"]]).firstObject;
    if(!original) return;
    db.run("UPDATE evidence SET active=? WHERE eid=?",@[@([kind isEqual:@"redo"]),target]);
    p=original;topic=p[@"topic"];role=p[@"role"];part=p[@"part"];direction=[p[@"direction"] intValue];
  } else if(direction && ([kind isEqual:@"keep"] || [kind isEqual:@"manual"])) vote=1;
  else if(direction && ([kind isEqual:@"dismiss"] || [kind isEqual:@"reject"])) vote=-1;
  NSString* project=p[@"project"]?:ns(c.project);
  db.run("INSERT INTO evidence(eid,target,project,lineage,room,genre,voice,role,part,track,source,kind,topic,direction,amount,vote,stamp) "
    "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)",@[key,target,project,p[@"lineage"],p[@"room"],p[@"genre"],p[@"voice"],
    role,part,p[@"track"]?:ns(c.track),ai?@"proposal":@"artist",kind,topic,@(direction),@(e.amount),@(vote),now()]);
  auto terms=[@[role,part,topic,kind,p[@"genre"],p[@"voice"]] componentsJoinedByString:@" "];
  addIndex(db,key,@"edit",terms);
  if([kind isEqual:@"keep"]||[kind isEqual:@"dismiss"]) db.run("UPDATE evidence SET active=0 WHERE eid=? AND kind='propose'",@[target]);
}

void Store::summarize(NSString* project) {
  db.run("INSERT OR REPLACE INTO summaries(project,worked,rejected,unresolved,updated) "
    "SELECT ?,coalesce(sum(kind IN ('keep','remember','correct','confirm') AND active),0),"
    "coalesce(sum(kind IN ('dismiss','reject') OR (kind IN ('manual','keep') AND NOT active)),0),"
    "coalesce(sum(kind='propose' AND active),0),? FROM evidence WHERE project=? "
    "AND room=coalesce((SELECT room FROM projects WHERE id=?),'')",@[project,now(),project,project]);
}

void Store::infer(NSDictionary* scope) {
  NSString* topic=scope[@"topic"];
  if(![@[@"level",@"pan",@"density",@"timing",@"velocity"] containsObject:topic]) return;
  auto filter=tags(scope);
  // One vote per family of copies. The last deliberate movement supersedes
  // an earlier one in the same context. A dismissal never votes for its inverse.
  auto votes=db.rows("SELECT direction,vote,stamp FROM evidence WHERE seq IN "
    "(SELECT max(seq) FROM evidence WHERE room=? AND genre=? AND voice=? AND role=? AND part=? AND topic=? "
    "AND active AND vote<>0 AND source='artist' GROUP BY lineage)",filter);
  int up=0,down=0,againstUp=0,againstDown=0;
  long long latest[2]={0,0};
  for(NSDictionary* vote in votes) {
    int v=[vote[@"vote"] intValue],d=[vote[@"direction"] intValue];
    if(v==1) {
      if(d>0) ++up;else ++down;
      latest[d>0]=std::max(latest[d>0],[vote[@"stamp"] longLongValue]);
    } else if(d>0) ++againstUp;else ++againstDown;
  }
  NSString* key=signature(scope, [@"inferred-" stringByAppendingString:topic]);
  auto existing=db.rows("SELECT * FROM lessons WHERE signature=?",@[key]).firstObject;
  int sign=up==down?[existing[@"direction"] intValue]:(up>down?1:-1);
  if(!sign) return;
  int support=sign>0?up:down,against=sign>0?(down+againstUp):(up+againstDown);
  bool strong=support>=3 && support>=against*2;
  if(!existing && !strong) return;
  // Explicit instructions take precedence, even over repeated inferred votes.
  id explicitRule=db.scalar("SELECT id FROM lessons WHERE room=? AND genre=? AND voice=? AND role=? AND part=? AND topic=? "
    "AND project='' AND status='confirmed' LIMIT 1",filter);
  if(explicitRule && !existing) return;
  bool pin=[existing[@"pin"] boolValue];
  bool switched=existing && [existing[@"direction"] intValue]!=sign;
  if(pin && switched) {
    sign=-sign;
    support=sign>0?up:down;against=sign>0?(down+againstUp):(up+againstDown);
  }
  NSString* state=(!explicitRule && (pin || strong))?@"tentative":@"review";
  if(existing && [existing[@"support"] intValue]==support && [existing[@"against"] intValue]==against &&
     [existing[@"direction"] intValue]==sign && [existing[@"status"] isEqual:state] &&
     [existing[@"reinforced"] longLongValue]==latest[sign>0]) return;
  if(existing) revise(existing,@"reflection");
  NSString* lesson=existing[@"id"]?:uid();
  db.run("INSERT INTO lessons(id,signature,project,room,genre,voice,role,part,track,body,status,source,topic,direction,support,against,conflict,reinforced,modified) "
    "VALUES(?,?,'',?,?,?,?,?,'',?,?,'inferred',?,?,?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET body=excluded.body,status=excluded.status,"
    "direction=excluded.direction,support=excluded.support,against=excluded.against,conflict=excluded.conflict,"
    "reinforced=excluded.reinforced,modified=excluded.modified",
    @[lesson,key,scope[@"room"],scope[@"genre"],scope[@"voice"],scope[@"role"],scope[@"part"],
      directionText(topic,sign,scope[@"role"]),state,topic,@(sign),@(support),@(against),@(against>0 || !strong),
      @(latest[sign>0]),now()]);
  db.run("UPDATE evidence SET lesson=? WHERE room=? AND genre=? AND voice=? AND role=? AND part=? AND topic=? "
    "AND source IN ('proposal','artist') AND kind NOT IN ('remember','correct','confirm') AND (lesson='' OR lesson=?)",
    [@[lesson] arrayByAddingObjectsFromArray:[filter arrayByAddingObject:lesson]]);
  reindex(lesson);
}

bool Store::reflect(bool finish,NSString* project,NSString* receipt,NSString* lineage) {
  Transaction tx(db);
  if(finish) {
    require(project.length && lineage.length && receipt.length<=128,"Finish an open project.");
    if(registered(db,receipt)) {tx.commit();return false;}
    db.run("INSERT OR IGNORE INTO projects(id,lineage) VALUES(?,?)",@[project,lineage]);
  }
  NSNumber* checkpoint=db.scalar("SELECT CAST(value AS INTEGER) FROM meta WHERE key='checkpoint'");
  auto projects=db.rows("SELECT DISTINCT project FROM evidence WHERE seq>?",@[checkpoint]);
  auto groups=db.rows("SELECT DISTINCT room,genre,voice,role,part,topic FROM evidence WHERE seq>? AND source='artist' "
                      "AND kind NOT IN ('remember','correct','confirm')",@[checkpoint]);
  for(NSDictionary* group in groups) infer(group);
  for(NSDictionary* row in projects) {
    NSString* name=row[@"project"];
    summarize(name);
    if([db.scalar("SELECT count(*) FROM evidence WHERE project=?",@[name]) intValue]>512) {
      // Keep every still-undoable gesture, the most recent edit in each scope
      // and any evidence attached to a lesson. Old repetitive movements turn
      // into anonymous counts and one representative per track and direction.
      db.exec("CREATE TEMP TABLE IF NOT EXISTS compact AS SELECT eid FROM evidence WHERE 0; DELETE FROM compact;");
      db.run("INSERT INTO compact SELECT eid FROM (SELECT eid,seq,row_number() OVER(PARTITION BY room,genre,voice,role,part,track,topic,direction "
             "ORDER BY seq DESC) AS occurrence FROM evidence WHERE project=? AND kind='manual' AND lesson='' AND active) "
             "WHERE occurrence>1 AND seq<(SELECT seq FROM evidence WHERE project=? ORDER BY seq DESC LIMIT 1 OFFSET 128) "
             "AND eid NOT IN (SELECT target FROM evidence WHERE target<>'')",@[name,name]);
      db.run("INSERT INTO totals SELECT ?,kind,count(*) FROM evidence WHERE eid IN compact GROUP BY kind "
             "ON CONFLICT(project,kind) DO UPDATE SET n=n+excluded.n",@[name]);
      db.exec("DELETE FROM search WHERE item IN compact AND kind='edit'; DELETE FROM evidence WHERE eid IN compact; DELETE FROM compact;");
    }
  }
  if(finish && project.length) {
    db.run("UPDATE projects SET finished=1 WHERE id=?",@[project]);
    summarize(project);
  }
  db.exec("UPDATE meta SET value=MAX(CAST(value AS INTEGER),coalesce((SELECT max(seq) FROM evidence),0)) WHERE key='checkpoint';"
          "UPDATE meta SET value=CAST(value AS INTEGER)+1 WHERE key='reflections';");
  if(projects.count || finish) changed();
  tx.commit();
  return true;
}

void Store::importLegacy() {
  if(legacy.empty() || [db.scalar("SELECT value FROM meta WHERE key='legacy'") boolValue]) return;
  std::error_code ec;
  if(!fs::is_regular_file(fs::symlink_status(legacy,ec))) return;
  if(fs::file_size(legacy,ec)>64*1024*1024) {lastError=@"The earlier learning file is too large. It was left untouched.";return;}
  NSData* data=[NSData dataWithContentsOfFile:ns(legacy.string())];
  id root=data?[NSJSONSerialization JSONObjectWithData:data options:0 error:nil]:nil;
  if(![root isKindOfClass:NSDictionary.class] || ![root[@"observations"] isKindOfClass:NSArray.class]) {
    lastError=@"Could not read the old learning file. It was left untouched.";return;
  }
  Transaction tx(db);
  for(id item in root[@"observations"]) @autoreleasepool {
    if(![item isKindOfClass:NSDictionary.class] || !asText(item[@"id"]).length || [item[@"status"] isEqual:@"forgotten"]) continue;
    NSString* eid=[@"legacy-" stringByAppendingString:token(asText(item[@"id"]))];
    if(registered(db,eid)) continue;
    auto original=asText(item[@"project"]);
    NSString* project=[@"import-" stringByAppendingString:token(original)];
    auto role=asText(item[@"role"]).lowercaseString;
    if([role isEqual:@"vocals"]) role=@"vocal";
    if(![roles() containsObject:role]) role=@"other";
    auto topic=asText(item[@"kind"]);
    if(![@[@"level",@"pan",@"listening",@"notes",@"device",@"clip",@"automation",@"level_ride",@"send",@"midi"] containsObject:topic]) topic=@"edit";
    auto source=asText(item[@"source"]);
    if(![@[@"session",@"delivered",@"blind listening"] containsObject:source]) source=@"observation";
    if([item[@"listener"] isEqual:@"model"]) source=@"model";
    auto status=asText(item[@"status"]);
    if(![@[@"confirmed",@"rejected"] containsObject:status] || ([source isEqual:@"model"] && [status isEqual:@"confirmed"])) status=@"observed";
    NSDictionary* sc=[item[@"scope"] isKindOfClass:NSDictionary.class]?item[@"scope"]:@{};
    auto level=asText(sc[@"level"]);
    if(![@[@"style",@"all",@"project",@"track"] containsObject:level]) level=@"project";
    NSString* genre=@"",*track=@"",*local=@"";
    if([level isEqual:@"style"]) {
      genre=asText(sc[@"value"]).lowercaseString;
      if(![genres() containsObject:genre]) genre=[@"style-" stringByAppendingString:token(genre)];
    }
    if([level isEqual:@"track"]) track=token(asText(sc[@"value"]));
    if([level isEqual:@"track"] || [level isEqual:@"project"]) local=project;
    double delta=[item[@"delta"] isKindOfClass:NSNumber.class]?[item[@"delta"] doubleValue]:0;
    int sign=(delta>0)-(delta<0);
    NSString* lesson=@"";
    if([status isEqual:@"confirmed"]) {
      NSString* body=sign?directionText(topic,sign,role):[NSString stringWithFormat:@"Earlier confirmed %@ choice for %@.",topic,role];
      auto key=signature(@{@"project":local,@"genre":genre,@"voice":@"",@"role":role,@"part":@"",@"track":track,@"room":@""},body);
      lesson=db.scalar("SELECT id FROM lessons WHERE signature=?",@[key])?:uid();
      db.run("INSERT OR IGNORE INTO lessons(id,signature,project,room,genre,voice,role,part,track,body,status,source,topic,direction,reinforced,modified)"
             " VALUES(?,?,?,'',?,'',?,'',?,?,'confirmed','legacy',?,?,?,?)",@[lesson,key,local,genre,role,track,body,topic,@(sign),now(),now()]);
      reindex(lesson);
    }
    db.run("INSERT INTO evidence(eid,project,lineage,room,genre,voice,role,part,track,source,kind,topic,direction,amount,stamp,scope,status,lesson) "
           "VALUES(?,?,?,'',?,'',?,'',?,?,'import',?,?,?,?,?,?,?)",@[eid,project,project,genre,role,track,source,topic,@(sign),@(delta),now(),level,status,lesson]);
    addIndex(db,eid,@"edit",[NSString stringWithFormat:@"%@ %@ %@ %@",topic,role,source,status]);
  }
  db.exec("UPDATE meta SET value='1' WHERE key='legacy'");
  changed();tx.commit();
}

NSDictionary* Store::request(const Context& c,NSDictionary* cmd) {
  NSString* op=asText(cmd[@"op"]);
  require(!op.length || op.length<40,"Invalid Wisdom request.");
  bool writing=[@[@"remember",@"correct",@"confirm",@"pin",@"forget",@"revert",@"settings",@"finish"] containsObject:op];
  if([op isEqual:@"recall"]) return recall(c,asText(cmd[@"question"]));
  if([@[@"backup",@"previewRestore",@"restore",@"export",@"automatic",@"stopAutomatic",@"backupNow"] containsObject:op])
    return archive(cmd);
  if([op isEqual:@"reflect"] || [op isEqual:@"finish"]) {
    if(!reflect([op isEqual:@"finish"],ns(c.project),asText(cmd[@"event"]),ns(c.lineage)))
      return @{@"ok":@YES,@"duplicate":@YES};
    if([op isEqual:@"finish"]) autoBackup();
    return @{@"ok":@YES};
  }
  auto p=preferences(c);
  if([op isEqual:@"list"]) {
    require(!cmd[@"offset"] || ([cmd[@"offset"] isKindOfClass:NSNumber.class] &&
        [cmd[@"offset"] longLongValue]>=0 && [cmd[@"offset"] longLongValue]<=INT_MAX),"Invalid preference page.");
    NSNumber* offset=cmd[@"offset"]?:@0;
    NSMutableArray* lessons=[NSMutableArray array];
    for(NSDictionary* row in db.rows("SELECT *, (SELECT count(*) FROM revisions WHERE lesson=lessons.id) AS edits "
        "FROM lessons WHERE room=? AND (project='' OR project=?) AND (track='' OR track=?) "
        "ORDER BY conflict DESC,pin DESC,modified DESC,rowid DESC LIMIT 33 OFFSET ?",@[p[@"room"],ns(c.project),ns(c.track),offset])) {
      NSMutableDictionary* item=[row mutableCopy];
      item[@"why"]=sourceLabel(row);
      item[@"scope"]=[row[@"track"] length]?@"track":[row[@"project"] length]?@"project":@"matching";
      [item removeObjectsForKeys:@[@"project",@"room",@"track",@"signature"]];
      [lessons addObject:item];
    }
    bool more=lessons.count>32;
    if(more) [lessons removeLastObject];
    NSMutableDictionary* summary=[db.rows("SELECT worked,rejected,unresolved,updated FROM summaries WHERE project=?",@[ns(c.project)]).firstObject mutableCopy];
    if(summary) {
      // These details are derived from active evidence, never a second copy of
      // the text. Forget removes a detail and its search entry together.
      summary[@"details"]=db.rows("SELECT kind,role,part,topic,amount,direction,active FROM evidence "
        "WHERE project=? AND room=? AND kind IN ('keep','manual','dismiss','reject','propose','remember','correct','confirm') "
        "AND (kind<>'propose' OR active) AND seq<=(SELECT CAST(value AS INTEGER) FROM meta WHERE key='checkpoint') "
        "ORDER BY seq DESC LIMIT 6",@[ns(c.project),p[@"room"]]);
    }
    NSMutableDictionary* info=[p mutableCopy];
    info[@"isolated"]=@([p[@"room"] length]>0);
    [info removeObjectsForKeys:@[@"id",@"lineage",@"room"]];
    return @{@"lessons":lessons,@"settings":info,@"summary":summary?:@{},@"private":@NO,@"more":@(more),
      @"recall":recall(c,@""),@"warning":lastError?:@"",@"genres":genres(),@"parts":parts(),@"roles":roles(),
      @"automatic":@(fs::exists(directory/"Automatic.plist")),
      @"events":db.scalar("SELECT count(*) FROM evidence WHERE room=?",@[p[@"room"]]),
      @"reflections":db.scalar("SELECT CAST(value AS INTEGER) FROM meta WHERE key='reflections'"),
      @"rolled":db.scalar("SELECT coalesce(sum(n),0) FROM totals WHERE project=?",@[ns(c.project)]),
      @"pending":db.scalar("SELECT count(*) FROM evidence WHERE room=? AND seq>(SELECT CAST(value AS INTEGER) FROM meta WHERE key='checkpoint')",@[p[@"room"]])};
  }
  if([op isEqual:@"evidence"]) {
    NSString* filter=queryWords(asText(cmd[@"query"]));
    NSString* sql=@"SELECT kind,role,part,source,genre,voice,topic,direction,amount,active,stamp,status,scope,(project=?) AS here FROM evidence WHERE room=?";
    NSMutableArray* args=[@[ns(c.project),p[@"room"]] mutableCopy];
    if(filter.length) {
      sql=[sql stringByAppendingString:@" AND (eid IN (SELECT item FROM search WHERE kind='edit' AND search MATCH ?) "
        "OR lesson IN (SELECT item FROM search WHERE kind='lesson' AND search MATCH ?))"];
      [args addObject:filter];[args addObject:filter];
    }
    if(asText(cmd[@"lesson"]).length) {sql=[sql stringByAppendingString:@" AND lesson=?"];[args addObject:cmd[@"lesson"]];}
    return @{@"evidence":db.rows([sql stringByAppendingString:@" ORDER BY seq DESC LIMIT 40"].UTF8String,args)};
  }
  require(writing && !c.project.empty() && !c.lineage.empty(),"Open a project to teach Wisdom.");
  NSString* receipt=asText(cmd[@"event"]);
  require(receipt.length<=128,"Invalid feedback identity.");
  Transaction tx(db);
  if(registered(db,receipt)) {tx.commit();return @{@"ok":@YES,@"duplicate":@YES};}
  db.run("INSERT OR IGNORE INTO projects(id,lineage) VALUES(?,?)",@[ns(c.project),ns(c.lineage)]);
  NSDictionary* result=@{@"ok":@YES};
  if([op isEqual:@"settings"]) {
    auto genre=validTag(cmd[@"genre"]?:p[@"genre"],genres());
    auto voice=validTag(cmd[@"voice"]?:p[@"voice"],@[@"instrumental",@"vocal"]);
    NSString* brief=cmd[@"brief"]?(clean(asText(cmd[@"brief"])).length?checkedNote(cmd[@"brief"]):@""):p[@"brief"];
    NSString* room=p[@"room"];
    if([cmd[@"isolated"] isKindOfClass:NSNumber.class]) room=[cmd[@"isolated"] boolValue]?p[@"lineage"]:@"";
    db.run("UPDATE projects SET genre=?,voice=?,room=?,brief=? WHERE id=?",@[genre,voice,room,brief,ns(c.project)]);
    if(![p[@"room"] isEqual:room]) summarize(ns(c.project));
  } else if([op isEqual:@"remember"] || [op isEqual:@"correct"]) {
    result=teach(c,cmd);
  } else {
    auto key=asText(cmd[@"lesson"]);
    auto lesson=db.rows("SELECT * FROM lessons WHERE id=? AND room=? AND (project='' OR project=?) AND (track='' OR track=?)",
      @[key,p[@"room"],ns(c.project),ns(c.track)]).firstObject;
    require(lesson,"This lesson is unavailable here.");
    if([op isEqual:@"confirm"]) {
      require([lesson[@"status"] isEqual:@"tentative"] && [lesson[@"source"] isEqual:@"inferred"],
        "Only tentative lessons need confirmation.");
      auto sig=signature(lesson,lesson[@"body"]);
      require(!db.scalar("SELECT id FROM lessons WHERE signature=? AND id<>?",@[sig,key]),"That preference is already saved.");
      revise(lesson,@"confirm");
      db.run("UPDATE lessons SET signature=?,status='confirmed',source='artist',conflict=0,modified=?,reinforced=? WHERE id=?",
        @[sig,now(),now(),key]);
      db.run("INSERT INTO evidence(eid,project,lineage,room,genre,voice,role,part,track,source,kind,topic,direction,stamp,scope,status,lesson) "
        "VALUES(?,?,?,?,?,?,?,?,?,'artist','confirm',?,?,?,'matching','confirmed',?)",
        @[uid(),ns(c.project),p[@"lineage"],p[@"room"],lesson[@"genre"],lesson[@"voice"],lesson[@"role"],lesson[@"part"],
          lesson[@"track"],lesson[@"topic"],lesson[@"direction"],now(),key]);
      reindex(key);
    } else if([op isEqual:@"pin"]) {
      revise(lesson,@"pin");
      db.run("UPDATE lessons SET pin=1-pin,modified=? WHERE id=?",@[now(),key]);
    } else if([op isEqual:@"forget"]) {
      auto projects=db.rows("SELECT DISTINCT project FROM evidence WHERE lesson=?",@[key]);
      db.run("DELETE FROM search WHERE item=? OR item IN (SELECT eid FROM evidence WHERE lesson=?)",@[key,key]);
      db.run("DELETE FROM evidence WHERE lesson=?",@[key]);
      db.run("DELETE FROM lessons WHERE id=?",@[key]);
      for(NSDictionary* row in projects) summarize(row[@"project"]);
      // Discard obsolete FTS segments too. Only opaque replay receipts survive.
      db.exec("INSERT INTO search(search) VALUES('optimize')");
    } else if([op isEqual:@"revert"]) {
      auto rev=db.rows("SELECT * FROM revisions WHERE lesson=? ORDER BY seq DESC LIMIT 1",@[key]).firstObject;
      require(rev,"No earlier revision is available.");
      auto data=[rev[@"snapshot"] dataUsingEncoding:NSUTF8StringEncoding];
      id previous=[NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
      require([previous isKindOfClass:NSDictionary.class] && [previous[@"id"] isEqual:key] && [previous[@"room"] isEqual:p[@"room"]],
              "This revision is not valid.");
      auto fields=@[@"signature",@"project",@"genre",@"voice",@"role",@"part",@"track",@"body",@"status",@"source",@"topic",
                    @"direction",@"pin",@"support",@"against",@"conflict",@"reinforced"];
      NSMutableArray* values=[NSMutableArray array];
      for(NSString* field in fields) {
        require(previous[field],"Incomplete revision.");
        [values addObject:previous[field]];
      }
      [values addObjectsFromArray:@[now(),key]];
      db.run("UPDATE lessons SET signature=?,project=?,genre=?,voice=?,role=?,part=?,track=?,body=?,status=?,source=?,"
             "topic=?,direction=?,pin=?,support=?,against=?,conflict=?,reinforced=?,modified=? WHERE id=?",values);
      db.run("DELETE FROM revisions WHERE seq=?",@[rev[@"seq"]]);
      reindex(key);
    }
  }
  changed();tx.commit();
  return result;
}
} // namespace tgp::wisdom
