// Theme, palette and the small custom widgets (fader, knob, meter).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>

#include "imgui_internal.h"
#include "ui/ui.h"

namespace tgp::ui {

ImFont* gFontSmall = nullptr;
ImFont* gFontBold = nullptr;

// Live 10/11 clip and track colours, in the colour chooser's order (5 rows x 14).
static const unsigned kPalette[70] = {
    0xFF94A6, 0xFFA529, 0xCC9927, 0xF7F47C, 0xBFFB00, 0x1AFF2F, 0x25FFA8, 0x5CFFE8, 0x8BC5FF, 0x5480E4, 0x92A7FF, 0xD86CE4, 0xE553A0, 0xFFFFFF,
    0xFF3636, 0xF66C03, 0x99724B, 0xFFF034, 0x87FF67, 0x3DC300, 0x00BFAF, 0x19E9FF, 0x10A4EE, 0x007DC0, 0x886CE4, 0xB677C6, 0xFF39D4, 0xD0D0D0,
    0xE2675A, 0xFFA374, 0xD3AD71, 0xEDFFAE, 0xD2E498, 0xBAD074, 0x9BC48D, 0xD4FDE1, 0xCDF1F8, 0xB9C1E3, 0xCDBBE4, 0xAE98E5, 0xE5DCE1, 0xA9A9A9,
    0xC6928B, 0xB78256, 0x99836A, 0xBFBA69, 0xA6BE00, 0x7DB04D, 0x88C2BA, 0x9BB3C4, 0x85A5C2, 0x8393CC, 0xA595B5, 0xBF9FBE, 0xBC7196, 0x7B7B7B,
    0xAF3333, 0xA95131, 0x724F41, 0xDBC300, 0x85961F, 0x539F31, 0x0A9C8E, 0x236384, 0x1A2F96, 0x2F52A2, 0x624BAD, 0xA34BAD, 0xCC2E6E, 0x3C3C3C};

ImU32 liveColor(int index, float alpha) {
  unsigned c = kPalette[((index % 70) + 70) % 70];
  return IM_COL32((c >> 16) & 255, (c >> 8) & 255, c & 255, int(alpha * 255));
}

ImU32 shade(ImU32 c, float k) {
  auto ch = [&](int sh) { return std::clamp(int(((c >> sh) & 255) * k), 0, 255); };
  return IM_COL32(ch(IM_COL32_R_SHIFT), ch(IM_COL32_G_SHIFT), ch(IM_COL32_B_SHIFT), (c >> IM_COL32_A_SHIFT) & 255);
}

void applyTheme() {
  ImGuiIO& io = ImGui::GetIO();
  const char* fonts[] = {"/System/Library/Fonts/Supplemental/Arial.ttf", "/Library/Fonts/Arial.ttf",
                         "/System/Library/Fonts/Helvetica.ttc"};
  const char* bold[] = {"/System/Library/Fonts/Supplemental/Arial Bold.ttf", "/Library/Fonts/Arial Bold.ttf"};
  ImFont* main = nullptr;
  for (auto* f : fonts) if (std::filesystem::exists(f)) { main = io.Fonts->AddFontFromFileTTF(f, 14.0f); break; }
  if (!main) main = io.Fonts->AddFontDefault();
  for (auto* f : bold) if (std::filesystem::exists(f)) { gFontBold = io.Fonts->AddFontFromFileTTF(f, 14.0f); break; }
  for (auto* f : fonts) if (std::filesystem::exists(f)) { gFontSmall = io.Fonts->AddFontFromFileTTF(f, 12.0f); break; }
  if (!gFontBold) gFontBold = main;
  if (!gFontSmall) gFontSmall = main;
  io.FontDefault = main;

  ImGuiStyle& st = ImGui::GetStyle();
  ImGui::StyleColorsDark(&st);
  st.WindowRounding=7;st.FrameRounding=5;st.GrabRounding=4;
  st.ChildRounding=6;st.TabRounding=5;
  st.WindowBorderSize=1;st.FrameBorderSize=0;
  st.ItemSpacing=ImVec2(6,4);
  st.FramePadding=ImVec2(7,4);
  st.WindowPadding=ImVec2(9,8);
  st.ScrollbarSize=11;
  ImVec4* c=st.Colors;
  auto color=[](unsigned rgb,float a=1.f){return ImVec4((rgb>>16)/255.f,((rgb>>8)&255)/255.f,(rgb&255)/255.f,a);};
  c[ImGuiCol_WindowBg]=color(0x101927);
  c[ImGuiCol_ChildBg]=color(0x131e30);
  c[ImGuiCol_PopupBg]=color(0x132139,.99f);
  c[ImGuiCol_Border]=color(0x293b53);
  c[ImGuiCol_FrameBg]=color(0x213550);
  c[ImGuiCol_FrameBgHovered]=color(0x304b68);
  c[ImGuiCol_FrameBgActive]=color(0x395b76);
  c[ImGuiCol_TitleBg]=color(0x0d1829);
  c[ImGuiCol_TitleBgActive]=color(0x1c324c);
  c[ImGuiCol_MenuBarBg]=color(0x0b1421);
  c[ImGuiCol_Button]=color(0x243750);
  c[ImGuiCol_ButtonHovered]=color(0x36516d);
  c[ImGuiCol_ButtonActive]=color(0x316880);
  c[ImGuiCol_Header]=color(0x224562);
  c[ImGuiCol_HeaderHovered]=color(0x2f5775);
  c[ImGuiCol_HeaderActive]=color(0x39678b);
  c[ImGuiCol_SliderGrab]=color(0x69ddf1);
  c[ImGuiCol_SliderGrabActive]=color(0xa1f0ff);
  c[ImGuiCol_CheckMark]=color(0x68e1f3);
  c[ImGuiCol_Tab]=color(0x192841);
  c[ImGuiCol_TabSelected]=color(0x294462);
  c[ImGuiCol_TabSelectedOverline]=color(0x75def1);
  c[ImGuiCol_TabHovered]=color(0x305471);
  c[ImGuiCol_Text]=color(0xe4efff);
  c[ImGuiCol_TextDisabled]=color(0x98adc5);
  c[ImGuiCol_Separator]=color(0x293d56);
}

void setParam(Param& p, double v) {
  p.value = v;
  p.live.store(float(v));
}

// dB <-> fader position, close to Live's fader feel: 0 dB near the top, finer resolution
// around unity (approximate taper).
static float dbToPos(float db, float minDb, float maxDb) {
  if (db <= minDb) return 0.f;
  if (db >= -24.f) return 0.40f + 0.60f * (db + 24.f) / (maxDb + 24.f);
  return 0.40f * (db - minDb) / (-24.f - minDb);
}
static float posToDb(float p, float minDb, float maxDb) {
  if (p >= 0.40f) return -24.f + (p - 0.40f) / 0.60f * (maxDb + 24.f);
  return minDb + p / 0.40f * (-24.f - minDb);
}

bool faderDb(const char* id, Param& p, ImVec2 size, float minDb, float maxDb) {
  ImGui::PushID(id);
  ImVec2 pos = ImGui::GetCursorScreenPos();
  ImGui::InvisibleButton("##fader", size);
  bool changed = false;
  float lin = p.live.load();
  float db = float(ampToDb(lin));
  float t = dbToPos(db, minDb, maxDb);
  if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0, 0)) {
    float dy = ImGui::GetIO().MouseDelta.y;
    float sens = ImGui::GetIO().KeyShift ? 0.1f : 1.f;
    t = std::clamp(t - dy / size.y * sens, 0.f, 1.f);
    db = posToDb(t, minDb, maxDb);
    setParam(p, t <= 0.f ? float(dbToAmp(-70)) : float(dbToAmp(db)));
    changed = true;
  }
  if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) { setParam(p, 1.f); changed = true; }
  ImDrawList* dl = ImGui::GetWindowDrawList();
  float cx = pos.x + size.x * 0.5f;
  dl->AddRectFilled(ImVec2(cx - 2, pos.y), ImVec2(cx + 2, pos.y + size.y), IM_COL32(20, 20, 22, 255), 2);
  float y0 = pos.y + size.y * (1 - dbToPos(0, minDb, maxDb));
  dl->AddLine(ImVec2(pos.x, y0), ImVec2(pos.x + size.x, y0), IM_COL32(90, 90, 95, 255));
  float gy = pos.y + size.y * (1 - t);
  bool automated = !p.automation.empty();
  dl->AddRectFilled(ImVec2(pos.x + 1, gy - 5), ImVec2(pos.x + size.x - 1, gy + 5),
                    automated ? IM_COL32(230, 80, 80, 255) : IM_COL32(192, 219, 240, 255), 2);
  dl->AddLine(ImVec2(pos.x + 3, gy), ImVec2(pos.x + size.x - 3, gy), IM_COL32(30, 30, 30, 255));
  if (ImGui::IsItemHovered() || ImGui::IsItemActive())
    ImGui::SetTooltip("%s%.1f dB%s", db > 0 ? "+" : "", db < -69.9f ? -INFINITY : db, automated ? "  (automated)" : "");
  ImGui::PopID();
  return changed;
}

