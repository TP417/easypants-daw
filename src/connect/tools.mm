#include "connect/tools.h"
#include <cmath>
namespace tgp::connect {
namespace {
NSDictionary* string(NSInteger length,NSString* description) {
  return @{@"type":@"string",@"minLength":@1,@"maxLength":@(length),@"description":description};
}
NSDictionary* choice(NSArray* values) {return @{@"type":@"string",@"enum":values};}
NSDictionary* integer(int low,int high) {return @{@"type":@"integer",@"minimum":@(low),@"maximum":@(high)};}
NSDictionary* number(double low,double high) {return @{@"type":@"number",@"minimum":@(low),@"maximum":@(high)};}
NSDictionary* boolean(NSString* description) {return @{@"type":@"boolean",@"description":description};}
NSDictionary* merge(NSDictionary* base,NSDictionary* extra) {
  NSMutableDictionary* all=[base mutableCopy];
  [all addEntriesFromDictionary:extra];return all;
}
NSDictionary* tool(NSString* name,NSString* text,NSDictionary* properties,NSArray* required,bool read=false) {
  return @{@"name":[@"easypants_" stringByAppendingString:name],@"description":text,
    @"inputSchema":@{@"type":@"object",@"properties":properties,@"required":required,@"additionalProperties":@NO},
    @"annotations":@{@"readOnlyHint":@(read),@"destructiveHint":@NO,@"openWorldHint":@NO}};
}
}
NSArray<NSDictionary*>* tools() {
  static NSArray* result=[] {
    auto track=integer(INT_MIN,INT_MAX);
    auto session=string(40,@"Active session from the last response");
    auto proposal=string(80,@"Exact pending proposal ID");
    auto path=string(1024,@"Absolute local path chosen by the artist");
    auto approved=boolean(@"True only after the artist explicitly requested or accepted this action.");
    auto question=string(240,@"Short current musical instruction. Leave out paths and personal details.");
    auto base=@{@"session":session,@"revision":integer(0,INT_MAX)};
    auto guard=merge(base,@{@"approved":approved,@"token":string(40,@"Project token issued for the current mix or master request")});
    auto sec=number(0,double(INT64_MAX/4)/768000);
    auto range=merge(guard,@{@"startSeconds":sec,@"endSeconds":sec,@"proposal":proposal});
    auto change=@{@"index":integer(0,INT_MAX),@"name":string(512,@"Exact control label"),
        @"value":number(0,1),@"realValue":number(-FLT_MAX,FLT_MAX)};
    auto required=@[@"session",@"revision"];
    auto permitted=required;
    return @[
      tool(@"mix",@"Start here for music production, mixing or mastering, including “I want to mix this track” without an app name. Attach or start headless. For a requested whole-project task use scope mix or master with a source, stems or confirmed session. Carry the token into reversible calls. With an unambiguous track, measure a passage and offer a reversible level suggestion. Never commits the suggestion. Ask about missing source or target. Pass named effects in question. For processing, use the returned Apple effects by default when no other effects are available. Use suitable available plug-ins or invite the artist to name a favourite once. Never silently substitute.",
        merge(base,@{@"source":path,@"scope":choice(@[@"mix",@"master",@"end"]),@"demo":boolean(@"Open Night Ferry only when requested."),
          @"privateSession":boolean(@"For private work, set true on the first call. Starts without personal memory or refuses to attach to a non-private session."),
          @"stems":@{@"type":@"array",@"minItems":@1,@"items":path,@"description":@"Aligned audio files supplied by the artist, all starting at beat zero."},
          @"switchProject":boolean(@"Only after confirmation to switch away from a clean project. Supply session and revision."),
          @"trackId":track,@"question":question}),@[]),
      tool(@"guide",@"Look up mixing, mastering and arrangement knowledge, including lessons from finished tracks. Returns the three best sections and related headings to request next. Works before opening a project. Omit topic to list everything.",
        @{@"topic":string(80,@"A job, symptom or heading, such as boomy bass, limiter distortion, static drop, mastering or fair A/B")},@[],true),
      tool(@"session",@"Inspect the current local project, track IDs, loading, missing devices, pending review and undo. No audio or paths.",
        @{},@[],true),
      tool(@"propose",@"Offer an alternative absolute fader level in dB and pan in percent on an identified track. Resolve the previous proposal first.",
        merge(base,@{@"trackId":track,@"level":number(-70,6),@"pan":number(-100,100)}),
        @[@"session",@"revision",@"trackId",@"level",@"pan"]),
      tool(@"render",@"Render a new stereo WAV locally. Supply proposal to audition it without keeping it. Omit for the unchanged original. New files only. Stereo float32 mixdown includes the current master chain. Whole song includes reported tails. Use tailSeconds to override or gainDb for headroom or matching.",
        merge(range,@{@"path":path,@"tailSeconds":sec,@"gainDb":number(-120,60),@"loop":boolean(@"Use the current loop only")}),
        [permitted arrayByAddingObject:@"path"]),
      tool(@"review",@"Within scope or with approval, keep or dismiss a named proposal. A kept change can be undone in either window or this connection.",
        merge(guard,@{@"proposal":proposal,@"decision":choice(@[@"keep",@"dismiss"])}),
        @[@"session",@"revision",@"proposal",@"decision"]),
      tool(@"history",@"Undo or redo exactly one edit in the same session on request.",
        merge(guard,@{@"action":choice(@[@"undo",@"redo"])}),[permitted arrayByAddingObject:@"action"]),
      tool(@"save_copy",@"Save the active mix to a new .easypants project or a new .als for a Live Set. Collects native media and continues work on the copy. Never replace a file.",
        merge(guard,@{@"path":path}),[permitted arrayByAddingObject:@"path"]),
      tool(@"wisdom",@"Recall up to five relevant musical preferences. For explicit artist feedback use remember or correct with one short musical note, scope and stable event ID. Use settings for genre, voice, project brief or isolation. Never store a transcript. Writes require approval.",
        merge(guard,@{@"action":choice(@[@"recall",@"remember",@"correct",@"settings",@"finish"]),@"trackId":track,
          @"question":question,@"body":string(240,@"One musical preference in the artist’s words"),@"scope":choice(@[@"matching",@"project",@"track",@"all"]),
          @"event":string(96,@"Unique ID for this feedback. Reuse for retries."),@"lesson":string(64,@"ID to correct"),
          @"role":choice(@[@"bass",@"drums",@"kick",@"snare",@"hats",@"percussion",@"vocal",@"guitar",@"keys",@"lead",@"pad",@"strings",@"fx",@"master",@"return",@"other",@"song"]),
          @"part":choice(@[@"intro",@"verse",@"chorus",@"break",@"build",@"drop",@"bridge",@"outro"]),
          @"genre":choice(@[@"house",@"techno",@"pop",@"rock",@"electronic",@"hip-hop",@"ambient",@"acoustic",@"disco",@"soul",@"jazz",@"other"]),
          @"voice":choice(@[@"instrumental",@"vocal"]),@"brief":string(240,@"This project's musical instructions"),
          @"isolated":boolean(@"Keep client work isolated from personal lessons")}),[required arrayByAddingObject:@"action"]),
      tool(@"add_effect",@"Insert a compatible effect by exact catalogue name and format on a track, group, return or master. Requires project token or approval.",
        merge(guard,@{@"trackId":track,@"name":string(160,@"Exact effect name"),@"key":string(1024,@"Catalogue identity"),@"format":choice(@[@"AU",@"VST3",@"CLAP"])}),
        @[@"session",@"revision",@"trackId",@"name"]),
      tool(@"device",@"Inspect controls by slot, search names or page with offset. Edit by exact index and name with normalized value or realValue in the reported range. Supply changes for one undoable batch.",
        merge(merge(guard,change),@{@"trackId":track,@"slot":integer(0,INT_MAX),@"search":string(256,@"Control name"),
          @"changes":@{@"type":@"array",@"items":@{@"type":@"object",@"properties":change,@"required":@[@"index",@"name"],@"additionalProperties":@NO}},
          @"offset":integer(0,INT_MAX)}),@[@"session",@"revision",@"trackId",@"slot"]),
      tool(@"analyze",@"Measure the full master or a section in seconds using the live graph. For masking and kick/bass pass two track IDs. Supply reference for level-matched comparisons or file alone to verify a printed WAV. timelineBins sets compact time slices.",
        merge(range,@{@"file":path,@"trackId":track,@"otherTrackId":track,@"reference":path,@"timelineBins":integer(1,128)}),required,true),
      tool(@"scan",@"Probe one pending installed bundle by name and format. For all untested VST3 and CLAP bundles use all with explicit approval or installer consent. Check progress with effects. Skip preferences and previous failures are respected.",
        merge(guard,@{@"all":boolean(@"Background scan of all untested bundles"),@"name":string(512,@"Exact pending bundle name"),@"format":choice(@[@"VST3",@"CLAP"])}),required),
      tool(@"effects",@"Search the trusted local effects catalogue. Use offset for another page. No bundle paths.",
        merge(guard,@{@"search":string(160,@"Part of name or manufacturer"),@"offset":integer(0,INT_MAX)}),required,true),
      tool(@"transport",@"Control the active engine. Locate and loop positions are in beats. Playback uses the current output device.",
        merge(guard,@{@"action":choice(@[@"play",@"stop",@"locate",@"loop"]),@"beat":sec,@"endBeat":sec,@"on":boolean(@"Loop enabled")}),
        [required arrayByAddingObject:@"action"]),
      tool(@"mixer",@"Apply a reversible fader, pan, mute or solo move within the requested project.",
        merge(guard,@{@"trackId":track,@"level":number(-70,6),@"pan":number(-100,100),@"mute":boolean(@"Mute"),@"solo":boolean(@"Solo")}),
        [required arrayByAddingObject:@"trackId"]),
      tool(@"effect",@"Bypass or enable a device. Removal requires specific approval. Match slot and device label.",
        merge(guard,@{@"trackId":track,@"slot":integer(0,INT_MAX),@"name":string(160,@"Device label"),
          @"action":choice(@[@"enable",@"bypass",@"remove"])}),@[@"session",@"revision",@"trackId",@"slot",@"name",@"action"]),
      tool(@"snapshot",@"Mark or recall a named position in session undo/redo history. New edits replace the redo branch. Use save_copy for permanent alternatives.",
        merge(guard,@{@"action":choice(@[@"mark",@"restore"]),@"name":string(100,@"Session snapshot name")}),@[@"session",@"revision",@"action",@"name"]),
      tool(@"routing",@"Create a named group or return, route trackId to destinationId (group or master), or set a send in dB to a return. Native sidechain ducks trackId from post-fader sourceId, attack and release in ms. Source and target must be separate audio or MIDI tracks. Clear with disconnect.",
        merge(guard,@{@"action":choice(@[@"group",@"return",@"route",@"send",@"sidechain",@"disconnect"]),@"trackId":track,@"destinationId":track,@"sourceId":track,
          @"name":string(128,@"New bus name"),@"level":number(-70,0),@"pre":boolean(@"New return uses pre-fader sends"),
          @"depth":number(0,60),@"threshold":number(-70,0),@"attack":number(.01,1000),@"release":number(1,5000)}),
        [required arrayByAddingObject:@"action"]),
      tool(@"automation",@"Write linear mixer automation as alternating beat and value pairs, ordered by beat. Level or send in dB, pan in percent. Replacing an existing lane requires specific approval.",
        merge(guard,@{@"trackId":track,@"destinationId":track,@"control":choice(@[@"level",@"pan",@"send"]),
          @"points":@{@"type":@"array",@"minItems":@2,@"items":number(-100,double(INT64_MAX/4)/768000)}}),
        @[@"session",@"revision",@"trackId",@"control",@"points"]),
      tool(@"show",@"Bring the same local session onscreen in Studio or Classic, preserving undo and unsaved changes.",
        @{@"window":choice(@[@"studio",@"classic"])},@[]),
      tool(@"close",@"Close a clean, idle headless session only when requested. Never discards unsaved work or closes the visible app.",
        guard,@[@"approved"])
    ];
  }();
  return result;
}
namespace {
bool valid(id value,NSDictionary* spec) {
  NSString* type=spec[@"type"];
  if([type isEqual:@"string"]) {
    if(![value isKindOfClass:NSString.class]) return false;
    if(spec[@"enum"]) return [spec[@"enum"] containsObject:value];
    NSString* s=value;
    return s.length>0 && s.length<=[spec[@"maxLength"] unsignedLongValue] &&
           [s rangeOfCharacterFromSet:NSCharacterSet.controlCharacterSet].location==NSNotFound && s.UTF8String;
  }
  if([type isEqual:@"object"]) {
    if(![value isKindOfClass:NSDictionary.class]) return false;
    for(NSString* key in spec[@"required"]) if(!value[key]) return false;
    for(NSString* key in value) {
      NSDictionary* field=spec[@"properties"][key];
      if(!field || !valid(value[key],field)) return false;
    }
    return true;
  }
  if([type isEqual:@"array"]) {
    if(![value isKindOfClass:NSArray.class] || ![value count]) return false;
    for(id entry in value) if(!valid(entry,spec[@"items"])) return false;
    return true;
  }
  if(![value isKindOfClass:NSNumber.class]) return false;
  bool flag=CFGetTypeID((__bridge CFTypeRef)value)==CFBooleanGetTypeID();
  if([type isEqual:@"boolean"]) return flag;
  double v=[value doubleValue];
  return !flag && std::isfinite(v) && (![type isEqual:@"integer"] || std::trunc(v)==v) &&
         v>=[spec[@"minimum"] doubleValue] && v<=[spec[@"maximum"] doubleValue];
}
}
NSString* validate(NSString* name,NSDictionary* args) {
  if(![name isKindOfClass:NSString.class] || ![args isKindOfClass:NSDictionary.class]) return @"Invalid tool or arguments.";
  for(NSDictionary* entry in tools()) if([entry[@"name"] isEqual:name]) {
    NSDictionary* schema=entry[@"inputSchema"];
    for(NSString* key in schema[@"required"]) if(!args[key]) return [@"Missing argument · " stringByAppendingString:key];
    for(NSString* key in args) {
      NSDictionary* spec=schema[@"properties"][key];
      if(!spec || !valid(args[key],spec)) return [@"Invalid argument · " stringByAppendingString:key];
    }
    if([schema[@"required"] containsObject:@"approved"] && ![args[@"approved"] boolValue]) return @"Ask the artist for approval first.";
    return nil;
  }
  return @"Unknown Easypants tool.";
}
}
