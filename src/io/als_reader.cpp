// .als reader. Element paths follow analysis of Sets and file schemas. See COMPATIBILITY.md.
#include "io/als_reader.h"

#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <stdexcept>

#include "pugixml.hpp"

namespace fs = std::filesystem;
namespace tgp {

std::vector<uint8_t> gunzipFile(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  if (!f) throw std::runtime_error("cannot open " + path);
  std::vector<uint8_t> raw((std::istreambuf_iterator<char>(f)), {});
  if (raw.size() < 2 || raw[0] != 0x1f || raw[1] != 0x8b) return raw;   // stored uncompressed
  z_stream zs{};
  if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) throw std::runtime_error("zlib init");
  std::vector<uint8_t> out(raw.size() * 8);
  zs.next_in = raw.data();
  zs.avail_in = uInt(raw.size());
  int rc;
  do {
    if (zs.total_out >= out.size()) out.resize(out.size() * 2);
    zs.next_out = out.data() + zs.total_out;
    zs.avail_out = uInt(out.size() - zs.total_out);
    rc = inflate(&zs, Z_NO_FLUSH);
    if (rc != Z_OK && rc != Z_STREAM_END) { inflateEnd(&zs); throw std::runtime_error("gzip: corrupt " + path); }
  } while (rc != Z_STREAM_END);
  out.resize(zs.total_out);
  inflateEnd(&zs);
  return out;
}

std::vector<uint8_t> hexToBytes(const char* hex) {
  std::vector<uint8_t> out;
  int hi = -1;
  for (const char* p = hex; *p; ++p) {
    int v;
    char c = *p;
    if (c >= '0' && c <= '9') v = c - '0';
    else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
    else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
    else continue;   // whitespace / line breaks
    if (hi < 0) hi = v;
    else { out.push_back(uint8_t(hi << 4 | v)); hi = -1; }
  }
  return out;
}

namespace {

using pugi::xml_node;

xml_node at(xml_node n, const char* path) { return n ? n.first_element_by_path(path, '/') : xml_node(); }
const char* sval(xml_node n, const char* path, const char* def = "") {
  xml_node e = at(n, path);
  return e ? e.attribute("Value").as_string(def) : def;
}
double dval(xml_node n, const char* path, double def = 0) {
  xml_node e = at(n, path);
  return e ? e.attribute("Value").as_double(def) : def;
}
bool bval(xml_node n, const char* path, bool def = false) {
  xml_node e = at(n, path);
  if (!e) return def;
  std::string v = e.attribute("Value").as_string();
  return v == "true" || v == "1";
}
int64_t ival(xml_node n, const char* path, int64_t def = 0) {
  xml_node e = at(n, path);
  return e ? e.attribute("Value").as_llong(def) : def;
}

struct Reader {
  LiveSet& set;
  std::string projectDir, setDir;
  std::map<std::string, std::string> resolved;   // cache for sample lookups
  // Missing-file search, like Live's: file name -> paths, over the folder that holds the
  // project (two levels up), built once and only when a sample is not where the Set says.
  std::multimap<std::string, std::string> index;
  bool indexed = false;
  void buildIndex() {
    indexed = true;
    if (projectDir.empty()) return;
    fs::path root = fs::path(projectDir).parent_path().parent_path();
    std::error_code ec;
    size_t n = 0;
    for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator() && n < 200000; it.increment(ec), ++n) {
      if (ec) break;
      const auto& name = it->path().filename().string();
      if (it.depth() > 7 || name == "Backup" || name == ".Trash" || (!name.empty() && name[0] == '.')) {
        if (it->is_directory(ec)) it.disable_recursion_pending();
        continue;
      }
      if (it->is_regular_file(ec)) index.emplace(name, it->path().string());
    }
  }

