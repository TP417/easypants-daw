#pragma once
#include <string>
#include <vector>

namespace tgp {

// User data lives in ~/Library/Application Support/Easypants.
std::string dataDir();
std::string applicationDataDir(const std::string& support, std::string& warning);
std::string dataDirWarning();
std::string executablePath();
std::string helperPath();          // EasyPantsScan, used to scan plugins out of process
std::vector<std::string> binaryArchs(const std::string& machoPath);   // "arm64", "x86_64"
std::string bundleExecutable(const std::string& bundlePath);
// stdout into `output` (stderr discarded, or with mergeStderr appended to it as well, for a
// caller that wants a failing child's own last words). Exit status; -1 not started, -2 timed
// out (killed), -3 killed by a signal.
int runProcess(const std::vector<std::string>& argv, std::string& output, double timeoutSec, bool mergeStderr = false);

}  // namespace tgp
