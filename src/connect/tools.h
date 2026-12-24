#pragma once
#import <Foundation/Foundation.h>
namespace tgp::connect {
NSArray<NSDictionary*>* tools();
NSString* validate(NSString* name,NSDictionary* args);
// Best section for a topic, or all topics. resources holds SKILL.md and Knowledge.
NSDictionary* guide(NSString* resources,NSString* topic);
}
