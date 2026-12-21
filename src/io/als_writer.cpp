#include "io/als_writer.h"

#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>

#include "io/als_reader.h"
#include "pugixml.hpp"

namespace fs = std::filesystem;

namespace tgp {

namespace {

pugi::xml_node node(void* p) { return pugi::xml_node(static_cast<pugi::xml_node_struct*>(p)); }

std::string fmtValue(const Param& p) {
  char b[64];
  switch (p.kind) {
    case ParamKind::Bool: return p.value > 0.5 ? "true" : "false";
    case ParamKind::Enum:
    case ParamKind::Int: std::snprintf(b, sizeof b, "%lld", (long long)std::llround(p.value)); return b;
    default: std::snprintf(b, sizeof b, "%.10g", p.value); return b;
  }
}

std::string hexBlock(const std::vector<uint8_t>& d, int indent) {
  static const char* hx = "0123456789ABCDEF";
  std::string out = "\n";
  std::string pad(size_t(indent), '\t');
  for (size_t i = 0; i < d.size(); ++i) {
    if (i % 40 == 0) out += pad;
    out += hx[d[i] >> 4];
    out += hx[d[i] & 15];
    if (i % 40 == 39 || i + 1 == d.size()) out += "\n";
  }
  out += std::string(size_t(std::max(0, indent - 1)), '\t');
  return out;
}

void setText(pugi::xml_node n, const std::string& s) {
  if (!n) return;
  n.text().set(s.c_str());
}

std::string num(double v) {
  char b[64];
  std::snprintf(b, sizeof b, "%.17g", v);
  return b;
}

// A pointee: what Live numbers Set-wide from NextPointeeId. Every one carries a LockEnvelope
// (AutomationTarget, *ModulationTarget, a MIDI track's 131 ControllerTargets.N), or is a bare
// Pointee; in 300 Sets Live saved, every such Id occurs once and below NextPointeeId. Live refuses
// a Set where two repeat ("non-unique Pointee IDs").
bool isPointee(pugi::xml_node c) {
  return c.attribute("Id") && (c.child("LockEnvelope") || !std::strcmp(c.name(), "Pointee"));
}

// Fresh ids for every pointee inside a copied element, taken from LiveSet/NextPointeeId.
void freshIds(pugi::xml_node n, int64_t& next) {
  for (pugi::xml_node c : n.children()) {
    if (isPointee(c)) c.attribute("Id").set_value(std::to_string(next++).c_str());
    freshIds(c, next);
  }
}

void eachElement(pugi::xml_node n, const std::function<void(pugi::xml_node)>& f) {
  for (pugi::xml_node c : n.children())
    if (c.type() == pugi::node_element) { f(c); eachElement(c, f); }
}

// What Live 11 refuses or misreads in a Set's XML. Live numbers every list's items together,
// whatever their kind, and will not load a Set where two siblings share an Id ("Non-unique list
// ids"), nor one where two pointees (isPointee) share an Id ("non-unique Pointee IDs"); pointees
// are numbered below NextPointeeId, and only a PointeeId (an envelope's target) refers to one. 300
// Sets Live itself saved all hold to this.
std::vector<IdProblem> idProblems(const pugi::xml_node& root, size_t max) {
  std::vector<IdProblem> out;
  std::map<int64_t, int> pointees;
  std::set<int64_t> referenced;
  std::function<void(pugi::xml_node, const std::string&)> walk = [&](pugi::xml_node n, const std::string& path) {
    std::map<std::string, int> ids;
    for (pugi::xml_node c : n.children()) {
      if (pugi::xml_attribute a = c.attribute("Id")) {
        ++ids[a.value()];
        if (isPointee(c)) ++pointees[a.as_llong(-1)];
      }
      if (!std::strcmp(c.name(), "PointeeId")) referenced.insert(c.attribute("Value").as_llong(-1));
      std::string named = c.child("Name").child("EffectiveName").attribute("Value").value();   // a track: say which
      walk(c, path + "/" + c.name() + (named.empty() ? "" : " '" + named + "'"));
    }
    for (auto& [id, k] : ids)
      if (k > 1 && out.size() < max) {
        std::string kinds;   // which elements share it, e.g. "AuPluginDevice, PluginDevice"
        for (pugi::xml_node c : n.children())
          if (c.attribute("Id") && id == c.attribute("Id").value()) kinds += (kinds.empty() ? "" : ", ") + std::string(c.name());
        out.push_back({"Id " + id + " repeated in " + path + " (" + kinds + "): Live refuses to load the Set", IdProblem::Refused});
      }
  };
  walk(root, root.name());
  int64_t next = root.first_element_by_path("LiveSet/NextPointeeId").attribute("Value").as_llong(-1);
  for (auto& [id, k] : pointees) {
    if (out.size() >= max) break;
    if (k > 1 && referenced.count(id))
      out.push_back({"pointee Id " + std::to_string(id) + " used " + std::to_string(k) + " times, and automation points at it: which parameter it drives is ambiguous",
                     IdProblem::Ambiguous});
    else if (k > 1)
      out.push_back({"pointee Id " + std::to_string(id) + " used " + std::to_string(k) + " times (nothing points at it): Live calls the Set corrupt",
                     IdProblem::Repeated});
    else if (next >= 0 && id >= next)
      out.push_back({"pointee Id " + std::to_string(id) + " not below NextPointeeId " + std::to_string(next), IdProblem::Untidy});
  }
  return out;
}

// Pointees repeated where nothing points at them take fresh Ids, and NextPointeeId is raised above
// every pointee: what an older writer left when it copied a track without fresh ids. A repeated
// pointee that automation points at is left alone (which one it means is not known).
std::vector<std::string> repairPointees(pugi::xml_node root) {
  std::vector<std::string> out;
  pugi::xml_node nextId = root.first_element_by_path("LiveSet/NextPointeeId");
  if (!nextId) return out;
  std::map<int64_t, std::vector<pugi::xml_node>> byId;
  std::set<int64_t> referenced;
  eachElement(root, [&](pugi::xml_node c) {
    if (isPointee(c)) byId[c.attribute("Id").as_llong(-1)].push_back(c);
    else if (!std::strcmp(c.name(), "PointeeId")) referenced.insert(c.attribute("Value").as_llong(-1));
  });
  int64_t was = nextId.attribute("Value").as_llong(0), next = was;
  if (!byId.empty()) next = std::max(next, byId.rbegin()->first + 1);
  for (auto& [id, nodes] : byId)
    if (nodes.size() > 1 && !referenced.count(id)) {
      for (size_t i = 1; i < nodes.size(); ++i) nodes[i].attribute("Id").set_value(std::to_string(next++).c_str());
      out.push_back("pointee Id " + std::to_string(id) + " was used " + std::to_string(nodes.size()) +
                    " times, nothing pointing at it; the later ones renumbered (Live calls a Set with repeated pointees corrupt)");
    }
  if (next != was) {
    if (out.empty()) out.push_back("NextPointeeId raised from " + std::to_string(was) + " to " + std::to_string(next) + ", above every pointee");
    nextId.attribute("Value").set_value(std::to_string(next).c_str());
  }
  return out;
}

// Repeated Ids in a track's Devices list, as an older Easypants writer left them when it inserted a
// plugin beside a device of another kind: the first device keeps its Id and each later repeat takes
// the next free one. Nothing in a Set refers to a device by its list Id (an automation lane's
// SelectedDevice only chooses what the lane shows), so the music is unchanged. Returns what moved.
std::vector<std::string> repairDeviceIds(pugi::xml_node root) {
  std::vector<std::string> out;
  std::function<void(pugi::xml_node, const std::string&)> walk = [&](pugi::xml_node n, const std::string& where) {
    std::string here = where;
    if (pugi::xml_node name = n.child("Name").child("EffectiveName")) here = name.attribute("Value").value();
    if (!std::strcmp(n.name(), "Devices")) {
      std::set<std::string> seen;
      int64_t mx = -1;
      for (pugi::xml_node c : n.children()) mx = std::max<int64_t>(mx, c.attribute("Id").as_llong(-1));
      for (pugi::xml_node c : n.children()) {
        pugi::xml_attribute a = c.attribute("Id");
        if (!a) continue;
        if (seen.insert(a.value()).second) continue;
        std::string was = a.value();
        a.set_value(std::to_string(++mx).c_str());
        seen.insert(a.value());
        std::string label = c.child("UserName").attribute("Value").value();
        out.push_back(here + ": " + c.name() + (label.empty() ? "" : " '" + label + "'") + " Id " + was + " -> " + a.value() +
                      " (the Set this was made from repeats it, and Live refuses to load such a Set)");
      }
    }
    for (pugi::xml_node c : n.children()) walk(c, here);
  };
  walk(root, "Set");
  return out;
}

// Serialise and gzip, to a temporary file first so a failed write never leaves half a Set.
// A Set Live would refuse is never written.
bool writeGz(const pugi::xml_document& doc, const std::string& path, std::string& err) {
  for (auto& p : idProblems(doc.document_element(), 50))
    if (p.severity != IdProblem::Untidy) { err = "not written: " + p.text + " (" + path + ")"; return false; }   // after repairs
  std::ostringstream oss;
  doc.save(oss, "\t", pugi::format_default, pugi::encoding_utf8);
  std::string xml = oss.str();
  std::string tmp = path + ".saving";
  gzFile gz = gzopen(tmp.c_str(), "wb6");
  if (!gz) { err = "cannot write " + path; return false; }
  int wrote = gzwrite(gz, xml.data(), unsigned(xml.size()));
  gzclose(gz);
  std::error_code ec;
  if (wrote != int(xml.size())) { fs::remove(tmp, ec); err = "write failed"; return false; }
  fs::rename(tmp, path, ec);
  if (ec) { fs::remove(tmp, ec); err = "cannot replace " + path + ": " + ec.message(); return false; }
  return true;
}

// Easypants sidecar: where relative sample paths resolve (the original project), so the copy
// finds its audio wherever it is saved. Live ignores this file.
void writeOrigin(const std::string& from, const std::string& path) {
  std::string origin = from;
  {
    std::ifstream o(from + ".origin");
    std::string line;
    if (o && std::getline(o, line) && !line.empty()) origin = line;
  }
  std::ofstream(path + ".origin") << origin << "\n";
}

// A Live 11.2 group track with no slots, sends or devices (from a Set Live saved);
// addGroups fills in one slot per scene and one send per return.
const char* kGroupTrackTemplate = R"(<GroupTrack Id="0">
<LomId Value="0" /><LomIdView Value="0" /><IsContentSelectedInDocument Value="false" /><PreferredContentViewMode Value="0" />
<TrackDelay><Value Value="0" /><IsValueSampleBased Value="false" /></TrackDelay>
<Name><EffectiveName Value="" /><UserName Value="" /><Annotation Value="" /><MemorizedFirstClipName Value="" /></Name>
<Color Value="0" /><AutomationEnvelopes><Envelopes /></AutomationEnvelopes>
<TrackGroupId Value="-1" /><TrackUnfolded Value="true" /><DevicesListWrapper LomId="0" /><ClipSlotsListWrapper LomId="0" />
<ViewData Value="{}" /><TakeLanes><TakeLanes /><AreTakeLanesFolded Value="true" /></TakeLanes><LinkedTrackGroupId Value="-1" />
<Slots />
<DeviceChain>
<AutomationLanes><AutomationLanes><AutomationLane Id="0"><SelectedDevice Value="0" /><SelectedEnvelope Value="0" />
<IsContentSelectedInDocument Value="false" /><LaneHeight Value="51" /></AutomationLane></AutomationLanes>
<AreAdditionalAutomationLanesFolded Value="false" /></AutomationLanes>
<ClipEnvelopeChooserViewState><SelectedDevice Value="0" /><SelectedEnvelope Value="0" /><PreferModulationVisible Value="false" /></ClipEnvelopeChooserViewState>
<AudioInputRouting><Target Value="AudioIn/External/S0" /><UpperDisplayString Value="Ext. In" /><LowerDisplayString Value="1/2" />
<MpeSettings><ZoneType Value="0" /><FirstNoteChannel Value="1" /><LastNoteChannel Value="15" /></MpeSettings></AudioInputRouting>
<MidiInputRouting><Target Value="MidiIn/External.All/-1" /><UpperDisplayString Value="Ext: All Ins" /><LowerDisplayString Value="" />
<MpeSettings><ZoneType Value="0" /><FirstNoteChannel Value="1" /><LastNoteChannel Value="15" /></MpeSettings></MidiInputRouting>
<AudioOutputRouting><Target Value="AudioOut/Master" /><UpperDisplayString Value="Master" /><LowerDisplayString Value="" />
<MpeSettings><ZoneType Value="0" /><FirstNoteChannel Value="1" /><LastNoteChannel Value="15" /></MpeSettings></AudioOutputRouting>
<MidiOutputRouting><Target Value="MidiOut/None" /><UpperDisplayString Value="None" /><LowerDisplayString Value="" />
<MpeSettings><ZoneType Value="0" /><FirstNoteChannel Value="1" /><LastNoteChannel Value="15" /></MpeSettings></MidiOutputRouting>
<Mixer>
<LomId Value="0" /><LomIdView Value="0" /><IsExpanded Value="true" />
<On><LomId Value="0" /><Manual Value="true" /><AutomationTarget Id="0"><LockEnvelope Value="0" /></AutomationTarget>
<MidiCCOnOffThresholds><Min Value="64" /><Max Value="127" /></MidiCCOnOffThresholds></On>
<ModulationSourceCount Value="0" /><ParametersListWrapper LomId="0" /><Pointee Id="0" />
<LastSelectedTimeableIndex Value="0" /><LastSelectedClipEnvelopeIndex Value="0" /><LastPresetRef><Value /></LastPresetRef>
<LockedScripts /><IsFolded Value="false" /><ShouldShowPresetName Value="true" /><UserName Value="" /><Annotation Value="" />
<SourceContext><Value /></SourceContext>
<Sends />
<Speaker><LomId Value="0" /><Manual Value="true" /><AutomationTarget Id="0"><LockEnvelope Value="0" /></AutomationTarget>
<MidiCCOnOffThresholds><Min Value="64" /><Max Value="127" /></MidiCCOnOffThresholds></Speaker>
<SoloSink Value="false" /><PanMode Value="0" />
<Pan><LomId Value="0" /><Manual Value="0" /><MidiControllerRange><Min Value="-1" /><Max Value="1" /></MidiControllerRange>
<AutomationTarget Id="0"><LockEnvelope Value="0" /></AutomationTarget><ModulationTarget Id="0"><LockEnvelope Value="0" /></ModulationTarget></Pan>
<SplitStereoPanL><LomId Value="0" /><Manual Value="-1" /><MidiControllerRange><Min Value="-1" /><Max Value="1" /></MidiControllerRange>
<AutomationTarget Id="0"><LockEnvelope Value="0" /></AutomationTarget><ModulationTarget Id="0"><LockEnvelope Value="0" /></ModulationTarget></SplitStereoPanL>
<SplitStereoPanR><LomId Value="0" /><Manual Value="1" /><MidiControllerRange><Min Value="-1" /><Max Value="1" /></MidiControllerRange>
<AutomationTarget Id="0"><LockEnvelope Value="0" /></AutomationTarget><ModulationTarget Id="0"><LockEnvelope Value="0" /></ModulationTarget></SplitStereoPanR>
<Volume><LomId Value="0" /><Manual Value="1" /><MidiControllerRange><Min Value="0.0003162277571" /><Max Value="1.99526238" /></MidiControllerRange>
<AutomationTarget Id="0"><LockEnvelope Value="0" /></AutomationTarget><ModulationTarget Id="0"><LockEnvelope Value="0" /></ModulationTarget></Volume>
<ViewStateSesstionTrackWidth Value="93" />
<CrossFadeState><LomId Value="0" /><Manual Value="1" /><AutomationTarget Id="0"><LockEnvelope Value="0" /></AutomationTarget></CrossFadeState>
<SendsListWrapper LomId="0" />
</Mixer>
<DeviceChain><Devices /><SignalModulations /></DeviceChain>
<FreezeSequencer>
<LomId Value="0" /><LomIdView Value="0" /><IsExpanded Value="true" />
<On><LomId Value="0" /><Manual Value="true" /><AutomationTarget Id="0"><LockEnvelope Value="0" /></AutomationTarget>
<MidiCCOnOffThresholds><Min Value="64" /><Max Value="127" /></MidiCCOnOffThresholds></On>
<ModulationSourceCount Value="0" /><ParametersListWrapper LomId="0" /><Pointee Id="0" />
<LastSelectedTimeableIndex Value="0" /><LastSelectedClipEnvelopeIndex Value="0" /><LastPresetRef><Value /></LastPresetRef>
<LockedScripts /><IsFolded Value="false" /><ShouldShowPresetName Value="true" /><UserName Value="" /><Annotation Value="" />
<SourceContext><Value /></SourceContext>
<ClipSlotList /><MonitoringEnum Value="1" />
<Sample><ArrangerAutomation><Events /><AutomationTransformViewState><IsTransformPending Value="false" />
<TimeAndValueTransforms /></AutomationTransformViewState></ArrangerAutomation></Sample>
<VolumeModulationTarget Id="0"><LockEnvelope Value="0" /></VolumeModulationTarget>
<TranspositionModulationTarget Id="0"><LockEnvelope Value="0" /></TranspositionModulationTarget>
<GrainSizeModulationTarget Id="0"><LockEnvelope Value="0" /></GrainSizeModulationTarget>
<FluxModulationTarget Id="0"><LockEnvelope Value="0" /></FluxModulationTarget>
<SampleOffsetModulationTarget Id="0"><LockEnvelope Value="0" /></SampleOffsetModulationTarget>
<PitchViewScrollPosition Value="-1073741824" /><SampleOffsetModulationScrollPosition Value="-1073741824" />
<Recorder><IsArmed Value="false" /><TakeCounter Value="1" /></Recorder>
</FreezeSequencer>
</DeviceChain>
</GroupTrack>)";

const char* kSendTemplate = R"(<TrackSendHolder Id="0"><Send><LomId Value="0" /><Manual Value="0.0003162277571" />
<MidiControllerRange><Min Value="0.0003162277571" /><Max Value="1" /></MidiControllerRange>
<AutomationTarget Id="0"><LockEnvelope Value="0" /></AutomationTarget><ModulationTarget Id="0"><LockEnvelope Value="0" /></ModulationTarget>
</Send><Active Value="true" /></TrackSendHolder>)";

