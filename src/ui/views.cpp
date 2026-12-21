// Transport bar, Mixer and Device views.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "devices/devices.h"
#include "devices/orbit.h"
#include "imgui_internal.h"
#include "ui/ui.h"

namespace tgp::ui {

// ---- transport ----------------------------------------------------------------------------
void drawTransport(State& s) {
  Song* sg = s.song();
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{7,4});
  const float width=ImGui::GetContentRegionAvail().x;
  auto button=[](const char* text,float w,bool on,ImU32 color) {
    ImGui::PushStyleColor(ImGuiCol_Button,on?color:IM_COL32(42,55,76,255));
    ImGui::PushStyleColor(ImGuiCol_Text,on?IM_COL32(8,23,36,255):IM_COL32(211,228,248,255));
    bool clicked=ImGui::Button(text,{w,29});
    ImGui::PopStyleColor(2);
    return clicked;
  };
  if(button("Constellation",107,false,0)) s.openConstellation=true;
  if(ImGui::IsItemHovered()) ImGui::SetTooltip("Show Constellation and Studio chat   Cmd+2");
  ImGui::SameLine();
  bool playing=s.engine.playing();
  if(button(playing?"Pause":"Play",63,playing,IM_COL32(97,233,202,255))) {
    if(playing) s.engine.stop();else s.engine.play();
  }
  ImGui::SameLine();
  if(button("Stop",56,false,0)) {
    if(!playing) s.engine.locate(0);
    s.engine.stop();
  }
  if(ImGui::IsItemHovered()) ImGui::SetTooltip("Stop twice to return to the beginning");
  ImGui::SameLine();
  if(button("Loop",57,s.engine.loopOn(),IM_COL32(255,194,88,255)))
    s.engine.setLoop(!s.engine.loopOn(),s.engine.loopStart(),s.engine.loopEnd());
  if(ImGui::IsItemHovered()) ImGui::SetTooltip("Shift-drag the ruler or select regions and press Cmd+L");
  if(sg) {
    double b=playing?s.engine.audibleBeat():s.engine.beat();
    ImGui::SameLine(0,15);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{10,7});
    if(s.set->nativeProject) {
      static float tempo;
      if(ImGui::GetActiveID()!=ImGui::GetID("##bpm")) tempo=float(s.set->tempo);
      ImGui::SetNextItemWidth(106);
      ImGui::BeginDisabled(s.session.busy());
      ImGui::DragFloat("##bpm",&tempo,.1f,40.f,240.f,"%.2f BPM",ImGuiSliderFlags_AlwaysClamp);
      if(ImGui::IsItemDeactivatedAfterEdit()) editLater(s,[&s,bpm=tempo]{return s.session.tempo(bpm);});
      if(ImGui::IsItemHovered()) ImGui::SetTooltip("Drag to change tempo. Cmd-click to enter a value.\nTurn on Follow tempo in the audio editor to keep loops in sync.");
      ImGui::EndDisabled();
    } else ImGui::Text("%.2f BPM%s",sg->tempo->tempoAt(b),sg->tempo->constant()?"":" (auto)");
    ImGui::PopStyleVar();
    ImGui::SameLine(0,14);
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%d / %d",sg->set->sigNum,sg->set->sigDen);
    ImGui::SameLine(0,16);
    ImGui::PushFont(gFontBold);
    ImGui::TextColored({.44f,.9f,1,1},"%s",beatsToBBS(b,sg->set->sigNum,sg->set->sigDen).c_str());
    ImGui::PopFont();
    ImGui::SameLine();
    ImGui::TextDisabled("%s",secondsToClock(sg->tempo->seconds(b)).c_str());
    if(width>1020) {
      ImGui::SameLine(0,15);
      ImGui::TextDisabled("Loop %s - %s", beatsToBBS(s.engine.loopStart(), sg->set->sigNum, sg->set->sigDen).c_str(),
                        beatsToBBS(s.engine.loopEnd(), sg->set->sigNum, sg->set->sigDen).c_str());
    }
  }
  float chip=width>1200?150:91;
  ImGui::SameLine(std::max(width-chip-84,ImGui::GetItemRectMax().x-ImGui::GetWindowPos().x+6));
  if(sg && sg->clipsReady()<sg->clipsTotal()) ImGui::TextColored({1,.77f,.36f,1},"%d / %d",sg->clipsReady(),sg->clipsTotal());
  else ImGui::TextDisabled("CPU %2.0f%%",s.engine.cpuLoad()*100);
  ImGui::SameLine(std::max(width-chip,ImGui::GetItemRectMax().x-ImGui::GetWindowPos().x+6));
  char label[64];
  if(s.engine.io().running()) {
    if(width>1200) std::snprintf(label,sizeof label,"%.1f kHz   /   %d smp",s.engine.io().rate()/1000,s.engine.io().bufferFrames());
    else std::snprintf(label,sizeof label,"%.1f kHz",s.engine.io().rate()/1000);
  } else std::snprintf(label,sizeof label,"No output");
  if(button(label,chip,!s.engine.io().running() || s.engine.overloads()>0,IM_COL32(255,153,102,255))) s.showAudio=true;
  if(ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nLatency compensation %d samples   /   %d overloads\nClick for audio settings",s.engine.io().name().c_str(),sg?sg->totalLatency:0,int(s.engine.overloads()));
  ImGui::PopStyleVar();
}