  // A Live automatable value: <X><Manual Value/><MidiControllerRange/><AutomationTarget Id/></X>
  ParamPtr param(xml_node n, const std::string& path, const std::string& name) {
    if (!n) return nullptr;
    auto p = std::make_shared<Param>();
    p->path = path;
    p->name = name;
    p->xml = n.internal_object();
    xml_node man = n.child("Manual");
    std::string v = man.attribute("Value").as_string();
    if (v == "true" || v == "false") {
      p->kind = ParamKind::Bool;
      p->value = v == "true";
      p->min = 0; p->max = 1;
    } else {
      p->value = man.attribute("Value").as_double();
      xml_node r = n.child("MidiControllerRange");
      if (r) { p->min = r.child("Min").attribute("Value").as_double(); p->max = r.child("Max").attribute("Value").as_double(); }
      else { p->kind = ParamKind::Enum; p->min = 0; p->max = std::max(1.0, p->value); }
    }
    xml_node at_ = n.child("AutomationTarget");
    if (at_) {
      p->automationId = at_.attribute("Id").as_llong(-1);
      if (p->automationId >= 0) set.byAutomationId[p->automationId] = p;
    }
    p->loaded = p->value;
    p->reset();
    return p;
  }

  static bool isParamNode(xml_node n) { return n.child("Manual") && n.child("AutomationTarget"); }

  // Every automatable value inside a native device, with a slash-separated path.
  void collectParams(xml_node n, const std::string& prefix, Device& d, int depth = 0) {
    for (xml_node c : n.children()) {
      std::string tag = c.name();
      if (tag == "On" && depth == 0) continue;
      if (tag == "Branches" || tag == "PluginDesc" || tag == "LastPresetRef" || tag == "SourceContext" ||
          tag == "ParameterList" || tag == "AudioEffectBranch") continue;
      std::string path = prefix.empty() ? tag : prefix + "/" + tag;
      if (isParamNode(c)) d.params.push_back(param(c, path, tag));
      else if (depth < 4 && c.first_child()) collectParams(c, path, d, depth + 1);
    }
  }

