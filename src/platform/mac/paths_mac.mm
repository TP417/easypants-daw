#import <Foundation/Foundation.h>

#include <mach-o/dyld.h>
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

#include "io/paths.h"

extern char** environ;
namespace fs = std::filesystem;

namespace tgp {

std::string executablePath() {
  char buf[4096];
  uint32_t sz = sizeof buf;
  if (_NSGetExecutablePath(buf, &sz) != 0) return {};
  std::error_code ec;
  return fs::weakly_canonical(buf, ec).string();
}

static fs::path repoRoot() {
#ifndef EP_PUBLIC
  // <repo>/build/tgp-cli or <repo>/build/Easypants.app/Contents/MacOS/Easypants
  fs::path p = fs::path(executablePath()).parent_path();
  for (int i = 0; i < 6 && !p.empty(); ++i, p = p.parent_path())
    if (fs::exists(p / "docs" / "re") && fs::exists(p / "CMakeLists.txt")) return p;
#endif
  return {};
}

std::string applicationDataDir(const std::string& support, std::string& warning) {
  fs::path previous = fs::path(support) / "Easy Pants", current = fs::path(support) / "Easypants";
  std::error_code ec;
  warning.clear();
  if (fs::is_directory(fs::symlink_status(previous, ec))) {
    if (fs::exists(fs::symlink_status(current, ec))) {
      warning = "Both data folders exist. Using Easypants and leaving the older Easy Pants folder untouched.";
    } else if (renamex_np(previous.c_str(), current.c_str(), RENAME_EXCL) != 0 &&
               fs::is_directory(fs::symlink_status(previous, ec))) {
      warning = "Could not move the data folder. Continuing with the older Easy Pants folder.";
      return previous.string();
    }
  }
  fs::create_directories(current, ec);
  if (ec) warning = "Application Support is unavailable. Check access before relying on recovery or Wisdom.";
  return current.string();
}

struct DataLocation { std::string path, warning; };
static const DataLocation& location() {
  static const DataLocation instance = [] {
    DataLocation value;
    fs::path root = repoRoot();
    if (!root.empty()) value.path = (root / "work").string();
    else value.path = applicationDataDir((fs::path(getenv("HOME") ? getenv("HOME") : "/tmp") /
      "Library/Application Support").string(), value.warning);
    if (!value.warning.empty()) fprintf(stderr, "%s\n", value.warning.c_str());
    return value;
  }();
  return instance;
}
std::string dataDir() {
  if (const char* e = getenv("TGP_DATA")) return e;
  return location().path;
}
std::string dataDirWarning() { return getenv("TGP_DATA") ? "" : location().warning; }

std::string helperPath() {
  fs::path exe = executablePath();
  auto bundled = exe.parent_path() / "EasyPantsScan";
  if (fs::is_regular_file(bundled)) return bundled.string();
  auto local = exe.parent_path() / "tgp-cli";
  if (fs::is_regular_file(local)) return local.string();
  auto root = repoRoot();
  if (!root.empty() && fs::is_regular_file(root / "build" / "tgp-cli")) return (root / "build" / "tgp-cli").string();
  return {};
}

std::string bundleExecutable(const std::string& bundlePath) {
  fs::path macos = fs::path(bundlePath) / "Contents" / "MacOS";
  std::error_code ec;
  std::string stem = fs::path(bundlePath).stem().string();
  if (fs::exists(macos / stem, ec)) return (macos / stem).string();
  for (auto& e : fs::directory_iterator(macos, ec)) if (e.is_regular_file()) return e.path().string();
  return {};
}

static uint32_t sw(uint32_t v) { return __builtin_bswap32(v); }

std::vector<std::string> binaryArchs(const std::string& path) {
  std::vector<std::string> out;
  std::ifstream f(path, std::ios::binary);
  uint32_t magic = 0;
  if (!f.read((char*)&magic, 4)) return out;
  auto name = [](cpu_type_t t) {
    return t == CPU_TYPE_ARM64 ? "arm64" : t == CPU_TYPE_X86_64 ? "x86_64" : t == CPU_TYPE_I386 ? "i386" : "other";
  };
  if (magic == FAT_CIGAM || magic == FAT_MAGIC) {
    uint32_t n = 0;
    f.read((char*)&n, 4);
    if (magic == FAT_CIGAM) n = sw(n);
    for (uint32_t i = 0; i < n && i < 16; ++i) {
      fat_arch a{};
      f.read((char*)&a, sizeof a);
      out.push_back(name(cpu_type_t(magic == FAT_CIGAM ? sw(uint32_t(a.cputype)) : uint32_t(a.cputype))));
    }
  } else if (magic == MH_MAGIC_64 || magic == MH_MAGIC) {
    cpu_type_t t = 0;
    f.read((char*)&t, 4);
    out.push_back(name(t));
  }
  return out;
}

int runProcess(const std::vector<std::string>& argv, std::string& output, double timeoutSec, bool mergeStderr) {
  int pipefd[2];
  if (pipe(pipefd) != 0) return -1;
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_adddup2(&fa, pipefd[1], 1);
  if (mergeStderr) posix_spawn_file_actions_adddup2(&fa, pipefd[1], 2);
  else posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addclose(&fa, pipefd[0]);
  std::vector<char*> args;
  for (auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
  args.push_back(nullptr);
  pid_t pid;
  int rc = posix_spawn(&pid, argv[0].c_str(), &fa, nullptr, args.data(), environ);
  posix_spawn_file_actions_destroy(&fa);
  close(pipefd[1]);
  if (rc != 0) { close(pipefd[0]); return -1; }
  output.clear();
  auto t0 = std::chrono::steady_clock::now();
  fcntl(pipefd[0], F_SETFL, O_NONBLOCK);
  int status = 0;
  for (;;) {
    char buf[4096];
    ssize_t k = read(pipefd[0], buf, sizeof buf);
    if (k > 0) { output.append(buf, size_t(k)); continue; }
    pid_t w = waitpid(pid, &status, WNOHANG);
    if (w == pid) {
      while ((k = read(pipefd[0], buf, sizeof buf)) > 0) output.append(buf, size_t(k));
      break;
    }
    if (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > timeoutSec) {
      kill(pid, SIGKILL);
      waitpid(pid, &status, 0);
      close(pipefd[0]);
      return -2;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  close(pipefd[0]);
  return WIFEXITED(status) ? WEXITSTATUS(status) : -3;
}

}  // namespace tgp
