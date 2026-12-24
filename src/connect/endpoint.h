#pragma once
#include <string>
#include <sys/types.h>
#ifdef __OBJC__
#import <Foundation/Foundation.h>
#endif

namespace tgp::connect {
inline constexpr size_t maxRequestBytes = 4U<<20; // protocol envelope, independent of track count
// One owner for each local profile, whether the window is open or closed.
struct Owner {
  int file = -1;
  ~Owner();
  bool acquire(std::string& reason);
};
std::string directory();
std::string address(pid_t pid);
bool enabled();
bool setEnabled(bool value);
bool scanConsent();
bool setScanConsent(bool value);
pid_t owner();
#ifdef __OBJC__
// Bounded, one-shot request. May wait for a process to start, but does not
// replay a request once bytes have been delivered.
NSDictionary* exchange(NSDictionary* request, bool launch, int timeout=90);
#endif
}
