// Arrangement view: ruler, track headers, clips with waveforms, playhead.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "imgui_internal.h"
#include "ui/ui.h"
#include "devices/orbit.h"

namespace tgp::ui {

namespace {

constexpr float kHeaderW = 236.f;
constexpr float kRulerH = 42.f;

struct Row {
  int index;        // into song->tracks
  int depth;
  float y, h;
};

bool hiddenByFold(Song& sg, int i) {
  for (int p = sg.tracks[size_t(i)]->parent; p >= 0; p = sg.tracks[size_t(p)]->parent)
    if (sg.tracks[size_t(p)]->model->folded) return true;
  return false;
}

using Drag = Editor::Drag;
}  // namespace

void drawArrangement(State& s, ImVec2 pos, ImVec2 size) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImGuiIO& io = ImGui::GetIO();
  dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(14, 24, 39, 255));
  Song* sg = s.song();
  if (!sg) {
    const char* msg = "Open a Live Set: File > Open Set..., the browser on the left, or drop an .als here";
    ImVec2 ts = ImGui::CalcTextSize(msg);
    dl->AddText(ImVec2(pos.x + (size.x - ts.x) / 2, pos.y + size.y / 2 - 8), IM_COL32(149, 172, 198, 255), msg);
    return;
  }
  LiveSet& set = *sg->set;
  const TempoMap& tm = *sg->tempo;
  const double rate = sg->sampleRate;
  const float x0 = pos.x + kHeaderW, W = std::max(50.f, size.x - kHeaderW);
  const float yTop = pos.y + kRulerH;
  const float H = size.y - kRulerH;
  ImGui::SetCursorScreenPos({x0,pos.y});
  ImGui::InvisibleButton("##arr", {W,size.y}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
  const bool hovered = ImGui::IsItemHovered() || (io.MousePos.x<x0 && ImGui::IsWindowHovered());
  const ImVec2 m = io.MousePos;
  const bool inTimeline = hovered && m.x >= x0;

  if(s.fitSong) {
    s.fitSong=false;
    double end=std::max(4.,s.set->songEnd);
    s.pxPerBeat=std::clamp((W-6)/end,.2,400.);
    // The first Metal frame may precede the main menu's measured height.
    const float inset=ImGui::GetFrameCount()<=1?ImGui::GetFrameHeight():0;
    const float buses=s.selTrack>=sg->firstReturn?10.f+40.f*(s.selTrack-sg->firstReturn+1):0.f;
    s.trackHeight=std::clamp(std::floor((H-3-inset-buses)/std::max(1,sg->firstReturn)),32.f,82.f);
    s.scrollY=s.scrollBeat=0;
  }

  // ---- rows
  std::vector<Row> rows;
  float y = 0;
  for (int i = 0; i < sg->firstReturn; ++i) {
    if (hiddenByFold(*sg, i)) continue;
    rows.push_back({i, sg->tracks[size_t(i)]->depth, y, s.trackHeight});
    y += s.trackHeight;
  }
  y += 10;
  for (int i = sg->firstReturn; i <= sg->masterIndex; ++i) {
    rows.push_back({i, 0, y, 40.f});
    y += 40.f;
  }
  const float contentH = y;
  if (s.revealLane) {
    for (auto& r : rows) if (r.index==s.selTrack && (r.y<s.scrollY || r.y+r.h>s.scrollY+H))
      s.scrollY=r.y-(H-r.h)/2;
    s.revealLane=false;
  }

  // ---- scroll and zoom
  double visBeats = W / s.pxPerBeat;
  if (hovered && io.MouseWheel != 0 && (io.KeyCtrl || io.KeySuper) && inTimeline) {
    double at = s.scrollBeat + (m.x - x0) / s.pxPerBeat;
    s.pxPerBeat = std::clamp(s.pxPerBeat * std::pow(1.15, io.MouseWheel), 0.2, 400.0);
    s.scrollBeat = at - (m.x - x0) / s.pxPerBeat;
  } else if (hovered && (io.MouseWheelH != 0 || (io.KeyShift && io.MouseWheel != 0))) {
    double d = (io.MouseWheelH != 0 ? -io.MouseWheelH : -io.MouseWheel) * 40.0 / s.pxPerBeat;
    s.scrollBeat += d;
    s.follow = false;
  } else if (hovered && io.MouseWheel != 0) {
    s.scrollY -= io.MouseWheel * 40.f;
  }
  s.scrollY = std::clamp(s.scrollY, 0.f, std::max(0.f, contentH - H + 20));
  s.scrollBeat = std::max(-4.0, s.scrollBeat);
  visBeats = W / s.pxPerBeat;
  auto bx = [&](double b) { return float(x0 + (b - s.scrollBeat) * s.pxPerBeat); };
  auto xb = [&](float x) { return s.scrollBeat + (x - x0) / s.pxPerBeat; };

  // playhead and follow
  const bool playing = s.engine.playing();
  const double ph = playing ? s.engine.audibleBeat() : s.engine.beat();
  if (playing && s.follow && !s.editor.regionDrag.kind) {
    float px = bx(ph);
    if (px > x0 + W - 3 || px < x0) s.scrollBeat = std::max(0.,ph - visBeats * 0.08);
  }

  // ---- grid step
  const double barLen = set.sigNum * 4.0 / set.sigDen;
  double step = barLen;
  while (step * s.pxPerBeat < 60) step *= 2;
  double sub=s.editor.grid(s.pxPerBeat,barLen);
  while (sub*s.pxPerBeat<5) sub*=2;
  auto& e=s.editor;
  auto& d=e.regionDrag;
  auto align=[&](double beat){return e.align(beat,s.pxPerBeat,barLen,io.KeyCtrl||io.KeySuper);};
  auto cursor=std::max(0.,align(xb(m.x)));
  int row=-1;
  float rowY=0;
  if (m.y>=yTop && m.y<yTop+H) for (auto& r : rows) {
    float top=yTop+r.y-s.scrollY;
    if (m.y>=top && m.y<top+r.h) {row=r.index;rowY=top;break;}
  }
  bool click=ImGui::IsMouseClicked(0), context=ImGui::IsMouseClicked(1);
  if (row>=0 && hovered && m.x<x0-62 && click) {s.session.select(row);e.clear();}
  bool onLane=row>=0 && row<sg->firstReturn;
  bool inRange=e.range.valid() && row>=e.range.top && row<=e.range.bottom && cursor>=e.range.from && cursor<e.range.to;
  if(inTimeline && !d.kind && onLane && context && inRange) ImGui::OpenPopup("Region actions");
  else if(inTimeline && !d.kind && onLane && click && e.rangeTool && !ImGui::IsMouseDoubleClicked(0)) {
    s.session.select(row);e.clear();e.cursor=cursor;
    d={Drag::Box,"",s.session.revision(),m,cursor,row};
  } else if (row>=0 && inTimeline && !d.kind) {
    Track* t=s.track(row);
    bool hit=false;
    auto region=[&](const ClipTiming& c,const AudioClip* audio) {
      float l=bx(c.start), r=bx(c.end);
      if (hit || m.x<l || m.x>=r || c.disabled) return;
      hit=true;
      auto id=s.session.handle(c.uid);
      auto kind=Drag::Move;
      bool fadeZone=audio && r-l>22 && m.y>=rowY+14 && m.y<rowY+27;
      if (fadeZone && std::abs(m.x-std::clamp(bx(c.start+audio->fadeBeats(true,tm.tempoAt(c.start))),l+5,r-5))<6) kind=Drag::In;
      else if (fadeZone && std::abs(m.x-std::clamp(bx(c.end-audio->fadeBeats(false,tm.tempoAt(c.end))),l+5,r-5))<6) kind=Drag::Out;
      else if (r-l>=12 && m.x-l<5) kind=Drag::Left;
      else if (r-l>=12 && r-m.x<5) kind=Drag::Right;
      ImGui::SetMouseCursor(kind==Drag::Move ? ImGuiMouseCursor_Hand : ImGuiMouseCursor_ResizeEW);
      if (kind==Drag::In || kind==Drag::Out) ImGui::SetTooltip("Drag fade %s",kind==Drag::In?"in":"out");
      if (!click && !context) return;
      e.cursor=cursor;
      bool open=ImGui::IsMouseDoubleClicked(0);
      selectRegion(s,row,id,io.KeyShift && click,open);
      if (!click || open || !e.regions.count(id) || io.KeyShift) return;
      d={kind,id,s.session.revision(),m,xb(m.x),-1,io.KeyAlt};
    };
    for (auto& c : t->audioClips) region(c.t,&c);
    for (auto& c : t->midiClips) region(c.t,nullptr);
    if (!hit && (click || context)) {
      s.session.select(row);
      e.clear();
      e.cursor=cursor;
      if(click && onLane && !ImGui::IsMouseDoubleClicked(0)) d={Drag::Box,"",s.session.revision(),m,cursor,row};
      if (ImGui::IsMouseDoubleClicked(0) && t->type==TrackType::Midi)
        editLater(s,[&s,row,cursor,barLen] {
          auto why=s.session.createMidi(row,cursor,cursor+barLen);
          if (why.empty()) {s.show(Panel::Editor);s.editor.piano=true;}
          return why;
        });
    }
    if (context) ImGui::OpenPopup("Region actions");
  }
  if (ImGui::BeginPopup("Region actions")) {
    if (ImGui::MenuItem("Region Editor","E",false,e.regions.size()==1)) {
      s.show(Panel::Editor);
      e.piano=true;
    }
    editorMenu(s);
    ImGui::EndPopup();
  }
  if (d.kind && (io.AppFocusLost || d.revision!=s.session.revision())) d={};
  if(d.kind==Drag::Box && ImGui::IsMouseDragPastThreshold(0,3)) {
    const int last=std::max(0,sg->firstReturn-1);
    const int at=row<0 ? (m.y<yTop?0:last):std::min(row,last);
    int top=d.note<0?0:std::min(int(d.note),at);
    int bottom=d.note<0?last:std::max(int(d.note),at);
    e.range={std::min(cursor,d.anchor),std::max(cursor,d.anchor),top,bottom};
    e.regions.clear();e.notes.clear();
    e.cursor=e.range.from;
    if(e.range.valid()) ImGui::SetTooltip("%.2f bars   /   %d tracks",e.range.length()/barLen,bottom-top+1);
    if(ImGui::IsMouseDown(0)) {
      if(m.y>yTop+H-8 && d.note>=0) s.scrollY+=6;
      if(m.y<yTop+8 && d.note>=0) s.scrollY-=6;
      if(m.x>x0+W-6) s.scrollBeat+=6/s.pxPerBeat;
      if(m.x<x0+4) s.scrollBeat=std::max(0.,s.scrollBeat-6/s.pxPerBeat);
    }
  }
  // ---- lanes
  dl->PushClipRect(ImVec2(pos.x, yTop), ImVec2(pos.x + size.x, pos.y + size.y), true);
  // vertical grid
  for (double b = std::floor(s.scrollBeat / sub) * sub; b < s.scrollBeat + visBeats; b += sub) {
    float x = bx(b);
    bool bar = std::fmod(b + 1e-9, barLen) < 1e-6;
    dl->AddLine(ImVec2(x, yTop), ImVec2(x, pos.y + size.y), bar ? IM_COL32(46, 65, 86, 255) : IM_COL32(27, 41, 58, 255));
  }
  if (s.engine.loopOn()) {
    dl->AddRectFilled(ImVec2(bx(s.engine.loopStart()), yTop), ImVec2(bx(s.engine.loopEnd()), pos.y + size.y),
                      IM_COL32(255, 200, 60, 10));
  }


  for (auto& r : rows) {
    float ry = yTop + r.y - s.scrollY;
    if (ry > pos.y + size.y || ry + r.h < yTop) continue;
    RtTrack& rt = *sg->tracks[size_t(r.index)];
    Track& t = *rt.model;
    bool sel = s.selTrack == r.index;
    // lane background
    dl->AddRectFilled(ImVec2(x0, ry), ImVec2(pos.x + size.x, ry + r.h - 1),
                      sel ? IM_COL32(60, 92, 126, 95) : IM_COL32(0, 0, 0, 0));
    dl->AddLine(ImVec2(pos.x, ry + r.h - 1), ImVec2(pos.x + size.x, ry + r.h - 1), IM_COL32(10, 17, 27, 255));

    // clips
    bool muted = t.mixer.speaker && t.mixer.speaker->live.load() < 0.5f;
    for (auto& rc : rt.clips) {
      const AudioClip& c = *rc->clip;
      double cs = c.t.start, ce = c.t.end;

      float xa = bx(cs), xe = bx(ce);
      if (xe < x0 || xa > pos.x + size.x) continue;
      bool csel = e.regions.count(s.session.handle(c.t.uid));
      ImU32 cc = liveColor(c.t.color);
      if (muted || c.t.disabled) cc = IM_COL32(110, 110, 110, 255);
      ImVec2 a(std::max(xa, x0), ry + 1), b(std::min(xe, pos.x + size.x), ry + r.h - 2);
      dl->AddRectFilled(a, b, shade(cc, 0.42f), 2);
      dl->AddRectFilled(a, ImVec2(b.x, a.y + 14), cc, 2);
      if (csel) dl->AddRect(ImVec2(xa, ry + 1), ImVec2(xe, ry + r.h - 2), IM_COL32(255, 255, 255, 230), 2, 0, 1.5f);
      // name
      dl->PushClipRect(a, b, true);
      ImGui::PushFont(gFontSmall);
      dl->AddText(ImVec2(std::max(xa, x0) + 3, ry + 1), IM_COL32(20, 20, 20, 255), c.t.name.c_str());
      ImGui::PopFont();
      // waveform
      const RenderedAudio* au = rc->audio.load();
      float wy0 = ry + 15, wy1 = ry + r.h - 3, wc = 0.5f * (wy0 + wy1), wh = 0.5f * (wy1 - wy0);
      if (au && !au->peaks.empty() && wy1 - wy0 > 6) {
        size_t blocks = au->peaks.size() / 2;
        for (float x = a.x; x < b.x; x += 1.f) {
          double b0 = xb(x), b1 = xb(x + 1);
          int64_t s0 = int64_t(tm.seconds(b0) * rate) - au->start, s1 = int64_t(tm.seconds(b1) * rate) - au->start;
          int64_t k0 = std::max<int64_t>(0, s0 / RenderedAudio::kPeakBlock), k1 = std::min<int64_t>(int64_t(blocks), s1 / RenderedAudio::kPeakBlock + 1);
          if (k1 <= k0) continue;
          float lo = 0, hi = 0;
          int64_t stride = std::max<int64_t>(1, (k1 - k0) / 24);
          for (int64_t k = k0; k < k1; k += stride) { lo = std::min(lo, au->peaks[size_t(2 * k)]); hi = std::max(hi, au->peaks[size_t(2 * k + 1)]); }
          float g = 0.95f / std::max(1e-4f, au->peak);   // normalised per clip, as Live draws it
          dl->AddLine(ImVec2(x, wc - std::min(1.f, hi * g) * wh), ImVec2(x, wc - std::max(-1.f, lo * g) * wh + 1),
                      shade(cc, 1.25f));
        }
      } else if (!au) {
        ImGui::PushFont(gFontSmall);
        dl->AddText(ImVec2(std::max(xa, x0) + 3, wc - 7), IM_COL32(200, 200, 200, 160), c.warped ? "warping..." : "loading...");
        ImGui::PopFont();
      } else if (!au->error.empty()) {
        ImGui::PushFont(gFontSmall);
        dl->AddText(ImVec2(std::max(xa, x0) + 3, wc - 7), IM_COL32(255, 120, 90, 255), au->error.c_str());
        ImGui::PopFont();
      }
      if (xe-xa>22 && !c.t.disabled) {
        auto fade=[&](float edge,float x) {
          ImU32 color=IM_COL32(250,250,252,230);
          if (std::abs(edge-x)>1) dl->AddLine({edge,wy1},{x,wy0+5},color,1.6f);
          if (csel || row==r.index) {
            float h=std::clamp(x,xa+5,xe-5);
            dl->AddRectFilled({h-4,wy0+1},{h+4,wy0+9},color,1);
            dl->AddRect({h-4,wy0+1},{h+4,wy0+9},IM_COL32(0,0,0,170),1);
          }
        };
        fade(xa,bx(cs+c.fadeBeats(true,tm.tempoAt(cs))));
        fade(xe,bx(ce-c.fadeBeats(false,tm.tempoAt(ce))));
      }
      dl->PopClipRect();
      if (rc->extended) {
        float start=std::min(xa-5,bx(rc->extended->t.start));
        ImU32 tint=IM_COL32(110,238,255,230);
        dl->AddLine({start,wy1},{xa,wy0+5},tint,1.5f);
        dl->AddLine({start,wy0+5},{xa,wy1},tint,1.5f);
      }
    }
    // MIDI clips
    for (auto& mc : t.midiClips) {
      float xa = bx(mc.t.start), xe = bx(mc.t.end);
      if (xe < x0 || xa > pos.x + size.x) continue;
      ImU32 cc = muted || mc.t.disabled ? IM_COL32(110,110,110,255) : liveColor(mc.t.color);
      ImVec2 a(std::max(xa, x0), ry + 1), b(std::min(xe, pos.x + size.x), ry + r.h - 2);
      dl->AddRectFilled(a, b, shade(cc, 0.42f), 2);
      dl->AddRectFilled(a, ImVec2(b.x, a.y + 14), cc, 2);
      dl->PushClipRect(a, b, true);
      ImGui::PushFont(gFontSmall);
      dl->AddText(ImVec2(a.x + 3, ry + 1), IM_COL32(20, 20, 20, 255), mc.t.name.c_str());
      ImGui::PopFont();
      int lo = 127, hi = 0;
      for (auto& n : mc.notes) { lo = std::min(lo, n.key); hi = std::max(hi, n.key); }
      if (hi >= lo) {
        float ny0 = ry + 16, ny1 = ry + r.h - 4;
        float kh = std::max(1.5f, (ny1 - ny0) / float(hi - lo + 1));
        const auto& tt = mc.t;
        const double cs0 = tt.loopStart + tt.startRelative;
        auto drawNote = [&](double nb, const MidiNote& n) {
          if (nb < tt.start - 1e-9 || nb >= tt.end) return;
          float nx = bx(nb), nx1 = std::max(nx + 1.5f, bx(std::min(tt.end, nb + n.duration)));
          if (nx1 < x0 || nx > pos.x + size.x) return;
          float yk = ny1 - float(n.key - lo + 1) * kh;
          dl->AddRectFilled(ImVec2(nx, yk), ImVec2(nx1, yk + std::max(1.f, kh - 0.5f)), shade(cc, 1.3f));
        };
        if (!tt.loopOn || tt.loopEnd <= tt.loopStart) {
          for (auto& n : mc.notes) if (n.time >= cs0 - 1e-9) drawNote(tt.start + n.time - cs0, n);
        } else {
          const double len = tt.loopEnd - tt.loopStart, firstEnd = tt.start + (tt.loopEnd - cs0);
          for (auto& n : mc.notes) if (n.time >= cs0 - 1e-9 && n.time < tt.loopEnd) drawNote(tt.start + n.time - cs0, n);
          const double firstVisible=firstEnd+std::max(0.,std::floor((s.scrollBeat-firstEnd)/len))*len;
          const double stop=std::min(tt.end,s.scrollBeat+size.x/s.pxPerBeat);
          int remaining=int(2000000/mc.notes.size());
          for (double base = firstVisible; base < stop && remaining-->0 && base+len>base; base += len)
            for (auto& n : mc.notes) if (n.time >= tt.loopStart - 1e-9 && n.time < tt.loopEnd) drawNote(base + n.time - tt.loopStart, n);
        }
      }
      dl->PopClipRect();
      if (e.regions.count(s.session.handle(mc.t.uid)))
        dl->AddRect({xa,ry+1},{xe,ry+r.h-2},IM_COL32(255,255,255,240),2,2.f);
    }
  }
  if(e.range.valid()) for(auto& r:rows) if(r.index>=e.range.top && r.index<=e.range.bottom) {
    float top=yTop+r.y-s.scrollY;
    float left=std::max(x0,bx(e.range.from)),right=std::min(x0+W,bx(e.range.to));
    if(right>left) {
      dl->AddRectFilled({left,top},{right,top+r.h-1},IM_COL32(153,225,255,77));
      dl->AddRect({left,top},{right,top+r.h-1},IM_COL32(163,236,255,240),1);
    }
  }
  // Draw the candidate separately, leaving the source waveform in place.
  if (d.kind && d.kind!=Drag::Box && ImGui::IsMouseDragPastThreshold(0,3)) {
    auto regions=s.session.read(s.selTrack,e.regions);
    auto i=s.selTrack;
    if (!regions.empty() && row>=0 && m.x>=x0) {
      double delta=xb(m.x)-d.anchor;
      double start=std::max(0.,align(regions.first()+delta));
      int target=d.kind==Drag::Move ? row : i;
      auto preview=[&](const ClipTiming& c,const AudioClip* audio) {
        if (d.kind!=Drag::Move && s.session.handle(c.uid)!=d.id) return;
        double a=c.start,b=c.end;
        double in=audio?audio->fadeBeats(true,tm.tempoAt(a)):0, out=audio?audio->fadeBeats(false,tm.tempoAt(b)):0;
        bool before=d.kind==Drag::In && in+delta<0 && m.x<bx(a);
        bool after=d.kind==Drag::Out && (m.x>bx(b) || std::any_of(s.track(i)->audioClips.begin(),s.track(i)->audioClips.end(),
          [&](auto& next){return next.crossfadeIn && std::abs(next.t.start-b)<1e-8;}));
        if (d.kind==Drag::Move) { a+=start-regions.first();b+=start-regions.first(); }
        if (d.kind==Drag::Left) a=std::clamp(align(a+delta),0.,std::max(0.,b-1./64));
        if (d.kind==Drag::Right) b=std::max(a+1./64,align(b+delta));
        if (d.kind==Drag::In) in=std::clamp(align(in+delta),0.,std::max(0.,b-a-out));
        if (d.kind==Drag::Out) out=std::clamp(align(out-delta),0.,std::max(0.,b-a-in));
        float y=rowY;
        if (target!=row) for (auto& r : rows) if (r.index==target) y=yTop+r.y-s.scrollY;
        float bottom=y+s.trackHeight-2;
        ImU32 color=d.copy?IM_COL32(94,240,198,255):IM_COL32(255,210,114,255);
        dl->AddRectFilled({bx(a),y},{bx(b),bottom},(color&0xffffff)|0x47000000);
        dl->AddRect({bx(a),y},{bx(b),bottom},color,2,2.f);
        bool replaces=false;
        if(d.kind==Drag::Move && s.set->nativeProject && e.replaceOverlaps &&
           s.track(target)->type==s.track(i)->type) {
          auto highlight=[&](const auto& clips) {
            for(auto& other:clips) {
              if(!d.copy && i==target && e.regions.count(s.session.handle(other.t.uid))) continue;
              auto left=std::max(a,other.t.start),right=std::min(b,other.t.end);
              if(right<=left+1.e-8) continue;
              replaces=true;
              dl->AddRectFilled({bx(left),y+1},{bx(right),bottom-1},IM_COL32(252,136,76,102));
            }
          };
          if(audio) highlight(s.track(target)->audioClips);
          else highlight(s.track(target)->midiClips);
        }
        if (in) dl->AddLine({bx(a),bottom},{bx(a+in),y+16},color,2);
        if (out) dl->AddLine({bx(b-out),y+16},{bx(b),bottom},color,2);
        if (before || after) {
          double edge=before?a:b;
          double length=std::max(AudioClip::defaultFadeSeconds*tm.tempoAt(edge)/60.,std::abs(align(xb(m.x)-edge)));
          dl->AddLine({bx(edge-length),bottom},{bx(edge),y+16},color,2);
          dl->AddLine({bx(edge-length),y+16},{bx(edge),bottom},color,2);
          ImGui::SetTooltip("Crossfade   %.3f beats",length);
          if (ImGui::IsMouseReleased(0))
            editLater(s,[&s,i,id=d.id,before,length]{
              return s.session.fades(i,{id},before?Session::Fade::JoinBefore:Session::Fade::JoinAfter,length);
            });
          return;
        }
        if (d.kind==Drag::In || d.kind==Drag::Out)
          ImGui::SetTooltip("Fade %s   %.3f beats",d.kind==Drag::In?"in":"out",d.kind==Drag::In?in:out);
        else ImGui::SetTooltip("%s   %s    /    %.3f beats%s",d.kind!=Drag::Move?"Trim":d.copy?"Copy":"Move",
               beatsToBBS(a,set.sigNum,set.sigDen).c_str(),b-a,replaces?"   /   Replace overlap":"");
        if (ImGui::IsMouseReleased(0) && d.kind!=Drag::Move)
          editLater(s,[&s,i,id=d.id,a,b,in,out]{return s.session.resize(i,id,a,b,in,out);});
      };
      for (auto& c : regions.audio) preview(c.t,&c);
      for (auto& c : regions.midi) preview(c.t,nullptr);
      if (ImGui::IsMouseReleased(0) && d.kind==Drag::Move)
        editLater(s,[&s,i,target,start,copy=d.copy,ids=e.regions,regions=std::move(regions)]{
          return s.session.place(i,ids,target,start,copy?&regions:nullptr);
        });
    }
  }
  if (!ImGui::IsMouseDown(0)) d={};
  if (bx(e.cursor)>=x0 && bx(e.cursor)<=x0+W)
    dl->AddLine({bx(e.cursor),yTop},{bx(e.cursor),yTop+H},IM_COL32(255,193,75,225));
  // playhead
  float phx = bx(ph);
  if (phx >= x0 && phx <= pos.x + size.x) dl->AddLine(ImVec2(phx, yTop), ImVec2(phx, pos.y + size.y), IM_COL32(255, 255, 255, 200), 1.f);
  dl->PopClipRect();

  // ---- track headers
  dl->PushClipRect(ImVec2(pos.x, yTop), ImVec2(x0, pos.y + size.y), true);
  dl->AddRectFilled(ImVec2(pos.x, yTop), ImVec2(x0, pos.y + size.y), IM_COL32(36, 36, 39, 255));
  for (auto& r : rows) {
    float ry = yTop + r.y - s.scrollY;
    if (ry > pos.y + size.y || ry + r.h < yTop) continue;
    RtTrack& rt = *sg->tracks[size_t(r.index)];
    Track& t = *rt.model;
    bool sel = s.selTrack == r.index;
    ImU32 col = r.index == sg->masterIndex ? IM_COL32(157, 181, 206, 255) : liveColor(t.color);
    float ind = 8.f * r.depth;
    dl->AddRectFilled(ImVec2(pos.x, ry), ImVec2(x0, ry + r.h - 1), sel ? IM_COL32(36, 64, 83, 255) : IM_COL32(24, 38, 56, 255));
    dl->AddRectFilled(ImVec2(pos.x + ind, ry), ImVec2(pos.x + ind + 5, ry + r.h - 1), col);
    float tx = pos.x + ind + 12;
    if (t.type == TrackType::Group) {
      ImGui::SetCursorScreenPos(ImVec2(tx - 2, ry + 3));
      ImGui::PushID(r.index);
      ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
      if (ImGui::ArrowButton("fold", t.folded ? ImGuiDir_Right : ImGuiDir_Down)) t.folded = !t.folded;
      ImGui::PopStyleColor();
      ImGui::PopID();
      tx += 20;
    }
    ImGui::PushFont(sel ? gFontBold : nullptr);
    dl->PushClipRect(ImVec2(tx, ry), ImVec2(x0 - 64, ry + r.h), true);
    dl->AddText(ImVec2(tx, ry + 5), IM_COL32(225, 225, 225, 255), t.name.c_str());
    dl->PopClipRect();
    ImGui::PopFont();
    // activator and solo
    ImGui::PushID(r.index + 10000);
    ImGui::SetCursorScreenPos(ImVec2(x0 - 58, ry + 4));
    char num[16];
    std::snprintf(num, sizeof num, "%d", r.index < sg->firstReturn ? r.index + 1 : 0);
    if (r.index == sg->masterIndex) std::snprintf(num, sizeof num, "M");
    else if (r.index >= sg->firstReturn) std::snprintf(num, sizeof num, "%c", char('A' + r.index - sg->firstReturn));
    mixerWidget(s, r.index, t.mixer.speaker, [&] { return toggle(num, t.mixer.speaker.get(), IM_COL32(103, 218, 240, 255), ImVec2(24, 18)); });
    if (r.index < sg->firstReturn) {
      ImGui::SameLine(0, 4);
      mixerWidget(s, r.index, t.mixer.solo, [&] { return toggle("S", t.mixer.solo.get(), IM_COL32(80, 150, 255, 255), ImVec2(22, 18)); });
    }
    // small volume readout
    if (r.h >= 40 && t.mixer.volume) {
      ImGui::PushFont(gFontSmall);
      char v[32];
      double db = ampToDb(t.mixer.volume->live.load());
      std::snprintf(v, sizeof v, "%s%.1f dB", db > 0 ? "+" : "", db < -69.9 ? -INFINITY : db);
      dl->AddText(ImVec2(x0 - 60, ry + 25), t.mixer.volume->automation.empty() ? IM_COL32(157, 181, 206, 255) : IM_COL32(230, 90, 90, 255), v);
      ImGui::PopFont();
    }
    ImGui::PopID();
    // device chain summary
    if (r.h >= 40 && !t.devices.empty()) {
      std::string chain;
      for (auto& d : t.devices) {
        std::string description=d->className=="EasyPantsOrbit"?patchName(Voice(int(d->params[0]->value))):d->displayName;
        chain+=(chain.empty()?"":" > ")+description;
      }
      ImGui::PushFont(gFontSmall);
      dl->PushClipRect(ImVec2(tx, ry), ImVec2(x0 - 64, ry + r.h), true);
      dl->AddText(ImVec2(tx, ry + 24), IM_COL32(149, 172, 198, 255), chain.c_str());
      dl->PopClipRect();
      ImGui::PopFont();
    }
  }
  dl->PopClipRect();
  dl->AddLine(ImVec2(x0, yTop), ImVec2(x0, pos.y + size.y), IM_COL32(14, 14, 16, 255));

  // ---- ruler
  dl->AddRectFilled(ImVec2(pos.x, pos.y), ImVec2(pos.x + size.x, yTop), IM_COL32(20, 33, 52, 255));
  dl->PushClipRect(ImVec2(x0, pos.y), ImVec2(pos.x + size.x, yTop), true);
  for (double b = std::floor(s.scrollBeat / step) * step; b < s.scrollBeat + visBeats + step; b += step) {
    float x = bx(b);
    dl->AddLine(ImVec2(x, pos.y + 26), ImVec2(x, yTop), IM_COL32(120, 120, 125, 255));
    char lab[16];
    std::snprintf(lab, sizeof lab, "%d", int(std::round(b / barLen)) + 1);
    dl->AddText(ImVec2(x + 3, pos.y + 24), IM_COL32(190, 190, 195, 255), lab);
  }
  for (double b = std::floor(s.scrollBeat / sub) * sub; b < s.scrollBeat + visBeats; b += sub)
    dl->AddLine(ImVec2(bx(b), yTop - 5), ImVec2(bx(b), yTop), IM_COL32(90, 90, 95, 255));
  // loop brace
  {
    float la = bx(s.engine.loopStart()), lb = bx(s.engine.loopEnd());
    dl->AddRectFilled(ImVec2(la, pos.y + 2), ImVec2(lb, pos.y + 10),
                      s.engine.loopOn() ? IM_COL32(255, 190, 50, 230) : IM_COL32(110, 110, 110, 160), 2);
  }
  // locators
  for (auto& l : set.locators) {
    float lx = bx(l.time);
    dl->AddTriangleFilled(ImVec2(lx, pos.y+23), ImVec2(lx - 4, pos.y+13), ImVec2(lx + 4, pos.y+13), IM_COL32(220, 220, 220, 255));
    ImGui::PushFont(gFontSmall);
    dl->AddText(ImVec2(lx + 6, pos.y+10), IM_COL32(220, 220, 220, 255), l.name.c_str());
    ImGui::PopFont();
  }
  if (phx >= x0) dl->AddTriangleFilled(ImVec2(phx, yTop), ImVec2(phx - 6, yTop - 12), ImVec2(phx + 6, yTop - 12), IM_COL32(255, 255, 255, 230));
  dl->PopClipRect();
  // ruler: click locates (Live: click in the scrub area); shift-drag sets the loop
  static bool loopDrag = false;
  static double loopA = 0;
  if (hovered && m.y < yTop && m.x >= x0 && ImGui::IsMouseClicked(0)) {
    double b = cursor;
    e.cursor = b; e.piano = false;
    if (io.KeyShift) { loopDrag = true; loopA = b; }
    else {
      e.range={};
      s.engine.locate(b);
      if(sg->firstReturn>0) d={Drag::Box,"",s.session.revision(),m,b,-1};
    }
  }
  if (loopDrag) {
    double b = cursor;
    double a = std::min(loopA, b), e = std::max(loopA, b);
    if (e - a >= 0.25) s.engine.setLoop(true, a, e);
    if (!ImGui::IsMouseDown(0)) loopDrag = false;
  }
  // header corner
  dl->AddRectFilled(ImVec2(pos.x, pos.y), ImVec2(x0, yTop), IM_COL32(23, 37, 56, 255));
  ImGui::SetCursorScreenPos(ImVec2(pos.x + 6, pos.y + 11));
  ImGui::PushFont(gFontSmall);
  ImGui::Checkbox("Follow", &s.follow);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(59);
  ImGui::SliderFloat("##h", &s.trackHeight, 32, 140, "H %.0f");
  ImGui::SameLine();
  if (ImGui::SmallButton("-")) s.pxPerBeat=std::max(.2,s.pxPerBeat/1.5);
  ImGui::SameLine();
  if (ImGui::SmallButton("+")) s.pxPerBeat=std::min(400.,s.pxPerBeat*1.5);
  ImGui::SameLine();
  if(ImGui::SmallButton("Fit")) s.fitSong=true;
  if(ImGui::IsItemHovered()) ImGui::SetTooltip("Fit the whole song");
  ImGui::PopFont();
}

}  // namespace tgp::ui
