// Shared UI state and helpers for Easypants's views.
#pragma once
#include <deque>
#include <set>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <vector>

#include "engine/engine.h"
#include "io/project.h"
#include "ui/session.h"
#include "wisdom/service.h"
#include "imgui.h"
#include "model/model.h"
#include "plugins/plugin.h"
#include "plugins/plugin_test.h"

namespace tgp::ui {

struct SetEntry { std::string path, name, folder, creator; int tracks = 0; int plugins = 0; };

enum class Panel { Devices, Mixer, Editor };
struct Editor {
  Session::Selection regions;
  Session::Range range;
  Session::Section copiedTime;
  bool rangeTool=false, audition=true, replaceOverlaps=true;
  Session::Regions clipboard;
  std::set<int64_t> notes;
  std::vector<MidiNote> noteClipboard;
  bool piano = false, snap = true, triplet = false, lockEnvelopes = false;
  int division = 16;  // 0 = adaptive
  double cursor = 0, noteCursor = 0;
  double rollScale = 60, rollStart = 0;
  int topKey = 72;
  std::string framed;
  struct Drag {
    enum Kind { None, Move, Left, Right, In, Out, Box, Velocity, Ramp, CurveIn, CurveOut } kind = None;
    std::string id;
    uint64_t revision = 0;
    ImVec2 origin{};
    double anchor = 0;
    int64_t note = -1;
    bool copy = false;
    int heard = -1;
  } regionDrag, noteDrag;
  void clear() { range={}; regions.clear(); notes.clear(); piano = false; framed.clear(); regionDrag = {}; noteDrag = {}; }
  double grid(double pixels, double bar) const;
  double align(double beat, double pixels, double bar, bool bypass = false) const;
};

// Cache vendor metadata only. Live readings always come from the processor.
struct PluginPanel {
  struct Row { int index;std::string name;PluginInstance::Control control;bool automated; };
  const PluginInstance* instance=nullptr;
  int count=-1;
  uint64_t version=0;
  char query[96]{};
  std::vector<Row> rows;
  std::vector<int> matches;
  void refresh(const Device& device,PluginInstance& plugin);
  void filter();
};

struct State {
  Engine engine;
  std::shared_ptr<LiveSet> set;
  std::string setPath;
  ProjectFile projectFile, recovery;
  // Undo entries and clipboards may predate Save As. Resolve their recordings
  // just before rebuilding the graph, without rewriting historical snapshots.
  std::map<uint64_t,std::string> collected;
  void relink(std::vector<AudioClip>& clips) const {
    if(collected.empty()) return;
    for(auto& c:clips) if(auto it=collected.find(c.sourceId);it!=collected.end()) c.path=it->second;
  }
  bool demo=false, saveAs=false, exportDialog=false, exportLoop=false, recoverDialog=false;
  bool requestBlank=false, requestDemo=false, scanRequested=false;
  double nextRecovery=0;
  uint64_t recoveryRevision=0;
  std::string title() const;
  std::string notification;
  uint64_t noticeId=0;
  void notify(const std::string& m) { notification=m; ++noticeId; message(m); }
  unsigned structure = 0;
  bool dirty = false, revealTrack = false, openConstellation = false;
  bool openClassic = false, openDialog = false, saveDialog = false, openConnections = false, openChat = false;
  bool automaticFades = true;
  wisdom::Service wisdom;
  wisdom::Context context(int track,double at=-1);
  bool openWisdom=false,openAssistants=false;
  unsigned wisdomEpoch=0;
  void connectAI() { openConstellation = openConnections = true; }
  Session session{*this};
  std::set<const Device*> touchedPlugins;
  PluginStateFn runningStates();
  std::map<const Device*,PluginPanel> pluginPanels;
  unsigned panelStructure=0;
  std::function<void()> deferredMove;
  double initialLoop = -1;
  bool checking = false, previewCheck=false, checkDone = false;
  bool headless=false, assistantCall=false, reveal=false, revealClassic=false, closeSession=false;
  std::string assistantSource, productionScope;
  std::string checkNext, agentEvent, captureId;
  double captureStart = 0;

  // selection (indices into engine.song()->tracks: tracks, returns, master)
  int selTrack = -1;
  Editor editor;
  Panel panel = Panel::Devices;
  bool switchPanel = true, revealLane = false;
  void show(Panel value) { panel = value; switchPanel = true; editor.piano = false; }
  const Device* selDevice = nullptr;
  int revealControl=-1;

  // arrangement view
  double pxPerBeat = 24.0;
  double scrollBeat = 0;
  float scrollY = 0;
  bool follow = true, fitSong=false, initialZoom=false;
  float trackHeight = 56;
  float bottomHeight = 300;

  bool showBrowser = true, showPluginManager = false, showLog = false, showAudio = false, showAbout = false;
  bool showDemo = false;
  int initialSelect = -1;
  double silentPlayAt = -1;
  int openEditorsAt = 0;   // developer: play from this beat with the output muted
  double initialScroll = 0;