// ---- mixer ------------------------------------------------------------------------------
static void strip(State& s, int i, float height) {
  Song* sg = s.song();
  RtTrack& rt = *sg->tracks[size_t(i)];
  Track& t = *rt.model;
  const float w = 84;
  ImGui::PushID(i);
  ImGui::BeginGroup();
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImDrawList* dl = ImGui::GetWindowDrawList();
  bool sel = s.selTrack == i;
  ImU32 col = i == sg->masterIndex ? IM_COL32(150, 150, 150, 255) : liveColor(t.color);
  dl->AddRectFilled({p.x-2,p.y},{p.x+w+2,p.y+height},sel?IM_COL32(36,55,74,230):IM_COL32(25,36,52,220),5);
  dl->AddRectFilled(p, ImVec2(p.x + w, p.y + 20), sel ? shade(col, 1.0f) : shade(col, 0.75f), 2);
  dl->PushClipRect(p, ImVec2(p.x + w - 2, p.y + 20), true);
  ImGui::PushFont(gFontSmall);
  dl->AddText(ImVec2(p.x + 4, p.y + 3), IM_COL32(15, 15, 15, 255), t.name.c_str());
  ImGui::PopFont();
  dl->PopClipRect();
  ImGui::InvisibleButton("hdr", ImVec2(w, 20));
  if (ImGui::IsItemClicked()) s.session.select(i);
  if (sel && s.revealTrack) { ImGui::SetScrollHereX(.5f); s.revealTrack = false; }
  // sends
  if (i < sg->firstReturn) {
    int k = 0;
    for (auto& sp : t.mixer.sends) {
      if (k % 2) ImGui::SameLine(0, 6);
      char lab[8];
      std::snprintf(lab, sizeof lab, "%c", char('A' + k));
      mixerWidget(s, i, sp, [&] { return knob(lab, *sp, 12, lab, false); });
      ++k;
    }
  } else {
    ImGui::Dummy(ImVec2(w, 4));
  }
  // pan
  if (t.mixer.pan) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + w / 2 - 16);
    mixerWidget(s, i, t.mixer.pan, [&] { return knob("pan", *t.mixer.pan, 14, "Pan", true); });
  }
  // fader + meter
  float peakL = t.peakL.exchange(0.f), peakR = t.peakR.exchange(0.f);
  static std::vector<float> holdL,holdR;
  if(holdL.size()!=sg->tracks.size()) {
    holdL.assign(sg->tracks.size(),0.f);holdR.assign(sg->tracks.size(),0.f);
  }
  holdL[size_t(i)] = std::max(peakL, holdL[size_t(i)] * 0.92f);
  holdR[size_t(i)] = std::max(peakR, holdR[size_t(i)] * 0.92f);
  float fh = std::max(60.f, height - (ImGui::GetCursorScreenPos().y - p.y) - 52.f);
  if (t.mixer.volume) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX()+14);
    mixerWidget(s, i, t.mixer.volume, [&] { return faderDb("vol", *t.mixer.volume, ImVec2(26, fh)); });
    ImGui::SameLine(0, 6);
    meter(holdL[size_t(i)], holdR[size_t(i)], ImVec2(20, fh));
    ImGui::PushFont(gFontSmall);
    double db = ampToDb(t.mixer.volume->live.load());
    ImGui::SetCursorPosX(ImGui::GetCursorPosX()+21);
    ImGui::Text("%s%.1f dB", db > 0 ? "+" : "", db < -69.9 ? -INFINITY : db);
    ImGui::PopFont();
  }
  // activator / solo
  char num[8];
  if (i == sg->masterIndex) std::snprintf(num, sizeof num, "Master");
  else if (i >= sg->firstReturn) std::snprintf(num, sizeof num, "%c", char('A' + i - sg->firstReturn));
  else std::snprintf(num, sizeof num, "%d", i + 1);
  if (i != sg->masterIndex) {
    mixerWidget(s, i, t.mixer.speaker, [&] { return toggle(num, t.mixer.speaker.get(), IM_COL32(103, 218, 240, 255), ImVec2(38, 20)); });
    if (i < sg->firstReturn) {
      ImGui::SameLine(0, 4);
      mixerWidget(s, i, t.mixer.solo, [&] { return toggle("S", t.mixer.solo.get(), IM_COL32(80, 150, 255, 255), ImVec2(38, 20)); });
    }
  } else {
    ImGui::TextDisabled("Master");
  }
  ImGui::EndGroup();
  ImGui::PopID();
  ImGui::SameLine(0, 10);
}

