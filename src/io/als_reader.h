#pragma once
#include <string>
#include <vector>

#include "model/model.h"

namespace tgp {

struct LoadOptions {
  // Folder that relative sample paths are resolved against (Live's project folder).
  // Default: found by walking up from the Set to the folder holding "Ableton Project Info",
  // or read from "<set>.origin" (a text file with the original Set path, written when a
  // Set is copied into Easypants's work area so the original is never touched).
  std::string projectDir;
};

// Reads a .als (gzip XML, Live 10.0_377 / 11.0_11202 schemas). Throws std::runtime_error.
std::shared_ptr<LiveSet> loadSet(const std::string& path, const LoadOptions& opt = {});

std::vector<uint8_t> gunzipFile(const std::string& path);
std::vector<uint8_t> hexToBytes(const char* hex);

}  // namespace tgp