  // loading
  std::string pendingOpen;
  std::optional<double> importAt;  // captured audible beat for a native file picker
  int loadFrames = 0;
  std::string busy;

  // browser
  std::vector<SetEntry> sets;
  std::future<std::vector<SetEntry>> setsFuture;   // Spotlight search running in the background
  char setFilter[128] = "";
  char pluginFilter[128] = "";
  std::set<std::string> requestedBundles;
  int browserTab = 0;

  // plugin tests (run one per frame, never in parallel: UAD DSP is limited)
  std::deque<PluginInfo> testQueue;
  std::vector<std::pair<PluginInfo, TestResult>> testResults;

  // messages
  std::vector<std::string> log;
  std::string status;
  double statusUntil = 0;

  void message(const std::string& m);
  Song* song() { return engine.song(); }
  Track* track(int i);
  // Structural edits are queued by the views and applied by App while audio is paused,
  // then the graph is rebuilt (plugins and finished clip renders are kept).
  std::vector<std::function<void()>> edits;
  void edit(std::function<void()> f) {
    if(session.busy() || deferredMove) {notify("Finish editing or discard the preview first");return;}
    session.changed(); ++structure; edits.push_back(std::move(f));
  }
};

// ---- look -----------------------------------------------------------------------------
ImU32 liveColor(int index, float alpha = 1.f);   // Live's 70-colour clip/track palette
ImU32 shade(ImU32 c, float k);                   // darker (<1) / lighter (>1)
void applyTheme();
extern ImFont* gFontSmall;
extern ImFont* gFontBold;

// ---- widgets -----------------------------------------------------------------------------
// Live-style volume fader in dB over a linear-amplitude parameter (Live stores gain linearly).
bool faderDb(const char* id, Param& p, ImVec2 size, float minDb = -70.f, float maxDb = 6.f);
bool knob(const char* id, Param& p, float radius, const char* label, bool bipolar);
bool toggle(const char* label, Param* p, ImU32 onColor, ImVec2 size);
void meter(float peakL, float peakR, ImVec2 size);
void setParam(Param& p, double v);   // writes both the live and the saved value
std::string beatsToBBS(double beat, int num, int den);
std::string secondsToClock(double s);

// ImGui widgets write through setParam. Capture the first manual value, then
// keep all frames of a mouse drag together, including a double-click reset.
template<class Widget>
void mixerWidget(State& s, int track, const ParamPtr& p, Widget draw) {
  if (!p) return;
  auto& session = s.session;
  bool locked = !p->automation.empty() || (session.busy() && !session.owns("mixer")) || !s.edits.empty();
  ImGui::BeginDisabled(locked);
  double before = p->value;
  bool changed = draw();
  ImGui::EndDisabled();
  if (locked || !changed) return;
  double after = p->value;
  // The widget already wrote the target. Restore only the manual baseline
  // for begin(), so the device thread never sees a transient reset.
  p->value = before;
  Session::Values fields{{p.get(), after}};
  if (!session.busy()) session.begin("mixer", track, fields);
  if (!session.preview("mixer", track, fields)) setParam(*p, before);
  if (!ImGui::IsMouseDown(0)) session.finish("mixer", true);
}

// ---- views -------------------------------------------------------------------------------
void drawTransport(State& s);
void addTrack(State& s, bool midi);
bool saveCurrent(State& s, bool saveAs=false);
bool saveNative(State& s,const std::string& path,bool recovery=false);
void recoveryTick(State& s,double now);
bool exportCurrent(State& s, const std::string& path, bool loop, bool allowPreview=false,double start=0,double end=0,double gain=1);
std::string openForAssistant(State&,const std::vector<std::string>& sources,bool demo);
std::string saveForAssistant(State&,const std::string& path);
void importSound(State& s, const std::string& path, std::optional<double> newLaneAt = {});
void drawEditor(State& s);
void drawDynamicEQ(State& s,Device& d,PluginInstance& plugin);
bool supportsDynamicEQ(PluginInstance& plugin);
void drawPluginControls(State& s,Device& d,PluginInstance& plugin);
void editLater(State& s, std::function<std::string()> action);
void selectRegion(State& s, int track, const std::string& id, bool extend, bool open);
void drawEditBar(State& s);
void editorKeys(State& s);
void editorMenu(State& s);
void editorGrid(State& s);
void drawArrangement(State& s, ImVec2 pos, ImVec2 size);
void drawMixer(State& s);
void drawDevices(State& s);
void drawOrbit(State& s,Device& d);
void drawBrowser(State& s);
void drawPluginManager(State& s);
void drawLog(State& s);
void drawAudioSettings(State& s);
void runPluginTests(State& s);
void startFindingSets(State& s);

}  // namespace tgp::ui
