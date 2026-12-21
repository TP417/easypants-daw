// Hosted effect fallback, shared by Audio Units, VST3 and CLAP.
#include "ui/ui.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace tgp::ui {
namespace {
bool contains(const std::string& text,const std::string& needle) {
  return needle.empty() || std::search(text.begin(),text.end(),needle.begin(),needle.end(),
    [](unsigned char a,unsigned char b){return std::tolower(a)==std::tolower(b);})!=text.end();
}
std::string display(const PluginPanel::Row& row,PluginInstance& pl,float v,bool choice=false) {
  auto text=choice?pl.paramDisplayAt(row.index,v):pl.paramDisplay(row.index);
  if(text.empty()) {
    char number[32];
    if(row.control.steps) std::snprintf(number,sizeof(number),"%d",int(std::round(row.control.steps*v)));
    else std::snprintf(number,sizeof(number),"%.1f%%",100*v);
    return number;
  }
  auto& unit=row.control.unit;
  if(!unit.empty() && !contains(text,unit)) text+=" "+unit;
  return text;
}
}
void PluginPanel::refresh(const Device& device,PluginInstance& plugin) {
  if(instance==&plugin && count==plugin.numParams() && version==plugin.parameterVersion()) return;
  instance=&plugin;
  count=plugin.numParams();
  version=plugin.parameterVersion();
  rows.clear();
  std::set<std::string> automation;
  for(auto& p:device.params) if(p && !p->automation.empty()) automation.insert(p->path);
  for(int i=0;i<count;++i) {
    auto c=plugin.control(i);
    if(c.hidden) continue;
    auto name=plugin.paramName(i);
    auto id=std::to_string(plugin.paramId(i));
    if(name.empty()) name="Parameter "+id;
    rows.push_back({i,std::move(name),std::move(c),automation.count("Plugin/"+id)!=0});
  }
  filter();
}
void PluginPanel::filter() {
  matches.clear();
  std::string text=query;
  for(int i=0;i<int(rows.size());++i)
    if(contains(rows[i].name,text) || contains(rows[i].control.unit,text)) matches.push_back(i);
}