// A sibling Id one above the largest among ALL the element's siblings: Live numbers a list's
// items together whatever their kind (an AuPluginDevice and a PluginDevice in one Devices list
// share one numbering), and refuses a Set where two of them repeat an Id ("Non-unique list ids").
void uniqueSiblingId(pugi::xml_node n) {
  int64_t mx = -1;
  for (pugi::xml_node c : n.parent().children())
    if (c != n) mx = std::max<int64_t>(mx, c.attribute("Id").as_llong(-1));
  n.attribute("Id").set_value(std::to_string(mx + 1).c_str());
}

void setVal(pugi::xml_node n, const char* path, const std::string& v) {
  if (pugi::xml_node e = n.first_element_by_path(path)) e.attribute("Value").set_value(v.c_str());
}

// An Audio Unit device as Live 11.2 saves one (preset references and parameters emptied),
// for Sets that have no Audio Unit to copy.
const char* kAuDeviceTemplate = R"(<AuPluginDevice Id="0">
<LomId Value="0" /><LomIdView Value="0" /><IsExpanded Value="true" />
<On><LomId Value="0" /><Manual Value="true" /><AutomationTarget Id="0"><LockEnvelope Value="0" /></AutomationTarget>
<MidiCCOnOffThresholds><Min Value="64" /><Max Value="127" /></MidiCCOnOffThresholds></On>
<ModulationSourceCount Value="0" /><ParametersListWrapper LomId="0" /><Pointee Id="0" />
<LastSelectedTimeableIndex Value="0" /><LastSelectedClipEnvelopeIndex Value="0" />
<LastPresetRef><Value /></LastPresetRef><LockedScripts /><IsFolded Value="false" /><ShouldShowPresetName Value="true" />
<UserName Value="" /><Annotation Value="" /><SourceContext><Value /></SourceContext>
<PluginDesc><AuPluginInfo Id="0"><WinPosX Value="60" /><WinPosY Value="90" />
<ComponentType Value="0" /><ComponentSubType Value="0" /><ComponentManufacturer Value="0" /><ComponentFlags Value="2" />
<Name Value="" /><Manufacturer Value="" />
<Preset><AuPreset Id="0"><OverwriteProtectionNumber Value="2818" /><MpeEnabled Value="0" />
<MpeSettings><ZoneType Value="0" /><FirstNoteChannel Value="1" /><LastNoteChannel Value="15" /></MpeSettings>
<ParameterSettings /><IsOn Value="true" /><PowerMacroControlIndex Value="-1" />
<PowerMacroMappingRange><Min Value="64" /><Max Value="127" /></PowerMacroMappingRange>
<IsFolded Value="false" /><StoredAllParameters Value="true" /><DeviceLomId Value="0" /><DeviceViewLomId Value="0" />
<IsOnLomId Value="0" /><ParametersListWrapperLomId Value="0" /><Buffer></Buffer><PresetRef />
<Name Value="" /><Manufacturer Value="0" /><SubType Value="0" /><Type Value="0" /></AuPreset></Preset>
<IsUnusable Value="false" /></AuPluginInfo></PluginDesc>
<MpeEnabled Value="false" /><MpeSettings><ZoneType Value="0" /><FirstNoteChannel Value="1" /><LastNoteChannel Value="15" /></MpeSettings>
<ParameterList /><AxisX Value="0" /><AxisY Value="0" />
<SideChain><OnOff><LomId Value="0" /><Manual Value="true" /><AutomationTarget Id="0"><LockEnvelope Value="0" /></AutomationTarget>
<MidiCCOnOffThresholds><Min Value="64" /><Max Value="127" /></MidiCCOnOffThresholds></OnOff>
<RoutedInput><Routable><Target Value="AudioIn/None" /><UpperDisplayString Value="No Output" /><LowerDisplayString Value="" />
<MpeSettings><ZoneType Value="0" /><FirstNoteChannel Value="1" /><LastNoteChannel Value="15" /></MpeSettings></Routable>
<Volume><LomId Value="0" /><Manual Value="1" /><MidiControllerRange><Min Value="0.0003162277571" /><Max Value="15.8489332" /></MidiControllerRange>
<AutomationTarget Id="0"><LockEnvelope Value="0" /></AutomationTarget><ModulationTarget Id="0"><LockEnvelope Value="0" /></ModulationTarget></Volume></RoutedInput>
<DryWet><LomId Value="0" /><Manual Value="1" /><MidiControllerRange><Min Value="0" /><Max Value="1" /></MidiControllerRange>
<AutomationTarget Id="0"><LockEnvelope Value="0" /></AutomationTarget><ModulationTarget Id="0"><LockEnvelope Value="0" /></ModulationTarget></DryWet>
</SideChain></AuPluginDevice>)";

