#pragma once
#import <Foundation/Foundation.h>
#include "ui/bridge.h"

// One explicitly enabled conversation per Constellation window and project.
// Only the desktop client reaches this interface (never the agent socket).
@interface EPChat : NSObject
- (void)send:(NSDictionary*)request state:(tgp::ui::State*)state reply:(void (^)(id,NSString*))reply;
- (void)cancel;
- (void)syncWisdom:(unsigned)epoch;
- (void)reset;
@end
