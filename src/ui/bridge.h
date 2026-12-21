#pragma once
#import <Foundation/Foundation.h>
#include "ui/ui.h"

namespace tgp::ui {
inline NSString* stringOf(const std::string& s) { return @(s.c_str()) ?: @"?"; }
NSDictionary* visibleRange(State& state, double from, int bins);
}

// One per client. Only call on the application thread, between ImGui frames.
@interface EPCommands : NSObject
- (instancetype)initWithState:(tgp::ui::State*)state;
- (NSDictionary*)send:(NSDictionary*)message;
- (void)disconnect;
@end
