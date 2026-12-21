// Browser, plugin manager, log, audio settings.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <chrono>
#include <future>
#include <sstream>

#include "io/paths.h"
#include "devices/orbit.h"
#include "imgui_internal.h"
#include "ui/dialogs.h"
#include "ui/ui.h"

namespace fs = std::filesystem;

namespace tgp::ui {

static bool contains(const std::string& hay, const char* needle) {
  if (!needle || !*needle) return true;
  std::string h = hay, n = needle;
  std::transform(h.begin(), h.end(), h.begin(), ::tolower);
  std::transform(n.begin(), n.end(), n.begin(), ::tolower);
  return h.find(n) != std::string::npos;
}

// Every .als under the home folder that Spotlight knows (Backups and Trash excluded).
static std::vector<SetEntry> findSets() {
  std::string out;
  const char* home = getenv("HOME");
  runProcess({"/usr/bin/mdfind", "-onlyin", home ? home : "/", "kMDItemFSName == '*.als'"}, out, 30.0);
  std::stringstream ss(out);
  std::string line;
  std::vector<SetEntry> sets;
  while (std::getline(ss, line)) {
    if (line.find("/Backup/") != std::string::npos || line.find("/.Trash/") != std::string::npos) continue;
    fs::path p(line);
    sets.push_back({line, p.stem().string(), p.parent_path().filename().string(), "", 0, 0});
  }
  std::sort(sets.begin(), sets.end(), [](auto& a, auto& b) { return a.name < b.name; });
  return sets;
}

void startFindingSets(State& s) { s.setsFuture = std::async(std::launch::async, findSets); }

static PluginInfo* gSelectedPlugin = nullptr;

static void insertPlugin(State& s,const PluginInfo& info) {
  auto* t=s.track(s.selTrack);
  if(!t) return;
  if(!s.set->nativeProject) {
    s.edit([t,info]{t->devices.push_back(deviceForPlugin(info));});
  } else {
    auto chain=t->devices;
    auto dev=deviceForPlugin(info);
    if(dev->isInstrument) {
      if(t->type!=TrackType::Midi) {s.notify("Choose a MIDI track for an instrument");return;}
      std::erase_if(chain,[](auto& d){return d->isInstrument;});
      chain.insert(chain.begin(),dev);
    } else chain.push_back(dev);
    editLater(s,[&s,i=s.selTrack,chain=std::move(chain)]{return s.session.chain(i,chain);});
  }
  s.show(Panel::Devices);
  if(info.key()==dynamicEQKey) s.bottomHeight=std::max(s.bottomHeight,374.f);
}
static void heading(const char* text) {
  ImGui::Spacing();
  ImGui::PushFont(gFontSmall);
  ImGui::TextColored({.52f,.77f,.9f,1},"%s",text);
  ImGui::PopFont();
  ImGui::Spacing();
}
static void inspector(State& s) {
  const int index=s.selTrack;
  auto t=s.track(index);
  if(!t || !s.set->nativeProject) return;
  ImGui::PushID(t);
  ImGui::Spacing();ImGui::Separator();
  heading(index==s.song()->masterIndex?"MASTER":t->type==TrackType::Midi?"INSTRUMENT TRACK":"AUDIO TRACK");
  bool primary=index<s.song()->firstReturn;
  if(primary) {
    static char name[129];
    if(ImGui::GetActiveID()!=ImGui::GetID("##name")) std::snprintf(name,sizeof name,"%s",t->name.c_str());
    ImGui::SetNextItemWidth(-1);
    ImGui::InputText("##name",name,sizeof name,ImGuiInputTextFlags_EnterReturnsTrue);
    if(ImGui::IsItemDeactivatedAfterEdit() && t->name!=name)
      editLater(s,[&s,index,text=std::string(name),color=t->color]{return s.session.label(index,text,color);});
    if(ImGui::IsItemHovered()) ImGui::SetTooltip("Rename track");
    const float width=std::max(10.f,(ImGui::GetContentRegionAvail().x-9*4)/10);
    int x=0;
    for(int c:{0,29,2,3,20,7,21,8,10,11}) {
      ImGui::PushID(c);
      if(x++) ImGui::SameLine(0,4);
      auto pos=ImGui::GetCursorScreenPos();
      if(ImGui::InvisibleButton("colour",{width,21}) && c!=t->color)
        editLater(s,[&s,index,c,text=t->name]{return s.session.label(index,text,c);});
      auto draw=ImGui::GetWindowDrawList();
      draw->AddRectFilled({pos.x+1,pos.y+4},{pos.x+width-1,pos.y+17},liveColor(c),3);
      if(c==t->color || ImGui::IsItemHovered())
        draw->AddRect({pos.x,pos.y+2},{pos.x+width,pos.y+19},IM_COL32(235,248,255,255),4);
      ImGui::PopID();
    }
    ImGui::PushFont(gFontSmall);
    if(t->type==TrackType::Midi) {
      size_t notes=0;
      for(auto& c:t->midiClips) notes+=c.notes.size();
      ImGui::TextDisabled("%zu regions    /    %zu notes",t->midiClips.size(),notes);
    } else ImGui::TextDisabled("%zu audio regions",t->audioClips.size());
    ImGui::PopFont();
  }
  bool instrument=false;
  for(auto& d:t->devices) if(d->isInstrument) {
    instrument=true;
    if(d->className=="EasyPantsOrbit") {
      heading("ORBIT");
      drawOrbit(s,*d);
    } else ImGui::TextWrapped("%s",d->displayName.c_str());
  }
  if(t->type==TrackType::Midi && !instrument && ImGui::Button("Add Orbit",{-1,24})) {
    auto chain=t->devices;
    chain.insert(chain.begin(),orbitDevice(Voice::Keys));
    editLater(s,[&s,index,chain]{return s.session.chain(index,chain);});
  }
  ImGui::Spacing();
  if(ImGui::Button("Devices",{-1,24})) s.show(Panel::Devices);
  if(primary && s.song()->firstReturn>1) {
    if(ImGui::Button("Remove track",{-1,23})) ImGui::OpenPopup("Remove track?");
    if(ImGui::BeginPopupModal("Remove track?",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) {
      ImGui::Text("Remove %s and its regions?",t->name.c_str());
      ImGui::TextDisabled("Cmd+Z restores the track.");
      if(ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
      ImGui::SameLine();
      if(ImGui::Button("Remove")) {
        editLater(s,[&s,index]{return s.session.removeTrack(index);});
        ImGui::CloseCurrentPopup();
      }
      ImGui::EndPopup();
    }
  }
  ImGui::PopID();
  ImGui::Spacing();ImGui::Separator();
  heading("TRY THIS");
  if(t->type==TrackType::Midi)
    ImGui::TextWrapped("Double-click a lane to add a bar. Double-click in the piano roll to draw a note.");
  else if(primary)
    ImGui::TextWrapped("Drop a sound here. Drag the upper squares on its waveform to fade.");
  else ImGui::TextWrapped("Solo a track to hear it in isolation. Export a WAV when your mix is ready.");
  if(ImGui::Button("Studio chat",{-1,24})) s.openConstellation=s.openChat=true;
}

void drawBrowser(State& s) {
  if (ImGui::BeginTabBar("browsertabs")) {
    if (ImGui::BeginTabItem("Projects", nullptr, s.browserTab == 0 ? ImGuiTabItemFlags_SetSelected : 0)) {
      if (s.browserTab == 0) s.browserTab = -1;
      const float half=std::floor((ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x)/2);
      heading("PROJECT");
      if(ImGui::Button("New",{half,24})) s.requestBlank=true;
      ImGui::SameLine();
      if(ImGui::Button("Open...",{half,24})) s.openDialog=true;
      if(ImGui::Button("Save",{half,24})) s.saveDialog=true;
      ImGui::SameLine();
      if(ImGui::Button("Export WAV...",{half,24})) {s.exportDialog=true;s.exportLoop=false;}
      if(ImGui::Button("Import audio...",{-1,24})) s.importAt=s.engine.beat();
      if(ImGui::Button("+ Audio",{half,24})) addTrack(s,false);
      ImGui::SameLine();
      ImGui::BeginDisabled(!s.set || !s.set->nativeProject);
      if(ImGui::Button("+ Instrument",{half,24})) addTrack(s,true);
      ImGui::EndDisabled();
      inspector(s);
      ImGui::Spacing();ImGui::Separator();
      heading("LIBRARY");
      if(ImGui::Button("Night Ferry demo",{-1,24})) s.requestDemo=true;
      if (s.setsFuture.valid() && s.setsFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        s.sets = s.setsFuture.get();
      if (s.sets.empty()) {
        if (s.setsFuture.valid()) ImGui::TextDisabled("Finding your Sets...");
        else if (ImGui::Button("Find Live Sets with Spotlight",{-1,24})) startFindingSets(s);
      }
      if (!s.sets.empty()) {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##sf", "search Sets", s.setFilter, sizeof s.setFilter);
        ImGui::BeginChild("setlist");
        ImGuiListClipper clip;
        std::vector<int> idx;
        for (int i = 0; i < int(s.sets.size()); ++i)
          if (contains(s.sets[size_t(i)].name + " " + s.sets[size_t(i)].folder, s.setFilter)) idx.push_back(i);
        clip.Begin(int(idx.size()));
        while (clip.Step())
          for (int k = clip.DisplayStart; k < clip.DisplayEnd; ++k) {
            auto& e = s.sets[size_t(idx[size_t(k)])];
            ImGui::PushID(idx[size_t(k)]);
            bool cur = e.path == s.setPath;
            if (ImGui::Selectable(e.name.c_str(), cur, ImGuiSelectableFlags_AllowDoubleClick) && ImGui::IsMouseDoubleClicked(0))
              s.pendingOpen = e.path;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\ndouble-click to open (read-only: Easypants never writes to it)", e.path.c_str());
            ImGui::PushFont(gFontSmall);
            ImGui::TextDisabled("   %s", e.folder.c_str());
            ImGui::PopFont();
            ImGui::PopID();
          }
        ImGui::EndChild();
      }
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Plugins", nullptr, s.browserTab == 1 ? ImGuiTabItemFlags_SetSelected : 0)) {
      if (s.browserTab == 1) s.browserTab = -1;
      if(ImGui::Button("Add Dynamic EQ Pro",{-1,26})) {
        PluginInfo info;
        if(PluginHost::get().findDynamicEQ(info)) insertPlugin(s,info);
        else s.notify("Dynamic EQ Pro is an optional download. Install the VST3, then try again.");
      }
      if (!PluginHost::get().scanned()) {
        ImGui::TextWrapped("If installed, add it to the selected track without a full scan.");
        ImGui::Separator();
        ImGui::TextWrapped("List Audio Units and known effects. Choose which new VST3 and CLAP plug-ins to scan.");
        if(ImGui::Button("Find plug-ins")) s.scanRequested=s.showPluginManager=true;
        ImGui::EndTabItem();
        ImGui::EndTabBar();
        return;
      }
      if(!PluginHost::get().pending().empty() && ImGui::Button("Review unscanned plug-ins",{-1,24})) s.showPluginManager=true;
      ImGui::SetNextItemWidth(-1);
      ImGui::InputTextWithHint("##pf", "search plugins", s.pluginFilter, sizeof s.pluginFilter);
      static std::vector<PluginInfo> list;
      static unsigned version = 0;
      if (version != PluginHost::get().generation()) { gSelectedPlugin=nullptr; list = PluginHost::get().list(); version = PluginHost::get().generation(); }
      ImGui::BeginChild("pluglist", ImVec2(0, -54));
      std::vector<int> idx;
      for (int i = 0; i < int(list.size()); ++i)
        if (contains(list[size_t(i)].vendor + " " + list[size_t(i)].name + " " + list[size_t(i)].format, s.pluginFilter)) idx.push_back(i);
      ImGuiListClipper clip;
      clip.Begin(int(idx.size()));
      while (clip.Step())
        for (int k = clip.DisplayStart; k < clip.DisplayEnd; ++k) {
          PluginInfo& p = list[size_t(idx[size_t(k)])];
          ImGui::PushID(idx[size_t(k)]);
          char label[256];
          std::snprintf(label, sizeof label, "%-4s  %s", p.format.c_str(), p.name.c_str());
          if (ImGui::Selectable(label, gSelectedPlugin == &p, ImGuiSelectableFlags_AllowDoubleClick)) {
            gSelectedPlugin = &p;
            if (ImGui::IsMouseDoubleClicked(0) && s.selTrack >= 0) {
              insertPlugin(s,p);
            }
          }
          if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s %s %s\n%s%s\ndouble-click: insert on the selected track", p.vendor.c_str(), p.name.c_str(),
                              p.version.c_str(), p.category.c_str(), p.arm64 ? "" : "  (Intel-only: runs via Rosetta)");
          ImGui::PopID();
        }
      ImGui::EndChild();
      ImGui::BeginDisabled(!gSelectedPlugin);
      if (ImGui::Button("Insert on track") && gSelectedPlugin && s.selTrack >= 0) {
        insertPlugin(s,*gSelectedPlugin);
      }
      ImGui::SameLine();
      if (ImGui::Button("Test") && gSelectedPlugin) s.testQueue.push_back(*gSelectedPlugin);
      ImGui::EndDisabled();
      ImGui::SameLine();
      if (ImGui::Button("Manager...")) s.showPluginManager = true;
      ImGui::TextDisabled("%zu plugins", list.size());
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
  }
}

void runPluginTests(State& s) {
  // one test per frame, never two at once (UAD DSP), and never while a test window is busy
  if (s.testQueue.empty()) return;
  PluginInfo info = s.testQueue.front();
  s.testQueue.pop_front();
  const Device* saved = nullptr;
  std::vector<const Device*> found;
  if (s.set) {
    for (auto& t : s.set->tracks) findPluginStates(t->devices, info, found);
    for (auto& t : s.set->returns) findPluginStates(t->devices, info, found);
    findPluginStates(s.set->master->devices, info, found);
    if (!found.empty()) saved = found.front();
  }
  TestResult r = testPlugin(info, saved, false);
  s.testResults.push_back({info, r});
  s.message("Plugin test " + info.name + ": " + r.verdict + (r.detail.empty() ? "" : " - " + r.detail));
}

void drawPluginManager(State& s) {
  if (!s.showPluginManager) return;
  ImGui::SetNextWindowSize(ImVec2(1000, 600), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Plugin Manager", &s.showPluginManager)) { ImGui::End(); return; }
  auto& host=PluginHost::get();
  auto skip=[&](std::string name,bool disabled) {
    if(!host.setSkipped(name,disabled)) {s.notify("Could not save the plug-in preference.");return;}
    s.testQueue.clear();
    s.requestedBundles.clear();
    s.scanRequested=true;
    s.notify(disabled?"Skipped on future loads. Current instances stay open until you close this project.":
                      "Allowed again. Scan if needed, then reopen the project.");
  };
  if(ImGui::Button(host.scanned()?"Refresh list":"Find plug-ins")) s.scanRequested=true;
  ImGui::SameLine();
  ImGui::TextDisabled("New or failed VST3 and CLAP plug-ins only run when you select them.");
  static char filter[128] = "";
  static bool onlyFailed = false;
  ImGui::SetNextItemWidth(260);
  ImGui::InputTextWithHint("##mf", "filter (vendor, name, format)", filter, sizeof filter);
  ImGui::SameLine();
  ImGui::Checkbox("problems only", &onlyFailed);
  auto list = PluginHost::get().list();
  std::vector<const PluginInfo*> shown;
  std::map<std::string, const TestResult*> results;
  for (auto& [pi, r] : s.testResults) results[pi.key()] = &r;
  for (auto& p : list) {
    if (!contains(p.vendor + " " + p.name + " " + p.format, filter)) continue;
    auto it = results.find(p.key());
    if (onlyFailed && (it == results.end() || it->second->verdict == "PASS") && p.arm64) continue;
    shown.push_back(&p);
  }
  ImGui::SameLine();
  if (ImGui::Button("Test all shown (one at a time)")) for (auto* p : shown) s.testQueue.push_back(*p);
  ImGui::SameLine();
  if (!s.testQueue.empty()) {
    ImGui::TextColored(ImVec4(1, 0.75f, 0.3f, 1), "%zu queued", s.testQueue.size());
    ImGui::SameLine();
    if (ImGui::SmallButton("Cancel")) s.testQueue.clear();
  }
  ImGui::SameLine();
  ImGui::TextDisabled("%zu shown of %zu", shown.size(), list.size());
  auto skipped=host.skipped();
  if(!skipped.empty() && ImGui::CollapsingHeader("Skipped on this Mac",ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::TextWrapped("Matching names stay closed across formats, including when you reopen projects. Existing instances are unchanged.");
    ImGui::BeginChild("Skipped",ImVec2(0,std::min(106.f,10.f+float(skipped.size())*ImGui::GetFrameHeightWithSpacing())),ImGuiChildFlags_Borders);
    for(auto& name:skipped) {
      if(!contains(name,filter)) continue;
      ImGui::PushID(name.c_str());
      if(ImGui::SmallButton("Allow")) skip(name,false);
      ImGui::SameLine(75);
      ImGui::TextUnformatted(name.c_str());
      ImGui::PopID();
    }
    ImGui::EndChild();
  }
  if(!host.pending().empty() && ImGui::CollapsingHeader("Choose plug-ins to scan",ImGuiTreeNodeFlags_DefaultOpen)) {
    ImGui::TextWrapped("Scanning can open a licence window. Skip keeps matching names closed across formats. Reopen your project after scanning.");
    ImGui::BeginChild("Pending",ImVec2(0,std::min(180.f,ImGui::GetContentRegionAvail().y*.45f)),ImGuiChildFlags_Borders);
    for(auto& item:host.pending()) {
      auto name=fs::path(item.path).filename().string();
      if(!contains(item.format+" "+name,filter) || (onlyFailed && !item.failed)) continue;
      ImGui::PushID(item.path.c_str());
      if(ImGui::SmallButton(item.failed?"Retry":"Scan")) {s.requestedBundles.insert(item.path);s.scanRequested=true;}
      ImGui::SameLine(66);
      if(ImGui::SmallButton("Skip")) skip(fs::path(item.path).stem().string(),true);
      ImGui::SameLine(124);
      ImGui::TextUnformatted(name.c_str());
      if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s",item.path.c_str());
      if(item.failed) {ImGui::SameLine();ImGui::TextDisabled("Previous scan failed");}
      ImGui::PopID();
    }
    ImGui::EndChild();
  }
  if (ImGui::BeginTable("plugs", 8, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Format", ImGuiTableColumnFlags_WidthFixed, 50);
    ImGui::TableSetupColumn("Vendor", ImGuiTableColumnFlags_WidthFixed, 150);
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthFixed, 230);
    ImGui::TableSetupColumn("Arch", ImGuiTableColumnFlags_WidthFixed, 90);
    ImGui::TableSetupColumn("Result", ImGuiTableColumnFlags_WidthFixed, 50);
    ImGui::TableSetupColumn("Load / latency", ImGuiTableColumnFlags_WidthFixed, 110);
    ImGui::TableSetupColumn("Detail", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Actions", ImGuiTableColumnFlags_WidthFixed, 96);
    ImGui::TableHeadersRow();
    ImGuiListClipper clip;
    clip.Begin(int(shown.size()));
    while (clip.Step())
      for (int k = clip.DisplayStart; k < clip.DisplayEnd; ++k) {
        const PluginInfo& p = *shown[size_t(k)];
        ImGui::PushID(k);
        ImGui::TableNextRow();
        ImGui::TableNextColumn(); ImGui::TextUnformatted(p.format.c_str());
        ImGui::TableNextColumn(); ImGui::TextUnformatted(p.vendor.c_str());
        ImGui::TableNextColumn(); ImGui::TextUnformatted(p.name.c_str());
        ImGui::TableNextColumn();
        if (p.arm64) ImGui::TextUnformatted(p.x86_64 ? "universal" : "arm64");
        else ImGui::TextColored(ImVec4(0.6f, 0.8f, 1, 1), p.format == "AU" ? "Intel (Rosetta)" : "Intel only");
        auto it = results.find(p.key());
        ImGui::TableNextColumn();
        if (it != results.end()) {
          const TestResult& r = *it->second;
          ImVec4 c = r.verdict == "PASS" ? ImVec4(0.4f, 0.9f, 0.4f, 1) : r.verdict == "WARN" ? ImVec4(1, 0.75f, 0.3f, 1) : ImVec4(1, 0.4f, 0.35f, 1);
          ImGui::TextColored(c, "%s", r.verdict.c_str());
          ImGui::TableNextColumn(); ImGui::Text("%.0f ms / %d", r.instantiateMs, r.latency);
          ImGui::TableNextColumn(); ImGui::TextUnformatted(r.detail.c_str());
        } else {
          ImGui::TableNextColumn();
          ImGui::TableNextColumn();
          if (!p.arm64 && p.format != "AU") ImGui::TextDisabled("needs a Rosetta host process (not built yet)");
        }
        ImGui::TableNextColumn();
        if (ImGui::SmallButton("Test")) s.testQueue.push_back(p);
        ImGui::SameLine();
        if (ImGui::SmallButton("Skip")) skip(p.name,true);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Do not load matching names in any format on this Mac. Reopen the project for this to take effect.");
        ImGui::PopID();
      }
    ImGui::EndTable();
  }
  ImGui::End();
}

void drawLog(State& s) {
  if (!s.showLog) return;
  ImGui::SetNextWindowSize(ImVec2(760, 420), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Log", &s.showLog)) { ImGui::End(); return; }
  if (Song* sg = s.song()) {
    ImGui::TextDisabled("Set: %zu notes from loading", sg->log.size() + sg->set->warnings.size());
    for (auto& l : sg->log) ImGui::TextWrapped("%s", l.c_str());
    for (auto& l : sg->set->warnings) ImGui::TextWrapped("%s", l.c_str());
    ImGui::Separator();
  }
  for (auto& l : s.log) ImGui::TextWrapped("%s", l.c_str());
  ImGui::End();
}

void drawAudioSettings(State& s) {
  if (!s.showAudio) return;
  ImGui::SetNextWindowSize(ImVec2(520, 260), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Audio", &s.showAudio)) { ImGui::End(); return; }
  static std::vector<AudioDeviceInfo> devs;
  static int sel = -1, rateSel = 0, bufSel = -1;
  if (devs.empty() || ImGui::Button("Refresh")) {
    devs = AudioIO::list();
    sel = -1;
    for (int i = 0; i < int(devs.size()); ++i) if (devs[size_t(i)].uid == s.engine.io().uid()) sel = i;
  }
  const char* cur = sel >= 0 ? devs[size_t(sel)].name.c_str() : "(none)";
  if (ImGui::BeginCombo("Output device", cur)) {
    for (int i = 0; i < int(devs.size()); ++i)
      if (ImGui::Selectable(devs[size_t(i)].name.c_str(), i == sel)) sel = i;
    ImGui::EndCombo();
  }
  std::vector<std::string> rates = {"Keep the device's current rate"};
  if (sel >= 0) for (double r : devs[size_t(sel)].rates) rates.push_back(std::to_string(int(r)) + " Hz");
  if (ImGui::BeginCombo("Sample rate", rates[size_t(std::min<int>(rateSel, int(rates.size()) - 1))].c_str())) {
    for (int i = 0; i < int(rates.size()); ++i) if (ImGui::Selectable(rates[size_t(i)].c_str(), i == rateSel)) rateSel = i;
    ImGui::EndCombo();
  }
  const int bufs[] = {64, 128, 256, 512, 1024, 2048};
  std::string bl = bufSel < 0 ? "Keep current (" + std::to_string(s.engine.io().bufferFrames()) + ")" : std::to_string(bufs[bufSel]);
  if (ImGui::BeginCombo("Buffer size", bl.c_str())) {
    if (ImGui::Selectable("Keep current", bufSel < 0)) bufSel = -1;
    for (int i = 0; i < 6; ++i) if (ImGui::Selectable(std::to_string(bufs[i]).c_str(), i == bufSel)) bufSel = i;
    ImGui::EndCombo();
  }
  ImGui::TextDisabled("Changing the rate changes it on the device itself (e.g. the Apollo / UA Console).");
  if (ImGui::Button("Apply") && sel >= 0) {
    double rate = rateSel > 0 ? devs[size_t(sel)].rates[size_t(rateSel - 1)] : 0;
    std::string err;
    if (!s.engine.openDevice(devs[size_t(sel)].uid, rate, bufSel >= 0 ? bufs[bufSel] : 0, err)) s.message("Audio device: " + err);
    else s.message("Audio: " + s.engine.io().name() + " at " + std::to_string(int(s.engine.io().rate())) + " Hz");
  }
  ImGui::End();
}

}  // namespace tgp::ui