// Live 11.2 VST3 descriptor. The surrounding PluginDevice fields are shared with
// the AU template above; plugin identity and state live in this descriptor.
const char* kVst3InfoTemplate = R"(<Vst3PluginInfo Id="0">
<WinPosX Value="60" /><WinPosY Value="90" />
<Preset><Vst3Preset Id="0"><OverwriteProtectionNumber Value="2818" />
<MpeEnabled Value="0" /><MpeSettings><ZoneType Value="0" /><FirstNoteChannel Value="1" />
<LastNoteChannel Value="15" /></MpeSettings><ParameterSettings /><IsOn Value="true" />
<PowerMacroControlIndex Value="-1" /><PowerMacroMappingRange><Min Value="64" /><Max Value="127" />
</PowerMacroMappingRange><IsFolded Value="false" /><StoredAllParameters Value="true" />
<DeviceLomId Value="0" /><DeviceViewLomId Value="0" /><IsOnLomId Value="0" />
<ParametersListWrapperLomId Value="0" />
<Uid><Fields.0 Value="0" /><Fields.1 Value="0" /><Fields.2 Value="0" /><Fields.3 Value="0" /></Uid>
<DeviceType Value="2" /><ProcessorState /><ControllerState /><Name Value="" /><PresetRef />
</Vst3Preset></Preset><Name Value="" />
<Uid><Fields.0 Value="0" /><Fields.1 Value="0" /><Fields.2 Value="0" /><Fields.3 Value="0" /></Uid>
<DeviceType Value="2" /></Vst3PluginInfo>)";

// An Audio Unit device element for an added device, made from any AuPluginDevice in the Set
// (or the built-in template).
pugi::xml_node writeAddedAU(pugi::xml_document& doc, pugi::xml_node devices, pugi::xml_node before, const Device& d,
                            const std::vector<uint8_t>& state, int64_t& next) {
  pugi::xml_node tmpl = doc.find_node([](pugi::xml_node x) { return std::strcmp(x.name(), "AuPluginDevice") == 0; });
  static pugi::xml_document builtIn;
  if (!tmpl) {
    if (!builtIn.first_child()) builtIn.load_string(kAuDeviceTemplate);
    tmpl = builtIn.first_child();
  }
  if (!tmpl) return {};
  pugi::xml_node n = before ? devices.insert_copy_before(tmpl, before) : devices.append_copy(tmpl);
  uniqueSiblingId(n);
  freshIds(n, next);
  setVal(n, "On/Manual", d.on && d.on->value < 0.5 ? "false" : "true");
  setVal(n, "UserName", d.displayName == d.plugin.name ? "" : d.displayName);
  setVal(n, "IsExpanded", "true");
  for (const char* path : {"LastPresetRef/Value", "SourceContext/Value", "PluginDesc/AuPluginInfo/Preset/AuPreset/PresetRef"})
    if (pugi::xml_node e = n.first_element_by_path(path)) while (e.first_child()) e.remove_child(e.first_child());
  if (pugi::xml_node e = n.child("ParameterList")) while (e.first_child()) e.remove_child(e.first_child());
  pugi::xml_node info = n.first_element_by_path("PluginDesc/AuPluginInfo");
  setVal(info, "ComponentType", std::to_string(d.plugin.auType));
  setVal(info, "ComponentSubType", std::to_string(d.plugin.auSubType));
  setVal(info, "ComponentManufacturer", std::to_string(d.plugin.auManufacturer));
  setVal(info, "Name", d.plugin.name);
  setVal(info, "Manufacturer", d.plugin.vendor);
  pugi::xml_node pr = info.first_element_by_path("Preset/AuPreset");
  setVal(pr, "Name", "");
  setVal(pr, "Type", std::to_string(d.plugin.auType));
  setVal(pr, "SubType", std::to_string(d.plugin.auSubType));
  setVal(pr, "Manufacturer", std::to_string(d.plugin.auManufacturer));
  setText(pr.child("Buffer"), hexBlock(state, 12));
  return n;
}

pugi::xml_node writeAddedVST3(pugi::xml_node devices, pugi::xml_node before, const Device& d,
                              const std::vector<uint8_t>& processor, const std::vector<uint8_t>& controller,
                              int64_t& next) {
  static pugi::xml_document base, descriptor;
  if (!base.first_child()) base.load_string(kAuDeviceTemplate);
  if (!descriptor.first_child()) descriptor.load_string(kVst3InfoTemplate);
  if (!base.first_child() || !descriptor.first_child()) return {};
  pugi::xml_node n = before ? devices.insert_copy_before(base.first_child(), before)
                            : devices.append_copy(base.first_child());
  n.set_name("PluginDevice");
  uniqueSiblingId(n);
  pugi::xml_node desc = n.child("PluginDesc");
  while (desc.first_child()) desc.remove_child(desc.first_child());
  pugi::xml_node info = desc.append_copy(descriptor.first_child());
  freshIds(n, next);
  setVal(n, "On/Manual", d.on && d.on->value < 0.5 ? "false" : "true");
  setVal(n, "UserName", d.displayName == d.plugin.name ? "" : d.displayName);
  setVal(info, "Name", d.plugin.name);
  setVal(info, "DeviceType", d.isInstrument ? "1" : "2");
  pugi::xml_node preset = info.first_element_by_path("Preset/Vst3Preset");
  setVal(preset, "Name", d.plugin.name);
  setVal(preset, "DeviceType", d.isInstrument ? "1" : "2");
  for (int i = 0; i < 4; ++i) {
    uint32_t word = 0;
    for (int b = 0; b < 4; ++b) word = (word << 8) | d.plugin.vst3Uid[i * 4 + b];
    std::string path = "Uid/Fields." + std::to_string(i);
    std::string value = std::to_string(int32_t(word));
    setVal(info, path.c_str(), value);
    setVal(preset, path.c_str(), value);
  }
  setText(preset.child("ProcessorState"), hexBlock(processor, 12));
  setText(preset.child("ControllerState"), hexBlock(controller, 12));
  return n;
}

// A copy of a loaded clip with its own arrangement range and content range.
pugi::xml_node writeClonedClip(void* src, const ClipTiming& t, pugi::xml_node into = {}) {
  pugi::xml_node s = node(src), events = into ? into : s.parent();
  pugi::xml_node after;   // keep the arrangement's clips in time order
  for (pugi::xml_node c : events.children())
    if (c.attribute("Time").as_double() <= t.start) after = c;
  pugi::xml_node n = after ? events.insert_copy_after(s, after) : events.prepend_copy(s);
  int64_t mx = -1;
  for (pugi::xml_node c : events.children()) if (c != n) mx = std::max<int64_t>(mx, c.attribute("Id").as_llong(-1));
  n.attribute("Id").set_value(std::to_string(mx + 1).c_str());
  n.attribute("Time").set_value(num(t.start).c_str());
  setVal(n, "CurrentStart", num(t.start));
  setVal(n, "CurrentEnd", num(t.end));
  setVal(n, "Loop/LoopStart", num(t.loopStart));
  setVal(n, "Loop/LoopEnd", num(t.loopEnd));
  setVal(n, "Loop/StartRelative", num(t.startRelative));
  if (!t.loopOn) {   // an unlooped clip ends at its end marker
    setVal(n, "Loop/OutMarker", num(t.loopEnd));
    setVal(n, "Loop/HiddenLoopStart", num(t.loopStart));
    setVal(n, "Loop/HiddenLoopEnd", num(t.loopEnd));
  }
  return n;
}

// Clip gain, and for a clip that now plays another file (a print), its sample reference:
// absolute path, path relative to the saved Set, size and length. The CRC Live uses to
// find moved files is cleared (0), so Live trusts the path.
void writeClipAudio(pugi::xml_node n, const AudioClip& c, const std::string& setPath) {
  if (pugi::xml_node v = n.child("SampleVolume")) {
    if (std::fabs(v.attribute("Value").as_double(1) - c.gain) > 1e-9) v.attribute("Value").set_value(num(c.gain).c_str());
  }
  if (!c.fileChanged) return;
  pugi::xml_node sr = n.child("SampleRef"), fr = sr.child("FileRef");
  std::error_code ec;
  fs::path rel = fs::relative(c.path, fs::path(setPath).parent_path(), ec);
  setVal(fr, "Path", c.path);
  setVal(fr, "RelativePath", ec ? std::string() : rel.string());
  setVal(fr, "RelativePathType", "1");
  setVal(fr, "Type", "1");
  setVal(fr, "OriginalFileSize", std::to_string(fs::file_size(c.path, ec)));
  setVal(fr, "OriginalCrc", "0");
  setVal(sr, "DefaultDuration", std::to_string(c.fileFrames));
  setVal(sr, "DefaultSampleRate", num(c.fileRate));
  setVal(n, "Name", c.t.name);
  setVal(n, "IsWarped", c.warped ? "true" : "false");
}

void collectDevices(const std::vector<DevicePtr>& devs, std::vector<const Device*>& out) {
  for (auto& d : devs) {
    out.push_back(d.get());
    for (auto& c : d->chains) collectDevices(c->devices, out);
  }
}


// ---- MIDI tracks, clips, notes and automation added in Easypants --------------------------

