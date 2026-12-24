#pragma once
#include <string>
#import <Foundation/Foundation.h>
@class EPCommands;
namespace tgp::ui {
struct State;
NSDictionary* measureFile(const std::string&,double start,double end,int bins);
NSDictionary* analyze(State&,double start,double end,int index,int other,int bins,const std::string& reference);
NSDictionary* assistantRequest(State&,EPCommands*,NSDictionary*);
}