  DevicePtr device(xml_node n) {
    auto d = std::make_shared<Device>();
    d->className = n.name();
    d->xml = n.internal_object();
    set.loadedDevices.push_back(d->xml);
    std::string cls = d->className;
    d->on = param(n.child("On"), "On", "On");
    d->displayName = sval(n, "UserName");
    if (cls == "AuPluginDevice") {
      d->kind = DeviceKind::AU;
      xml_node info = at(n, "PluginDesc/AuPluginInfo");
      auto& pr = d->plugin;
      pr.format = DeviceKind::AU;
      pr.auType = uint32_t(ival(info, "ComponentType"));
      pr.auSubType = uint32_t(ival(info, "ComponentSubType"));
      pr.auManufacturer = uint32_t(ival(info, "ComponentManufacturer"));
      pr.name = sval(info, "Name");
      pr.vendor = sval(info, "Manufacturer");
      d->state = hexToBytes(at(info, "Preset/AuPreset/Buffer").text().as_string());
      d->isInstrument = pr.auType == 'aumu';
    } else if (cls == "PluginDevice") {
      xml_node v3 = at(n, "PluginDesc/Vst3PluginInfo");
      xml_node v2 = at(n, "PluginDesc/VstPluginInfo");
      auto& pr = d->plugin;
      if (v3) {
        d->kind = pr.format = DeviceKind::VST3;
        pr.name = sval(v3, "Name");
        // Uid/Fields.0..3: four int32 words of the 128-bit class id, most significant first
        for (int i = 0; i < 4; ++i) {
          char path[32];
          std::snprintf(path, sizeof path, "Uid/Fields.%d", i);
          uint32_t w = uint32_t(ival(v3, path));
          for (int b = 0; b < 4; ++b) pr.vst3Uid[i * 4 + b] = uint8_t(w >> (24 - 8 * b));
        }
        d->state = hexToBytes(at(v3, "Preset/Vst3Preset/ProcessorState").text().as_string());
        d->state2 = hexToBytes(at(v3, "Preset/Vst3Preset/ControllerState").text().as_string());
        d->isInstrument = ival(v3, "DeviceType") == 1;
      } else if (v2) {
        d->kind = pr.format = DeviceKind::VST2;
        pr.name = sval(v2, "PlugName");
        pr.vst2UniqueId = int32_t(ival(v2, "UniqueId"));
        pr.vst2Path = sval(v2, "Path");
        pr.vst2ShellClient = bval(v2, "IsShellClient");
        d->state = hexToBytes(at(v2, "Preset/VstPreset/Buffer").text().as_string());
        d->isInstrument = bval(v2, "IsInstrument");
      }
      // plugin parameters configured for automation
    } else if (cls.rfind("MxDevice", 0) == 0) {
      d->kind = DeviceKind::MaxForLive;
      d->isInstrument = cls == "MxDeviceInstrument";
    } else if (cls == "AudioEffectGroupDevice" || cls == "InstrumentGroupDevice" || cls == "DrumGroupDevice" ||
               cls == "MidiEffectGroupDevice") {
      d->kind = DeviceKind::Rack;
      d->isInstrument = cls != "AudioEffectGroupDevice" && cls != "MidiEffectGroupDevice";
      for (int m = 0; m < 16; ++m) {
        char tag[32];
        std::snprintf(tag, sizeof tag, "MacroControls.%d", m);
        if (xml_node mc = n.child(tag)) d->params.push_back(param(mc, tag, "Macro " + std::to_string(m + 1)));
      }
      for (xml_node br : n.child("Branches").children()) {
        auto ch = std::make_shared<Chain>();
        ch->name = sval(br, "Name/EffectiveName");
        xml_node mix = br.child("MixerDevice");
        ch->volume = param(mix.child("Volume"), "Volume", "Volume");
        ch->pan = param(mix.child("Panorama"), "Pan", "Pan");
        ch->speaker = param(mix.child("Speaker"), "Speaker", "Speaker");
        if (cls == "DrumGroupDevice" && br.child("BranchInfo")) {   // Live stores the pad note as 128 - note
          ch->receiveNote = 128 - int(ival(br, "BranchInfo/ReceivingNote", 92));
          ch->sendNote = int(ival(br, "BranchInfo/SendingNote", 60));
        }
        xml_node devs;
        for (xml_node c : br.child("DeviceChain").children()) if (c.child("Devices")) { devs = c.child("Devices"); break; }
        for (xml_node dn : devs.children()) ch->devices.push_back(device(dn));
        d->chains.push_back(ch);
      }
    } else {
      d->kind = DeviceKind::Native;
      static const char* instruments[] = {"OriginalSimpler", "MultiSampler", "UltraAnalog", "Operator",
                                          "InstrumentVector", "LoungeLizard", "StringStudio", "Collision",
                                          "InstrumentImpulse", "Drift", "InstrumentMeld"};
      for (auto* s : instruments) if (cls == s) d->isInstrument = true;
    }
    if (d->kind == DeviceKind::AU || d->kind == DeviceKind::VST3 || d->kind == DeviceKind::VST2) {
      for (xml_node pp : at(n, "ParameterList").children("PluginFloatParameter")) {
        auto p = param(pp.child("ParameterValue"), std::string("Plugin/") + sval(pp, "ParameterName"),
                       sval(pp, "ParameterName"));
        if (p) { p->path = "Plugin/" + std::to_string(ival(pp, "ParameterId")); d->params.push_back(p); }
      }
    } else if (d->kind == DeviceKind::Native) {
      collectParams(n, "", *d);
      for (xml_node c : n.children())   // plain values (no Manual): device modes, options
        if (!c.first_child() && c.attribute("Value")) d->attrs[c.name()] = c.attribute("Value").as_string();
      if (cls == "OriginalSimpler") simplerSample(n, *d);
    }
    if (d->displayName.empty()) d->displayName = d->kind == DeviceKind::AU || d->kind == DeviceKind::VST3 ||
                                                         d->kind == DeviceKind::VST2 ? d->plugin.name : deviceClassName(cls);
    return d;
  }

