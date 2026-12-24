// Local opt-in MCP transport. Single outstanding request per client, framed
// JSON, same UID only. All project operations use the app-thread bridge.
#include "ui/agents.h"
#include "ui/bridge.h"
#include "connect/endpoint.h"
#include "ui/assistants.h"
#include "io/paths.h"
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <fcntl.h>
#include <cmath>
#include <chrono>
#include <filesystem>

namespace tgp::ui {
namespace {
using Clock = std::chrono::steady_clock;
struct Link {
  std::string path;
  int server = -1, client = -1;
  EPCommands* commands = nil;
  NSMutableData* input = nil;
  NSData* response = nil;
  size_t offset = 0;
  Clock::time_point deadline;
  std::string session, captureId, preview;
  uint64_t previewEpoch = 0;
  uint64_t revision = 0, epoch = 0;
  bool listening = false;
  bool developer=false;
  Clock::time_point last=Clock::now();
  void end(State& s) {
    if (client >= 0) close(client);
    client = -1;
    response = input = nil;
    offset = 0;
    if (listening) { s.engine.monitor.discard(); s.captureId.clear(); }
    listening = false;
  }
  void reply(NSDictionary* result) {
    response = [NSJSONSerialization dataWithJSONObject:result options:0 error:nil] ?: [@"{}" dataUsingEncoding:NSUTF8StringEncoding];
  }
  void error(NSString* reason) { reply(@{@"error": reason}); }
  void begin(State& s, NSDictionary* request) {
    if (![request isKindOfClass:NSDictionary.class]) { error(@"Invalid request"); return; }
    NSString* type = request[@"type"];
    if([type isEqual:@"assistant"] || [type isEqual:@"reveal"]) {
      try { reply(assistantRequest(s,commands,request)); }
      catch(const std::exception& e) {error(@(e.what()));}
      catch(...) {error(@"The session could not complete the request.");}
      deadline=Clock::now()+std::chrono::seconds(10);
      return;
    }
    if(!developer) {error(@"Only the published assistant tools are available.");return;}
    if ([type isEqual:@"listen"]) {
      auto& e = s.engine;
      revision = s.session.revision();
      session = s.session.id();
      epoch = e.meterEpoch();
      if (!s.song() || s.song()->clipsReady() < s.song()->clipsTotal() || !s.edits.empty() || !s.pendingOpen.empty()) {
        error(@"Wait for the session to finish loading"); return;
      }
      if (![request[@"id"] isKindOfClass:NSString.class] || ![request[@"id"] length] || [request[@"id"] length]>80 ||
          ![request[@"v"] isEqual:@1] || ![request[@"session"] isEqual:stringOf(session)] ||
          ![request[@"baseRevision"] isEqual:@(revision)] || !e.playing() || !e.io().running() ||
          (s.session.busy() && !s.session.reviewing()) || !e.monitor.arm(int(e.sampleRate()*3))) {
        error(@"Need active, uninterrupted playback at the captured revision"); return;
      }
      listening = true;
      previewEpoch = s.session.previewEpoch();
      preview = s.session.reviewing() ? s.session.proposal->id : "";
      s.captureId = captureId = [request[@"id"] UTF8String];
      s.captureStart = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
      s.message("Agent listening request — capturing 3 seconds of the current master");
      return;
    }
    if (![@[@"subscribe",@"mix",@"undo",@"select",@"range",@"locate",@"play",@"stop",@"loop",@"note",@"move",@"propose",@"trim"] containsObject:type]) {
      error(@"Unsupported agent operation"); return;
    }
    auto result = [commands send:request];
    if (!result[@"error"] && ![type isEqual:@"subscribe"] && ![type isEqual:@"range"]) {
      s.agentEvent = "Agent · " + std::string(type.UTF8String) + " · revision " + std::to_string(s.session.revision());
      s.message(s.agentEvent);
    }
    reply(result);
  }
  void collect(State& s) {
    auto& e = s.engine;
    auto& tap = e.monitor;
    auto phase = tap.status.load();
    if (session != s.session.id() || revision != s.session.revision() ||
        s.session.previewEpoch()!=previewEpoch || s.captureId!=captureId ||
        !e.playing() || e.meterEpoch()!=epoch || phase==MonitorCapture::cancelled) {
      error(@"Passage interrupted. No excerpt delivered.");
    } else if (phase == MonitorCapture::finished) {
      auto pcm = [NSData dataWithBytes:tap.samples.data() length:tap.count*2*sizeof(float)];
      const double sr = e.sampleRate();
      const auto& tm = *s.song()->tempo;
      reply(@{@"session":stringOf(session), @"previewProposal":stringOf(preview), @"id":stringOf(captureId), @"revision":@(revision), @"rate":@(sr), @"channels":@2,
              @"from":@(tm.beat(tap.first/sr)), @"until":@(tm.beat((tap.first+tap.count)/sr)),
              @"stereoFloat32":[pcm base64EncodedStringWithOptions:0]});
    } else return;
    s.captureId.clear();
    tap.discard();
    listening = false;
  }
};
Link link;
}

bool agentsRunning() {return link.server>=0;}
bool agentsIdle(int seconds) {
  return link.client<0 && Clock::now()-link.last>=std::chrono::seconds(seconds);
}
bool startAgents(State& s,bool developer) {
  if(agentsRunning()) return true;
  auto path=connect::address(getpid());
  if(path.empty() || connect::owner()!=getpid()) {s.message("Local access needs a private profile.");return false;}
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  if (strlcpy(addr.sun_path, path.c_str(), sizeof addr.sun_path) >= sizeof addr.sun_path) {
    s.message("Agent endpoint path too long"); return false;
  }
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  struct stat st{};
  if(!lstat(path.c_str(),&st) && S_ISSOCK(st.st_mode) && st.st_uid==getuid()) unlink(path.c_str());
  if (fd < 0 || fcntl(fd,F_SETFL,O_NONBLOCK) || bind(fd,(sockaddr*)&addr,sizeof addr) || listen(fd,8)) {
    if (fd >= 0) close(fd);
    s.message("Could not open local agent endpoint"); return false;
  }
  fcntl(fd,F_SETFD,FD_CLOEXEC);
  link.path = path;
  link.server = fd;
  link.developer=developer;
  link.last=Clock::now();
  link.commands = [[EPCommands alloc] initWithState:&s];
  s.message("Local assistant connection ready");
  return true;
}

void pumpAgents(State& s) {
  auto& l = link;
  if (l.server < 0) return;
  auto now = Clock::now();
  if (l.client < 0) {
    s.engine.monitor.discard();
    int fd = accept(l.server,nullptr,nullptr);
    if (fd < 0) return;
    uid_t uid;
    gid_t gid;
    int enabled = 1;
    if (getpeereid(fd,&uid,&gid) || uid != getuid() || fcntl(fd,F_SETFL,O_NONBLOCK) ||
        setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&enabled,sizeof enabled)) { close(fd); return; }
    fcntl(fd,F_SETFD,FD_CLOEXEC);
    l.client = fd;
    l.last=now;
    l.input = [NSMutableData data];
    l.deadline = now + std::chrono::seconds(10);
  }
  if (now >= l.deadline) { l.end(s); return; }
  if (l.listening) {
    char byte;
    if (recv(l.client,&byte,1,MSG_PEEK) == 0) { l.end(s); return; }
    l.collect(s);
  } else if (!l.response) {
    char data[4096];
    auto n = recv(l.client,data,sizeof data,0);
    if (n < 0 && errno == EAGAIN) return;
    if (n <= 0 || l.input.length+n > connect::maxRequestBytes) { l.end(s); return; }
    [l.input appendBytes:data length:n];
    if (data[n-1]=='\n') l.begin(s,[NSJSONSerialization JSONObjectWithData:l.input options:0 error:nil]);
  }
  if (l.response) {
    auto n = send(l.client, (const char*)l.response.bytes + l.offset, l.response.length-l.offset,0);
    if (n < 0 && errno == EAGAIN) return;
    if (n <= 0 || (l.offset+=n) == l.response.length) l.end(s);
  }
}

void stopAgents() {
  if (link.client >= 0) close(link.client);
  if (link.server >= 0) { close(link.server); unlink(link.path.c_str()); }
  link = {};
}
}
