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
    auto guard=merge(base,@{@"approved":approved});
    auto required=@[@"session",@"revision"];
    auto permitted=[required arrayByAddingObject:@"approved"];
    return @[
      tool(@"mix",@"Start here for music production, mixing or mastering, including “I want to mix this track” without an app name. Attach to the open Easypants session or start it locally. With an unambiguous track, measure a passage and offer a reversible level suggestion. Never commits the suggestion. Ask about missing source or target. Pass named effects in question. For processing, use the returned Apple effects by default when no other effects are available. Otherwise invite the artist to name a favourite once. Never silently substitute.",
        merge(base,@{@"source":path,@"demo":boolean(@"Open Night Ferry only when requested."),
          @"privateSession":boolean(@"For private work, set true on the first call. Starts without personal memory or refuses to attach to a non-private session."),
          @"stems":@{@"type":@"array",@"minItems":@1,@"maxItems":@64,@"items":path,@"description":@"Aligned audio files supplied by the artist, all starting at beat zero."},
          @"switchProject":boolean(@"Only after confirmation to switch away from a clean project. Supply session and revision."),
          @"trackId":track,@"question":question}),@[]),
      tool(@"session",@"Inspect the current local project, track IDs, loading, missing devices, pending review and undo. No audio or paths.",
        @{},@[],true),
      tool(@"propose",@"Offer an alternative absolute fader level in dB and pan in percent on an identified track. Resolve the previous proposal first.",
        merge(base,@{@"trackId":track,@"level":number(-70,6),@"pan":number(-100,100)}),
        @[@"session",@"revision",@"trackId",@"level",@"pan"]),
      tool(@"render",@"Render a new stereo WAV locally. Supply proposal to audition it without keeping it. Omit for the unchanged original. Use a new destination chosen by the artist.",
        merge(guard,@{@"path":path,@"proposal":proposal,@"loop":boolean(@"Use the current loop only")}),
        [permitted arrayByAddingObject:@"path"]),
      tool(@"review",@"Only after the artist decides, keep or dismiss a named proposal. A kept change can be undone in either window or this connection.",
        merge(guard,@{@"proposal":proposal,@"decision":choice(@[@"keep",@"dismiss"])}),
        @[@"session",@"revision",@"approved",@"proposal",@"decision"]),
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
      tool(@"add_effect",@"Append one approved mixing effect to a native track by exact catalogue name. Use the artist’s preferred effect or suggest a listed stock Apple effect. Ask before inserting. Third-party effects require the visible app.",
        merge(guard,@{@"trackId":track,@"name":string(160,@"Exact effect name"),@"format":choice(@[@"AU",@"VST3",@"CLAP"])}),
        @[@"session",@"revision",@"approved",@"trackId",@"name"]),
      tool(@"device",@"Inspect one track device and its controls by zero-based slot. To adjust one control after explicit approval, pass its index, exact name and normalized value (0 to 1).",
        merge(guard,@{@"trackId":track,@"slot":integer(0,511),@"index":integer(0,100000),@"name":string(160,@"Exact control label"),
          @"value":number(0,1),@"offset":integer(0,100000)}),@[@"session",@"revision",@"trackId",@"slot"]),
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
  if([type isEqual:@"array"]) {
    if(![value isKindOfClass:NSArray.class] || ![value count] || [value count]>[spec[@"maxItems"] unsignedLongValue]) return false;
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