void drawMixer(State& s) {
  Song* sg = s.song();
  if (!sg) { ImGui::TextDisabled("No Set loaded."); return; }
  ImGui::BeginChild("mixstrips", ImVec2(0, 0), false, ImGuiWindowFlags_HorizontalScrollbar);
  float h = ImGui::GetContentRegionAvail().y - ImGui::GetStyle().ScrollbarSize - 4;
  for (int i = 0; i < sg->firstReturn; ++i) {
    bool hidden = false;
    for (int p = sg->tracks[size_t(i)]->parent; p >= 0; p = sg->tracks[size_t(p)]->parent)
      if (sg->tracks[size_t(p)]->model->folded) hidden = true;
    if (!hidden) strip(s, i, h);
  }
  ImGui::Dummy(ImVec2(12, 1));
  ImGui::SameLine();
  for (int i = sg->firstReturn; i <= sg->masterIndex; ++i) strip(s, i, h);
  ImGui::EndChild();
}

// ---- devices ------------------------------------------------------------------------------
static const char* kindBadge(const Device& d) {
  switch (d.kind) {
    case DeviceKind::AU: return "AU";
    case DeviceKind::VST3: return "VST3";
    case DeviceKind::VST2: return "VST2";
    case DeviceKind::Rack: return "Rack";
    case DeviceKind::MaxForLive: return "M4L";
    case DeviceKind::CLAP: return "CLAP";
    case DeviceKind::Native: return d.className=="EasyPantsOrbit"?"Built in":"Live";
    default: return "?";
  }
}

static void deviceCard(State& s, Device& d, Processor* proc, std::vector<DevicePtr>* owner, int index, int depth);

void drawOrbit(State& s,Device& d) {
  if(d.params.size()!=4) return;
  ImGui::PushID(&d);
  auto& patch=d.params[0];
  ImGui::SetNextItemWidth(-1);
  ImGui::BeginDisabled(s.session.busy());
  if(ImGui::BeginCombo("##voice",patchName(Voice(int(patch->value))))) {
    for(int i=0;i<int(Voice::Count);++i) {
      if(ImGui::Selectable(patchName(Voice(i)),i==int(patch->value)) && i!=int(patch->value)) {
        s.session.apply(s.selTrack,{{patch.get(),double(i)}});
        if(s.editor.audition) s.engine.audition(s.selTrack,i==int(Voice::Kit)?36:i==int(Voice::Bass)?40:64,96);
      }
    }
    ImGui::EndCombo();
  }
  ImGui::EndDisabled();
  float width=ImGui::GetContentRegionAvail().x;
  ImGui::Spacing();
  for(int i=1;i<=3;++i) {
    if(i>1) ImGui::SameLine(0,(width-3*44)/3);
    else ImGui::SetCursorPosX(ImGui::GetCursorPosX()+std::max(0.f,(width/3-44)/2));
    auto& p=d.params[i];
    mixerWidget(s,s.selTrack,p,[&]{return knob(p->name.c_str(),*p,20,p->name.c_str(),false);});
  }
  auto x=ImGui::GetCursorPosX();
  for(int i=1;i<=3;++i) {
    char value[24];
    std::snprintf(value,sizeof(value),"%.0f%%",100*d.params[i]->live.load());
    if(i>1) ImGui::SameLine();
    ImGui::SetCursorPosX(x+(i-.5f)*width/3-ImGui::CalcTextSize(value).x*.5f);
    ImGui::TextColored({.54f,.91f,.96f,1}, "%s",value);
  }
  ImGui::Spacing();
  ImGui::PopID();
}

