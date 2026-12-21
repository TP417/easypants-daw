// Classic arrangement and piano roll share the same grid, commands and history.
#include "ui/ui.h"
#include "devices/orbit.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace tgp::ui {
namespace {
using Drag = Editor::Drag;
constexpr ImU32 ink = IM_COL32(235,241,250,255), amber = IM_COL32(255,192,74,255);
constexpr ImU32 aqua = IM_COL32(102,222,240,255), dim = IM_COL32(159,172,190,255);
constexpr ImU32 ground = IM_COL32(27,30,36,255);
double bar(State& s) { return s.set->sigNum*4./s.set->sigDen; }
bool cmd() { return ImGui::GetIO().KeyCtrl || ImGui::GetIO().KeySuper; }
bool pressed(ImGuiKey k) { return ImGui::IsKeyPressed(k,false); }
std::string selectedId(const Editor& e) { return e.regions.size()==1 ? *e.regions.begin() : ""; }
MidiClip* midi(State& s) {
  auto* t = s.track(s.selTrack);
  if (t && s.editor.regions.size()==1)
    for (auto& c : t->midiClips) if (s.editor.regions.count(s.session.handle(c.t.uid))) return &c;
  return nullptr;
}
bool rollFocus(State& s) { return s.panel==Panel::Editor && s.editor.piano && midi(s); }
std::vector<MidiNote> picked(State& s) {
  std::vector<MidiNote> notes;
  if (auto* c=midi(s)) for (auto& n : c->notes) if (s.editor.notes.count(n.noteId)) notes.push_back(n);
  return notes;
}
void hint(const char* text) {
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s",text);
}
void selectAll(State& s) {
  auto& e=s.editor;
  if (rollFocus(s)) {
    e.notes.clear();
    auto& c=*midi(s);
    double start=c.t.loopStart+c.t.startRelative;
    double lo=c.t.loopOn?std::min(start,c.t.loopStart):start;
    double hi=c.t.loopOn?c.t.loopEnd:start+c.t.end-c.t.start;
    for (auto& n : c.notes) if (n.enabled && n.noteId>=0 && n.time>=lo && n.time<hi) e.notes.insert(n.noteId);
  } else if (auto t=s.track(s.selTrack)) {
    e.clear();
    for (auto& c : t->audioClips) if (!c.t.disabled) e.regions.insert(s.session.handle(c.t.uid));
    for (auto& c : t->midiClips) if (!c.t.disabled) e.regions.insert(s.session.handle(c.t.uid));
  }
}
void transform(State& s, double time, int pitch, double duration, double velocity,
               bool copy=false, bool quantize=false) {
  auto& e=s.editor;
  auto notes=picked(s);
  std::vector<Session::NoteEdit> change;
  for (auto& n : notes) {
    n.key+=pitch;
    n.time+=time;
    n.duration+=duration;
    n.velocity=std::clamp(n.velocity+float(velocity),1.f,127.f);
    if (quantize) {
      double grid=e.grid(e.rollScale,bar(s));
      n.time=std::round(n.time/grid)*grid;
    }
    change.push_back({n.noteId,n.key,n.velocity,n.time,n.duration});
  }
  int i=s.selTrack;
  auto id=selectedId(e);
  if (copy) editLater(s,[&s,i,id,notes=std::move(notes)]{return s.session.insertNotes(i,id,notes);});
  else editLater(s,[&s,i,id,pitch,change=std::move(change)]{
    auto why=s.session.notes(i,id,change);
    if(why.empty() && pitch && !change.empty() && s.editor.audition)
      s.engine.audition(i,change.front().key,int(change.front().velocity));
    return why;
  });
}
enum class Action { Copy,Cut,Delete,Duplicate,Paste,Split,Quantize,Loop };
using Fade=Session::Fade;
void fadeSelection(State& s,Fade action) {
  editLater(s,[&s,i=s.selTrack,ids=s.editor.regions,action] {return s.session.fades(i,ids,action);});
}
void passage(State& s,Session::Time op) {
  auto r=s.editor.range;
  if(op==Session::Time::Paste && !r.valid()) {r.top=s.selTrack;r.from=s.editor.cursor;}
  if(op==Session::Time::Duplicate || op==Session::Time::Insert || op==Session::Time::Remove) {
    r.top=0;r.bottom=s.song()->firstReturn-1;
  }
  editLater(s,[&s,op,r] {
    auto why=s.session.arrange(op,r);
    if(why.empty() && (op==Session::Time::Copy || op==Session::Time::Cut))
      s.message("Copied time across "+std::to_string(r.bottom-r.top+1)+" tracks");
    return why;
  });
}
void command(State& s, Action action) {
  int i=s.selTrack;
  auto& e=s.editor;
  auto ids=e.regions;
  auto id=selectedId(e);
  if (rollFocus(s)) {
    auto notes=action==Action::Paste ? e.noteClipboard : picked(s);
    if (notes.empty()) return;
    if (action==Action::Copy || action==Action::Cut) e.noteClipboard=notes;
    if (action==Action::Cut || action==Action::Delete)
      editLater(s,[&s,i,id,selected=e.notes]{return s.session.eraseNotes(i,id,selected);});
    if (action==Action::Paste || action==Action::Duplicate) {
      double first=INFINITY,last=-INFINITY;
      for (auto& n : notes) { first=std::min(first,n.time); last=std::max(last,n.time+n.duration); }
      double length=last-first, step=e.grid(e.rollScale,bar(s));
      double at=action==Action::Paste ? e.noteCursor : first+(e.snap ? std::ceil(length/step-1e-8)*step : length);
      for (auto& n : notes) n.time+=at-first;
      editLater(s,[&s,i,id,notes=std::move(notes)]{return s.session.insertNotes(i,id,notes);});
    }
    if (action==Action::Quantize) transform(s,0,0,0,0,false,true);
    return;
  }
  if(action==Action::Paste && !e.copiedTime.lanes.empty()) {passage(s,Session::Time::Paste);return;}
  if(e.range.valid() && action!=Action::Paste) {
    if(action==Action::Loop) {
      s.engine.setLoop(true,e.range.from,e.range.to);
      s.engine.locate(e.range.from);
    } else if(action==Action::Cut) passage(s,Session::Time::Cut);
    else if(action==Action::Copy) passage(s,Session::Time::Copy);
    else if(action==Action::Delete) passage(s,Session::Time::Erase);
    else if(action==Action::Duplicate) passage(s,Session::Time::Repeat);
    return;
  }
  auto regions=action==Action::Paste ? e.clipboard : s.session.read(i,ids);
  if (regions.empty()) return;
  if (action==Action::Copy || action==Action::Cut) {e.clipboard=regions;e.copiedTime={};}
  if (action==Action::Delete || action==Action::Cut)
    editLater(s,[&s,i,ids]{return s.session.place(i,ids,-1,0);});
  if (action==Action::Duplicate || action==Action::Paste) {
    double at=action==Action::Paste ? e.cursor : regions.last();
    editLater(s,[&s,i,at,regions=std::move(regions)]{return s.session.place(i,{},i,at,&regions);});
  }
  if (action==Action::Split)
    editLater(s,[&s,i,id,at=e.cursor]{return s.session.split(i,id,at);});
  if (action==Action::Loop) {
    s.engine.setLoop(true,regions.first(),regions.last());
    s.engine.locate(regions.first());
  }
}
void activate(State& s) {
  s.show(Panel::Editor);
  s.editor.piano = midi(s)!=nullptr;
  s.bottomHeight=std::max(s.bottomHeight,320.f);
}
} // namespace