bool knob(const char* id, Param& p, float r, const char* label, bool bipolar) {
  ImGui::PushID(id);
  ImVec2 pos = ImGui::GetCursorScreenPos();
  ImVec2 sz(r * 2 + 4, r * 2 + 4 + (label ? 13.f : 0.f));
  ImGui::InvisibleButton("##knob", sz,ImGuiButtonFlags_EnableNav);
  float lo = float(p.min), hi = float(p.max);
  float v = p.live.load();
  bool isGain = p.path.find("Send") != std::string::npos;   // sends: dB-ish feel on linear gain
  float t;
  auto toT = [&](float x) {
    if (isGain) return x <= 0.000317f ? 0.f : std::clamp(float((ampToDb(x) + 70.0) / 70.0), 0.f, 1.f);
    return (x - lo) / std::max(1e-9f, hi - lo);
  };
  auto fromT = [&](float tt) {
    if (isGain) return tt <= 0.f ? 0.0003162f : float(dbToAmp(-70.0 + 70.0 * tt));
    return lo + tt * (hi - lo);
  };
  t = toT(v);
  bool changed = false;
  if(ImGui::IsItemFocused()) {
    int step=int(ImGui::IsKeyPressed(ImGuiKey_UpArrow))-int(ImGui::IsKeyPressed(ImGuiKey_DownArrow));
    if(step) {
      t=std::clamp(t+step*(ImGui::GetIO().KeyShift?.001f:.01f),0.f,1.f);
      setParam(p,fromT(t));
      changed=true;
    }
  }
  if (ImGui::IsItemActive() && ImGui::IsMouseDragging(0, 0)) {
    float sens = ImGui::GetIO().KeyShift ? 0.001f : 0.006f;
    t = std::clamp(t - ImGui::GetIO().MouseDelta.y * sens, 0.f, 1.f);
    setParam(p, fromT(t));
    changed = true;
  }
  if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
    setParam(p, isGain ? 0.0003162f : (bipolar ? 0.f : float(p.value)));
    changed = true;
  }
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImVec2 c(pos.x + r + 2, pos.y + r + 2);
  const float a0 = 0.75f * IM_PI, a1 = 2.25f * IM_PI;
  dl->PathArcTo(c, r, a0, a1, 24);
  dl->PathStroke(IM_COL32(59, 83, 108, 255), ImDrawFlags_None, 3.0f);
  float am = bipolar ? 1.5f * IM_PI : a0;
  float av = a0 + (a1 - a0) * t;
  dl->PathArcTo(c, r, std::min(am, av), std::max(am, av), 24);
  dl->PathStroke(!p.automation.empty() ? IM_COL32(230, 80, 80, 255) : IM_COL32(101, 222, 241, 255), ImDrawFlags_None, 3.0f);
  dl->AddLine(c, ImVec2(c.x + std::cos(av) * r, c.y + std::sin(av) * r), IM_COL32(220, 220, 220, 255), 1.5f);
  if (label) {
    ImVec2 ts = ImGui::CalcTextSize(label);
    dl->AddText(ImVec2(c.x - ts.x * 0.5f, pos.y + r * 2 + 3), IM_COL32(164, 186, 209, 255), label);
  }
  if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
    if (isGain) ImGui::SetTooltip("%s: %.1f dB", p.name.c_str(), v <= 0.000317f ? -INFINITY : ampToDb(v));
    else ImGui::SetTooltip("%s: %.3g", p.name.c_str(), v);
  }
  ImGui::PopID();
  return changed;
}