static void deviceParams(State& s, Device& d, Processor* proc) {
  if(d.className=="EasyPantsOrbit") {drawOrbit(s,d);return;}
  auto* pp = dynamic_cast<PluginProcessor*>(proc);
  if (pp) {
    PluginInstance& pl = pp->plugin();
    if(supportsDynamicEQ(pl)) {drawDynamicEQ(s,d,pl);return;}
    if(pl.info().key()==dynamicEQKey) ImGui::TextWrapped("This EQ version uses a different parameter layout.");
    drawPluginControls(s,d,pl);
    return;
  }
  ImGui::PushFont(gFontSmall);
  int k = 0;
  for (auto& p : d.params) {
    if (!p) continue;
    // a plugin that is not running: the parameters Live saved for it, by name; Live's
    // unassigned slots (id -1, no name) are not shown
    bool slot = p->path.rfind("Plugin/", 0) == 0;
    if (slot && p->path == "Plugin/-1" && p->name.empty()) continue;
    ImGui::PushID(k++);
    float v = p->live.load();
    ImGui::SetNextItemWidth(-130);
    bool changed = false;
    if (p->kind == ParamKind::Bool) {
      bool b = v > 0.5f;
      if (ImGui::Checkbox("##b", &b)) { setParam(*p, b ? 1.f : 0.f); changed = true; }
    } else if (p->kind == ParamKind::Enum) {
      int iv = int(std::lround(v));
      if (ImGui::InputInt("##e", &iv)) { setParam(*p, float(iv)); changed = true; }
    } else {
      if (ImGui::SliderFloat("##f", &v, float(p->min), float(p->max), "%.3g")) { setParam(*p, v); changed = true; }
    }
    if (changed) s.session.changed();
    ImGui::SameLine();
    if (!p->automation.empty()) { ImGui::TextColored(ImVec4(0.9f, 0.35f, 0.35f, 1), "*"); ImGui::SameLine(0, 2); }
    ImGui::TextUnformatted(slot && !p->name.empty() ? p->name.c_str() : p->path.c_str());
    ImGui::PopID();
  }
  ImGui::PopFont();
}

