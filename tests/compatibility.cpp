// Synthetic format and routing tests. No vendor files, audio hardware or plug-in scans.
#include "io/als_reader.h"
#include "io/editable_copy.h"
#include "plugins/plugin.h"
#include <zlib.h>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;
using namespace tgp;

static void require(bool ok, const std::string& message) {
  if (!ok) throw std::runtime_error(message);
}

int main() try {
  auto pattern = (fs::temp_directory_path() / "ep-format-XXXXXX").string();
  require(mkdtemp(pattern.data()) != nullptr, "No scratch folder");
  struct Scratch {
    fs::path folder;
    ~Scratch() { std::error_code ec; fs::remove_all(folder, ec); }
  } scratch{pattern};
  const auto original = (scratch.folder / "Input.als").string();
  const auto output = (scratch.folder / "Edited.als").string();
  const std::string xml = R"(<Ableton><LiveSet><NextPointeeId Value="10"/>
    <Tracks><AudioTrack Id="1"><Name><EffectiveName Value="Before"/><UserName Value="Before"/></Name>
    <ExtraField Value="KeepThis"/></AudioTrack></Tracks><MasterTrack Id="2"/></LiveSet></Ableton>)";
  gzFile file = gzopen(original.c_str(), "wb");
  require(file != nullptr, "Cannot create test file");
  const auto written = gzwrite(file, xml.data(), xml.size());
  require(gzclose(file) == Z_OK && written == int(xml.size()), "Incomplete fixture");
  auto project = loadSet(original);
  require(project->tracks.size() == 1 && project->tracks[0]->name == "Before", "Load failed");
  project->tracks[0]->name = "After";
  SaveReport report;
  std::string error;
  bool saved = saveEditableCopy(*project, output, {}, report, error);
  require(saved && report.notSaved.empty(), "Save failed " + error);
  require(loadSet(output)->tracks.at(0)->name == "After", "Edit missing");
  auto bytes = gunzipFile(output);
  require(std::string(bytes.begin(), bytes.end()).find("KeepThis") != std::string::npos, "Unknown data lost");
  require(!saveEditableCopy(*project, original, {}, report, error), "Original overwritten");
  require(!saveEditableCopy(*project, output, {}, report, error), "Existing copy overwritten");
  auto unchanged = gunzipFile(original);
  require(std::string(unchanged.begin(), unchanged.end()) == xml, "Input changed");

  PluginInfo info{};
  info.vendor = "Universal Audio";
  info.name = "UAD Example";
  require(isUadDsp(info), "Missed DSP name");
  info.name = "UADx Example";
  require(!isUadDsp(info), "Native plug-in classified as hardware-dependent");
  info.name = "UAD Example";
  info.vendor = "Other";
  require(!isUadDsp(info), "Unexpected vendor match");
  return 0;
} catch (const std::exception& error) {
  std::fprintf(stderr, "%s\n", error.what());
  return 1;
}
