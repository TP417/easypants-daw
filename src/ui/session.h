#pragma once
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>
#include "model/model.h"
#include "wisdom/service.h"

namespace tgp::ui {
struct State;

// Only the app thread owns edits. A preview is a lease on its original parameters.
// Revision is monotonic even on undo. The content token can go back to a clean save.
class Session {
 public:
  struct Value { Param* param; double value; };
  using Values = std::vector<Value>;
  explicit Session(State& s) : s_(s) {}
  void reset();
  void changed();  // older UI edits without a reversible command form a history boundary
  void saved();
  bool begin(const std::string& owner, int track, const Values& fields);
  bool preview(const std::string& owner, int track, const Values& fields);
  bool finish(const std::string& owner, bool commit);
  bool apply(int track, const Values& fields);
  bool adjustPlugin(int track,Device& device,int index,float value);
  void pumpEditors();
  // Apply one reversible mutation with the callback suspended.
  void graphEdit(std::function<void()> exchange);
  std::string snapshot(const std::string& name,bool restore);
  bool undo();
  bool redo();
  bool canRedo() const { return !busy() && !future_.empty(); }
  struct Proposal {
    std::string id;
    int index;
    double level=0, pan=0, oldLevel=0, oldPan=0;
    std::string title, detail;
    std::function<void()> exchange;
    std::string action;
    wisdom::Context context;
    wisdom::Event evidence;
  };
  std::optional<Proposal> proposal;
  void offered(double at=-1);
  bool reviewing() const { return owns("proposal"); }
  bool review(const std::string& id, const std::string& action);
  uint64_t previewEpoch() const { return previewEpoch_; }
  bool busy() const { return !owner_.empty(); }
  bool owns(const std::string& owner) const { return owner_ == owner; }
  bool canUndo() const { return !busy() && !history_.empty(); }
  uint64_t revision() const { return revision_; }
  const std::string& id() const { return id_; }
  void select(int index);
  std::string addTracks(std::vector<TrackPtr> additions);
  std::string removeTrack(int index);
  std::string chain(int index,std::vector<DevicePtr> devices);
  std::string label(int index, const std::string& name, int color);
  std::string tempo(double bpm);
  std::string handle(uint64_t uid);
  struct Regions {
    std::vector<AudioClip> audio;
    std::vector<MidiClip> midi;
    bool empty() const { return audio.empty() && midi.empty(); }
    double first() const;
    double last() const;
  };
  struct Range {
    double from=0, to=0;
    int top=-1,bottom=-1;
    bool valid() const {return top>=0 && bottom>=top && from>=0 && to-from>=1./64;}
    double length() const {return to-from;}
  };
  struct Section {
    std::vector<std::pair<TrackType,Regions>> lanes;
    double length=0;
  };
  enum class Time { Copy, Cut, Erase, Paste, Repeat, Duplicate, Remove, Insert, Breakdown };
  std::string arrange(Time action, Range range, const std::string& proposalId={});
  Range focusRange();
  std::string suggest(const std::string& id,const std::string& action,Range range,int index);
  std::string gain(int index,const std::string& clip,double db);
  std::string curve(int index,const std::string& clip,bool incoming,double amount);
  std::string followTempo(int index,const std::string& clip,bool follow);
  using Selection = std::set<std::string>;
  Regions read(int index, const Selection& selected);
  // Move, paste or remove a selection as one transaction. A paste uses a
  // snapshot, so copy, delete, save and paste still references the source.
  std::string place(int source, const Selection& selected, int target, double start,
                    const Regions* paste = nullptr);
  std::string split(int index, const std::string& clip, double beat);
  enum class Fade { Reset, Clear, JoinBefore, JoinAfter };
  std::string fades(int index, const Selection& ids, Fade action, double beats=0);
  std::string resize(int index, const std::string& clip, double start, double end, double fadeIn, double fadeOut);
  std::string createMidi(int index, double start, double end);
  std::string move(int index, const std::string& clip, double start);
  std::string trim(int index, const std::string& clip, double left, double right, double fadeIn, double fadeOut);
  struct NoteEdit {
    int64_t id;
    int key;
    double velocity;
    std::optional<double> time, duration;
  };
  std::string notes(int index, const std::string& clip, const std::vector<NoteEdit>& edits);

  std::string insertNotes(int index, const std::string& clip, std::vector<MidiNote> add);
  std::string eraseNotes(int index, const std::string& clip, const std::set<int64_t>& ids);

 private:
  std::string makeRoom(Regions& lane,const ClipTiming& incoming,TrackType type);
  std::string checkLane(int index, bool desktop = true);
  void commit(std::map<int, Regions> lanes, int target, Selection selection, double at);
  void changeMidi(int index, size_t slot, MidiClip clip, std::set<int64_t> selection);
  void invalidate(ClipTiming& clip);
  std::string replaceTracks(std::vector<TrackPtr> tracks, int selected, double end);
  using CheckedEdit=std::function<std::string()>;
  struct Entry { uint64_t content; CheckedEdit restore; std::string evidence; };
  void observed(int track, wisdom::Event event, double at=-1);
  void record(std::function<void()> restore);
  void recordChecked(CheckedEdit restore);
  bool travel(std::deque<Entry>& from, std::deque<Entry>& to);
  State& s_;
  uint64_t previewEpoch_ = 0, revision_ = 0, content_ = 0, clean_ = 0, offers_=0;
  int target_ = -1;
  std::string id_, owner_;
  Values before_;
  Device* editingPlugin_=nullptr;
  std::map<int,float> originalPluginValues_;
  std::deque<Entry> history_, future_;
  std::map<std::string,uint64_t> snapshots_;
  std::map<uint64_t, std::string> handles_;
};
}  // namespace tgp::ui
