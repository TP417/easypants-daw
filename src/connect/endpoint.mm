#include "connect/endpoint.h"
#include "io/paths.h"
#include <chrono>
#include <filesystem>
#include <thread>
#include <vector>
#include <spawn.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>

namespace fs = std::filesystem;
namespace tgp::connect {
namespace {
bool privateDirectory(const fs::path& path) {
  struct stat st{};
  return (mkdir(path.c_str(),0700)==0 || errno==EEXIST) && !lstat(path.c_str(),&st)
    && S_ISDIR(st.st_mode) && st.st_uid==getuid() && !(st.st_mode&077);
}
int localFile(const char* name,int flags) {
  auto dir=directory();
  if(dir.empty()) return -1;
  int fd=open((fs::path(dir)/name).c_str(),flags|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK,0600);
  struct stat st{};
  if(fd>=0 && (fstat(fd,&st) || !S_ISREG(st.st_mode) || st.st_nlink!=1 ||
                st.st_uid!=getuid() || st.st_mode&077)) {close(fd);return -1;}
  return fd;
}
}
std::string directory() {
  auto root=fs::path(dataDir());
  if(!root.is_absolute()) return {};
  std::error_code ec;
  fs::create_directories(root,ec);
  if(ec || !privateDirectory(root/"agents")) return {};
  return (root/"agents").string();
}
std::string address(pid_t pid) {
  auto dir=directory();
  if(dir.empty() || pid<=0) return {};
  auto name=std::to_string(pid)+".sock";
  auto path=(fs::path(dir)/name).string();
  if(path.size()<sizeof(sockaddr_un::sun_path)) return path;
  // Darwin limits sun_path to 104 bytes. An unusually long home directory
  // must still work, without allowing other local users into the socket.
  auto shortDir="/private/tmp/easypants-"+std::to_string(getuid());
  return privateDirectory(shortDir)?shortDir+"/"+name:"";
}
bool enabled() {
  int fd=localFile("enabled",O_RDONLY);
  if(fd<0) return false;
  close(fd);
  return true;
}
bool scanConsent() {
  int fd=localFile("scan-installed",O_RDONLY);
  if(fd<0) return false;
  close(fd);return true;
}
bool setScanConsent(bool value) {
  if(!value) {
    auto dir=directory();
    return !dir.empty() && (!unlink((fs::path(dir)/"scan-installed").c_str()) || errno==ENOENT);
  }
  int fd=localFile("scan-installed",O_RDONLY|O_CREAT);
  if(fd<0) return false;
  close(fd);return true;
}
bool setEnabled(bool value) {
  if(!value) {
    setScanConsent(false);
    auto dir=directory();
    return !dir.empty() && (!unlink((fs::path(dir)/"enabled").c_str()) || errno==ENOENT);
  }
  int fd=localFile("enabled",O_RDONLY|O_CREAT);
  if(fd<0) return false;
  close(fd);
  return true;
}
Owner::~Owner() {if(file>=0) close(file);}
bool Owner::acquire(std::string& reason) {
  file=localFile("session.lock",O_RDWR|O_CREAT);
  if(file<0) {reason="Cannot access the private application support folder.";return false;}
  if(flock(file,LOCK_EX|LOCK_NB)) {
    reason="An Easypants session is already using this profile.";
    close(file);file=-1;return false;
  }
  auto pid=std::to_string(getpid())+"\n";
  if(ftruncate(file,0) || pwrite(file,pid.data(),pid.size(),0)!=(ssize_t)pid.size()) {
    reason="Could not register the session.";close(file);file=-1;return false;
  }
  return true;
}
pid_t owner() {
  int fd=localFile("session.lock",O_RDONLY);
  if(fd<0) return 0;
  char buffer[32]{};
  pid_t result=0;
  if(flock(fd,LOCK_EX|LOCK_NB) && errno==EWOULDBLOCK && pread(fd,buffer,sizeof(buffer)-1,0)>0)
    result=atoi(buffer);
  close(fd);
  return result>0?result:0;
}
namespace {
pid_t start(bool privateSession) {
  auto exe=fs::path(executablePath()).parent_path()/"Easypants";
  if(exe.parent_path().filename()!="MacOS") return -1;
  char* args[]={const_cast<char*>(exe.c_str()),const_cast<char*>("--headless"),
                privateSession?const_cast<char*>("--private"):nullptr,nullptr};
  posix_spawn_file_actions_t files;
  posix_spawn_file_actions_init(&files);
  for(int i=0;i<3;++i) posix_spawn_file_actions_addopen(&files,i,"/dev/null",i?O_WRONLY:O_RDONLY,0);
  posix_spawnattr_t attr;
  posix_spawnattr_init(&attr);
  posix_spawnattr_setflags(&attr,POSIX_SPAWN_SETSID|POSIX_SPAWN_CLOEXEC_DEFAULT);
  pid_t pid=-1;
  // Do not pass a client's provider keys, tokens or loader overrides to the DAW
  // or to plug-ins it may load. Keep the same profile and local test isolation.
  std::vector<std::string> environment{"PATH=/usr/bin:/bin:/usr/sbin:/sbin"};
  for(const char* name:{"HOME","USER","LOGNAME","LANG","LC_ALL","LC_CTYPE","TMPDIR",
                        "__CF_USER_TEXT_ENCODING","TGP_DATA","TGP_SCREENSHOT","TGP_SCREENSHOT_FRAME","EP_CHECK_SIZE",
                        "TGP_PLUGIN_TEST_ROOT","TGP_PLUGIN_CATALOG_ONLY"}) {
    if(const char* value=std::getenv(name)) environment.emplace_back(std::string(name)+"="+value);
  }
  std::vector<char*> envp;
  for(auto& item:environment) envp.push_back(item.data());
  envp.push_back(nullptr);
  int result=posix_spawn(&pid,exe.c_str(),&files,&attr,args,envp.data());
  posix_spawn_file_actions_destroy(&files);
  posix_spawnattr_destroy(&attr);
  // A long-running stdio client can span several launches. Reap each
  // child, including a second launcher that lost the profile lock.
  if(!result) std::thread([pid] {while(waitpid(pid,nullptr,0)<0 && errno==EINTR) {}}).detach();
  return result?-1:pid;
}
int attach(pid_t pid, int timeout) {
  auto path=address(pid);
  if(path.empty()) return -1;
  sockaddr_un addr{};
  addr.sun_family=AF_UNIX;
  if(strlcpy(addr.sun_path,path.c_str(),sizeof addr.sun_path)>=sizeof addr.sun_path) return -1;
  int fd=socket(AF_UNIX,SOCK_STREAM,0);
  if(fd<0) return -1;
  uid_t user;gid_t group;pid_t peer=0;socklen_t size=sizeof peer;
  int yes=1;timeval t{timeout,0};
  if(setsockopt(fd,SOL_SOCKET,SO_NOSIGPIPE,&yes,sizeof yes) ||
     setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&t,sizeof t) ||
     setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&t,sizeof t) ||
     ::connect(fd,(sockaddr*)&addr,sizeof addr) || getpeereid(fd,&user,&group) || user!=getuid() ||
     getsockopt(fd,SOL_LOCAL,LOCAL_PEERPID,&peer,&size) || peer!=pid) {close(fd);return -1;}
  return fd;
}
}
NSDictionary* exchange(NSDictionary* request,bool launch,int timeout) {
  NSMutableData* data=[[NSJSONSerialization dataWithJSONObject:request options:0 error:nil] mutableCopy];
  if(!data || data.length>=maxRequestBytes) return @{@"error":@"This request is too large."};
  [data appendBytes:"\n" length:1];
  pid_t pid=owner(),child=-1;
  if(!pid && launch) {
    if(!enabled()) return @{@"error":@"Open Easypants and enable local access in Window → Connect Assistants first."};
    child=start([request[@"name"] isEqual:@"easypants_mix"] && [request[@"arguments"][@"privateSession"] boolValue]);
    if(child<0) return @{@"error":@"Could not start Easypants. Check the installation and permissions."};
  } else if(!pid) return @{@"error":@"No active Easypants session."};
  int fd=-1;
  for(int i=0;i<(launch?300:60);++i) {
    if(pid>0 && (fd=attach(pid,timeout))>=0) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    pid=owner();
    if(child>0 && kill(child,0) && errno==ESRCH) {
      child=-1;
      if(!pid) break;
    }
  }
  if(fd<0) return @{@"error":@"Could not attach. Check Window → Connect Assistants in the open app. No second session was created."};
  size_t offset=0;
  while(offset<data.length) {
    auto n=send(fd,(const char*)data.bytes+offset,data.length-offset,0);
    if(n<=0) break;
    offset+=n;
  }
  auto input=[NSMutableData data];
  char block[16384];
  while(offset==data.length && input.length<64*1024*1024) {
    auto n=recv(fd,block,sizeof block,0);
    if(n<=0) break;
    [input appendBytes:block length:n];
  }
  close(fd);
  id response=input.length?[NSJSONSerialization JSONObjectWithData:input options:0 error:nil]:nil;
  if(![response isKindOfClass:NSDictionary.class])
    return @{@"error":@"Connection interrupted. Inspect the active session before trying another edit."};
  return response;
}
} // namespace tgp::connect