double Editor::grid(double pixels, double barLength) const {
  double g=division ? 4./division : barLength;
  if (!division) {
    while (g*pixels>36 && g>1./64) g/=2;
    while (g*pixels<10 && g<64) g*=2;
  }
  return triplet ? g*2/3 : g;
}
double Editor::align(double beat, double pixels, double length, bool bypass) const {
  double g=grid(pixels,length);
  return bypass || !snap ? beat : std::round(beat/g)*g;
}

void editLater(State& s, std::function<std::string()> action) {
  if (s.deferredMove || s.session.busy() || !s.edits.empty()) {s.message("Finish the current edit first"); return;}
  s.deferredMove=[&s,revision=s.session.revision(),action=std::move(action)] {
    if (revision!=s.session.revision()) {s.message("The project changed during this edit");return;}
    if (auto error=action(); !error.empty()) s.message(error);
  };
}
void selectRegion(State& s,int track,const std::string& id,bool extend,bool open) {
  s.session.select(track);
  auto& e=s.editor;
  e.piano=false;e.range={};
  if (extend && e.regions.erase(id)) {e.notes.clear(); return;}
  if (!extend && (open || !e.regions.count(id))) e.regions.clear();
  e.regions.insert(id);
  if (e.regions.size()!=1 || e.framed!=id) e.notes.clear();
  if (open) activate(s);
}
void editorKeys(State& s) {
  auto& io=ImGui::GetIO();
  auto& e=s.editor;
  if (pressed(ImGuiKey_Escape)) {
    if (e.regionDrag.kind || e.noteDrag.kind) { e.regionDrag={}; e.noteDrag={}; }
    else if (rollFocus(s)) e.notes.clear();
    else e.clear();
    return;
  }
  if (e.regionDrag.kind || e.noteDrag.kind) return;
  if(!cmd() && !rollFocus(s) && pressed(ImGuiKey_R)) e.rangeTool=!e.rangeTool;
  if (cmd()) {
    if(io.KeyShift && !rollFocus(s) && e.range.valid()) {
      if(pressed(ImGuiKey_D)) {passage(s,Session::Time::Duplicate);return;}
      if(pressed(ImGuiKey_Backspace) || pressed(ImGuiKey_Delete)) {passage(s,Session::Time::Remove);return;}
    }
    if(!rollFocus(s) && e.range.valid() && pressed(ImGuiKey_I) && io.KeyShift) {passage(s,Session::Time::Insert);return;}
    if (pressed(ImGuiKey_Z)) { if (io.KeyShift) s.session.redo(); else s.session.undo(); }
    if (pressed(ImGuiKey_A)) selectAll(s);
    if (pressed(ImGuiKey_C)) command(s,Action::Copy);
    if (pressed(ImGuiKey_X)) command(s,Action::Cut);
    if (pressed(ImGuiKey_V)) command(s,Action::Paste);
    if (pressed(ImGuiKey_D)) command(s,Action::Duplicate);
    if (pressed(ImGuiKey_E)) command(s,Action::Split);
    if (pressed(ImGuiKey_U)) command(s,Action::Quantize);
    if (pressed(ImGuiKey_L)) command(s,Action::Loop);
    if (pressed(ImGuiKey_4)) e.snap=!e.snap;
    if (!io.KeyAlt && pressed(ImGuiKey_3)) e.triplet=!e.triplet;
    if (io.KeyAlt && !rollFocus(s)) {
      if (pressed(ImGuiKey_F)) fadeSelection(s,Fade::JoinAfter);
      if (pressed(ImGuiKey_Backspace)||pressed(ImGuiKey_Delete)) fadeSelection(s,Fade::Clear);
    }
    return;
  }
  if (pressed(ImGuiKey_E) && e.regions.size()==1) activate(s);
  if (pressed(ImGuiKey_Backspace)||pressed(ImGuiKey_Delete)) command(s,Action::Delete);
  int x=ImGui::IsKeyPressed(ImGuiKey_RightArrow)-ImGui::IsKeyPressed(ImGuiKey_LeftArrow);
  int y=ImGui::IsKeyPressed(ImGuiKey_UpArrow)-ImGui::IsKeyPressed(ImGuiKey_DownArrow);
  if (!x && !y) return;
  if (rollFocus(s)) {
    double tick=e.snap?e.grid(e.rollScale,bar(s)):1./96;
    if (e.notes.empty()) e.noteCursor+=x*tick;
    else transform(s,io.KeyShift?0:x*tick,io.KeyAlt?0:y*(io.KeyShift?12:1),io.KeyShift?x*tick:0,io.KeyAlt?y:0);
  } else if (x) {
    double step=e.snap?e.grid(s.pxPerBeat,bar(s)):1./96;
    auto regions=s.session.read(s.selTrack,e.regions);
    if (regions.empty()) e.cursor=std::max(0.,e.cursor+x*step);
    else editLater(s,[&s,i=s.selTrack,ids=e.regions,start=regions.first()+x*step]{return s.session.place(i,ids,i,start);});
  }
}
void editorMenu(State& s) {
  auto& e=s.editor;
  bool roll=rollFocus(s), any=roll ? !e.notes.empty() : !e.regions.empty() || e.range.valid();
  if (ImGui::MenuItem("Undo","Cmd+Z",false,s.session.canUndo())) editLater(s,[&s]{s.session.undo();return "";});
  if (ImGui::MenuItem("Redo","Shift+Cmd+Z",false,s.session.canRedo())) editLater(s,[&s]{s.session.redo();return "";});
  ImGui::Separator();
  if (ImGui::MenuItem("Cut","Cmd+X",false,any)) command(s,Action::Cut);
  if (ImGui::MenuItem("Copy","Cmd+C",false,any)) command(s,Action::Copy);
  if (ImGui::MenuItem("Paste at cursor","Cmd+V",false,roll?!e.noteClipboard.empty():!e.clipboard.empty() || !e.copiedTime.lanes.empty())) command(s,Action::Paste);
  if (ImGui::MenuItem("Duplicate","Cmd+D",false,any)) command(s,Action::Duplicate);
  if (ImGui::MenuItem("Delete","Delete",false,any)) command(s,Action::Delete);
  if (ImGui::MenuItem(roll?"Select all notes":"Select all on track","Cmd+A",false,s.song())) selectAll(s);
  ImGui::Separator();
  if (ImGui::MenuItem("Split region at cursor","Cmd+E",false,!roll && e.regions.size()==1)) command(s,Action::Split);
  if (ImGui::MenuItem("Loop selection","Cmd+L",false,!roll && any)) command(s,Action::Loop);
  if (ImGui::MenuItem("Quantize note starts","Cmd+U",false,roll && any)) command(s,Action::Quantize);
  if (!roll) {
    ImGui::Separator();
    ImGui::MenuItem("Time selection tool","R",&e.rangeTool);
    if(ImGui::MenuItem("Select loop on all tracks",nullptr,false,s.song() && s.song()->firstReturn>0)) {
      e.clear();e.cursor=s.engine.loopStart();
      e.range={e.cursor,s.engine.loopEnd(),0,s.song()->firstReturn-1};
    }
    bool ripple=e.range.valid() && s.set && s.set->nativeProject;
    if(ImGui::MenuItem("Duplicate time on all tracks","Shift+Cmd+D",false,ripple)) passage(s,Session::Time::Duplicate);
    if(ImGui::MenuItem("Insert silence on all tracks","Shift+Cmd+I",false,ripple)) passage(s,Session::Time::Insert);
    if(ImGui::MenuItem("Delete time on all tracks","Shift+Cmd+Delete",false,ripple)) passage(s,Session::Time::Remove);
    ImGui::Separator();
    bool audio=!e.regions.empty() && s.track(s.selTrack) && s.track(s.selTrack)->type==TrackType::Audio;
    if (ImGui::MenuItem("Crossfade adjacent regions","Cmd+Opt+F",false,audio)) fadeSelection(s,Fade::JoinAfter);
    if (ImGui::MenuItem("Reset fades",nullptr,false,audio)) fadeSelection(s,Fade::Reset);
    if (ImGui::MenuItem("Remove fades","Cmd+Opt+Delete",false,audio)) fadeSelection(s,Fade::Clear);
    ImGui::MenuItem("Automatic fades on new edges",nullptr,&s.automaticFades);
    if(s.set && s.set->nativeProject) ImGui::MenuItem("Replace overlapping regions",nullptr,&e.replaceOverlaps);
    ImGui::Separator();
  }
  ImGui::MenuItem("Snap to grid","Cmd+4",&e.snap);
  ImGui::MenuItem("Triplets","Cmd+3",&e.triplet);
  ImGui::MenuItem("Lock envelopes to timeline",nullptr,&e.lockEnvelopes);
}
void editorGrid(State& s) {
  auto& e=s.editor;
  ImGui::Checkbox("Snap",&e.snap);
  hint("Cmd+4 toggles snapping. Hold Cmd while dragging for free movement.");
  ImGui::SameLine();
  std::string label=e.division ? "1/"+std::to_string(e.division) : "Auto";
  ImGui::SetNextItemWidth(69);
  if (ImGui::BeginCombo("##grid",label.c_str())) {
    for (int n : {0,1,2,4,8,16,32,64}) {
      auto name=n ? "1/"+std::to_string(n) : "Auto";
      if (ImGui::Selectable(name.c_str(),e.division==n)) e.division=n;
    }
    ImGui::EndCombo();
  }
  ImGui::SameLine();
  ImGui::Checkbox("Triplet",&e.triplet);
}
void drawEditBar(State& s) {
  if (!s.song()) return;
  auto& e=s.editor;
  bool roll=rollFocus(s);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,ImVec2(6,3));
  editorGrid(s);
  ImGui::SameLine();
  ImGui::TextDisabled(" / ");
  ImGui::SameLine();
  ImGui::BeginDisabled(!s.session.canUndo());
  if (ImGui::Button("Undo")) s.session.undo();
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::BeginDisabled(!s.session.canRedo());
  if (ImGui::Button("Redo")) s.session.redo();
  ImGui::EndDisabled();
  ImGui::SameLine();
  if(!roll) {
    ImGui::Checkbox("Time",&e.rangeTool);
    hint("R toggles time selection. Drag across regions or drag the ruler to select all tracks.");
    ImGui::SameLine();
  }
  ImGui::BeginDisabled(roll?e.notes.empty():e.regions.empty() && !e.range.valid());
  if (ImGui::Button("Duplicate")) command(s,Action::Duplicate);
  hint(e.range.valid()?"Repeat over the next passage. Shift+Cmd+D inserts time on all tracks.":
       !roll && s.set->nativeProject && e.replaceOverlaps?"Cmd+D repeats after the selection, replacing overlaps. Cmd+Z restores them.":"Cmd+D");
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::BeginDisabled(roll?e.notes.empty():e.regions.size()!=1);
  if (ImGui::Button(roll?"Quantize":"Split")) command(s,roll?Action::Quantize:Action::Split);
  hint(roll?"Cmd+U snaps note starts to the grid":"Click inside a region, then Cmd+E");
  ImGui::EndDisabled();
  if(e.range.valid() && !roll) {
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(.43f,.84f,.94f,1),"%.2f bars / %d tracks",e.range.length()/bar(s),e.range.bottom-e.range.top+1);
    if(s.set->nativeProject && ImGui::GetContentRegionAvail().x>820) {
      ImGui::SameLine();if(ImGui::Button("Duplicate time")) passage(s,Session::Time::Duplicate);
    }
  } else if (ImGui::GetContentRegionAvail().x>665) {
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(.43f,.84f,.94f,1),roll?"   Notes  %zu":"   Regions  %zu",roll?e.notes.size():e.regions.size());
    ImGui::SameLine();
    ImGui::TextDisabled("  %s",beatsToBBS(e.cursor,s.set->sigNum,s.set->sigDen).c_str());
    if (ImGui::GetContentRegionAvail().x>840) {
      ImGui::SameLine();
      ImGui::Checkbox("Lock envelopes",&e.lockEnvelopes);
      hint("Allow region edits on automated tracks. Keep track automation fixed to the timeline.");
    }
  }
  ImGui::PopStyleVar();
}

