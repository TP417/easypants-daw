#include "io/editable_copy.h"
#include "io/als_reader.h"
#include "pugixml.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <unistd.h>

namespace fs = std::filesystem;
namespace tgp {
namespace {
// History and clipboard can refer to a deleted region, even after Save As.
// Run the existing in-place writer against a private XML tree. Temporarily
// rebind only the writer's pointers, never audio buffers or processor objects.
// The note sourceEvent stays in the immutable input, including on duplicates.
class WriteDocument {
  LiveSet& set;
  std::shared_ptr<void> original;
  std::vector<void*> tracks, devices, clips;
  std::map<void**,void*> bindings;
  std::vector<std::pair<bool*,bool>> flags;
  std::map<Param*,int64_t> automation;
  std::map<void*,void*> mapped;

  void bind(void*& slot) {
    if (bindings.emplace(&slot,slot).second && slot) slot = mapped.at(slot);
  }
  void flag(bool& b) { flags.emplace_back(&b,b); }
  void device(Device& d) {
    bind(d.xml);
    bind(d.cloneOf);
    for (auto& chain : d.chains) for (auto& child : chain->devices) device(*child);
  }
  void lane(Track& t) {
    bind(t.xml);
    bind(t.cloneOf);
    for (auto& d : t.devices) device(*d);
    // cloneOf and sourceEvent refer to immutable input. A copy must not
    // inherit later edits to the original, even in the same save.
    auto timing = [&](ClipTiming& c) { bind(c.xml); };
    for (auto& c : t.audioClips) { timing(c.t); flag(c.edgesChanged); flag(c.fileChanged); }
    for (auto& c : t.midiClips) { timing(c.t); flag(c.notesChanged); }
    for (auto& c : t.frozenClips) timing(c.t);
  }
 public:
  explicit WriteDocument(LiveSet& s) : set(s), original(s.doc), tracks(s.loadedTracks),
      devices(s.loadedDevices), clips(s.loadedClips) {}
  void prepare() {
    auto copy = std::make_shared<pugi::xml_document>();
    auto& input = *static_cast<pugi::xml_document*>(original.get());
    copy->reset(input);
    // Bind by parallel traversal. No reliance on names or on already-unique Live IDs.
    auto walk = [&](auto&& self, pugi::xml_node a, pugi::xml_node b) -> void {
      if (!b) throw std::runtime_error("Incomplete XML copy");
      mapped.emplace(a.internal_object(),b.internal_object());
      auto dest = b.first_child();
      for (auto child : a.children()) {
        self(self,child,dest);
        dest = dest.next_sibling();
      }
    };
    walk(walk,input,*copy);
    set.doc = copy;
    for (auto list : {&set.loadedTracks,&set.loadedDevices,&set.loadedClips})
      for (auto& p : *list) p = mapped.at(p);
    for (auto& t : set.tracks) lane(*t);
    for (auto& t : set.returns) lane(*t);
    lane(*set.master);
    flag(set.locatorsChanged);
    for (auto* p : set.allParams()) if (p) {
      bind(p->xml);
      bind(p->cloneOf);
      flag(p->automationChanged);
      automation[p] = p->automationId;
    }
  }
  ~WriteDocument() {
    for (auto [p,v] : bindings) *p = v;
    for (auto [p,v] : flags) *p = v;
    for (auto [p,v] : automation) p->automationId = v;
    set.doc = original;
    set.loadedTracks.swap(tracks);
    set.loadedDevices.swap(devices);
    set.loadedClips.swap(clips);
  }
};

struct Staging {
  fs::path dir;
  ~Staging() {
    std::error_code ec;
    for (auto file : {"Set.als", "Set.als.saving", "Set.als.origin"}) fs::remove(dir/file,ec);
    fs::remove(dir,ec);
  }
};
}

bool saveEditableCopy(LiveSet& set, const std::string& path, const PluginStateFn& state,
                      SaveReport& report, std::string& error) {
  if (!set.doc) { error = "Save As requires a loaded Live Set"; return false; }
  const auto origin = path+".origin";
  if (access(path.c_str(),F_OK)==0 || access(origin.c_str(),F_OK)==0) { error = "Choose an unused name"; return false; }
  auto pattern = (fs::path(path).parent_path()/".easypants-XXXXXX").string();
  if (!mkdtemp(pattern.data())) { error = "Cannot create staging directory"; return false; }
  Staging stage{pattern};
  auto tmp = (stage.dir/"Set.als").string();
  WriteDocument working(set);
  try {
    working.prepare();
    if (!saveSetAs(set,tmp,state,report,error,path)) return false;
  } catch (const std::exception& e) {
    error = std::string("Cannot stage Set: ")+e.what();
    return false;
  }
  if (!report.notSaved.empty()) { error = "Unsupported edit: " + report.notSaved.front(); return false; }
  if (renamex_np((tmp+".origin").c_str(),origin.c_str(),RENAME_EXCL)) {
    error = "Could not publish media origin"; return false;
  }
  if (renamex_np(tmp.c_str(),path.c_str(),RENAME_EXCL)) {
    unlink(origin.c_str());
    error = "Could not publish new Set"; return false;
  }
  return true;
}
}  // namespace tgp
