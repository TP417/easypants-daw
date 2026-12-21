#pragma once
#include <memory>
#include <string>
#ifdef __OBJC__
#import <Foundation/Foundation.h>
#endif

namespace tgp::wisdom {
// Only controlled musical categories and anonymous identities cross this seam.
// The service never receives an audio buffer, a track name or a chat transcript.
struct Context {
  std::string project, lineage, role, section, track;
};
struct Event {
  std::string id, kind, topic, target;
  int direction = 0;
  double amount = 0;
};
class Service {
 public:
  Service();
  ~Service();
  Service(const Service&) = delete;
  Service& operator=(const Service&) = delete;
  void configure(const std::string& directory, const std::string& legacyFile = {});
  bool enabled() const;
  bool isPrivate() const;
  void setPrivate(bool value);
  void observe(Context context, Event event);
  void milestone();
  void copyProjectContext(Context parent,Context copy);
  void close();
#ifdef __OBJC__
  NSDictionary* request(const Context& context, NSDictionary* command);
#endif
 private:
  struct Worker;
  std::shared_ptr<Worker> worker_;
  bool private_=false;
};
} // namespace tgp::wisdom