namespace {
std::string pitchName(int key) {
  static const char* names[]={"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
  if (key<0 || key>127) return "-";
  return names[key%12]+std::to_string(key/12-2);
}
const char* kitLabel(int key) {
  switch(key) {
    case 35:case 36:return "Kick";
    case 38:case 39:case 40:return "Clap";
    case 42:case 44:return "Hat";
    case 46:return "Open";
    default:return "";
  }
}
void pianoRoll(State& s, MidiClip& c) {
  auto& io=ImGui::GetIO();
  auto& e=s.editor;
  auto& d=e.noteDrag;
  bool kit=false;
  for(auto& dev:s.track(s.selTrack)->devices)
    if(dev->className=="EasyPantsOrbit" && int(dev->params[0]->value)==int(Voice::Kit)) kit=true;
  auto id=s.session.handle(c.t.uid);
  auto* dl=ImGui::GetWindowDrawList();
  const auto& t=c.t;
  const double first=t.loopStart+t.startRelative;
  const double lo=t.loopOn ? std::min(first,t.loopStart) : first;
  const double hi=t.loopOn ? t.loopEnd : first+t.end-t.start;
  if (!(hi>lo)) {ImGui::TextDisabled("No playable MIDI range");return;}
  ImGui::TextColored(ImVec4(.45,.88,.94,1),"Piano Roll");
  ImGui::SameLine();
  if (ImGui::SmallButton("Fit")) e.framed.clear();
  ImGui::SameLine();
  if (ImGui::SmallButton("-##roll")) e.rollScale=std::max(1.,e.rollScale/1.5);
  ImGui::SameLine();
  if (ImGui::SmallButton("+##roll")) e.rollScale=std::min(600.,e.rollScale*1.5);
  ImGui::SameLine();
  ImGui::Checkbox("Audition",&e.audition);
  hint("Hear notes as you edit with the transport stopped");
  ImGui::SameLine();
  if (t.loopOn) { ImGui::TextColored(ImVec4(1,.77,.32,1),"All repeats"); ImGui::SameLine(); }
  if (e.notes.empty()) ImGui::TextDisabled("Double-click to draw   /   Drag below for a velocity ramp");
  else {
    auto notes=picked(s);
    if (!notes.empty()) {
      const auto& n=notes.front();
      ImGui::Text("%zu selected     %s     Beat %.3f     Length %.3f     Velocity %.1f",
                  notes.size(),pitchName(n.key).c_str(),n.time,n.duration,n.velocity);
    }
  }
  ImVec2 p=ImGui::GetCursorScreenPos(),size=ImGui::GetContentRegionAvail(),m=io.MousePos;
  if (size.y<85 || size.x<150) return;
  ImGui::InvisibleButton("##roll",size,ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
  bool hover=ImGui::IsItemHovered();
  float x0=p.x+60, x1=p.x+size.x-3, y0=p.y+20, y1=p.y+size.y-6;
  float velH=std::clamp(size.y*.26f,34.f,84.f),vy=y1-velH;
  float row=14, bottom=vy-8;
  int count=std::max(1,int((bottom-y0)/row));
  if (e.framed!=id) {
    e.framed=id;
    e.rollScale=std::clamp(double(x1-x0-2)/(hi-lo),1.,400.);
    e.rollStart=e.noteCursor=lo;
    int min=127,max=0;
    for (auto& n : c.notes) if (n.time>=lo && n.time<hi) {min=std::min(min,n.key);max=std::max(max,n.key);}
    e.topKey=(min>max?(kit?40:60):(min+max)/2)+count/2;
  }
  if (hover && !d.kind) {
    if (cmd() && io.MouseWheel) {
      double at=e.rollStart+(m.x-x0)/e.rollScale;
      e.rollScale=std::clamp(e.rollScale*std::pow(1.2,io.MouseWheel),1.,600.);
      e.rollStart=at-(m.x-x0)/e.rollScale;
    } else if (io.KeyShift || io.MouseWheelH)
      e.rollStart-=(io.MouseWheelH?io.MouseWheelH:io.MouseWheel)*45/e.rollScale;
    else if (io.MouseWheel) e.topKey+=io.MouseWheel>0?2:-2;
  }
  e.topKey=std::clamp(e.topKey,std::min(127,count-1),127);
  e.rollStart=std::clamp(e.rollStart,lo,std::max(lo,hi-(x1-x0)/e.rollScale));
  auto px=[&](double beat){return float(x0+(beat-e.rollStart)*e.rollScale);};
  auto py=[&](int key){return y0+row*(e.topKey-key);};
  auto velY=[&](float v){return y1-v*velH/127;};
  auto align=[&](double v){return e.align(v,e.rollScale,bar(s),cmd());};
  double step=e.grid(e.rollScale,bar(s)), grid=step;
  while (grid*e.rollScale<5) grid*=2;
  double at=e.rollStart+(m.x-x0)/e.rollScale;
  int pitch=e.topKey-int(std::floor((m.y-y0)/row));
  bool onKey=hover && m.x<x0 && m.y>=y0 && m.y<bottom && pitch>=0 && pitch<=127;
  if(onKey) {
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if(ImGui::IsMouseClicked(0)) {e.piano=true;s.engine.audition(s.selTrack,pitch,96);}
    ImGui::SetTooltip("%s    MIDI %d",pitchName(pitch).c_str(),pitch);
  }
  dl->AddRectFilled(p,{x1,y1+6},ground,3);
  dl->PushClipRect({p.x,y0},{x1,bottom},true);
  for (int key=e.topKey;key>=0 && py(key)<bottom;--key) {
    float y=py(key);
    bool black=(0x54a>>(key%12))&1;
    ImU32 bg=black?IM_COL32(35,38,45,255):IM_COL32(46,50,57,255);
    dl->AddRectFilled({x0,y},{x1,y+row-1},bg);
    bool lit=onKey && pitch==key;
    dl->AddRectFilled({p.x,y},{x0-3,y+row-1},lit?aqua:black?IM_COL32(64,70,84,255):IM_COL32(195,201,211,255));
    auto label=kit?kitLabel(key):"";
    if (*label || key%12==0 || (hover && pitch==key))
      dl->AddText({p.x+6,y},black && !lit?ink:ground,*label?label:pitchName(key).c_str());
  }
  dl->PopClipRect();
  dl->AddText({p.x+4,vy},dim,"Velocity");
  dl->AddText({p.x+4,y1-12},dim,"1 - 127");
  dl->PushClipRect({x0,p.y},{x1,y1+6},true);
  double labelStep=bar(s);
  while (labelStep*e.rollScale<45) labelStep*=2;
  for (double b=std::floor(e.rollStart/grid)*grid;px(b)<x1;b+=grid) {
    bool beat=std::abs(b-std::round(b))<1e-6;
    dl->AddLine({px(b),y0},{px(b),y1},beat?IM_COL32(130,143,158,110):IM_COL32(130,143,158,45));
  }
  for (double b=std::floor(e.rollStart/labelStep)*labelStep;px(b)<x1;b+=labelStep) {
    dl->AddLine({px(b),p.y+2},{px(b),y1},IM_COL32(158,176,196,140));
    dl->AddText({px(b)+4,p.y+3},dim,std::to_string(1+int(std::round(b/bar(s)))).c_str());
  }
  if (px(hi)<x1) dl->AddRectFilled({px(hi),p.y},{x1,y1+4},IM_COL32(12,14,19,186));
  dl->AddLine({px(e.noteCursor),p.y},{px(e.noteCursor),y1},amber);
  double ph=s.engine.playing()?s.engine.audibleBeat():s.engine.beat();
  if (ph>=t.start && ph<t.end) {
    double local=first+ph-t.start;
    if (t.loopOn && local>=hi && hi>t.loopStart) local=t.loopStart+std::fmod(local-t.loopStart,hi-t.loopStart);
    dl->AddLine({px(local),p.y},{px(local),y1},ink,1.5f);
  }
  const MidiNote *hit=nullptr,*anchor=nullptr;
  auto kind=Drag::Move;
  float best=10;
  for (auto& n : c.notes) {
    if (!n.enabled || n.noteId<0 || n.time<lo-1e-9 || n.time>=hi) continue;
    if (n.noteId==d.note) anchor=&n;
    if (!hover || m.x<x0) continue;
    float l=px(n.time),r=std::max(l+4,px(n.time+n.duration)),y=py(n.key);
    if (m.y>=y0 && m.y<bottom && m.y>=y && m.y<y+row && m.x>=l && m.x<=r) {
      hit=&n;
      float edge=std::min(4.f,(r-l)*.23f);
      kind=m.x<l+edge?Drag::Left:m.x>r-edge?Drag::Right:Drag::Move;
    }
    if (m.y>=vy-5) {
      float distance=std::abs(m.x-l)+std::abs(m.y-velY(n.velocity))*.4f;
      if (distance<best) {best=distance;hit=&n;kind=Drag::Velocity;}
    }
  }
  if (hit && !d.kind) {
    ImGui::SetMouseCursor(kind==Drag::Velocity?ImGuiMouseCursor_ResizeNS:kind==Drag::Move?ImGuiMouseCursor_Hand:ImGuiMouseCursor_ResizeEW);
    ImGui::SetTooltip("%s     %.3f beats     Velocity %.1f",pitchName(hit->key).c_str(),hit->duration,hit->velocity);
  }
  if (d.kind && (d.revision!=s.session.revision() || io.AppFocusLost || d.id!=id)) d={};
  if (hover && (ImGui::IsMouseClicked(0)||ImGui::IsMouseClicked(1)) && m.x>=x0) {
    e.piano=true;
    e.noteCursor=std::clamp(align(at),lo,hi);
    bool context=ImGui::IsMouseClicked(1),dbl=ImGui::IsMouseDoubleClicked(0);
    if (hit) {
      if (io.KeyShift && !context && e.notes.erase(hit->noteId)) d={};
      else {
        if (!io.KeyShift && !e.notes.count(hit->noteId)) e.notes.clear();
        e.notes.insert(hit->noteId);
        if (dbl) {
          e.notes={hit->noteId};
          command(s,Action::Delete);
        } else if (!context) {
          d={kind,id,s.session.revision(),m,at,hit->noteId,io.KeyAlt};
          if(e.audition && kind==Drag::Move) {
            d.heard=hit->key;
            s.engine.audition(s.selTrack,hit->key,int(hit->velocity));
          }
        }
      }
    } else {
      if (!io.KeyShift) e.notes.clear();
      if (!context && m.y>=y0 && m.y<bottom) {
        if (dbl && at<hi) {
          double start=e.snap && !cmd()?std::floor(at/step)*step:at;
          start=std::max(lo,start);
          MidiNote n{start,std::min(step,hi-start),pitch};
          editLater(s,[&s,i=s.selTrack,id,n]{
            auto why=s.session.insertNotes(i,id,{n});
            if(why.empty() && s.editor.audition) s.engine.audition(i,n.key,int(n.velocity));
            return why;
          });
        } else d={Drag::Box,id,s.session.revision(),m,at};
      } else if(!context && m.y>=vy-4) d={Drag::Ramp,id,s.session.revision(),m,at};
    }
    if (context) ImGui::OpenPopup("Note actions");
  }
  bool moving=d.kind && io.MouseDragMaxDistanceSqr[0]>=4;
  int transpose=0;
  double delta=0, length=0, velocity=0;
  ImVec2 a{std::min(d.origin.x,m.x),std::min(d.origin.y,m.y)},b{std::max(d.origin.x,m.x),std::max(d.origin.y,m.y)};
  if (moving && d.kind==Drag::Box) {
    dl->AddRectFilled(a,b,IM_COL32(92,215,249,39));
    dl->AddRect(a,b,aqua);
    if (ImGui::IsMouseReleased(0)) for (auto& n : c.notes)
      if (n.enabled && n.noteId>=0 && n.time>=lo && n.time<hi && px(n.time+n.duration)>=a.x &&
          px(n.time)<=b.x && py(n.key)+row>=a.y && py(n.key)<=b.y) e.notes.insert(n.noteId);
  } else if (moving && anchor) {
    double dx=at-d.anchor;
    if (d.kind==Drag::Velocity) velocity=std::round((d.origin.y-m.y)*127/velH);
    if (d.kind==Drag::Move) {
      delta=align(dx);
      transpose=int(std::round((d.origin.y-m.y)/row));
      if(e.audition && d.heard!=anchor->key+transpose && ImGui::IsMouseDown(0)) {
        d.heard=anchor->key+transpose;
        s.engine.audition(s.selTrack,d.heard,int(anchor->velocity));
      }
    }
    if (d.kind==Drag::Left) {delta=align(anchor->time+dx)-anchor->time;length=-delta;}
    if (d.kind==Drag::Right) length=align(anchor->time+anchor->duration+dx)-anchor->time-anchor->duration;
    ImGui::SetTooltip("%s   %s     Beat %.3f     Length %.3f     Velocity %.1f",
       d.copy?"Copy":"Edit",pitchName(anchor->key+transpose).c_str(),anchor->time+delta,anchor->duration+length,
       std::clamp(anchor->velocity+velocity,1.,127.));
    if (ImGui::IsMouseReleased(0)) transform(s,delta,transpose,length,velocity,d.copy && d.kind==Drag::Move);
  }
  ImU32 base=liveColor(c.t.color);
  bool ramp=moving && d.kind==Drag::Ramp && std::abs(d.origin.x-m.x)>=2;
  std::vector<Session::NoteEdit> changes;
  float yA=std::clamp(d.origin.y,vy,y1),yB=std::clamp(m.y,vy,y1);
  auto velocityAt=[&](float y){return std::clamp(std::round((y1-y)*127/velH),1.f,127.f);};
  if(ramp) {
    dl->AddLine({d.origin.x,yA},{m.x,yB},aqua,2);
    ImGui::SetTooltip("Velocity   %.0f to %.0f",velocityAt(yA),velocityAt(yB));
  } else if(hover && m.y>=vy && !hit && !d.kind)
    ImGui::SetTooltip("Drag a ramp across notes. Hold Shift to limit it to selected notes.");
  for (auto& n : c.notes) {
    if (n.time<lo-1e-9 || n.time>=hi) continue;
    bool sel=e.notes.count(n.noteId), preview=sel && moving && anchor;
    float left=px(n.time+(preview?delta:0)),right=px(n.time+n.duration+(preview?delta+length:0));
    float top=py(n.key+(preview?transpose:0)),v=std::clamp(n.velocity+float(preview?velocity:0),1.f,127.f);
    if(ramp && n.enabled && n.noteId>=0 && left>=a.x-1 && left<=b.x+1 && (e.notes.empty() || sel)) {
      v=velocityAt(yA+(yB-yA)*(left-d.origin.x)/(m.x-d.origin.x));
      if(ImGui::IsMouseReleased(0) && v!=n.velocity) changes.push_back({n.noteId,n.key,v,{},{}});
      sel=true;
    }
    ImU32 color=sel?amber:n.enabled?shade(base,.62f+v*.004f):dim;
    if (preview && d.copy) dl->AddRect({px(n.time),py(n.key)},{px(n.time+n.duration),py(n.key)+row-1},dim,2);
    if (left>x1 || right<x0) continue;
    if (top>=y0 && top+row<=bottom+1) {
      ImVec2 end{std::max(left+3,right-1),top+row-1};
      dl->AddRectFilled({left,top+1},end,color,2);
      if (sel || hit==&n) dl->AddRect({left,top+1},end,ink,2,1.4f);
      if (right-left>32) dl->AddText({left+4,top},ground,pitchName(n.key+(preview?transpose:0)).c_str());
    }
    dl->AddLine({left+1,y1},{left+1,velY(v)},color,sel?2.5f:1.5f);
    dl->AddCircleFilled({left+1,velY(v)},sel?4.6f:3.4f,color);
    if (hit==&n || sel) dl->AddCircle({left+1,velY(v)},5,ink);
  }
  dl->PopClipRect();
  if(!changes.empty()) editLater(s,[&s,i=s.selTrack,id,changes=std::move(changes)]{
    return s.session.notes(i,id,changes);
  });
  if (!ImGui::IsMouseDown(0)) d={};
  if (ImGui::BeginPopup("Note actions")) {editorMenu(s);ImGui::EndPopup();}
}

void audioEditor(State& s,const AudioClip& c) {
  auto& e=s.editor;
  auto& t=c.t;
  auto id=s.session.handle(t.uid);
  int i=s.selTrack;
  auto& io=ImGui::GetIO();
  bool locked=c.protectedEdges || c.warped || t.loopOn || c.pitchCoarse || c.pitchFine || !s.song()->tempo->constant();
  double bpm=s.song()->tempo->tempoAt(t.start);
  double in=c.fadeBeats(true,bpm), out=c.fadeBeats(false,bpm), len=t.end-t.start;
  auto& lane=s.track(i)->audioClips;
  auto after=std::find_if(lane.begin(),lane.end(),[&](const auto& next){
    return !next.t.disabled && std::abs(next.t.start-t.end)<1e-8;
  });
  bool joined=after!=lane.end() && after->crossfadeIn==1;
  ImGui::TextColored(ImVec4(.45,.88,.94,1),"Audio");
  ImGui::SameLine();
  static float gain=0;
  ImGui::SetNextItemWidth(116);
  if(ImGui::GetActiveID()!=ImGui::GetID("##clipGain")) gain=std::max(-60.f,float(ampToDb(c.gain)));
  ImGui::DragFloat("##clipGain",&gain,.1f,-60,24,"Gain %.1f dB",ImGuiSliderFlags_AlwaysClamp);
  if(ImGui::IsItemDeactivatedAfterEdit()) editLater(s,[&s,i,id,value=gain]{return s.session.gain(i,id,value);});
  hint("Drag to adjust region gain. Cmd-click to type a value.");
  if(ImGui::GetContentRegionAvail().x>690) {
    ImGui::SameLine();
    ImGui::Text("%.2f beats   /   %.3f s offset",len,t.loopStart+t.startRelative);
  }
  ImGui::SameLine();
  ImGui::BeginDisabled(locked);
  if (ImGui::SmallButton("Reset fades")) fadeSelection(s,Fade::Reset);
  ImGui::SameLine();
  if (ImGui::SmallButton("Remove fades")) fadeSelection(s,Fade::Clear);
  if (after!=lane.end() && !joined) {
    ImGui::SameLine();
    if (ImGui::SmallButton("Crossfade next")) fadeSelection(s,Fade::JoinAfter);
  }
  ImGui::EndDisabled();
  if(s.set->nativeProject && !locked) {
    bool follow=c.sourceBpm>0;
    if(ImGui::Checkbox("Follow tempo",&follow))
      editLater(s,[&s,i,id,follow]{return s.session.followTempo(i,id,follow);});
    hint("Keep the region in time as BPM changes. Turn off to restore the recording's original speed.");
    auto curveMenu=[&](bool incoming) {
      ImGui::SameLine();
      ImGui::TextDisabled("%s",incoming?"In":joined?"Join":"Out");
      ImGui::SameLine();
      double k=incoming?c.curveIn:c.curveOut;
      ImGui::SetNextItemWidth(117);
      ImGui::BeginDisabled(incoming && c.crossfadeIn);
      if(ImGui::BeginCombo(incoming?"##curveIn":"##curveOut",k==1?"Equal power":k==-1?"Slow":k==0?"Linear":"Custom")) {
        for(int v:{0,1,-1})
          if(ImGui::Selectable(v==1?"Equal power":v==-1?"Slow":"Linear",k==v))
            editLater(s,[&s,i,id,incoming,v]{return s.session.curve(i,id,incoming,v);});
        ImGui::EndCombo();
      }
      ImGui::EndDisabled();
    };
    curveMenu(true);curveMenu(false);
  }
  if (locked) ImGui::TextDisabled("Protected edges. Warp, loops, pitch shifts, curves and tempo changes are read-only here.");
  else if (joined || c.crossfadeIn) ImGui::TextDisabled("Linked crossfade. Drag the outgoing square on the left region to adjust. Remove fades to unlink.");
  else ImGui::TextDisabled(s.set->nativeProject?"Drag squares for fades, circles for shape, lower edges for trim. Cmd bypasses snap.":"Drag the top squares to fade, or the lower edges to trim. Hold Cmd to bypass snapping.");
  ImVec2 p=ImGui::GetCursorScreenPos(),size=ImGui::GetContentRegionAvail(),m=io.MousePos;
  if (size.x<110 || size.y<46) return;
  ImGui::InvisibleButton("##audio",size);
  auto* dl=ImGui::GetWindowDrawList();
  float l=p.x+7,r=p.x+size.x-7,y=p.y+24,bottom=p.y+size.y-7;
  double scale=(r-l)/len;
  auto x=[&](double v){return float(l+v*scale);};
  auto& d=e.noteDrag;
  auto kind=Drag::None;
  double kIn=c.curveIn,kOut=c.curveOut;
  auto yMid=[&](double k){return bottom-(bottom-y)*fadeGain(.5f,k);};
  auto nearCurve=[&](double left,double right,double k) {
    return (right-left)*scale>24 && std::abs(m.x-x((left+right)*.5))<9 && std::abs(m.y-yMid(k))<9;
  };
  if (ImGui::IsItemHovered()) {
    if (m.y<=y+10) {
      if (std::abs(m.x-x(in))<12) kind=Drag::In;
      else if (std::abs(m.x-x(len-out))<12) kind=Drag::Out;
    } else if (std::abs(m.x-l)<9) kind=Drag::Left;
    else if (std::abs(m.x-r)<9) kind=Drag::Right;
    if(s.set->nativeProject && !locked) {
      if(!c.crossfadeIn && nearCurve(0,in,kIn)) kind=Drag::CurveIn;
      if(nearCurve(len-out,len,kOut)) kind=Drag::CurveOut;
    }
    bool curve=kind==Drag::CurveIn || kind==Drag::CurveOut;
    if (kind && !locked) ImGui::SetMouseCursor(curve?ImGuiMouseCursor_ResizeNS:ImGuiMouseCursor_ResizeEW);
    if(curve) ImGui::SetTooltip("Drag up for equal power or down for a slower fade. Double-click for linear.");
    if (ImGui::IsMouseClicked(0)) {
      e.cursor=std::clamp(e.align(t.start+(m.x-l)/scale,scale,bar(s),cmd()),t.start,t.end);
      if(curve && ImGui::IsMouseDoubleClicked(0))
        editLater(s,[&s,i,id,incoming=kind==Drag::CurveIn]{return s.session.curve(i,id,incoming,0);});
      else if (!locked && kind) d={kind,id,s.session.revision(),m};
    }
  }
  if (d.kind && (d.id!=id || d.revision!=s.session.revision() || io.AppFocusLost)) d={};
  double a=0,b=len;
  if (d.kind && io.MouseDragMaxDistanceSqr[0]>=4) {
    double dx=(m.x-d.origin.x)/scale;
    auto snap=[&](double v){return e.align(v,scale,bar(s),cmd());};
    if (d.kind==Drag::In) in=std::clamp(snap(in+dx),0.,std::max(0.,len-out));
    if (d.kind==Drag::Out) out=std::clamp(snap(out-dx),0.,std::max(0.,len-in));
    if (d.kind==Drag::Left) a=std::clamp(snap(dx),0.,std::max(0.,len-1./64));
    if (d.kind==Drag::Right) b=std::clamp(snap(len+dx),std::min(1./64,len),len);
    if(d.kind==Drag::CurveIn || d.kind==Drag::CurveOut) {
      bool incoming=d.kind==Drag::CurveIn;
      double& k=incoming?kIn:kOut;
      k=std::clamp(k+4.*(d.origin.y-m.y)/(bottom-y),-1.,1.);
      if(ImGui::IsMouseReleased(0)) editLater(s,[&s,i,id,incoming,k]{return s.session.curve(i,id,incoming,k);});
    } else if (ImGui::IsMouseReleased(0) && d.kind==Drag::Out && joined)
      editLater(s,[&s,i,id,out]{return s.session.fades(i,{id},Fade::JoinAfter,out);});
    else if (ImGui::IsMouseReleased(0))
      editLater(s,[&s,i,id,l=t.start+a,r=t.start+b,in,out]{return s.session.resize(i,id,l,r,in,out);});
  }
  if (!ImGui::IsMouseDown(0)) d={};
  dl->AddRectFilled({l,y},{r,bottom},ground,2);
  const RenderedAudio* audio=nullptr;
  for (auto& rc : s.song()->tracks[i]->clips) if (rc->clip==&c) audio=rc->audio.load();
  float center=(y+bottom)/2,h=(bottom-y)*.46f;
  if (audio && !audio->peaks.empty()) {
    size_t blocks=audio->peaks.size()/2;
    for (int k=0;k<int(r-l);++k) {
      auto first=size_t(k*blocks/(r-l)), last=std::min(blocks,size_t((k+1)*blocks/(r-l))+1);
      float low=0,high=0;
      for (auto j=first;j<last;j+=std::max<size_t>(1,(last-first)/32)) {
        low=std::min(low,audio->peaks[j*2]);
        high=std::max(high,audio->peaks[j*2+1]);
      }
      float g=h*float(dbToAmp(gain))/std::max(.0001f,audio->peak);
      dl->AddLine({l+k,std::max(y,center-high*g)},{l+k,std::min(bottom,center-low*g+1)},liveColor(t.color));
    }
  } else dl->AddText({l+12,center},dim,audio?"Missing media":"Loading audio...");
  dl->AddRectFilled({l,y},{x(a),bottom},IM_COL32(0,0,0,165));
  dl->AddRectFilled({x(b),y},{r,bottom},IM_COL32(0,0,0,165));
  auto fade=[&](float edge,float end,double k,ImU32 color,bool handles) {
    for(int j=0;j<=32;++j) {
      float p=j/32.f;
      dl->PathLineTo({edge+(end-edge)*p,bottom-(bottom-y)*fadeGain(p,k)});
    }
    dl->PathStroke(color,ImDrawFlags_None,2.f);
    if(!locked && handles) {
      dl->AddRectFilled({end-5,y-5},{end+5,y+5},amber,2);
      if(s.set->nativeProject && std::abs(edge-end)>24) {
        dl->AddCircleFilled({(edge+end)*.5f,yMid(k)},5,ground);
        dl->AddCircle({(edge+end)*.5f,yMid(k)},5,amber,0,2);
      }
    }
  };
  fade(x(a),x(a+in),kIn,ink,!c.crossfadeIn);fade(x(b),x(b-out),kOut,ink,true);
  if (joined) fade(x(b-out),x(b),kOut,aqua,false);
  if (e.cursor>=t.start && e.cursor<t.end) dl->AddLine({x(e.cursor-t.start),y},{x(e.cursor-t.start),bottom},amber);
  char label[80];
  if (c.crossfadeIn) std::snprintf(label,sizeof label,"Linked to previous");
  else if (!in && c.defaultFadeIn) std::snprintf(label,sizeof label,"Fade in   Auto 4 ms");
  else std::snprintf(label,sizeof label,"Fade in   %.3f beats",in);
  dl->AddText({l,p.y},ink,label);
  if (!out && c.defaultFadeOut) std::snprintf(label,sizeof label,"Fade out   Auto 4 ms");
  else std::snprintf(label,sizeof label,"%s   %.3f beats",joined?"Crossfade":"Fade out",out);
  dl->AddText({r-ImGui::CalcTextSize(label).x,p.y},ink,label);
}
} // namespace

void drawEditor(State& s) {
  auto& e=s.editor;
  auto* track=s.track(s.selTrack);
  if (!track || e.regions.size()!=1) {
    ImGui::TextDisabled("Select one region to edit. Double-click an empty MIDI lane to create a bar.");
    return;
  }
  if (track->frozen) {ImGui::TextDisabled("This track is frozen.");return;}
  ImGui::PushFont(gFontSmall);
  if (auto* clip=midi(s)) pianoRoll(s,*clip);
  else for (auto& c : track->audioClips) if (e.regions.count(s.session.handle(c.t.uid))) audioEditor(s,c);
  ImGui::PopFont();
}
} // namespace tgp::ui