// An empty Live 11.2 arrangement MIDI clip (structure from a Set Live saved); times, name,
// colour and notes are filled in.
const char* kMidiClipTemplate = R"(<MidiClip Id="0" Time="0">
<LomId Value="0" /><LomIdView Value="0" /><CurrentStart Value="0" /><CurrentEnd Value="4" />
<Loop><LoopStart Value="0" /><LoopEnd Value="4" /><StartRelative Value="0" /><LoopOn Value="false" /><OutMarker Value="4" />
<HiddenLoopStart Value="0" /><HiddenLoopEnd Value="4" /></Loop>
<Name Value="" /><Annotation Value="" /><Color Value="0" /><LaunchMode Value="0" /><LaunchQuantisation Value="0" />
<TimeSignature><TimeSignatures><RemoteableTimeSignature Id="0"><Numerator Value="4" /><Denominator Value="4" /><Time Value="0" />
</RemoteableTimeSignature></TimeSignatures></TimeSignature>
<Envelopes><Envelopes /></Envelopes>
<ScrollerTimePreserver><LeftTime Value="0" /><RightTime Value="16" /></ScrollerTimePreserver>
<TimeSelection><AnchorTime Value="0" /><OtherTime Value="0" /></TimeSelection>
<Legato Value="false" /><Ram Value="false" /><GrooveSettings><GrooveId Value="-1" /></GrooveSettings><Disabled Value="false" />
<VelocityAmount Value="0" />
<FollowAction><FollowTime Value="4" /><IsLinked Value="true" /><LoopIterations Value="1" /><FollowActionA Value="4" />
<FollowActionB Value="0" /><FollowChanceA Value="100" /><FollowChanceB Value="0" /><JumpIndexA Value="1" /><JumpIndexB Value="1" />
<FollowActionEnabled Value="false" /></FollowAction>
<Grid><FixedNumerator Value="1" /><FixedDenominator Value="16" /><GridIntervalPixel Value="20" /><Ntoles Value="2" />
<SnapToGrid Value="true" /><Fixed Value="true" /></Grid>
<FreezeStart Value="0" /><FreezeEnd Value="0" /><IsWarped Value="true" /><TakeId Value="1" />
<Notes><KeyTracks /><PerNoteEventStore><EventLists /></PerNoteEventStore><NoteIdGenerator><NextId Value="0" /></NoteIdGenerator></Notes>
<BankSelectCoarse Value="-1" /><BankSelectFine Value="-1" /><ProgramChange Value="-1" />
<NoteEditorFoldInZoom Value="-1" /><NoteEditorFoldInScroll Value="0" /><NoteEditorFoldOutZoom Value="-1" />
<NoteEditorFoldOutScroll Value="0" /><NoteEditorFoldScaleZoom Value="-1" /><NoteEditorFoldScaleScroll Value="0" />
<ScaleInformation><RootNote Value="0" /><Name Value="Major" /></ScaleInformation><IsInKey Value="false" />
<NoteSpellingPreference Value="3" /><PreferFlatRootNote Value="false" />
<ExpressionGrid><FixedNumerator Value="1" /><FixedDenominator Value="16" /><GridIntervalPixel Value="20" /><Ntoles Value="2" />
<SnapToGrid Value="false" /><Fixed Value="false" /></ExpressionGrid>
</MidiClip>)";

void clearChildren(pugi::xml_node n) {
  if (n) while (n.first_child()) n.remove_child(n.first_child());
}

// A clip's notes as Live 11 stores them: one KeyTrack per key, each MidiNoteEvent with its
// NoteId. Ids of notes that were loaded are kept (per-note expression refers to them); new
// notes take the next free id. Expression lists of notes that are gone are removed.
void writeNotes(pugi::xml_node clip, MidiClip& m) {
  pugi::xml_node notes = clip.child("Notes");
  if (!notes) notes = clip.append_child("Notes");
  pugi::xml_node kts = notes.child("KeyTracks");
  if (!kts) kts = notes.prepend_child("KeyTracks");
  clearChildren(kts);
  pugi::xml_node gen = notes.first_element_by_path("NoteIdGenerator/NextId");
  int64_t next = gen ? gen.attribute("Value").as_llong(0) : 0;
  for (auto& n : m.notes) next = std::max(next, n.noteId + 1);
  std::set<int64_t> used;
  for (auto& n : m.notes) {
    if (n.noteId < 0 || used.count(n.noteId)) n.noteId = next++;
    used.insert(n.noteId);
  }
  std::map<int, std::vector<const MidiNote*>> byKey;
  for (auto& n : m.notes) byKey[n.key].push_back(&n);
  int k = 0;
  for (auto& [key, list] : byKey) {
    pugi::xml_node kt = kts.append_child("KeyTrack");
    kt.append_attribute("Id") = k++;
    pugi::xml_node ns = kt.append_child("Notes");
    for (const MidiNote* n : list) {
      pugi::xml_node e = ns.append_child("MidiNoteEvent");
      e.append_attribute("Time") = num(n->time).c_str();
      e.append_attribute("Duration") = num(n->duration).c_str();
      e.append_attribute("Velocity") = num(n->velocity).c_str();
      e.append_attribute("VelocityDeviation") = "0";
      e.append_attribute("OffVelocity") = num(n->offVelocity).c_str();
      e.append_attribute("Probability") = num(n->probability).c_str();
      e.append_attribute("IsEnabled") = n->enabled ? "true" : "false";
      e.append_attribute("NoteId") = std::to_string(n->noteId).c_str();
    }
    kt.append_child("MidiKey").append_attribute("Value") = key;
  }
  if (pugi::xml_node lists = notes.first_element_by_path("PerNoteEventStore/EventLists"))
    for (pugi::xml_node c = lists.first_child(); c;) {
      pugi::xml_node nx = c.next_sibling();
      pugi::xml_attribute id = c.attribute("NoteId");
      if (id && !used.count(id.as_llong())) lists.remove_child(c);
      c = nx;
    }
  if (!gen) {
    pugi::xml_node g = notes.child("NoteIdGenerator");
    if (!g) g = notes.append_child("NoteIdGenerator");
    gen = g.append_child("NextId");
    gen.append_attribute("Value") = "0";
  }
  gen.attribute("Value").set_value(std::to_string(next).c_str());
}

// The desktop writer has an immutable original per loaded note. Carry all
// attributes and expression through a pitch change, copy or paste, including
// across clips. New notes have no original and get the ordinary Live defaults.
bool patchNotes(pugi::xml_node clip, const MidiClip& m) {
  auto notes = clip.child("Notes");
  auto keys = notes.child("KeyTracks");
  auto lists = notes.first_element_by_path("PerNoteEventStore/EventLists");
  auto gen = notes.first_element_by_path("NoteIdGenerator/NextId").attribute("Value");
  if (!keys || !gen) return false;
  std::map<int,pugi::xml_node> lanes;
  int nextLane = 0;
  for (auto lane : keys.children("KeyTrack")) {
    nextLane = std::max(nextLane,lane.attribute("Id").as_int()+1);
    lanes[lane.child("MidiKey").attribute("Value").as_int()] = lane;
    while (auto e = lane.child("Notes").child("MidiNoteEvent")) lane.child("Notes").remove_child(e);
  }
  for (auto e=lists.first_child(); e;) {
    auto next = e.next_sibling();
    if (e.attribute("NoteId")) lists.remove_child(e);
    e = next;
  }
  std::set<int64_t> ids;
  std::vector<const MidiNote*> ordered;
  for (auto& n : m.notes) ordered.push_back(&n);
  std::stable_sort(ordered.begin(),ordered.end(),[](auto a,auto b){return a->time < b->time;});
  int64_t next = gen.as_llong();
  for (auto* note : ordered) {
    auto& n = *note;
    if (n.noteId < 0 || n.noteId == INT64_MAX || !ids.insert(n.noteId).second) return false;
    next = std::max(next,n.noteId+1);
    auto& lane = lanes[n.key];
    if (!lane) {
      lane = keys.append_child("KeyTrack");
      lane.append_attribute("Id") = nextLane++;
      lane.append_child("Notes");
      lane.append_child("MidiKey").append_attribute("Value") = n.key;
    }
    auto src = node(n.sourceEvent);
    auto dest = lane.child("Notes");
    auto event = src ? dest.append_copy(src) : dest.append_child("MidiNoteEvent");
    auto attr = [&](const char* name) {
      auto a = event.attribute(name);
      return a ? a : event.append_attribute(name);
    };
    attr("NoteId").set_value(std::to_string(n.noteId).c_str());
    attr("Time").set_value(n.time,17);
    attr("Duration").set_value(n.duration,17);
    if (!src || src.attribute("Velocity").as_float(100)!=n.velocity) attr("Velocity").set_value(n.velocity,9);
    if (!src) {
      attr("VelocityDeviation") = 0;
      attr("OffVelocity") = n.offVelocity;
      attr("Probability") = n.probability;
      attr("IsEnabled") = n.enabled;
    } else {
      auto original = src.parent().parent().parent().parent();
      for (auto e : original.first_element_by_path("PerNoteEventStore/EventLists").children()) {
        if (e.attribute("NoteId").as_llong(-1)!=src.attribute("NoteId").as_llong(-2)) continue;
        if (!lists) return false;
        auto copy = lists.append_copy(e);
        copy.attribute("NoteId").set_value(std::to_string(n.noteId).c_str());
        if (copy.attribute("Id")) uniqueSiblingId(copy);
      }
    }
  }
  gen.set_value(std::to_string(next).c_str());
  for (auto& [key,lane] : lanes) if (!lane.child("Notes").first_child()) keys.remove_child(lane);
  return true;
}

void setClipTiming(pugi::xml_node n, const ClipTiming& t) {
  n.attribute("Time").set_value(num(t.start).c_str());
  setVal(n, "CurrentStart", num(t.start));
  setVal(n, "CurrentEnd", num(t.end));
  setVal(n, "Loop/LoopStart", num(t.loopStart));
  setVal(n, "Loop/LoopEnd", num(t.loopEnd));
  setVal(n, "Loop/StartRelative", num(t.startRelative));
  setVal(n, "Loop/LoopOn", t.loopOn ? "true" : "false");
  setVal(n, "Loop/OutMarker", num(t.loopEnd));
  setVal(n, "Loop/HiddenLoopStart", num(t.loopStart));
  setVal(n, "Loop/HiddenLoopEnd", num(t.loopEnd));
}

// A new arrangement MIDI clip in a track's sequencer, in time order among its clips.
pugi::xml_node writeNewMidiClip(pugi::xml_node trackXml, MidiClip& m) {
  pugi::xml_node events = trackXml.first_element_by_path("DeviceChain/MainSequencer/ClipTimeable/ArrangerAutomation/Events");
  if (!events) return {};
  static pugi::xml_document tmpl;
  if (!tmpl.first_child()) tmpl.load_string(kMidiClipTemplate);
  pugi::xml_node after;
  for (pugi::xml_node c : events.children())
    if (c.attribute("Time").as_double() <= m.t.start) after = c;
  pugi::xml_node n = after ? events.insert_copy_after(tmpl.first_child(), after) : events.prepend_copy(tmpl.first_child());
  uniqueSiblingId(n);
  setClipTiming(n, m.t);
  setVal(n, "Name", m.t.name);
  setVal(n, "Color", std::to_string(m.t.color));
  writeNotes(n, m);
  return n;
}