static void deviceCard(State& s, Device& d, Processor* proc, std::vector<DevicePtr>* owner, int index, int depth) {
  ImGui::PushID(&d);
  bool isRack = d.kind == DeviceKind::Rack;
  auto* plugin=dynamic_cast<PluginProcessor*>(proc);
  bool eq=plugin && supportsDynamicEQ(plugin->plugin());
  float w = isRack ? 0 : eq?650:plugin?375:300;
  if(eq && depth==0 && s.switchPanel) s.bottomHeight=std::max(s.bottomHeight,350.f);
  ImGui::BeginChild("card", ImVec2(isRack ? 0 : w, 0), ImGuiChildFlags_Borders | (isRack ? ImGuiChildFlags_AutoResizeX : 0),
                    ImGuiWindowFlags_HorizontalScrollbar);
  bool on = !d.on || d.on->live.load() > 0.5f;
  mixerWidget(s,s.selTrack,d.on,[&]{
    return toggle(on ? "On" : "Off", d.on.get(), IM_COL32(100, 219, 235, 255), ImVec2(30, 18));
  });
  ImGui::SameLine();
  ImGui::PushFont(gFontBold);
  std::string title = d.displayName;
  ImGui::TextUnformatted(title.c_str());
  ImGui::PopFont();
  ImGui::SameLine();
  ImGui::TextDisabled("%s", kindBadge(d));
  // a renamed plugin: say which plugin it is ("Kick EQ" -> FabFilter Pro-Q 4)
  if (!d.plugin.name.empty() && d.displayName != d.plugin.name)
    ImGui::TextDisabled("%s%s%s", d.plugin.vendor.c_str(), d.plugin.vendor.empty() ? "" : " ", d.plugin.name.c_str());
  if (proc) {
    if (int l = proc->latency()) { ImGui::SameLine(); ImGui::TextDisabled("%d smp", l); }
    std::string st = proc->status();
    auto* pp = dynamic_cast<PluginProcessor*>(proc);
    if (pp && pp->plugin().outOfProcess()) { ImGui::SameLine(); ImGui::TextColored(ImVec4(0.6f, 0.8f, 1, 1), "Rosetta"); }
    if (!st.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Text, proc->loaded() ? ImVec4(1, 0.6f, 0.3f, 1) : ImVec4(1, 0.45f, 0.35f, 1));
      ImGui::TextWrapped("%s", st.c_str());
      ImGui::PopStyleColor();
    }
    if(pp) {
      auto& pl=pp->plugin();
      auto message=pl.editorError();
      if(!message.empty()) ImGui::TextWrapped("%s",message.c_str());
      else if(pl.info().hasEditor) {
        if(ImGui::Button(pl.editorOpen()?"Show editor":"Open editor")) {
          pl.openEditor(title);
          if(pl.info().format!="VST3" && pl.editorError().empty()) s.touchedPlugins.insert(&d);
        }
        ImGui::SameLine();
      } else ImGui::TextDisabled("Using host controls");
    }
  } else {
    ImGui::TextDisabled("(not running)");
  }
  if (owner && ImGui::SmallButton("Remove")) {
    Device* target = &d;
    if(s.set->nativeProject && depth==0) {
      auto chain=*owner;
      chain.erase(chain.begin()+index);
      editLater(s,[&s,i=s.selTrack,chain]{return s.session.chain(i,chain);});
    } else s.edit([owner, target] {
      owner->erase(std::remove_if(owner->begin(), owner->end(), [&](const DevicePtr& x) { return x.get() == target; }), owner->end());
    });
  }
  ImGui::Separator();
  if (isRack) {
    for (auto& ch : d.chains) {
      ImGui::BeginGroup();
      ImGui::PushID(ch.get());
      if (ch->speaker) { if (toggle(" ", ch->speaker.get(), IM_COL32(255, 200, 40, 255), ImVec2(16, 16))) s.session.changed(); ImGui::SameLine(); }
      ImGui::TextUnformatted(ch->name.empty() ? "Chain" : ch->name.c_str());
      if (ch->volume) { ImGui::SameLine(); if (knob("cv", *ch->volume, 9, nullptr, false)) s.session.changed(); }
      ImGui::BeginChild("chain", ImVec2(0, 0), ImGuiChildFlags_AutoResizeX, ImGuiWindowFlags_HorizontalScrollbar);
      for (size_t k = 0; k < ch->devices.size(); ++k) {
        Processor* cp = proc ? proc->find(ch->devices[k].get()) : nullptr;
        deviceCard(s, *ch->devices[k], cp, &ch->devices, int(k), depth + 1);
        ImGui::SameLine();
      }
      ImGui::EndChild();
      ImGui::PopID();
      ImGui::EndGroup();
    }
  } else {
    ImGui::BeginChild("params", ImVec2(0, 0));
    deviceParams(s, d, proc);
    ImGui::EndChild();
  }
  ImGui::EndChild();
  ImGui::PopID();
}

void drawDevices(State& s) {
  Song* sg = s.song();
  if (!sg || s.selTrack < 0 || s.selTrack >= int(sg->tracks.size())) {
    ImGui::TextDisabled("Select a track to see its devices.");
    return;
  }
  RtTrack& rt = *sg->tracks[size_t(s.selTrack)];
  Track& t = *rt.model;
  ImGui::PushFont(gFontBold);
  ImGui::TextUnformatted(t.name.c_str());
  ImGui::PopFont();
  ImGui::SameLine();
  ImGui::TextDisabled("%zu device%s · %d samples latency%s", t.devices.size(), t.devices.size()==1?"":"s", rt.chainLatency, t.frozen ? ", frozen" : "");
  ImGui::SameLine();
  if (ImGui::SmallButton("+ Plugin...")) { s.browserTab = 1; s.showBrowser = true; }
  ImGui::BeginChild("chainrow", ImVec2(0, 0), false, ImGuiWindowFlags_HorizontalScrollbar);
  ImGui::BeginDisabled(s.session.busy() && !s.session.owns("mixer") && !s.session.owns("plugin"));
  for (size_t k = 0; k < t.devices.size(); ++k) {
    Processor* p = k < rt.chain.size() ? rt.chain[k].get() : nullptr;
    bool focus=s.selDevice==t.devices[k].get();
    if(focus) ImGui::PushStyleColor(ImGuiCol_Border,IM_COL32(87,200,222,185));
    deviceCard(s, *t.devices[k], p, &t.devices, int(k), 0);
    if(focus) {
      ImGui::PopStyleColor();
      if(s.revealControl>=0) {
        ImGui::SetScrollHereX(.5f);
        s.revealControl=-1;
      }
    }
    ImGui::SameLine();
    if (k >= t.devices.size()) break;
  }
  if (t.devices.empty()) ImGui::TextDisabled("No devices. Add one from the Plugins browser.");
  ImGui::EndDisabled();
  ImGui::EndChild();
}

}  // namespace tgp::ui