bool toggle(const char* label, Param* p, ImU32 onColor, ImVec2 size) {
  bool on = p && p->live.load() > 0.5f;
  ImGui::PushStyleColor(ImGuiCol_Button, on ? ImGui::ColorConvertU32ToFloat4(onColor) : ImVec4(0.24f, 0.24f, 0.26f, 1));
  ImGui::PushStyleColor(ImGuiCol_Text, on ? ImVec4(0.05f, 0.05f, 0.05f, 1) : ImVec4(0.7f, 0.7f, 0.7f, 1));
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
  bool clicked = ImGui::Button(label, size);
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(2);
  if (clicked && p) setParam(*p, on ? 0.f : 1.f);
  return clicked;
}

void meter(float pkL, float pkR, ImVec2 size) {
  ImVec2 pos = ImGui::GetCursorScreenPos();
  ImGui::Dummy(size);
  ImDrawList* dl = ImGui::GetWindowDrawList();
  float w = (size.x - 1) * 0.5f;
  auto bar = [&](float x, float pk) {
    dl->AddRectFilled(ImVec2(x, pos.y), ImVec2(x + w, pos.y + size.y), IM_COL32(8, 16, 28, 255));
    float db = float(ampToDb(pk));
    float t = std::clamp((db + 60.f) / 66.f, 0.f, 1.f);
    if (t <= 0) return;
    float y = pos.y + size.y * (1 - t);
    ImU32 col = db > 0 ? IM_COL32(255, 60, 50, 255) : db > -6 ? IM_COL32(255, 200, 50, 255) : IM_COL32(77, 230, 186, 255);
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, pos.y + size.y), col);
  };
  bar(pos.x, pkL);
  bar(pos.x + w + 1, pkR);
}

