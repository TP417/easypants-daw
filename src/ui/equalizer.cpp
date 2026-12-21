// A compact panel for the optional Dynamic EQ Pro VST3. The graph reads the
// same filter design as the effect. Sound and state still belong to the plug-in.
#include "ui/ui.h"
#include "../../plugins/dynamic-eq-pro/params.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace tgp::ui {
namespace eq=easypants::dynamic_eq;
bool supportsDynamicEQ(PluginInstance& plugin) {
  if(plugin.info().key()!=dynamicEQKey || plugin.numParams()!=eq::kParams) return false;
  for(int i=0;i<eq::kParams;++i) if(plugin.paramId(i)!=uint32_t(i)) return false;
  return true;
}
void drawDynamicEQ(State& s,Device& device,PluginInstance& plugin) {
  constexpr ImU32 colors[]={IM_COL32(90,226,255,255),IM_COL32(92,232,190,255),IM_COL32(162,231,125,255),
    IM_COL32(255,214,100,255),IM_COL32(255,150,105,255),IM_COL32(255,131,167,255),
    IM_COL32(212,150,255,255),IM_COL32(147,164,255,255)};
  static_assert(eq::kParams==104);
  auto values=eq::defaults();
  for(int i=0;i<eq::kParams;++i) values[i]=plugin.paramValue(i);
  auto* storage=ImGui::GetStateStorage();
  auto key=ImGui::GetID("band");
  int band=storage->GetInt(key,0);
  if(s.selDevice==&device && s.revealControl>=0 && s.revealControl<eq::kParams)
    band=s.revealControl/eq::kPerBand;
  auto set=[&](int slot,double normalized) {
    int id=band*eq::kPerBand+slot;
    if(s.session.adjustPlugin(s.selTrack,device,id,float(normalized))) values[id]=plugin.paramValue(id);
  };
  auto value=[&](int slot){return values[band*eq::kPerBand+slot];};
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{5,5});
  ImGui::PushFont(gFontSmall);
  for(int i=0;i<eq::Core::kMaxBands;++i) {
    if(i) ImGui::SameLine();
    auto color=colors[i];
    bool on=values[i*eq::kPerBand+eq::Enabled]>=.5;
    ImGui::PushStyleColor(ImGuiCol_Button,i==band?color:on?(color&0xffffff)|0x54000000:IM_COL32(38,51,72,255));
    ImGui::PushStyleColor(ImGuiCol_Text,i==band?IM_COL32(12,28,42,255):on?color:IM_COL32(165,187,208,255));
    if(ImGui::Button(std::to_string(i+1).c_str(),{30,21})) band=i;
    ImGui::PopStyleColor(2);
  }
  auto choice=[&](int slot,float width,std::initializer_list<const char*> options) {
    ImGui::PushID(slot);
    int n=int(options.size())-1;
    int current=std::clamp(int(std::lround(value(slot)*n)),0,n);
    ImGui::SetNextItemWidth(width);
    if(ImGui::BeginCombo("##choice",options.begin()[current])) {
      for(int i=0;i<=n;++i) {
        bool external=slot==eq::Detector && i==2;
        ImGui::BeginDisabled(external);
        if(ImGui::Selectable(options.begin()[i],i==current)) set(slot,double(i)/n);
        ImGui::EndDisabled();
      }
      ImGui::EndCombo();
    }
    ImGui::PopID();
  };
  ImGui::SameLine();
  bool enabled=value(eq::Enabled)>=.5;
  if(ImGui::Checkbox("Band",&enabled)) set(eq::Enabled,enabled);
  ImGui::SameLine();choice(eq::Shape,121,{"Bell","Low shelf","High shelf","Low cut","High cut","Notch"});
  ImGui::SameLine();choice(eq::Placement,96,{"Stereo","Left","Right","Mid","Side"});
  ImGui::SameLine();
  if(ImGui::Button("Reset")) {
    auto initial=eq::defaults();
    for(int slot=0;slot<eq::kPerBand;++slot) set(slot,initial[slot]);
  }
  if(ImGui::IsItemHovered()) ImGui::SetTooltip("Reset just the selected band");

  const double rate=std::max(8000.,s.engine.sampleRate()),upper=std::min(20000.,.45*rate);
  const double span=std::log(upper/20.);
  ImVec2 pos=ImGui::GetCursorScreenPos(),mouse=ImGui::GetIO().MousePos;
  float width=ImGui::GetContentRegionAvail().x,height=std::clamp(ImGui::GetContentRegionAvail().y-84,95.f,205.f);
  const float x0=pos.x+29,x1=pos.x+width-14,mid=pos.y+(height-12)/2,scale=(height-28)/36;
  auto x=[&](double f){return x0+float(std::clamp(std::log(f/20.)/span,0.,1.))*(x1-x0);};
  auto y=[&](double db){return mid-std::clamp(float(db),-18.f,18.f)*scale;};
  auto* draw=ImGui::GetWindowDrawList();
  ImGui::InvisibleButton("##response",{width,height});
  draw->AddRectFilled(pos,{pos.x+width,pos.y+height},IM_COL32(9,19,36,255),6);
  const ImU32 faint=IM_COL32(104,158,190,44),label=IM_COL32(148,175,201,255);
  for(int db:{-12,-6,0,6,12}) {
    draw->AddLine({x0,y(db)},{x1,y(db)},db?faint:IM_COL32(111,169,207,135));
    if(db%12==0) draw->AddText({pos.x+4,y(db)-6},label,std::to_string(db).c_str());
  }
  for(int f:{20,50,100,200,500,1000,2000,5000,10000,20000}) if(f<=upper) {
    auto name=f<1000?std::to_string(f):std::to_string(f/1000)+"k";
    draw->AddLine({x(f),pos.y+6},{x(f),pos.y+height-14},faint);
    draw->AddText({x(f)-ImGui::CalcTextSize(name.c_str()).x/2,pos.y+height-14},label,name.c_str());
  }
  if(ImGui::IsItemActivated()) {
    float distance=11;
    for(int i=0;i<eq::Core::kMaxBands;++i) {
      auto b=eq::decode(values,i);
      if(!b.enabled) continue;
      float dist=std::hypot(mouse.x-x(b.frequencyHz),mouse.y-y(eq::Core::dynamicShape(b.shape)?b.staticDb:0));
      if(dist<distance) {distance=dist;band=i;}
    }
    storage->SetBool(ImGui::GetID("onNode"),distance<11);
  }
  auto current=eq::decode(values,band);
  bool dynamic=eq::Core::dynamicShape(current.shape);
  if(ImGui::IsItemActive() && (!storage->GetBool(ImGui::GetID("onNode")) || ImGui::IsMouseDragging(0,2))) {
    double hz=20*std::exp(span*std::clamp((mouse.x-x0)/(x1-x0),0.f,1.f));
    set(eq::Enabled,1);
    set(eq::Frequency,eq::toNormalized(eq::Frequency,hz));
    if(dynamic) set(eq::StaticGain,eq::toNormalized(eq::StaticGain,std::clamp((mid-mouse.y)/scale,-18.f,18.f)));
    current=eq::decode(values,band);
  }
  if(ImGui::IsItemHovered()||ImGui::IsItemActive()) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImGui::SetTooltip("Band %d   %.0f Hz   %+.1f dB\nClick to place, drag to adjust. Shading shows the full dynamic range.",
                      band+1,current.frequencyHz,dynamic?current.staticDb:0);
  }
  const auto accent=colors[band];
  if(current.enabled) {
    eq::Core probe;
    probe.prepare(rate);
    probe.setBand(band,current);
    ImVec2 prev{},prevRange{};
    for(int i=0;i<=240;++i) {
      double f=20*std::exp(span*i/240.);
      ImVec2 a{x(f),y(probe.responseDb(band,f))},b{a.x,y(probe.responseDb(band,f,true))};
      if(i>0) {
        if(dynamic && std::abs(current.dynamicRangeDb)>.01) {
          draw->AddQuadFilled(prev,a,b,prevRange,(accent&0xffffff)|0x42000000);
          draw->AddLine(prevRange,b,(accent&0xffffff)|0x99000000);
        }
        draw->AddLine(prev,a,accent,2.f);
      }
      prev=a;prevRange=b;
    }
  }
  for(int k=1;k<=eq::Core::kMaxBands;++k) {
    int i=(band+k)%eq::Core::kMaxBands;
    auto b=eq::decode(values,i);
    if(!b.enabled) continue;
    ImVec2 p{x(b.frequencyHz),y(eq::Core::dynamicShape(b.shape)?b.staticDb:0)};
    draw->AddCircleFilled(p,i==band?7.f:5.f,colors[i],24);
    draw->AddCircle(p,i==band?9.f:6.f,IM_COL32(10,25,40,255),24,2.f);
  }
  if(!current.enabled) draw->AddText({x0+9,pos.y+7},accent,"Click the graph to place this band");
  storage->SetInt(key,band);
  auto drag=[&](int slot,const char* format,float speed,float width) {
    float v=float(eq::toPlain(slot,value(slot)));
    ImGui::PushID(slot);
    ImGui::SetNextItemWidth(width);
    if(ImGui::DragFloat("##value",&v,speed,float(eq::toPlain(slot,0)),float(eq::toPlain(slot,1)),
                        format,ImGuiSliderFlags_AlwaysClamp)) set(slot,eq::toNormalized(slot,v));
    ImGui::PopID();
  };
  drag(eq::Frequency,"%.0f Hz",std::max(.3f,float(current.frequencyHz*.006)),110);
  ImGui::SameLine();drag(eq::Q,"Q %.3f",.015f,90);
  ImGui::SameLine();ImGui::BeginDisabled(!dynamic);
  drag(eq::StaticGain,"Gain %+.1f dB",.1f,115);
  ImGui::SameLine();drag(eq::DynamicRange,"Range %+.1f dB",.1f,120);
  ImGui::SameLine();drag(eq::Threshold,"Threshold %.1f dB",.25f,145);
  drag(eq::Attack,"Attack %.2f ms",.2f,125);
  ImGui::SameLine();drag(eq::Release,"Release %.1f ms",1,130);
  ImGui::SameLine();choice(eq::Detector,109,{"Own band","Free filter","External"});
  if(current.detector==eq::Core::Detector::FreeFilter) {
    ImGui::SameLine();drag(eq::KeyLow,"Lo %.0f Hz",2,100);
    ImGui::SameLine();drag(eq::KeyHigh,"Hi %.0f Hz",8,100);
  } else {
    ImGui::SameLine();
    ImGui::TextDisabled(current.detector==eq::Core::Detector::External?"External key unavailable":"Selected band response");
  }
  ImGui::EndDisabled();
  ImGui::PopFont();
  ImGui::PopStyleVar();
}
}