// Newly imported files are unwarped and use seconds for source offsets. Live 11
// audio and MIDI clips share the same header through TakeId.
pugi::xml_node writeImportedAudio(pugi::xml_node track, const AudioClip& c, double tempo) {
  auto events = track.first_element_by_path("DeviceChain/MainSequencer/Sample/ArrangerAutomation/Events");
  if (!events || c.warped || c.t.loopOn || c.path.empty() || c.fileFrames <= 0 || c.fileRate <= 0 ||
      c.pitchCoarse || c.pitchFine || ((c.fadeIn || c.fadeOut) && !c.edgesChanged) || !fs::is_regular_file(c.path)) return {};
  pugi::xml_document doc;
  doc.load_string(kMidiClipTemplate);
  auto clip = doc.first_child();
  clip.set_name("AudioClip");
  while (clip.last_child() && clip.last_child() != clip.child("TakeId")) clip.remove_child(clip.last_child());
  static constexpr char audio[] = R"(<SampleRef><FileRef>
<RelativePathType Value="1"/><RelativePath Value=""/><Path Value=""/><Type Value="1"/>
<LivePackName Value=""/><LivePackId Value=""/><OriginalFileSize Value="0"/><OriginalCrc Value="0"/>
</FileRef><LastModDate Value="0"/><SourceContext/><SampleUsageHint Value="0"/>
<DefaultDuration Value="0"/><DefaultSampleRate Value="0"/></SampleRef>
<Onsets><UserOnsets/><HasUserOnsets Value="false"/></Onsets>
<WarpMode Value="4"/><GranularityTones Value="30"/><GranularityTexture Value="65"/>
<FluctuationTexture Value="25"/><TransientResolution Value="6"/><TransientLoopMode Value="2"/>
<TransientEnvelope Value="100"/><ComplexProFormants Value="100"/><ComplexProEnvelope Value="128"/>
<Sync Value="true"/><HiQ Value="true"/><Fade Value="false"/><Fades>
<FadeInLength Value="0"/><FadeOutLength Value="0"/><ClipFadesAreInitialized Value="true"/>
<CrossfadeInState Value="0"/><FadeInCurveSkew Value="0"/><FadeInCurveSlope Value="0"/>
<FadeOutCurveSkew Value="0"/><FadeOutCurveSlope Value="0"/><IsDefaultFadeIn Value="true"/>
<IsDefaultFadeOut Value="true"/></Fades><PitchCoarse Value="0"/><PitchFine Value="0"/>
<SampleVolume Value="1"/><MarkerDensity Value="2"/><AutoWarpTolerance Value="4"/>
<WarpMarkers><WarpMarker Id="0" SecTime="0" BeatTime="0"/><WarpMarker Id="1" SecTime="1" BeatTime="2"/></WarpMarkers>
<SavedWarpMarkersForStretched/><MarkersGenerated Value="true"/><IsSongTempoMaster Value="false"/>)";
  if (!clip.append_buffer(audio, sizeof(audio)-1, pugi::parse_default | pugi::parse_fragment)) return {};
  auto marker = clip.child("WarpMarkers").last_child();
  marker.attribute("BeatTime").set_value(tempo/60., 17);
  setClipTiming(clip, c.t);
  setVal(clip, "ScrollerTimePreserver/RightTime", num(c.t.loopEnd));
  setVal(clip, "Color", std::to_string(c.t.color));
  setVal(clip, "Fade", c.fadesOn ? "true" : "false");
  pugi::xml_node before;
  for (auto other : events.children())
    if (other.attribute("Time").as_double() > c.t.start) { before = other; break; }
  auto result = before ? events.insert_copy_before(clip,before) : events.append_copy(clip);
  uniqueSiblingId(result);
  return result;
}

// A new track: a copy of a matching track in this Set (so its slots, sends and routing
// options match the Set), emptied of clips, devices and automation, with fresh ids, its
// own name, colour and mixer values, output to the Master.
pugi::xml_node writeNewTrack(pugi::xml_document& doc, Track& t, pugi::xml_node after, int64_t& next, std::string& why) {
  pugi::xml_node tracks = doc.first_element_by_path("Ableton/LiveSet/Tracks");
  bool audio = t.type == TrackType::Audio;
  pugi::xml_node tmpl = tracks.child(audio ? "AudioTrack" : "MidiTrack");
  if (!tmpl) { why = audio ? "no audio track template" : "the Set has no MIDI track to copy the structure from"; return {}; }
  pugi::xml_node n;
  if (after) n = tracks.insert_copy_after(tmpl, after);
  else n = tracks.prepend_copy(tmpl);
  int64_t mx = -1;
  for (pugi::xml_node c : tracks.children()) if (c != n) mx = std::max<int64_t>(mx, c.attribute("Id").as_llong(-1));
  n.attribute("Id").set_value(std::to_string(mx + 1).c_str());
  freshIds(n, next);
  setVal(n, "Name/EffectiveName", t.name);
  setVal(n, "Name/UserName", t.name);
  setVal(n, "Name/Annotation", "");
  setVal(n, "Name/MemorizedFirstClipName", "");
  setVal(n, "Color", std::to_string(t.color));
  setVal(n, "TrackGroupId", "-1");
  setVal(n, "LinkedTrackGroupId", "-1");
  setVal(n, "Freeze", "false");
  setVal(n, "SavedPlayingSlot", "-1");
  clearChildren(n.first_element_by_path("AutomationEnvelopes/Envelopes"));
  pugi::xml_node chain = n.child("DeviceChain");
  setVal(chain, "AudioOutputRouting/Target", "AudioOut/Master");
  setVal(chain, "AudioOutputRouting/UpperDisplayString", "Master");
  setVal(chain, "AudioOutputRouting/LowerDisplayString", "");
  clearChildren(chain.first_element_by_path("DeviceChain/Devices"));
  clearChildren(chain.first_element_by_path(audio ? "MainSequencer/Sample/ArrangerAutomation/Events"
                                                 : "MainSequencer/ClipTimeable/ArrangerAutomation/Events"));
  if (audio) {
    clearChildren(n.first_element_by_path("TakeLanes/TakeLanes"));
    setVal(chain, "MainSequencer/MonitoringEnum", "2");
    setVal(chain, "MainSequencer/Recorder/IsArmed", "false");
    setVal(n, "TrackDelay/Value", "0");
    setVal(chain, "Mixer/PanMode", "0");
  }
  clearChildren(chain.first_element_by_path("FreezeSequencer/Sample/ArrangerAutomation/Events"));
  for (const char* seq : {"MainSequencer/ClipSlotList", "FreezeSequencer/ClipSlotList"})
    for (pugi::xml_node slot : chain.first_element_by_path(seq).children("ClipSlot"))
      clearChildren(slot.first_element_by_path("ClipSlot/Value"));
  pugi::xml_node mixer = chain.child("Mixer");
  auto manual = [&](const char* path, const ParamPtr& p, const char* def) {
    setVal(mixer, path, p ? fmtValue(*p) : std::string(def));
  };
  manual("Volume/Manual", t.mixer.volume, "1");
  manual("Pan/Manual", t.mixer.pan, "0");
  setVal(mixer, "Speaker/Manual", !t.mixer.speaker || t.mixer.speaker->value > 0.5 ? "true" : "false");
  setVal(mixer, "SoloSink", "false");
  size_t r = 0;
  for (pugi::xml_node h : mixer.child("Sends").children("TrackSendHolder")) {
    double v = r < t.mixer.sends.size() && t.mixer.sends[r] ? t.mixer.sends[r]->value : 0.0003162277571;
    setVal(h, "Send/Manual", num(v));
    ++r;
  }
  // the model's mixer parameters now live in this element (automation can address them)
  auto bind = [&](ParamPtr& p, const char* path) {
    if (!p) return;
    pugi::xml_node e = mixer.first_element_by_path(path);
    if (!e) return;
    p->xml = e.internal_object();
    p->automationId = e.child("AutomationTarget").attribute("Id").as_llong(-1);
    p->loaded = p->value;
  };
  bind(t.mixer.volume, "Volume");
  bind(t.mixer.pan, "Pan");
  bind(t.mixer.speaker, "Speaker");
  bind(t.mixer.solo, "SoloSink");
  if (t.mixer.solo) setVal(mixer, "SoloSink", t.mixer.solo->value > .5 ? "true" : "false");
  r = 0;
  for (auto holder : mixer.child("Sends").children("TrackSendHolder")) {
    if (r < t.mixer.sends.size() && t.mixer.sends[r]) {
      auto& p = t.mixer.sends[r];
      auto send = holder.child("Send");
      p->xml = send.internal_object();
      p->automationId = send.child("AutomationTarget").attribute("Id").as_llong(-1);
      p->loaded = p->value;
    }
    ++r;
  }
  return n;
}

// Plugin parameters added in Easypants (to automate them): a PluginFloatParameter in the
// device's ParameterList, as Live 11 writes one, with a fresh automation target.
void writePluginParams(pugi::xml_node dev, Device& d, int64_t& next) {
  pugi::xml_node list = dev.child("ParameterList");
  if (!list) return;
  int visual = 0;
  for (pugi::xml_node c : list.children()) (void)c, ++visual;
  for (auto& p : d.params) {
    if (p->xml || p->path.rfind("Plugin/", 0) != 0) continue;
    pugi::xml_node e = list.append_child("PluginFloatParameter");
    e.append_attribute("Id") = "0";
    uniqueSiblingId(e);
    e.append_child("ParameterName").append_attribute("Value") = p->name.c_str();
    e.append_child("ParameterId").append_attribute("Value") = p->path.c_str() + 7;
    e.append_child("ParameterIdFlankBool").append_attribute("Value") = "false";
    e.append_child("VisualIndex").append_attribute("Value") = visual++;
    pugi::xml_node v = e.append_child("ParameterValue");
    v.append_child("LomId").append_attribute("Value") = "0";
    v.append_child("Manual").append_attribute("Value") = num(p->value).c_str();
    pugi::xml_node r = v.append_child("MidiControllerRange");
    r.append_child("Min").append_attribute("Value") = "0";
    r.append_child("Max").append_attribute("Value") = "1";
    int64_t at = next++, mt = next++;
    pugi::xml_node a = v.append_child("AutomationTarget");
    a.append_attribute("Id") = std::to_string(at).c_str();
    a.append_child("LockEnvelope").append_attribute("Value") = "0";
    pugi::xml_node m = v.append_child("ModulationTarget");
    m.append_attribute("Id") = std::to_string(mt).c_str();
    m.append_child("LockEnvelope").append_attribute("Value") = "0";
    for (const char* range : {"LastUserRange", "LastInternalRange"}) {
      pugi::xml_node lr = e.append_child(range);
      lr.append_child("First").append_attribute("Value") = "0";
      lr.append_child("Last").append_attribute("Value") = "1";
    }
    p->xml = v.internal_object();
    p->automationId = at;
    p->loaded = p->value;
  }
}