std::string beatsToBBS(double beat, int num, int den) {
  double perBar = num * 4.0 / den;
  double b = std::max(0.0, beat);
  int bar = int(b / perBar);
  double inBar = b - bar * perBar;
  int bt = int(inBar / (4.0 / den));
  int six = int((inBar - bt * (4.0 / den)) / 0.25);
  char s[32];
  std::snprintf(s, sizeof s, "%d.%d.%d", bar + 1, bt + 1, six + 1);
  return s;
}

std::string secondsToClock(double s) {
  if (s < 0) s = 0;
  int m = int(s / 60);
  double r = s - m * 60;
  char b[32];
  std::snprintf(b, sizeof b, "%d:%06.3f", m, r);
  return b;
}

Track* State::track(int i) {
  Song* sg = song();
  if (!sg || i < 0 || i >= int(sg->tracks.size())) return nullptr;
  return sg->tracks[size_t(i)]->model;
}

std::string State::title() const {
  return setPath.empty() ? (demo?"Night Ferry":"Untitled") : std::filesystem::path(setPath).stem().string();
}

void State::message(const std::string& m) {
  log.push_back(m);
  status = m;
  statusUntil = (ImGui::GetCurrentContext()?ImGui::GetTime():0) + 6;
}

}  // namespace tgp::ui