  // Simpler's sample and the plain values that say how it plays (first sample part; a
  // Simpler has exactly one). Stored as attrs "Sample/..." and "Globals/...".
  void simplerSample(xml_node n, Device& d) {
    xml_node parts = at(n, "Player/MultiSampleMap/SampleParts");
    int count = 0;
    for (xml_node pt : parts.children("MultiSamplePart")) {
      if (count++) continue;
      d.attrs["Sample/Path"] = resolveSample(at(pt, "SampleRef/FileRef"));
      for (const char* k : {"RootKey", "Detune", "TuneScale", "Volume", "Panorama", "SampleStart", "SampleEnd"})
        d.attrs[std::string("Sample/") + k] = sval(pt, k);
      d.attrs["Sample/LoopMode"] = sval(pt, "SustainLoop/Mode");
    }
    d.attrs["Sample/Parts"] = std::to_string(count);
    for (const char* k : {"NumVoices", "PlaybackMode", "RetriggerMode"})
      d.attrs[std::string("Globals/") + k] = sval(n, (std::string("Globals/") + k).c_str());
  }

  std::string resolveSample(xml_node fileRef) {
    std::string abs = sval(fileRef, "Path");
    std::string rel = sval(fileRef, "RelativePath");
    if (abs.empty() && rel.empty()) {
      // Live 10 (10.0_377) form: <RelativePath><RelativePathElement Dir/>..</RelativePath>,
      // <Name Value=file/>, absolute location in <SearchHint><PathHint>.
      std::string name = sval(fileRef, "Name");
      for (xml_node e : fileRef.child("RelativePath").children("RelativePathElement"))
        rel += std::string(e.attribute("Dir").as_string()) + "/";
      if (!rel.empty() || !name.empty()) rel += name;
      std::string hint;
      for (xml_node e : at(fileRef, "SearchHint/PathHint").children("RelativePathElement"))
        hint += "/" + std::string(e.attribute("Dir").as_string());
      if (!hint.empty()) abs = hint + "/" + name;
    }
    std::string key = abs + "|" + rel;
    if (auto it = resolved.find(key); it != resolved.end()) return it->second;
    std::string found;
    std::error_code ec;
    if (!abs.empty() && fs::exists(abs, ec)) found = abs;
    if (found.empty() && !rel.empty()) {
      for (auto& base : {projectDir, setDir}) {
        if (base.empty()) continue;
        fs::path p = fs::path(base) / rel;
        if (fs::exists(p, ec)) { found = fs::weakly_canonical(p, ec).string(); break; }
      }
    }
    if (found.empty() && !projectDir.empty()) {   // moved files: search by name (+ size when known)
      if (!indexed) buildIndex();
      std::string fname = fs::path(abs.empty() ? rel : abs).filename().string();
      long long want = ival(fileRef, "OriginalFileSize", ival(fileRef, "SearchHint/FileSize", 0));
      auto range = index.equal_range(fname);
      for (auto it = range.first; it != range.second && found.empty(); ++it)
        if (want <= 0 || (long long)fs::file_size(it->second, ec) == want) found = it->second;
      if (found.empty() && range.first != range.second) found = range.first->second;
    }
    if (found.empty()) {
      set.warnings.push_back("missing sample: " + (abs.empty() ? rel : abs));
      found = abs;
    }
    resolved[key] = found;
    return found;
  }

