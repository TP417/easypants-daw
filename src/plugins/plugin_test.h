// Plugin self-test: instantiate, optionally restore a Set's state, process 3 s of noise (or
// a chord for instruments), check output, state round trip, optional editor. One plugin at
// a time; the instance is destroyed before returning (UAD DSP is limited).
#pragma once
#include <string>

#include "model/model.h"
#include "plugins/plugin.h"

namespace tgp {

struct TestResult {
  std::string name, format, verdict, detail;
  double instantiateMs = 0, prepareMs = 0, processXRealtime = 0;
  int latency = 0, params = 0;
  double inRms = 0, outRms = 0, diffDb = 0;
  bool stateRestored = false, stateRoundTrip = false, oop = false;
  bool stateCaptured = false;        // getState returned a non-empty state
};

// Recall in a fresh process: a parameter moved off its default, the state saved, then
// loaded by the recall test in a new process and the parameter read back.
struct RecallResult {
  std::string status = "untested";   // "ok", "FAILED", "n/a" (no movable parameter), "untested"
  std::string detail;
};
RecallResult recallCheck(const PluginInfo& info, const std::string& tgpCli, const std::string& scratchDir);
// Which parameters the recall check moves: reported with every result so sweeps run with
// different selections are not compared as if they were the same test.
constexpr const char* kRecallProbe = "v3 (patch-data flags + performance/UI name filter, up to 3 parameters)";

TestResult testPlugin(const PluginInfo& info, const Device* saved, bool openEditor);
// The step testPlugin is in ("instantiate", "process", ...), for crash reports.
extern const char* volatile testStage;
// Keep the plugin instantiated this long after the test (to read its DSP load, say).
extern double testHoldSeconds;
void findPluginStates(const std::vector<DevicePtr>& devs, const PluginInfo& info, std::vector<const Device*>& out);

}  // namespace tgp
