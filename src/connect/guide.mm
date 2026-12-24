// Finds bundled production advice. Reads only the skill and its guides.
#include "connect/tools.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace tgp::connect {
namespace {
struct Part {
  NSString* guide;
  NSString* heading;
  NSString* text;
  double score;
};
bool has(NSString* text,NSString* find) {
  return [text rangeOfString:find options:NSCaseInsensitiveSearch|NSDiacriticInsensitiveSearch].location!=NSNotFound;
}
int count(NSString* text,NSString* find) {
  int n=0;
  NSRange left=NSMakeRange(0,text.length);
  while(n<4) {
    auto hit=[text rangeOfString:find options:NSCaseInsensitiveSearch range:left];
    if(hit.location==NSNotFound) break;
    ++n;
    left=NSMakeRange(NSMaxRange(hit),text.length-NSMaxRange(hit));
  }
  return n;
}
NSString* title(const Part& p) {
  return p.guide?[NSString stringWithFormat:@"%@ › %@",p.guide,p.heading]:p.heading;
}
}
NSDictionary* guide(NSString* resources,NSString* topic) {
  std::vector<Part> parts;
  auto add=[&](NSString* path,bool skill) {
    NSString* all=[NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:nil];
    if(!all.length) return false;
    NSString* name=nil;
    bool first=true;
    for(NSString* section in [all componentsSeparatedByString:@"\n## "]) {
      NSString* heading=[section componentsSeparatedByString:@"\n"].firstObject;
      if(first) {
        first=false;
        if(skill) continue;
        name=[heading stringByReplacingOccurrencesOfString:@"# " withString:@""];
        heading=@"About this guide";
      }
      parts.push_back({name,heading,section,0});
    }
    return true;
  };
  if(!add([resources stringByAppendingPathComponent:@"SKILL.md"],true))
    return @{@"error":@"Production handbook missing. Check the installation."};
  NSString* folder=[resources stringByAppendingPathComponent:@"Knowledge"];
  auto files=[[NSFileManager.defaultManager contentsOfDirectoryAtPath:folder error:nil] sortedArrayUsingSelector:@selector(compare:)];
  for(NSString* file in files) if([file.pathExtension isEqual:@"md"]) add([folder stringByAppendingPathComponent:file],false);

  auto topics=[NSMutableArray array];
  for(auto& p:parts) [topics addObject:title(p)];
  topic=[topic stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
  if(!topic.length) return @{@"topics":topics};

  static NSSet* const common=[NSSet setWithArray:@[@"of",@"in",@"to",@"my",@"it",@"is",@"we",@"out",@"the",@"and",@"for",@"with",@"too",@"how",@"what",@"why",@"does",@"are",@"not",@"has",@"sounds",@"sound",@"make",@"more",@"very",@"this",@"that",@"from"]];
  auto words=[NSMutableArray array];
  for(NSString* w in [topic.lowercaseString componentsSeparatedByCharactersInSet:NSCharacterSet.alphanumericCharacterSet.invertedSet])
    if(w.length>1 && ![common containsObject:w]) {
      // "warmer" should also find "warm".
      NSString* stem=w;
      for(NSString* end in @[@"ing",@"er",@"ed",@"s"]) if([w hasSuffix:end] && w.length>=end.length+4) {
        stem=[w substringToIndex:w.length-end.length];
        break;
      }
      [words addObject:stem];
    }
  std::vector<double> weight;
  for(NSString* w in words) {
    auto n=std::count_if(parts.begin(),parts.end(),[&](const Part& p){return has(p.text,w);});
    weight.push_back(std::log(1.+double(parts.size())/(1.+double(n))));
  }
  for(auto& p:parts) {
    NSString* full=title(p);
    if([full caseInsensitiveCompare:topic]==NSOrderedSame) p.score+=1000;
    if(has(p.heading,topic)) p.score+=100;
    else if(p.guide && has(p.guide,topic)) p.score+=30;
    if(has(p.text,topic)) p.score+=6;
    int found=0;
    const double length=1+p.text.length/2500.;
    for(NSUInteger k=0;k<words.count;++k) {
      int hits=count(p.text,words[k]);
      found+=hits>0;
      p.score+=weight[k]*(hits?2+hits/length:0)+(has(p.heading,words[k])?12:0)
        +(has(p.text,[@"\n| " stringByAppendingString:words[k]])?8:0); // a table row about it
    }
    if(found && found==int(words.count)) p.score+=10;
    if([p.heading isEqual:@"Guides"] && p.score<100) p.score=0; // an index, not an answer
  }
  std::stable_sort(parts.begin(),parts.end(),[](const Part& a,const Part& b) {return a.score>b.score;});
  if(parts.front().score<=0) return @{@"message":@"Nothing matched. Choose one of these topics.",@"topics":topics};
  auto more=[NSMutableArray array];
  auto also=[NSMutableArray array];
  for(size_t i=1;i<parts.size() && also.count<2 && parts[i].score>0;++i)
    [also addObject:@{@"topic":title(parts[i]),@"section":parts[i].text}];
  for(size_t i=1+also.count;i<parts.size() && more.count<8 && parts[i].score>0;++i) [more addObject:title(parts[i])];
  // The next headings are precise topics for a follow-up call.
  return @{@"topic":title(parts.front()),@"section":parts.front().text,@"also":also,@"more":more};
}
} // namespace tgp::connect