  void timing(xml_node c, ClipTiming& t) {
    t.xml = c.internal_object();
    set.loadedClips.push_back(t.xml);
    t.start = dval(c, "CurrentStart", c.attribute("Time").as_double());
    t.end = dval(c, "CurrentEnd");
    t.loopStart = dval(c, "Loop/LoopStart");
    t.loopEnd = dval(c, "Loop/LoopEnd");
    t.startRelative = dval(c, "Loop/StartRelative");
    t.loopOn = bval(c, "Loop/LoopOn");
    t.disabled = bval(c, "Disabled");
    t.name = sval(c, "Name");
    t.color = int(ival(c, "Color"));
  }

  AudioClip audioClip(xml_node c) {
    AudioClip a;
    timing(c, a.t);
    xml_node fr = at(c, "SampleRef/FileRef");
    a.path = resolveSample(fr);
    a.relPath = sval(fr, "RelativePath");
    a.fileRate = dval(c, "SampleRef/DefaultSampleRate");
    a.fileFrames = ival(c, "SampleRef/DefaultDuration");
    a.warped = bval(c, "IsWarped");
    a.warpMode = WarpMode(ival(c, "WarpMode"));
    for (xml_node m : c.child("WarpMarkers").children("WarpMarker"))
      a.warp.push_back({m.attribute("SecTime").as_double(), m.attribute("BeatTime").as_double()});
    a.pitchCoarse = dval(c, "PitchCoarse");
    a.pitchFine = dval(c, "PitchFine");
    a.gain = dval(c, "SampleVolume", 1.0);
    a.fadesOn = bval(c, "Fade");
    a.fadeIn = dval(c, "Fades/FadeInLength");
    a.fadeOut = dval(c, "Fades/FadeOutLength");
    a.hiQ = bval(c, "HiQ", true);
    a.defaultFadeIn = bval(c, "Fades/IsDefaultFadeIn", true);
    a.defaultFadeOut = bval(c, "Fades/IsDefaultFadeOut", true);
    a.crossfadeIn = int(ival(c,"Fades/CrossfadeInState"));
    a.protectedEdges = !at(c,"Fades/FadeInLength") || !at(c,"Fades/FadeOutLength") || !c.child("Fade") ||
        !at(c,"Loop/LoopStart") || !at(c,"Loop/LoopEnd") || !at(c,"Loop/StartRelative") ||
        at(c,"Envelopes/Envelopes").first_child() || a.crossfadeIn < 0 || a.crossfadeIn > 1 ||
        ival(c,"Fades/CrossfadeOutState") || dval(c,"Fades/FadeInCurveSkew") || dval(c,"Fades/FadeInCurveSlope") ||
        dval(c,"Fades/FadeOutCurveSkew") || dval(c,"Fades/FadeOutCurveSlope");
    set.songEnd = std::max(set.songEnd, a.t.end);
    return a;
  }

  MidiClip midiClip(xml_node c) {
    MidiClip m;
    timing(c, m.t);
    for (xml_node kt : at(c, "Notes/KeyTracks").children("KeyTrack")) {
      int key = int(ival(kt, "MidiKey"));
      for (xml_node ne : kt.child("Notes").children("MidiNoteEvent")) {
        MidiNote n;
        n.key = key;
        n.time = ne.attribute("Time").as_double();
        n.duration = ne.attribute("Duration").as_double();
        n.velocity = ne.attribute("Velocity").as_float(100);
        n.offVelocity = ne.attribute("OffVelocity").as_float(64);
        n.probability = ne.attribute("Probability").as_float(1);
        n.enabled = std::string(ne.attribute("IsEnabled").as_string("true")) != "false";
        n.sourceEvent = ne.internal_object();
        n.noteId = ne.attribute("NoteId").as_llong(-1);
        m.notes.push_back(n);
      }
    }
    std::sort(m.notes.begin(), m.notes.end(), [](auto& a, auto& b) { return a.time < b.time; });
    set.songEnd = std::max(set.songEnd, m.t.end);
    return m;
  }

