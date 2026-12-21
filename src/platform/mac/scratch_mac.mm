#include "io/scratch.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <thread>

#include "io/paths.h"

namespace fs = std::filesystem;

namespace tgp {

namespace {

constexpr const char* kMarker = ".easypants-job";
constexpr const char* kReserved = ".easypants-reserved";   // "reserved <bytes>": what the folder may grow to
constexpr const char* kLock = ".scratch.lock";
constexpr double kLockWait = 30;   // seconds; the lock is normally held for moments

// Registry the signal handler reads: fixed storage, no allocation in the handler.
constexpr int kMaxJobs = 16, kMaxOwned = 16, kPath = 1024;
struct Slot {
  std::atomic<bool> used{false};
  char dir[kPath] = {};
  char owned[kMaxOwned][kPath] = {};
};
Slot slots[kMaxJobs];
std::mutex slotsMutex;
struct sigaction previous[32];
std::atomic<bool> handlersInstalled{false};

void removeTree(const char* dir) {   // async-signal-safe: fork + execve
  if (!dir[0]) return;
  pid_t pid = fork();
  if (pid == 0) {
    const char* argv[] = {"/bin/rm", "-rf", "--", dir, nullptr};
    execve("/bin/rm", const_cast<char* const*>(argv), nullptr);
    _exit(127);
  }
  if (pid > 0) {
    int st;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
  }
}

void onCancel(int sig) {
  for (auto& s : slots) {
    if (!s.used.load()) continue;
    for (auto& f : s.owned) if (f[0]) unlink(f);
    removeTree(s.dir);
    s.used = false;
  }
  struct sigaction& prev = previous[sig];
  if (prev.sa_handler != SIG_DFL && prev.sa_handler != SIG_IGN && prev.sa_handler != nullptr) {
    prev.sa_handler(sig);
    return;
  }
  signal(sig, SIG_DFL);
  raise(sig);
}

void installHandlers() {
  if (handlersInstalled.exchange(true)) return;
  for (int sig : {SIGINT, SIGTERM, SIGHUP}) {
    struct sigaction sa{};
    sa.sa_handler = onCancel;
    sigemptyset(&sa.sa_mask);
    sigaction(sig, &sa, &previous[sig]);
  }
}

// The scratch lock: an flock on <data>/.scratch.lock, shared with tools/scratch.py. It is
// held while folders are made, swept, released and reserved for, so a reservation sees
// every other one. flock locks belong to an open file, so a second open in this process
// would wait on itself: one descriptor per process, re-entrant for nested calls, with
// threads taking turns on the mutex first. A holder that never lets go (a stopped process)
// makes us give up after kLockWait rather than hang.
std::recursive_mutex lockMutex;
int lockFd = -1, lockDepth = 0;

class ScratchLock {
 public:
  ScratchLock() {
    lockMutex.lock();
    if (lockDepth++ > 0) return;
    std::error_code ec;
    fs::create_directories(ScratchJob::root(), ec);
    lockFd = open(ScratchJob::lockPath().c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (lockFd < 0) return;
    auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(kLockWait);
    while (flock(lockFd, LOCK_EX | LOCK_NB) != 0) {
      if ((errno != EWOULDBLOCK && errno != EINTR) || std::chrono::steady_clock::now() > until) {
        close(lockFd);
        lockFd = -1;
        return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }
  ~ScratchLock() {
    if (--lockDepth == 0 && lockFd >= 0) {
      flock(lockFd, LOCK_UN);
      close(lockFd);
      lockFd = -1;
    }
    lockMutex.unlock();
  }
  ScratchLock(const ScratchLock&) = delete;
  ScratchLock& operator=(const ScratchLock&) = delete;
  bool held() const { return lockFd >= 0; }
};

std::string sanitize(const std::string& s) {
  std::string o;
  for (char c : s) o += (std::isalnum((unsigned char)c) || c == '-') ? c : '-';
  return o.empty() ? "job" : o.substr(0, 40);
}

std::string mib(unsigned long long b) {
  char s[32];
  std::snprintf(s, sizeof s, "%.1f MiB", b / 1048576.0);
  return s;
}
std::string gib(unsigned long long b) {
  char s[32];
  std::snprintf(s, sizeof s, "%.1f GiB", b / 1073741824.0);
  return s;
}

unsigned long long treeBytes(const fs::path& p) {
  unsigned long long n = 0;
  std::error_code ec;
  for (auto it = fs::recursive_directory_iterator(p, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
    if (it->is_regular_file(ec)) n += it->file_size(ec);
  return n;
}

// Directory entries without throwing: folders come and go under us while we look.
std::vector<fs::directory_entry> entries(const fs::path& dir) {
  std::vector<fs::directory_entry> out;
  std::error_code ec;
  for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) out.push_back(*it);
  return out;
}

bool gone(const fs::path& p) {
  std::error_code ec;
  return fs::symlink_status(p, ec).type() == fs::file_type::not_found;
}

struct Marker {
  int pid = 0;
  double leaseUntil = 0;   // unix expiry of a lease, or 0
  bool owned() const { return pid != 0 || leaseUntil > 0; }
  bool live(double now) const { return leaseUntil > 0 ? leaseUntil >= now : pid > 0 && (kill(pid, 0) == 0 || errno != ESRCH); }
};

Marker readMarker(const fs::path& dir) {
  Marker m;
  std::ifstream f(dir / kMarker);
  std::string key;
  double v = 0;
  if (f >> key >> v) {
    if (key == "pid") m.pid = int(v);
    else if (key == "lease") m.leaseUntil = v;
  }
  return m;
}

unsigned long long readReserved(const fs::path& dir) {
  std::ifstream f(dir / kReserved);
  std::string key;
  unsigned long long n = 0;
  if (f >> key >> n && key == "reserved") return n;
  return 0;
}

// Written beside, then renamed into place: a reader never sees half a marker (half of
// "pid 41234" is a different, possibly dead, process).
bool writeAtomically(const fs::path& p, const std::string& text) {
  fs::path tmp = p;
  tmp += ".tmp";
  {
    std::ofstream f(tmp, std::ios::trunc);
    f << text;
    f.close();
    if (!f) return false;
  }
  std::error_code ec;
  fs::rename(tmp, p, ec);
  if (ec) fs::remove(tmp, ec);
  return !gone(p) && !fs::exists(tmp, ec);
}

// Removes a job or lease folder: everything in it first, then its marker, then the folder,
// so a removal that fails part-way still carries the marker and is tried again by the next
// sweep. True when nothing is left; otherwise `err` says what is left and why, so nobody
// reports a deletion that did not happen.
bool removeOwnedFolder(const fs::path& dir, std::string& err, unsigned long long* freed = nullptr) {
  if (gone(dir)) return true;
  unsigned long long before = treeBytes(dir);
  std::error_code first;
  for (auto& e : entries(dir)) {
    if (e.path().filename() == kMarker) continue;
    std::error_code ec;
    fs::remove_all(e.path(), ec);
    if (ec && !first) first = ec;
  }
  bool onlyMarker = true;
  for (auto& e : entries(dir)) onlyMarker &= e.path().filename() == kMarker;
  if (onlyMarker) {
    std::error_code ec;
    fs::remove(dir / kMarker, ec);
    if (!ec) fs::remove(dir, ec);
    if (ec && !first) first = ec;
  }
  if (gone(dir)) {
    if (freed) *freed += before;
    return true;
  }
  unsigned long long left = treeBytes(dir);
  if (freed && before > left) *freed += before - left;
  char held[32];
  if (left < 100000) std::snprintf(held, sizeof held, "%llu byte%s", left, left == 1 ? "" : "s");
  else std::snprintf(held, sizeof held, "%.1f MB", left / 1e6);
  err = "could not remove " + dir.string() + ": " + (first ? first.message() : std::string("files appeared while it was being removed")) +
        "; " + held + " left";
  return false;
}

// Under the lock. Removes folders of jobs whose process has gone and, with `leases`, leases
// that have expired. Returns how many went completely.
int sweepLocked(bool leases, unsigned long long* freed, std::vector<std::string>* failures) {
  double now = double(std::time(nullptr));
  int n = 0;
  for (auto& e : entries(ScratchJob::root())) {
    std::error_code ec;
    if (!e.is_directory(ec)) continue;
    Marker m = readMarker(e.path());
    if (!m.owned() || m.live(now)) continue;          // not ours, still running, or a live lease
    if (m.leaseUntil > 0 && !leases) continue;
    std::string err;
    if (removeOwnedFolder(e.path(), err, freed)) ++n;
    else if (failures) failures->push_back(err);
  }
  return n;
}

// What scratch holds as the bounds see it. A live job or lease counts as the larger of what
// it reserved and what it holds; anything else (an unowned file, a folder whose owner has
// gone but which could not be removed) counts as what it holds.
struct Usage {
  unsigned long long counted = 0, outstanding = 0;   // outstanding: reserved, not yet written
  unsigned long long mineHeld = 0, mineReserved = 0;
};

Usage usage(const std::string& mine) {
  Usage u;
  double now = double(std::time(nullptr));
  for (auto& e : entries(ScratchJob::root())) {
    std::error_code ec;
    bool dir = e.is_directory(ec);
    unsigned long long held = dir ? treeBytes(e.path()) : e.file_size(ec), reserved = 0;
    if (ec) held = 0;
    if (dir) {
      Marker m = readMarker(e.path());
      if (m.owned() && m.live(now)) reserved = readReserved(e.path());
    }
    u.counted += std::max(held, reserved);
    if (reserved > held) u.outstanding += reserved - held;
    if (!mine.empty() && e.path().filename() == mine) {
      u.mineHeld = held;
      u.mineReserved = reserved;
    }
  }
  return u;
}

// The folder directly in scratch that holds `path` (the path itself or anything inside it),
// by name, or "" when `path` is not inside scratch.
std::string topName(const std::string& path) {
  std::error_code ec;
  fs::path r = fs::weakly_canonical(fs::absolute(ScratchJob::root(), ec), ec);
  fs::path p = fs::weakly_canonical(fs::absolute(path, ec), ec);
  fs::path rel = p.lexically_relative(r);
  if (rel.empty() || rel.begin() == rel.end()) return "";
  std::string first = rel.begin()->string();
  return first == ".." || first == "." || first.empty() ? "" : first;
}

bool withinBounds(unsigned long long counted, unsigned long long outstanding, unsigned long long bytes, unsigned long long others,
                  std::string& why) {
  if (counted > ScratchJob::capBytes()) {
    why = "scratch would hold " + mib(counted) + " (" + mib(others) + " of it held or reserved by other jobs), over its " +
          mib(ScratchJob::capBytes()) + " cap (TGP_SCRATCH_CAP_GB or TGP_SCRATCH_CAP_MB): finish or release open comparisons first";
    return false;
  }
  std::error_code ec;
  fs::space_info sp = fs::space(ScratchJob::root(), ec);
  if (!ec && sp.available < outstanding + ScratchJob::floorBytes()) {
    why = "writing " + mib(bytes) + (outstanding > bytes ? " (with " + mib(outstanding - bytes) + " reserved but not yet written)" : "") +
          " would leave less than " + gib(ScratchJob::floorBytes()) + " free on the volume (TGP_FREE_FLOOR_GB); " + gib(sp.available) +
          " free now";
    return false;
  }
  return true;
}

std::string lockRefusal() {
  return "cannot take the scratch lock " + ScratchJob::lockPath() + " (held by another process for " + std::to_string(int(kLockWait)) +
         " s, or not writable): nothing reserved";
}

void stampNow(char (&stamp)[32]) {
  std::time_t now = std::time(nullptr);
  std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", std::localtime(&now));
}

}  // namespace

std::string ScratchJob::root() { return (fs::path(dataDir()) / "scratch").string(); }
std::string ScratchJob::lockPath() { return (fs::path(dataDir()) / kLock).string(); }

ScratchJob::ScratchJob(const std::string& purpose) {
  // Made under the lock: a sweep elsewhere never meets this folder before its marker. Without
  // the lock (it could not be had) the folder is still made; only the bounds need it.
  ScratchLock lock;
  sweepLocked(true, nullptr, nullptr);
  std::error_code ec;
  fs::create_directories(root(), ec);
  char stamp[32];
  stampNow(stamp);
  std::mt19937 rng(std::random_device{}());
  char tail[16];
  std::snprintf(tail, sizeof tail, "%04x", unsigned(rng() & 0xffff));
  fs::path d = fs::path(root()) / (sanitize(purpose) + "-" + stamp + "-" + std::to_string(getpid()) + "-" + tail);
  if (!fs::create_directory(d, ec)) return;
  if (!writeAtomically(d / kMarker, "pid " + std::to_string(getpid()) + "\npurpose " + purpose + "\nstarted " + stamp + "\n")) {
    fs::remove_all(d, ec);
    return;
  }
  dir_ = d.string();
  std::lock_guard<std::mutex> lk(slotsMutex);
  for (int i = 0; i < kMaxJobs; ++i)
    if (!slots[i].used.load()) {
      std::memset(slots[i].owned, 0, sizeof slots[i].owned);
      std::snprintf(slots[i].dir, kPath, "%s", dir_.c_str());
      slots[i].used = true;
      slot_ = i;
      break;
    }
  installHandlers();
}

ScratchJob::~ScratchJob() {
  std::string err;
  if (!cleanup(err)) std::fprintf(stderr, "scratch: %s\n", err.c_str());
}

bool ScratchJob::cleanup(std::string& err) {
  err.clear();
  if (dir_.empty() || cleaned_) return true;
  if (slot_ >= 0) {
    std::lock_guard<std::mutex> lk(slotsMutex);
    slots[slot_].used = false;
    slot_ = -1;
  }
  if (keep_) {
    std::fprintf(stderr, "scratch kept for diagnosis: %s\n", dir_.c_str());
    cleaned_ = true;
    return true;
  }
  std::vector<std::string> left;
  for (auto& f : owned_) {
    std::error_code ec;
    fs::remove(f, ec);
    if (!gone(f)) left.push_back("could not remove " + f + ": " + (ec ? ec.message() : std::string("still there")));
  }
  {
    ScratchLock lock;   // so a reservation never lands in a folder half removed
    std::string e;
    if (!removeOwnedFolder(dir_, e)) left.push_back(e);
  }
  for (auto& l : left) err += (err.empty() ? "" : "; ") + l;
  cleaned_ = left.empty();
  return cleaned_;
}

std::string ScratchJob::path(const std::string& name) const { return (fs::path(dir_) / name).string(); }

void ScratchJob::own(const std::string& path) {
  owned_.push_back(path);
  if (slot_ < 0) return;
  std::lock_guard<std::mutex> lk(slotsMutex);
  for (auto& f : slots[slot_].owned)
    if (!f[0]) { std::snprintf(f, kPath, "%s", path.c_str()); break; }
}

void ScratchJob::release(const std::string& path) {
  owned_.erase(std::remove(owned_.begin(), owned_.end(), path), owned_.end());
  if (slot_ < 0) return;
  std::lock_guard<std::mutex> lk(slotsMutex);
  for (auto& f : slots[slot_].owned)
    if (path == f) f[0] = 0;
}

unsigned long long ScratchJob::bytes() const { return dir_.empty() ? 0 : treeBytes(dir_); }

int ScratchJob::sweepAbandoned(unsigned long long* freed, std::vector<std::string>* failures) {
  ScratchLock lock;   // removing dead jobs' folders is safe even if the lock cannot be had
  return sweepLocked(true, freed, failures);
}

std::vector<ScratchJob::Entry> ScratchJob::list() {
  std::vector<Entry> out;
  double now = double(std::time(nullptr));
  for (auto& e : entries(root())) {
    std::error_code ec;
    bool dir = e.is_directory(ec);
    Entry x;
    x.name = e.path().filename().string();
    x.bytes = dir ? treeBytes(e.path()) : e.file_size(ec);
    Marker m = dir ? readMarker(e.path()) : Marker{};
    x.pid = m.pid;
    x.leaseUntil = m.leaseUntil;
    x.owned = m.owned();
    x.alive = x.owned && m.live(now);
    x.reserved = x.alive ? readReserved(e.path()) : 0;
    out.push_back(x);
  }
  return out;
}

std::string ScratchJob::createLease(const std::string& purpose, double seconds, std::string& err) {
  ScratchLock lock;
  sweepLocked(true, nullptr, nullptr);
  std::error_code ec;
  fs::create_directories(root(), ec);
  char stamp[32];
  stampNow(stamp);
  std::time_t now = std::time(nullptr);
  std::mt19937 rng(std::random_device{}());
  char tail[16];
  std::snprintf(tail, sizeof tail, "%06x", unsigned(rng() & 0xffffff));
  fs::path d = fs::path(root()) / (sanitize(purpose) + "-" + stamp + "-" + tail);
  if (!fs::create_directory(d, ec)) { err = "cannot create " + d.string(); return ""; }
  if (!writeAtomically(d / kMarker, "lease " + std::to_string((long long)(now + (long long)seconds)) + "\npurpose " + purpose +
                                        "\nstarted " + stamp + "\n")) {
    fs::remove_all(d, ec);
    err = "cannot write the lease marker in " + d.string();
    return "";
  }
  return d.string();
}

bool ScratchJob::releaseLease(const std::string& dir, std::string& err) {
  err.clear();
  if (dir.empty()) { err = "no lease folder given"; return false; }
  if (gone(dir)) return true;   // already gone (swept once it expired): nothing is left
  if (readMarker(dir).leaseUntil <= 0) { err = dir + " is not a lease folder: left alone"; return false; }
  ScratchLock lock;
  return removeOwnedFolder(dir, err);
}

bool ScratchJob::releaseLease(const std::string& dir) {
  std::string err;
  return releaseLease(dir, err);
}

static unsigned long long envBytes(const char* name, double unit, double def) {
  const char* v = getenv(name);
  double x = v && *v ? std::atof(v) : def;
  return (unsigned long long)(std::max(0.0, x) * unit);
}
unsigned long long ScratchJob::capBytes() {
  if (const char* mb = getenv("TGP_SCRATCH_CAP_MB"); mb && *mb) return envBytes("TGP_SCRATCH_CAP_MB", 1048576.0, 0);
  return envBytes("TGP_SCRATCH_CAP_GB", 1073741824.0, 2);
}
unsigned long long ScratchJob::floorBytes() { return envBytes("TGP_FREE_FLOOR_GB", 1073741824.0, 20); }
unsigned long long ScratchJob::totalBytes() { return treeBytes(root()); }
unsigned long long ScratchJob::countedBytes() { return usage("").counted; }

bool ScratchJob::reserve(const std::string& folder, unsigned long long bytes, std::string& why) {
  why.clear();
  ScratchLock lock;
  if (!lock.held()) { why = lockRefusal(); return false; }
  std::string name = topName(folder);
  if (name.empty()) {
    why = folder + " is not inside job scratch (" + root() + "): a reservation belongs to a job or lease folder there";
    return false;
  }
  fs::path top = fs::path(root()) / name;
  double now = double(std::time(nullptr));
  Marker m = readMarker(top);
  // Expiry is enforced here, at the point of use: an expired lease is swept with the rest
  // and refused, never refilled; other jobs' dead folders and expired leases neither count
  // nor linger.
  bool expired = m.leaseUntil > 0 && !m.live(now);
  sweepLocked(true, nullptr, nullptr);
  if (expired) {
    why = "the lease " + name + " expired before this was written" + (gone(top) ? " (removed)" : "") + ": nothing reserved";
    return false;
  }
  if (gone(top)) { why = top.string() + " no longer exists: nothing reserved"; return false; }
  if (!m.owned()) { why = top.string() + " carries no job marker: a reservation belongs to a job or lease folder"; return false; }
  if (!m.live(now)) { why = "the job that owned " + name + " has gone: nothing reserved"; return false; }
  if (bytes > capBytes()) {
    why = "writing " + mib(bytes) + " is more than scratch's whole " + mib(capBytes()) + " cap (TGP_SCRATCH_CAP_GB or TGP_SCRATCH_CAP_MB)";
    return false;
  }
  Usage u = usage(name);
  // The folder grows by `bytes` from the larger of what it reserved and what it holds, so a
  // job that wrote first and reserves later is still counted for both.
  unsigned long long before = std::max(u.mineHeld, u.mineReserved), record = before + bytes;
  unsigned long long counted = u.counted - before + record;
  unsigned long long outstanding = u.outstanding - (u.mineReserved > u.mineHeld ? u.mineReserved - u.mineHeld : 0) + (record - u.mineHeld);
  if (!withinBounds(counted, outstanding, bytes, u.counted - before, why)) return false;
  if (!writeAtomically(top / kReserved, "reserved " + std::to_string(record) + "\n")) {
    why = "cannot record the reservation in " + top.string() + ": nothing reserved";
    return false;
  }
  return true;
}

bool ScratchJob::reserve(unsigned long long bytes, std::string& why) {
  why.clear();
  ScratchLock lock;
  if (!lock.held()) { why = lockRefusal(); return false; }
  sweepLocked(false, nullptr, nullptr);
  Usage u = usage("");
  return withinBounds(u.counted + bytes, u.outstanding + bytes, bytes, u.counted, why);
}

bool isTemporaryPath(const std::string& path) {
  if (path.empty()) return false;
  std::error_code ec;
  std::string p = fs::weakly_canonical(fs::absolute(path, ec), ec).string();
  auto under = [&](std::string base) {
    if (base.empty()) return false;
    std::error_code e2;
    std::string b = fs::weakly_canonical(fs::absolute(base, e2), e2).string();
    if (!b.empty() && b.back() != '/') b += '/';
    return p.rfind(b, 0) == 0;
  };
  if (under(ScratchJob::root())) return true;
  for (const char* t : {"/tmp", "/private/tmp", "/var/folders", "/private/var/folders"})
    if (under(t)) return true;
  if (const char* t = getenv("TMPDIR"); t && *t) return under(t);
  return false;
}

}  // namespace tgp
