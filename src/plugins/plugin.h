// Third-party plugin hosting: AU (v2/v3, in or out of process), VST3, CLAP.
// Uses the public interfaces for each format.
#pragma once
#include <array>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <set>
#include <optional>
#include <string>
#include <vector>

#include "engine/processor.h"
#include "model/model.h"

namespace tgp {
inline constexpr const char* dynamicEQKey="VST3:A1E5D0B49C104A488B16C7E23F0A9021";

struct PluginInfo {
  std::string format;          // "AU", "VST3", "CLAP"
  std::string name, vendor, version, category;   // category: effect / instrument / midi
  std::string path;            // bundle (VST3/CLAP) or component URL (AU)
  bool arm64 = true, x86_64 = false;
  bool hasEditor = true;
  uint32_t auType = 0, auSubType = 0, auManufacturer = 0;
  std::array<uint8_t, 16> vst3Uid{};
  std::string clapId;
  std::string key() const;     // same identity scheme as PluginRef::key()
};

class PluginInstance {
 public:
  struct Control {
    std::string unit;
    int steps=0;
    bool readOnly=false,hidden=false;
    double minimum=0,maximum=1;
    bool hasRange=false;
    std::optional<double> current;
  };
  struct Change {int index;float before,after;};
  using Gesture=std::vector<Change>;
  virtual ~PluginInstance() = default;
  virtual const PluginInfo& info() const = 0;
  virtual bool prepare(double sampleRate, int maxBlock, std::string& err) = 0;
  virtual void process(const TransportInfo& ti, float* L, float* R, int n, const MidiEvent* ev, int nev) = 0;
  virtual int latency() const = 0;
  virtual double tailSeconds() const { return 0; }
  // Clears the plugin's audio history (voices, delays, reverb) without touching its state.
  virtual void reset() {}
  virtual std::string recallWarning() const {return {};}
  // state blobs exactly as Live stores them: AU ClassInfo plist / VST3 processor+controller
  virtual bool setState(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, std::string& err) = 0;
  virtual bool getState(std::vector<uint8_t>& a, std::vector<uint8_t>& b) = 0;
  // factory presets the plugin publishes (Audio Units), and loading one by index
  virtual std::vector<std::string> factoryPresets() { return {}; }
  virtual bool loadFactoryPreset(int i) { (void)i; return false; }
  // parameters (normalised 0..1)
  virtual int numParams() const = 0;
  virtual std::string paramName(int i) const = 0;
  virtual Control control(int i) const {return {};}
  virtual uint64_t parameterVersion() const {return 0;}
  virtual std::string paramDisplay(int i) const { (void)i; return {}; }
  // The text the plugin shows for normalised value v (the parameter is left as it was).
  virtual std::string paramDisplayAt(int i, float v) {
    float old = paramValue(i);
    setParamValue(i, v);
    std::string s = paramDisplay(i);
    setParamValue(i, old);
    return s;
  }
  virtual uint32_t paramId(int i) const = 0;
  // False for parameters a plugin says are not part of its saved patch: read-only meters,
  // hidden, bypass and program-change parameters, values omitted from presets.
  virtual bool paramIsPatchData(int i) const { (void)i; return true; }
  virtual float paramValue(int i) const = 0;
  virtual void setParamValue(int i, float v) = 0;                 // UI thread
  virtual void setParamFromAudio(uint32_t id, float v, int offset) = 0;   // audio thread (automation)
  // editor window (main thread)
  virtual bool hasEditor() const = 0;
  virtual void openEditor(const std::string& title) = 0;
  virtual void closeEditor() = 0;
  virtual bool editorOpen() const = 0;
  virtual std::string editorError() const {return {};}
  virtual void idle() {}
  virtual std::vector<Gesture> takeGestures() {return {};}
  // Commit pending UI events while the processor is exclusively owned.
  virtual bool editsPending() const {return false;}
  virtual bool flushEdits() {return true;}
  virtual bool outOfProcess() const { return false; }
  virtual int renderErrors() const { return 0; }
  virtual std::string renderErrorDetail() const { return {}; }   // e.g. the first error code and when
};
using PluginPtr = std::unique_ptr<PluginInstance>;

// The plugin registry: scanning, lookup by a Set's identity, instantiation.
class PluginHost {
 public:
  static PluginHost& get();
  // A regular catalogue refresh reads metadata only. Opening a project must
  // not run unrelated plug-ins or wake licensing software. Only an explicit
  // selection of installed paths can start a VST3/CLAP probe.
  struct Pending {std::string path, format; bool failed;};
  void scan(const std::function<void(const std::string&)>& progress = {},
            const std::set<std::string>& requested = {});
  const std::vector<Pending>& pending() const {return pending_;}
  // Independent of the vendor's installation and of any project. Main thread.
  bool setSkipped(const std::string& name,bool skip);
  std::vector<std::string> skipped() const;
  unsigned generation() const {return generation_;}
  bool findDynamicEQ(PluginInfo& info);
  bool findAddon(const std::string& key,PluginInfo& info);
  bool prepareAddons(const LiveSet& set);
  void scanPending();
  void pollScan(bool allow=true);
  bool scanning() const {return probe_.valid();}
  const std::string& scanError() const {return scanError_;}
  bool scanned() const { return scanned_; }
  std::vector<PluginInfo> list() const;
  // Previews: exact identity, then the same name in another format (loaded with defaults:
  // state is format-specific). `substituted` reports the second case. Delivery and edits
  // that write state use findExact only: a substitute is never acceptable there.
  const PluginInfo* find(const PluginRef& ref, bool* substituted = nullptr) const;
  const PluginInfo* findExact(const PluginRef& ref) const;
  // Installed plugins with this name (any format), e.g. to say what exists instead.
  std::vector<PluginInfo> sameName(const std::string& name) const;
  PluginPtr create(const PluginInfo& info, std::string& err);   // main thread
  std::vector<std::string> scanLog;

