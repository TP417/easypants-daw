#pragma once
#include <string>
#include <vector>

namespace tgp {
std::string openFileDialog(const std::string& title, const std::vector<std::string>& exts, const std::string& startDir = {});
std::string saveFileDialog(const std::string& title, const std::string& defaultName, const std::string& startDir = {});
void revealInFinder(const std::string& path);
}  // namespace tgp

namespace tgp {
void alertFailure(const std::string& title,const std::string& problem);
std::string resourceFile(const char* base,const char* extension);
void rememberDocument(const std::string& path);
}