  void envelopes(xml_node trackNode) {
    for (xml_node env : at(trackNode, "AutomationEnvelopes/Envelopes").children("AutomationEnvelope")) {
      int64_t id = ival(env, "EnvelopeTarget/PointeeId", -1);
      auto it = set.byAutomationId.find(id);
      if (it == set.byAutomationId.end()) {   // orphaned envelopes exist in real Sets
        set.warnings.push_back("automation envelope targets missing id " + std::to_string(id));
        continue;
      }
      Param& p = *it->second;
      for (xml_node ev : at(env, "Automation/Events").children()) {
        AutoPoint pt;
        pt.time = ev.attribute("Time").as_double();
        std::string v = ev.attribute("Value").as_string();
        pt.value = v == "true" ? 1.0 : v == "false" ? 0.0 : ev.attribute("Value").as_double();
        if (ev.attribute("CurveControl1X")) {
          pt.curved = true;
          pt.c1x = ev.attribute("CurveControl1X").as_float();
          pt.c1y = ev.attribute("CurveControl1Y").as_float();
          pt.c2x = ev.attribute("CurveControl2X").as_float();
          pt.c2y = ev.attribute("CurveControl2Y").as_float();
        }
        p.automation.push_back(pt);
      }
      std::stable_sort(p.automation.begin(), p.automation.end(), [](auto& a, auto& b) { return a.time < b.time; });
    }
  }

  void mixer(xml_node mix, Track& t) {
    t.mixer.volume = param(mix.child("Volume"), "Mixer/Volume", "Volume");
    t.mixer.pan = param(mix.child("Pan"), "Mixer/Pan", "Pan");
    t.mixer.speaker = param(mix.child("Speaker"), "Mixer/Speaker", "Track On");
    auto solo = std::make_shared<Param>();
    solo->path = "Mixer/Solo"; solo->name = "Solo"; solo->kind = ParamKind::Bool;
    solo->xml = mix.child("SoloSink").internal_object();
    solo->value = solo->loaded = bval(mix, "SoloSink"); solo->reset();
    t.mixer.solo = solo;
    int k = 0;
    for (xml_node h : mix.child("Sends").children("TrackSendHolder")) {
      t.mixer.sends.push_back(param(h.child("Send"), "Mixer/Send." + std::to_string(k), std::string(1, char('A' + k))));
      ++k;
    }
    if (t.type == TrackType::Master) {
      t.mixer.tempo = param(mix.child("Tempo"), "Mixer/Tempo", "Tempo");
      t.mixer.timeSignature = param(mix.child("TimeSignature"), "Mixer/TimeSignature", "Time Signature");
    }
  }

  TrackPtr track(xml_node n, TrackType type) {
    auto t = std::make_shared<Track>();
    t->type = type;
    t->xml = n.internal_object();
    if (type != TrackType::Master) set.loadedTracks.push_back(t->xml);
    t->id = n.attribute("Id").as_int(-1);
    t->name = sval(n, "Name/EffectiveName");
    if (type == TrackType::Master && t->name.empty()) t->name = "Master";
    t->color = int(ival(n, "Color", ival(n, "ColorIndex")));
    t->groupId = int(ival(n, "TrackGroupId", -1));
    t->folded = !bval(n, "TrackUnfolded", true);
    t->output = sval(n, "DeviceChain/AudioOutputRouting/Target", "AudioOut/Master");
    t->frozen = bval(n, "Freeze");
    mixer(at(n, "DeviceChain/Mixer"), *t);
    for (xml_node d : at(n, "DeviceChain/DeviceChain/Devices").children()) t->devices.push_back(device(d));
    for (xml_node c : at(n, "DeviceChain/MainSequencer/Sample/ArrangerAutomation/Events").children("AudioClip"))
      t->audioClips.push_back(audioClip(c));
    for (xml_node c : at(n, "DeviceChain/MainSequencer/ClipTimeable/ArrangerAutomation/Events").children("MidiClip"))
      t->midiClips.push_back(midiClip(c));
    if (t->frozen)
      for (xml_node c : at(n, "DeviceChain/FreezeSequencer/Sample/ArrangerAutomation/Events").children("AudioClip"))
        t->frozenClips.push_back(audioClip(c));
    return t;
  }
};