// A parameter's automation as the track's AutomationEnvelope (replacing any it had).
bool writeEnvelope(pugi::xml_node trackXml, const Param& p) {
  pugi::xml_node envs = trackXml.first_element_by_path("AutomationEnvelopes/Envelopes");
  if (!envs || p.automationId < 0) return false;
  pugi::xml_node env;
  for (pugi::xml_node e : envs.children("AutomationEnvelope"))
    if (e.first_element_by_path("EnvelopeTarget/PointeeId").attribute("Value").as_llong(-2) == p.automationId) env = e;
  if (!env) {
    env = envs.append_child("AutomationEnvelope");
    env.append_attribute("Id") = "0";
    uniqueSiblingId(env);
    env.append_child("EnvelopeTarget").append_child("PointeeId").append_attribute("Value") = std::to_string(p.automationId).c_str();
    pugi::xml_node a = env.append_child("Automation");
    a.append_child("Events");
    pugi::xml_node vs = a.append_child("AutomationTransformViewState");
    vs.append_child("IsTransformPending").append_attribute("Value") = "false";
    vs.append_child("TimeAndValueTransforms");
  }
  pugi::xml_node events = env.first_element_by_path("Automation/Events");
  clearChildren(events);
  const char* type = p.kind == ParamKind::Bool ? "BoolEvent" : p.kind == ParamKind::Enum || p.kind == ParamKind::Int ? "EnumEvent" : "FloatEvent";
  int id = 0;
  for (const AutoPoint& pt : p.automation) {
    pugi::xml_node e = events.append_child(type);
    e.append_attribute("Id") = id++;
    e.append_attribute("Time") = num(pt.time).c_str();
    if (p.kind == ParamKind::Bool) e.append_attribute("Value") = pt.value > 0.5 ? "true" : "false";
    else if (type[0] == 'E') e.append_attribute("Value") = std::to_string(std::llround(pt.value)).c_str();
    else e.append_attribute("Value") = num(pt.value).c_str();
    if (pt.curved && type[0] == 'F') {   // Live 11 Bezier segment to the next point
      e.append_attribute("CurveControl1X") = num(pt.c1x).c_str();
      e.append_attribute("CurveControl1Y") = num(pt.c1y).c_str();
      e.append_attribute("CurveControl2X") = num(pt.c2x).c_str();
      e.append_attribute("CurveControl2Y") = num(pt.c2y).c_str();
    }
  }
  return true;
}

// A copy of a loaded native device on another track (for example a gain control,
// envelope and all, on a new bass): the element copied with fresh ids, then each parameter of
// the copy bound to its element in the copy (same position as in the original), its value
// written and its automation target taken, so its envelope is written by the automation pass.
pugi::xml_node writeClonedDevice(pugi::xml_node devs, pugi::xml_node before, Device& d, int64_t& next) {
  pugi::xml_node src = node(d.cloneOf);
  if (!src || !devs) return {};
  pugi::xml_node n = before ? devs.insert_copy_before(src, before) : devs.append_copy(src);
  uniqueSiblingId(n);
  freshIds(n, next);
  auto bind = [&](Param* p) {
    if (!p || !p->cloneOf) return;
    std::vector<int> steps;   // child positions from the original device down to the parameter
    pugi::xml_node x = node(p->cloneOf);
    while (x && x != src) {
      int i = 0;
      for (pugi::xml_node s = x.previous_sibling(); s; s = s.previous_sibling()) ++i;
      steps.push_back(i);
      x = x.parent();
    }
    if (x != src) return;
    pugi::xml_node y = n;
    for (auto it = steps.rbegin(); it != steps.rend() && y; ++it) {
      y = y.first_child();
      for (int k = 0; k < *it && y; ++k) y = y.next_sibling();
    }
    if (!y) return;
    p->xml = y.internal_object();
    p->automationId = y.child("AutomationTarget").attribute("Id").as_llong(-1);
    if (pugi::xml_node man = y.child("Manual")) man.attribute("Value").set_value(fmtValue(*p).c_str());
    p->loaded = p->value;
  };
  bind(d.on.get());
  for (auto& p : d.params) bind(p.get());
  return n;
}

void collectParamsOf(Device& d, std::vector<Param*>& out) {
  for (auto& p : d.params) out.push_back(p.get());
  if (d.on) out.push_back(d.on.get());
  for (auto& c : d.chains)
    for (auto& dd : c->devices) collectParamsOf(*dd, out);
}

}  // namespace

