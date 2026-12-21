#pragma once
#import <Foundation/Foundation.h>
#include <filesystem>
namespace tgp::connect {
// Setup runs only from a visible user action. The connector executable
// cannot change client settings, enable itself, or request a provider login.
struct Setup {
  std::filesystem::path home, data, executable, resources;
  NSDictionary* inspect(NSString* client) const;
  NSDictionary* change(NSString* client,bool install) const;
  std::filesystem::path archive() const {return resources/"Easypants-ChatGPT.zip";}
};
}