std::string findProjectDir(const fs::path& setPath) {
  std::error_code ec;
  for (fs::path p = setPath.parent_path(); !p.empty() && p != p.root_path(); p = p.parent_path())
    if (fs::exists(p / "Ableton Project Info", ec)) return p.string();
  return setPath.parent_path().string();
}

}  // namespace

std::shared_ptr<LiveSet> loadSet(const std::string& path, const LoadOptions& opt) {
  auto data = gunzipFile(path);
  auto docp = std::make_shared<pugi::xml_document>();
  pugi::xml_document& doc = *docp;
  auto res = doc.load_buffer(data.data(), data.size(), pugi::parse_default | pugi::parse_declaration);
  if (!res) throw std::runtime_error(std::string("XML: ") + res.description());
  xml_node root = doc.child("Ableton");
  xml_node ls = root.child("LiveSet");
  if (!ls) throw std::runtime_error("not a Live Set (no <LiveSet>)");

  auto set = std::make_shared<LiveSet>();
  set->doc = docp;
  set->path = path;
  set->creator = root.attribute("Creator").as_string();
  set->schema = root.attribute("MinorVersion").as_string();
  Reader r{*set};
  r.setDir = fs::path(path).parent_path().string();
  r.projectDir = opt.projectDir;
  if (r.projectDir.empty()) {
    std::ifstream origin(path + ".origin");
    std::string orig;
    if (origin && std::getline(origin, orig) && !orig.empty()) r.projectDir = findProjectDir(orig);
    else r.projectDir = findProjectDir(path);
  }

  for (xml_node n : ls.child("Tracks").children()) {
    std::string tag = n.name();
    TrackType tt = tag == "MidiTrack" ? TrackType::Midi : tag == "GroupTrack" ? TrackType::Group
                 : tag == "ReturnTrack" ? TrackType::Return : TrackType::Audio;
    auto t = r.track(n, tt);
    (tt == TrackType::Return ? set->returns : set->tracks).push_back(t);
  }
  // Live 10/11 keep returns in <Tracks>; older Sets used <ReturnTracks>
  for (xml_node n : ls.child("ReturnTracks").children()) set->returns.push_back(r.track(n, TrackType::Return));
  xml_node mt = ls.child("MasterTrack");
  set->master = r.track(mt, TrackType::Master);
  for (xml_node n : ls.child("SendsPre").children()) set->sendsPre.push_back(std::string(n.attribute("Value").as_string()) == "true");
  set->sendsPre.resize(set->returns.size(), false);

  // envelopes after all params exist (they reference ids anywhere in the Set)
  for (xml_node n : ls.child("Tracks").children()) r.envelopes(n);
  for (xml_node n : ls.child("ReturnTracks").children()) r.envelopes(n);
  r.envelopes(mt);

  if (set->master->mixer.tempo) set->tempo = set->master->mixer.tempo->value;
  if (auto& ts = set->master->mixer.timeSignature) {
    // Live encodes the signature as numerator-1 + 99 * log2(denominator)
    int v = int(ts->value);
    set->sigNum = v % 99 + 1;
    set->sigDen = 1 << (v / 99);
  }
  for (xml_node l : at(ls, "Locators/Locators").children("Locator"))
    set->locators.push_back({dval(l, "Time"), sval(l, "Name")});
  set->loopOn = bval(ls, "Transport/LoopOn");
  set->loopStart = dval(ls, "Transport/LoopStart");
  set->loopLength = dval(ls, "Transport/LoopLength", 16);
  return set;
}

}  // namespace tgp