void drawPluginControls(State& s,Device& d,PluginInstance& pl) {
  if(s.panelStructure!=s.structure) {
    s.pluginPanels.clear();s.panelStructure=s.structure;
  }
  auto& panel=s.pluginPanels[&d];
  panel.refresh(d,pl);
  int reveal=-1;
  if(s.selDevice==&d && s.revealControl>=0) {
    if(panel.query[0]) {panel.query[0]=0;panel.filter();}
    for(int p=0;p<int(panel.matches.size());++p)
      if(panel.rows[panel.matches[p]].index==s.revealControl) {reveal=p;break;}
  }
  if(panel.rows.empty()) {
    ImGui::TextWrapped("This plug-in exposes no host controls. You can still bypass or remove it.");
    return;
  }
  ImGui::PushFont(gFontSmall);
  bool changed=false;
  if(panel.rows.size()>8 || panel.query[0]) {
    ImGui::SetNextItemWidth(-78);
    if(ImGui::InputTextWithHint("##filter","Find a control or unit",panel.query,sizeof(panel.query))) {
      panel.filter();changed=true;
    }
    ImGui::SameLine();
    if(panel.query[0]) {
      if(ImGui::Button("Clear",{69,0})) {panel.query[0]=0;panel.filter();changed=true;}
    } else ImGui::TextDisabled("%zu controls",panel.rows.size());
  }
  ImGui::BeginChild("controls");
  if(changed) ImGui::SetScrollY(0);
  if(panel.matches.empty()) ImGui::TextDisabled("No matching controls.");
  ImGuiListClipper clipper;
  clipper.Begin(int(panel.matches.size()),ImGui::GetFrameHeightWithSpacing());
  if(reveal>=0) clipper.IncludeItemByIndex(reveal);
  while(clipper.Step()) for(int pos=clipper.DisplayStart;pos<clipper.DisplayEnd;++pos) {
    const auto& row=panel.rows[panel.matches[pos]];
    const auto& c=row.control;
    int i=row.index;
    ImGui::PushID(i);
    float v=pl.paramValue(i);
    v=std::isfinite(v)?std::clamp(v,0.f,1.f):0.f;
    auto value=display(row,pl,v);
    const bool locked=row.automated || c.readOnly || (s.session.busy() && !s.session.owns("plugin"));
    float width=ImGui::GetContentRegionAvail().x;
    float label=std::floor(width*.40f), field=std::max(40.f,width-label-8);
    auto origin=ImGui::GetCursorScreenPos();
    // Clip long vendor labels without moving the control or changing row height.
    auto* dl=ImGui::GetWindowDrawList();
    dl->PushClipRect(origin,{origin.x+label,origin.y+ImGui::GetFrameHeight()},true);
    dl->AddText({origin.x,origin.y+ImGui::GetStyle().FramePadding.y},
      row.automated?IM_COL32(255,172,104,255):ImGui::GetColorU32(ImGuiCol_Text),row.name.c_str());
    dl->PopClipRect();
    ImGui::Dummy({label,ImGui::GetFrameHeight()});
    bool hovered=ImGui::IsItemHovered();
    ImGui::SameLine(0,8);
    ImGui::BeginDisabled(locked && !c.readOnly);
    ImGui::SetNextItemWidth(field);
    bool edit=false;
    if(c.readOnly) {
      ImGui::ProgressBar(v,{field,ImGui::GetFrameHeight()},value.c_str());
    } else if(c.steps==1) {
      bool b=v>=.5f;
      if(ImGui::Checkbox("##switch",&b)) {v=b?1.f:0.f;edit=true;}
      hovered|=ImGui::IsItemHovered();
      ImGui::SameLine();
      ImGui::TextUnformatted(value.c_str());
    } else if(c.steps>1 && c.steps<=32) {
      if(ImGui::BeginCombo("##list",value.c_str())) {
        for(int j=0;j<=c.steps;++j) {
          float normalized=float(j)/c.steps;
          ImGui::PushID(j);
          auto name=display(row,pl,normalized,true);
          bool selected=int(std::round(v*c.steps))==j;
          if(ImGui::Selectable(name.c_str(),selected)) {v=normalized;edit=true;}
          if(selected) ImGui::SetItemDefaultFocus();
          ImGui::PopID();
        }
        ImGui::EndCombo();
      }
    } else {
      ImGui::PushStyleColor(ImGuiCol_SliderGrab,IM_COL32(34,117,145,255));
      ImGui::PushStyleColor(ImGuiCol_SliderGrabActive,IM_COL32(35,139,160,255));
      if(ImGui::SliderFloat("##value",&v,0.f,1.f,"",ImGuiSliderFlags_NoInput|ImGuiSliderFlags_NoRoundToFormat)) {
        if(c.steps>0) v=std::round(v*c.steps)/c.steps;
        edit=true;
      }
      ImGui::PopStyleColor(2);
      auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();
      dl->PushClipRect(a,b,true);
      dl->AddText({a.x+std::max(4.f,(field-ImGui::CalcTextSize(value.c_str()).x)*.5f),
        a.y+ImGui::GetStyle().FramePadding.y},ImGui::GetColorU32(ImGuiCol_Text),value.c_str());
      dl->PopClipRect();
    }
    ImGui::EndDisabled();
    if(hovered || ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) || ImGui::IsItemActive()) {
      ImGui::SetTooltip("%s · %s%s",row.name.c_str(),value.c_str(),
        row.automated?" · Automated":c.readOnly?" · Read only":"");
    }
    if(edit && !locked) s.session.adjustPlugin(s.selTrack,d,i,v);
    if(pos==reveal) ImGui::SetScrollHereY(.5f);
    ImGui::PopID();
  }
  ImGui::EndChild();
  ImGui::PopFont();
}
}  // namespace tgp::ui
