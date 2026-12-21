#pragma once
#include "io/als_writer.h"
#include <map>

namespace tgp {
// A Finder package contains an atomically replaced manifest and immutable
// audio files. The ticket belongs to one open document, independent of undo.
struct ProjectFile {
  std::string path, revision;
  // A save revision changes every write. Copies share an evidence lineage.
  std::string projectId, lineage;
  std::map<uint64_t,std::string> media;  // in-memory source identity -> collected file name
};
// A foreign document cannot contain our UUID. Use its file contents so a
// rename or another open doesn't create independent evidence.
std::string externalProjectId(const std::string& path);
std::shared_ptr<LiveSet> openProject(const std::string& path, ProjectFile& file);
bool writeProject(const LiveSet& set, const std::string& path, const PluginStateFn& state,
                  ProjectFile& file, std::string& error);
}