namespace {

// The node in `copyRoot` at the place `srcNode` has under `srcRoot` (a copied subtree).
pugi::xml_node samePlace(pugi::xml_node srcRoot, pugi::xml_node copyRoot, pugi::xml_node srcNode) {
  std::vector<int> steps;
  pugi::xml_node x = srcNode;
  while (x && x != srcRoot) {
    int i = 0;
    for (pugi::xml_node s = x.previous_sibling(); s; s = s.previous_sibling()) ++i;
    steps.push_back(i);
    x = x.parent();
  }
  if (x != srcRoot) return {};
  pugi::xml_node y = copyRoot;
  for (auto it = steps.rbegin(); it != steps.rend() && y; ++it) {
    y = y.first_child();
    for (int k = 0; k < *it && y; ++k) y = y.next_sibling();
  }
  return y;
}

// Tracks copied in Easypants (a time edit's overflow lane): the source track's element copied
// after it with fresh ids and a track id no other track has; its clips, session clips and
// envelopes cleared (the clip and automation passes write the copy's own); every device and
// parameter of the copy bound to its element, so the later passes treat it as loaded.
void writeClonedTracks(LiveSet& set, int64_t& next, SaveReport& rep) {
  for (auto& t : set.tracks) {
    if (t->xml || !t->cloneOf) continue;
    pugi::xml_node src = node(t->cloneOf);
    if (!src || !src.parent()) { rep.notSaved.push_back("copied track '" + t->name + "' (its source is gone)"); continue; }
    pugi::xml_node n = src.parent().insert_copy_after(src, src);
    int64_t mx = -1;
    for (pugi::xml_node c : src.parent().children()) if (c != n) mx = std::max<int64_t>(mx, c.attribute("Id").as_llong(-1));
    n.attribute("Id").set_value(std::to_string(mx + 1).c_str());
    t->id = int(mx + 1);
    freshIds(n, next);
    std::function<void(Device&)> bindDevice = [&](Device& d) {
      if (d.cloneOf) {
        if (pugi::xml_node y = samePlace(src, n, node(d.cloneOf))) { d.xml = y.internal_object(); d.cloneOf = nullptr; }
      }
      for (auto& c : d.chains) for (auto& dd : c->devices) bindDevice(*dd);
    };
    for (auto& d : t->devices) bindDevice(*d);
    std::vector<Param*> ps;
    for (auto* p : {t->mixer.volume.get(), t->mixer.pan.get(), t->mixer.speaker.get(), t->mixer.solo.get()}) if (p) ps.push_back(p);
    for (auto& s2 : t->mixer.sends) ps.push_back(s2.get());
    for (auto& d : t->devices) collectParamsOf(*d, ps);
    std::function<void(Device&)> chainParams = [&](Device& d) {
      for (auto& c : d.chains) {
        for (auto* p : {c->volume.get(), c->pan.get(), c->speaker.get(), c->solo.get()}) if (p) ps.push_back(p);
        for (auto& dd : c->devices) chainParams(*dd);
      }
    };
    for (auto& d : t->devices) chainParams(*d);
    for (Param* p : ps) {
      if (!p->cloneOf) continue;
      pugi::xml_node y = samePlace(src, n, node(p->cloneOf));
      if (!y) continue;
      p->xml = y.internal_object();
      p->automationId = y.child("AutomationTarget").attribute("Id").as_llong(-1);
      p->cloneOf = nullptr;
    }
    setVal(n, "Name/EffectiveName", t->name);
    setVal(n, "Name/UserName", t->name);
    for (const char* path : {"DeviceChain/MainSequencer/Sample/ArrangerAutomation/Events", "DeviceChain/MainSequencer/ClipTimeable/ArrangerAutomation/Events",
                             "AutomationEnvelopes/Envelopes"})
      if (pugi::xml_node e = n.first_element_by_path(path)) clearChildren(e);
    if (pugi::xml_node slots = n.first_element_by_path("DeviceChain/MainSequencer/ClipSlotList"))
      for (pugi::xml_node cs : slots.children("ClipSlot"))
        if (pugi::xml_node v = cs.first_element_by_path("ClipSlot/Value")) clearChildren(v);
    t->xml = n.internal_object();
    rep.added++;
  }
}

bool writeSet(LiveSet& set, const std::string& path, const PluginStateFn& state, SaveReport& rep, std::string& err,
              const std::string& destination = {}) {
  auto& doc = *static_cast<pugi::xml_document*>(set.doc.get());
  {
    pugi::xml_node nid = doc.first_element_by_path("Ableton/LiveSet/NextPointeeId");
    int64_t nx = nid.attribute("Value").as_llong(0);
    writeClonedTracks(set, nx, rep);
    if (nid) nid.attribute("Value").set_value(std::to_string(nx).c_str());
  }

  // parameters
  for (Param* p : set.allParams()) {
    if (!p->xml || p->value == p->loaded) continue;
    pugi::xml_node n = node(p->xml);
    if (p->path == "Mixer/Solo") {   // <SoloSink Value=...> is a plain value, not a Manual
      n.attribute("Value").set_value(p->value > 0.5 ? "true" : "false");
    } else if (pugi::xml_node man = n.child("Manual")) {
      man.attribute("Value").set_value(fmtValue(*p).c_str());
    } else continue;
    rep.params++;
  }

  // devices: plugin states, removals
  std::vector<const Device*> devices;
  std::vector<Track*> tracks;
  for (auto& t : set.tracks) tracks.push_back(t.get());
  for (auto& t : set.returns) tracks.push_back(t.get());
  tracks.push_back(set.master.get());
  for (auto* t : tracks) collectDevices(t->devices, devices);
  pugi::xml_node nextId = doc.first_element_by_path("Ableton/LiveSet/NextPointeeId");
  int64_t next = nextId.attribute("Value").as_llong(0);
  // Added tracks are written before their devices and clips, after the track before them.
  {
    pugi::xml_node prev;
    for (auto& tp : set.tracks) {
      Track& t = *tp;
      if (!t.xml && !t.cloneOf && (t.type == TrackType::Midi || t.type == TrackType::Audio)) {
        std::string why;
        pugi::xml_node n = writeNewTrack(doc, t, prev, next, why);
        if (!n) { rep.notSaved.push_back("added track '" + t.name + "': " + why); continue; }
        t.xml = n.internal_object();
        set.loadedTracks.push_back(t.xml);
        rep.added++;
      }
      if (t.xml) prev = node(t.xml);
    }
  }
  // Added AU/VST3 devices on tracks: new elements, placed before the next loaded device.
  for (auto* t : tracks) {
    if (!t->xml && t->type != TrackType::Master) continue;
    pugi::xml_node tx = t->type == TrackType::Master && !t->xml ? doc.first_element_by_path("Ableton/LiveSet/MasterTrack") : node(t->xml);
    pugi::xml_node devs = tx.first_element_by_path("DeviceChain/DeviceChain/Devices");
    for (size_t i = 0; i < t->devices.size(); ++i) {
      Device& d = *t->devices[i];
      if (!d.xml && d.cloneOf && devs) {   // a copy of a loaded native device
        pugi::xml_node before;
        for (size_t j = i + 1; j < t->devices.size() && !before; ++j)
          if (t->devices[j]->xml) before = node(t->devices[j]->xml);
        if (pugi::xml_node n = writeClonedDevice(devs, before, d, next)) {
          d.xml = n.internal_object();
          set.loadedDevices.push_back(d.xml);
          rep.added++;
        }
        continue;
      }
      if (d.xml || (d.kind != DeviceKind::AU && d.kind != DeviceKind::VST3) || !devs) continue;
      std::vector<uint8_t> a, b;
      if (!(state && state(d, a, b) && !a.empty())) a = d.state;
      if (b.empty()) b = d.state2;
      if (a.empty()) continue;   // reported below
      pugi::xml_node before;
      for (size_t j = i + 1; j < t->devices.size() && !before; ++j)
        if (t->devices[j]->xml) before = node(t->devices[j]->xml);
      pugi::xml_node n = d.kind == DeviceKind::AU ? writeAddedAU(doc, devs, before, d, a, next)
                                                  : writeAddedVST3(devs, before, d, a, b, next);
      if (!n) continue;
      d.xml = n.internal_object();
      d.state = a;
      d.state2 = b;
      set.loadedDevices.push_back(d.xml);
      rep.added++;
    }
  }
  // plugin parameters added to devices (to be automated)
  for (auto* t : tracks)
    for (auto& d : t->devices)
      if (d->xml && (d->kind == DeviceKind::AU || d->kind == DeviceKind::VST3)) writePluginParams(node(d->xml), *d, next);
  std::set<void*> present;
  for (auto* d : devices) {
    if (!d->xml) { rep.notSaved.push_back("added device '" + d->displayName + "' (not written yet)"); continue; }
    present.insert(d->xml);
    if (!state || (d->kind != DeviceKind::AU && d->kind != DeviceKind::VST3)) continue;
    std::vector<uint8_t> a, b;
    if (!state(*d, a, b) || a.empty()) continue;
    pugi::xml_node dn = node(d->xml);
    if (d->kind == DeviceKind::AU) {
      pugi::xml_node buf = dn.first_element_by_path("PluginDesc/AuPluginInfo/Preset/AuPreset/Buffer");
      if (buf) { setText(buf, hexBlock(a, 12)); rep.states++; }
    } else {
      pugi::xml_node pr = dn.first_element_by_path("PluginDesc/Vst3PluginInfo/Preset/Vst3Preset");
      if (pr) {
        setText(pr.child("ProcessorState"), hexBlock(a, 12));
        if (!b.empty()) setText(pr.child("ControllerState"), hexBlock(b, 12));
        rep.states++;
      }
    }
  }
  // devices gone from the model: removed once each, outermost first (a removed rack takes the
  // devices in its chains with it; removing those again would touch freed nodes)
  {
    std::set<void*> gone;
    for (void* x : set.loadedDevices) if (!present.count(x)) gone.insert(x);
    std::vector<void*> outermost;
    for (void* x : gone) {
      bool inside = false;
      for (pugi::xml_node a = node(x).parent(); a && !inside; a = a.parent()) inside = gone.count(a.internal_object()) > 0;
      if (!inside) outermost.push_back(x);
    }
    for (void* x : outermost) {
      pugi::xml_node n = node(x);
      if (n.parent()) { n.parent().remove_child(n); rep.removed++; }
    }
  }

  // clips: moves and removals
  std::set<void*> clipsNow;
  for (auto* t : tracks) {
    // copies of loaded clips first, while the clips they copy are still in the document
    // a copied track takes its clips into its own sequencer (the source clip may be on another track)
    pugi::xml_node own;
    if (t->xml && (t->cloneOf || !destination.empty())) own = node(t->xml).first_element_by_path(t->type == TrackType::Midi ? "DeviceChain/MainSequencer/ClipTimeable/ArrangerAutomation/Events"
                                                                                           : "DeviceChain/MainSequencer/Sample/ArrangerAutomation/Events");
    auto cloneAdded = [&](ClipTiming& ct) {
      if (ct.xml || !ct.cloneOf) return;
      if (!destination.empty() && !own) return;
      ct.xml = writeClonedClip(ct.cloneOf, ct, own).internal_object();
      set.loadedClips.push_back(ct.xml);
      rep.added++;
    };
    auto relocate = [&](ClipTiming& ct) {
      if (destination.empty() || !ct.xml || !own || node(ct.xml).parent()==own) return;
      auto moved = own.append_move(node(ct.xml));
      if (moved) uniqueSiblingId(moved);
      else rep.notSaved.push_back("cannot move region between tracks");
    };
    for (auto& c : t->audioClips) {
      relocate(c.t);
      if (!c.t.xml && !c.t.cloneOf && t->xml && !t->frozen) {
        auto n = writeImportedAudio(node(t->xml), c, set.tempo);
        if (n) {
          c.t.xml = n.internal_object();
          c.fileChanged = true;
          set.loadedClips.push_back(c.t.xml);
          ++rep.added;
        }
      }
      bool fresh = !c.t.xml && c.t.cloneOf;
      cloneAdded(c.t);
      if (fresh && c.t.xml) {   // a cut piece: its own fades, not the original clip's edges
        pugi::xml_node n = node(c.t.xml);
        if (n.child("Fades")) {
          setVal(n, "Fades/FadeInLength", num(c.fadeIn));
          setVal(n, "Fades/FadeOutLength", num(c.fadeOut));
          setVal(n, "Fades/CrossfadeInState", std::to_string(c.crossfadeIn));
          setVal(n, "Fades/IsDefaultFadeIn", c.defaultFadeIn ? "true" : "false");
          setVal(n, "Fades/IsDefaultFadeOut", c.defaultFadeOut ? "true" : "false");
        }
        setVal(n, "Fade", c.fadesOn ? "true" : "false");
      }
    }
    for (auto& c : t->midiClips) { relocate(c.t); cloneAdded(c.t); }
    for (auto& c : t->midiClips) {
      if (!c.t.xml && !c.t.cloneOf && t->xml) {   // a MIDI clip made in Easypants
        pugi::xml_node n = writeNewMidiClip(node(t->xml), c);
        if (!n) continue;
        c.t.xml = n.internal_object();
        set.loadedClips.push_back(c.t.xml);
        if (!destination.empty() && !patchNotes(n,c)) {err="Cannot preserve new MIDI note identities";return false;}
        c.notesChanged = false;
        rep.added++;
      } else if (c.t.xml && c.notesChanged) {
        if (!destination.empty()) {
          if (!patchNotes(node(c.t.xml),c)) { err="Cannot preserve this region's note identities"; return false; }
        } else {
          writeNotes(node(c.t.xml), c);
          setClipTiming(node(c.t.xml), c.t);
        }
        c.notesChanged = false;
        rep.notesWritten++;
      }
    }
    for (auto& c : t->midiClips)
      if (!c.t.xml) rep.notSaved.push_back("added MIDI clip '" + c.t.name + "' on '" + t->name + "' (not written)");
    for (auto& c : t->audioClips) {
      if (!c.t.xml) { rep.notSaved.push_back("added clip '" + c.t.name + "' on '" + t->name + "' (not written yet)"); continue; }
      clipsNow.insert(c.t.xml);
      pugi::xml_node n = node(c.t.xml);
      writeClipAudio(n, c, destination.empty() ? path : destination);
      if (c.edgesChanged) {
        // Hidden loop markers and the original file's OutMarker are independent
        // of these non-looped edits. Leave them intact.
        setVal(n, "CurrentEnd", num(c.t.end));
        setVal(n, "Loop/LoopStart", num(c.t.loopStart));
        setVal(n, "Loop/LoopEnd", num(c.t.loopEnd));
        setVal(n, "Loop/StartRelative", num(c.t.startRelative));
        setVal(n, "Fade", c.fadesOn ? "true" : "false");
        setVal(n, "Fades/FadeInLength", num(c.fadeIn));
        setVal(n, "Fades/FadeOutLength", num(c.fadeOut));
        setVal(n, "Fades/ClipFadesAreInitialized", "true");
        setVal(n, "Fades/CrossfadeInState", std::to_string(c.crossfadeIn));
        setVal(n, "Fades/IsDefaultFadeIn", c.defaultFadeIn ? "true" : "false");
        setVal(n, "Fades/IsDefaultFadeOut", c.defaultFadeOut ? "true" : "false");
        c.edgesChanged = false;
      }
      double old = n.attribute("Time").as_double();
      if (std::fabs(old - c.t.start) > 1e-9) {
        n.attribute("Time").set_value(c.t.start, 17);
        setVal(n, "CurrentStart", num(c.t.start));
        setVal(n, "CurrentEnd", num(c.t.end));
        rep.clipsMoved++;
      }
    }
    for (auto& c : t->midiClips) if (c.t.xml) {
      clipsNow.insert(c.t.xml);
      auto clip = node(c.t.xml);
      if (!destination.empty()) {
        if (clip.child("CurrentEnd").attribute("Value").as_double()!=c.t.end)
          setVal(clip,"CurrentEnd",num(c.t.end));
        if (clip.first_element_by_path("Loop/StartRelative").attribute("Value").as_double()!=c.t.startRelative)
          setVal(clip,"Loop/StartRelative",num(c.t.startRelative));
        if (clip.first_element_by_path("Loop/LoopEnd").attribute("Value").as_double()!=c.t.loopEnd)
          setVal(clip,"Loop/LoopEnd",num(c.t.loopEnd));
      }
      if (std::fabs(clip.attribute("Time").as_double() - c.t.start) > 1e-9) {
        clip.attribute("Time").set_value(num(c.t.start).c_str());
        setVal(clip, "CurrentStart", num(c.t.start));
        setVal(clip, "CurrentEnd", num(c.t.end));
        ++rep.clipsMoved;
      }
    }
    for (auto& c : t->frozenClips) if (c.t.xml) clipsNow.insert(c.t.xml);
    // clip activator (Live's 0 key): written as the model has it
    for (auto* clips : {&t->audioClips})
      for (auto& c : *clips) if (c.t.xml) setVal(node(c.t.xml), "Disabled", c.t.disabled ? "true" : "false");
    for (auto& c : t->midiClips) if (c.t.xml) setVal(node(c.t.xml), "Disabled", c.t.disabled ? "true" : "false");
  }
  for (void* x : set.loadedClips)
    if (!clipsNow.count(x)) {
      pugi::xml_node n = node(x);
      if (n.parent()) { n.parent().remove_child(n); rep.removed++; }
    }

  if (!destination.empty()) for (auto* t : tracks) if (t->xml) {
    auto events = node(t->xml).first_element_by_path(t->type==TrackType::Midi ?
        "DeviceChain/MainSequencer/ClipTimeable/ArrangerAutomation/Events" :
        "DeviceChain/MainSequencer/Sample/ArrangerAutomation/Events");
    std::vector<pugi::xml_node> ordered;
    for (auto n : events.children()) if (n.attribute("Time")) ordered.push_back(n);
    auto earlier = [](auto a,auto b){return a.attribute("Time").as_double()<b.attribute("Time").as_double();};
    if (!std::is_sorted(ordered.begin(),ordered.end(),earlier)) {
      std::stable_sort(ordered.begin(),ordered.end(),earlier);
      for (auto n : ordered) events.append_move(n);
    }
  }

  // a loaded track renamed or re-routed in Easypants (the master Set's print track): name, group
  // and output written where the model differs from the document
  for (auto* t : tracks) {
    if (!t->xml || t->type == TrackType::Master) continue;
    pugi::xml_node n = node(t->xml);
    if (pugi::xml_node en = n.first_element_by_path("Name/EffectiveName"); en && t->name != en.attribute("Value").as_string()) {
      setVal(n, "Name/EffectiveName", t->name);
      setVal(n, "Name/UserName", t->name);
    }
    if (pugi::xml_node g = n.child("TrackGroupId"); g && g.attribute("Value").as_int(-1) != t->groupId)
      g.attribute("Value").set_value(std::to_string(t->groupId).c_str());
    if (pugi::xml_node o = n.first_element_by_path("DeviceChain/AudioOutputRouting/Target"); o && t->output != o.attribute("Value").as_string()) {
      o.attribute("Value").set_value(t->output.c_str());
      if (t->output == "AudioOut/Master") {
        setVal(n, "DeviceChain/AudioOutputRouting/UpperDisplayString", "Master");
        setVal(n, "DeviceChain/AudioOutputRouting/LowerDisplayString", "");
      }
    }
  }

  // tracks
  std::set<void*> tracksNow;
  for (auto* t : tracks) {
    if (t->xml) tracksNow.insert(t->xml);
    else if (t->type != TrackType::Master) rep.notSaved.push_back("added track '" + t->name + "' (not written yet)");
  }
  for (void* x : set.loadedTracks)
    if (!tracksNow.count(x)) {
      pugi::xml_node n = node(x);
      if (n.parent()) { n.parent().remove_child(n); rep.removed++; }
    }

  // automation written or changed in Easypants
  for (auto* t : tracks) {
    if (!t->xml && t->type != TrackType::Master) continue;
    pugi::xml_node tx = t->type == TrackType::Master && !t->xml ? doc.first_element_by_path("Ableton/LiveSet/MasterTrack") : node(t->xml);
    std::vector<Param*> ps;
    for (auto* p : {t->mixer.volume.get(), t->mixer.pan.get(), t->mixer.speaker.get()}) if (p) ps.push_back(p);
    if (t->type == TrackType::Master && t->mixer.tempo) ps.push_back(t->mixer.tempo.get());
    for (auto& s : t->mixer.sends) ps.push_back(s.get());
    for (auto& d : t->devices) collectParamsOf(*d, ps);
    for (Param* p : ps) {
      if (!p->automationChanged) continue;
      if (writeEnvelope(tx, *p)) { rep.envelopes++; p->automationChanged = false; }
      else rep.notSaved.push_back("automation of '" + p->name + "' on '" + t->name + "' (no automation target)");
    }
  }

  // locators (a time edit moves them): rewritten as the model has them
  if (set.locatorsChanged) {
    pugi::xml_node locs = doc.first_element_by_path("Ableton/LiveSet/Locators/Locators");
    if (locs) {
      clearChildren(locs);
      int id = 0;
      for (const Locator& l : set.locators) {
        pugi::xml_node x = locs.append_child("Locator");
        x.append_attribute("Id") = id++;
        x.append_child("LomId").append_attribute("Value") = "0";
        x.append_child("Time").append_attribute("Value") = num(l.time).c_str();
        x.append_child("Name").append_attribute("Value") = l.name.c_str();
        x.append_child("Annotation").append_attribute("Value") = "";
        x.append_child("IsSongStart").append_attribute("Value") = "false";
      }
    } else if (!set.locators.empty()) {
      rep.notSaved.push_back("locators (no Locators element in the Set)");
    }
    set.locatorsChanged = false;
  }

  if (nextId) nextId.attribute("Value").set_value(std::to_string(next).c_str());
  rep.idsRepaired = repairDeviceIds(doc.document_element());
  for (auto& r : repairPointees(doc.document_element())) rep.idsRepaired.push_back(r);

  if (!writeGz(doc, path, err)) return false;
  writeOrigin(set.path, path);
  return true;
}

}  // namespace

