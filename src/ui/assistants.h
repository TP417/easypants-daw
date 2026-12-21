#pragma once
#import <Foundation/Foundation.h>
@class EPCommands;
namespace tgp::ui {
struct State;
NSDictionary* assistantRequest(State&,EPCommands*,NSDictionary*);
}