 private:
  PluginHost();
  std::set<std::string> skippedNames_;
  std::vector<PluginInfo> scanAU();
  unsigned generation_=0;
  std::vector<Pending> pending_;
  mutable std::mutex m_;
  std::vector<PluginInfo> plugins_;
  bool scanned_ = false;
  std::string scanError_;
  std::vector<Pending> queue_;
  std::future<std::string> probe_;
};

// Makes parameter edits made on the UI side (setParamValue) part of the plugin's saved state.
// VST3: the processor learns of controller edits only in process(). AU: some plugins
// (Arturia) keep their patch in their own state blob and update it only from parameter
// events in the render path, so the edits are also sent there while a few silent blocks
// are processed. `edits` holds (parameter index, normalised value). Call before getState.
bool commitParameterEdits(PluginInstance& p, const std::vector<std::pair<int, float>>& edits, std::string& err);

// UAD-2 plugins ("UAD ..." by Universal Audio, not native UADx) run on an Apollo's DSP.
// Without one connected, create() refuses them and the device is bypassed.
bool isUadDsp(const PluginInfo& info);

PluginPtr createAU(const PluginInfo& info, std::string& err);     // platform/mac
DevicePtr deviceForPlugin(const PluginInfo& info);               // a new document device for a plugin
PluginPtr createVST3(const PluginInfo& info, std::string& err);
PluginPtr createCLAP(const PluginInfo& info, std::string& err);

// A plugin in a device chain: restores the Set's state, follows automation of the
// parameters Live stored as PluginFloatParameter, reports latency for compensation.
class PluginProcessor : public Processor {
 public:
  PluginProcessor(PluginPtr p, Device& d);
  void prepare(double sr, int maxBlock) override;
  void process(const TransportInfo& ti, float* L, float* R, int n, const MidiEvent* ev, int nev) override;
  int latency() const override { return latency_; }
  double tailSeconds() const override;
  void reset() override;
  bool instrument() const override { return instrument_; }
  std::string status() const override;
  bool loaded() const override {return status_.empty();}
  void idle() override;
  PluginInstance& plugin() { return *p_; }

 private:
  PluginPtr p_;
  int latency_ = 0;
  bool instrument_ = false;
  struct Mapped { Param* param; uint32_t id; float last; };
  std::vector<Mapped> automated_;
  std::string status_;
};

}  // namespace tgp