bool addGroups(const std::string& in, const std::string& out, const std::vector<GroupSpec>& groups, std::string& err) {
  std::vector<uint8_t> data;
  try { data = gunzipFile(in); } catch (const std::exception& e) { err = e.what(); return false; }
  pugi::xml_document doc;
  if (!doc.load_buffer(data.data(), data.size(), pugi::parse_default | pugi::parse_declaration)) { err = "cannot parse " + in; return false; }
  pugi::xml_node ls = doc.first_element_by_path("Ableton/LiveSet"), tracks = ls.child("Tracks");
  pugi::xml_node nextId = ls.child("NextPointeeId");
  if (!tracks || !nextId) { err = in + " is not a Live 11 Set"; return false; }
  int64_t next = nextId.attribute("Value").as_llong(0);
  size_t scenes = 0;
  for (pugi::xml_node s : ls.child("Scenes").children()) { (void)s; ++scenes; }
  size_t returns = 0;
  for (pugi::xml_node t : tracks.children("ReturnTrack")) { (void)t; ++returns; }
  pugi::xml_document tmpl;
  tmpl.load_string(kGroupTrackTemplate);
  pugi::xml_document send;
  send.load_string(kSendTemplate);

  for (const GroupSpec& g : groups) {
    std::vector<pugi::xml_node> members;
    for (pugi::xml_node t : tracks.children()) {
      std::string tag = t.name(), name = t.first_element_by_path("Name/EffectiveName").attribute("Value").as_string();
      if (std::find(g.members.begin(), g.members.end(), name) == g.members.end()) continue;
      if (tag != "AudioTrack" && tag != "MidiTrack") { err = "'" + name + "' is not an audio or MIDI track"; return false; }
      if (t.child("TrackGroupId").attribute("Value").as_int(-1) != -1) { err = "'" + name + "' is already in a group"; return false; }
      members.push_back(t);
    }
    for (const std::string& m : g.members)
      if (std::none_of(members.begin(), members.end(), [&](pugi::xml_node t) {
            return m == t.first_element_by_path("Name/EffectiveName").attribute("Value").as_string(); })) {
        err = "group '" + g.name + "': no track '" + m + "'";
        return false;
      }
    if (members.empty()) { err = "group '" + g.name + "' has no tracks"; return false; }

    int64_t id = -1;
    for (pugi::xml_node t : tracks.children()) id = std::max<int64_t>(id, t.attribute("Id").as_llong(-1));
    pugi::xml_node n = tracks.insert_copy_before(tmpl.first_child(), members.front());
    n.attribute("Id").set_value(std::to_string(id + 1).c_str());
    setVal(n, "Name/EffectiveName", g.name);
    setVal(n, "Name/UserName", g.name);
    setVal(n, "Color", g.color >= 0 ? std::to_string(g.color) : members.front().child("Color").attribute("Value").as_string("0"));
    pugi::xml_node slots = n.child("Slots");
    for (size_t i = 0; i < scenes; ++i) {
      pugi::xml_node s = slots.append_child("GroupTrackSlot");
      s.append_attribute("Id").set_value(std::to_string(i).c_str());
      s.append_child("LomId").append_attribute("Value").set_value("0");
    }
    pugi::xml_node sends = n.first_element_by_path("DeviceChain/Mixer/Sends");
    for (size_t i = 0; i < returns; ++i)
      sends.append_copy(send.first_child()).attribute("Id").set_value(std::to_string(i).c_str());
    freshIds(n, next);

    pugi::xml_node after = n;
    for (pugi::xml_node m : members) {
      pugi::xml_node moved = tracks.insert_move_after(m, after);
      setVal(moved, "TrackGroupId", std::to_string(id + 1));
      setVal(moved, "DeviceChain/AudioOutputRouting/Target", "AudioOut/GroupTrack");
      setVal(moved, "DeviceChain/AudioOutputRouting/UpperDisplayString", "Group");
      setVal(moved, "DeviceChain/AudioOutputRouting/LowerDisplayString", "");
      after = moved;
    }
  }
  nextId.attribute("Value").set_value(std::to_string(next).c_str());
  repairDeviceIds(doc.document_element());
  repairPointees(doc.document_element());
  if (!writeGz(doc, out, err)) return false;
  writeOrigin(in, out);
  return true;
}

bool saveSetAs(LiveSet& set, const std::string& path, const PluginStateFn& state, SaveReport& rep, std::string& err,
               const std::string& destination) {
  if (!set.doc) { err = "this Set was not loaded from a Live file (saving new Sets as .als is not built yet)"; return false; }
  std::error_code ec;
  if (!set.path.empty() && fs::exists(path, ec) && fs::equivalent(path, set.path, ec)) {
    err = "Save As does not overwrite the Set it was opened from; use Save";
    return false;
  }
  return writeSet(set, path, state, rep, err, destination);
}

bool saveSet(LiveSet& set, const PluginStateFn& state, SaveReport& rep, std::string& backup, std::string& err) {
  if (!set.doc) { err = "this Set was not loaded from a Live file (saving new Sets as .als is not built yet)"; return false; }
  if (set.path.empty()) { err = "this Set has no file yet; use Save As"; return false; }
  // the version on disk goes to Backup/<name> [YYYY-MM-DD HHMMSS].als first, as Live does
  std::error_code ec;
  fs::path p(set.path);
  if (fs::exists(p, ec)) {
    std::time_t now = std::time(nullptr);
    char stamp[32];
    std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H%M%S", std::localtime(&now));
    fs::path dir = p.parent_path() / "Backup";
    fs::create_directories(dir, ec);
    fs::path b = dir / (p.stem().string() + " [" + stamp + "]" + p.extension().string());
    for (int k = 2; fs::exists(b, ec); ++k) b = dir / (p.stem().string() + " [" + stamp + " " + std::to_string(k) + "]" + p.extension().string());
    fs::copy_file(p, b, ec);
    if (ec) { err = "cannot back up " + p.string() + ": " + ec.message() + " (not saved)"; return false; }
    backup = b.string();
  }
  return writeSet(set, set.path, state, rep, err);
}

std::vector<IdProblem> liveIdProblems(const std::string& path, std::string& err) {
  std::vector<uint8_t> data;
  try { data = gunzipFile(path); } catch (const std::exception& e) { err = e.what(); return {}; }
  pugi::xml_document doc;
  if (!doc.load_buffer(data.data(), data.size())) { err = path + " is not XML"; return {}; }
  return idProblems(doc.document_element(), 20);
}

}  // namespace tgp
