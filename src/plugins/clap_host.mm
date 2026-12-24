// CLAP hosting (MIT headers). Live 11 cannot host CLAP, so Sets never reference these;
// Easypants loads them so every installed plugin can be used.
#import <Cocoa/Cocoa.h>

#include <dlfcn.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <unordered_map>

#include "clap/clap.h"
#include "plugins/plugin.h"

namespace tgp {

namespace {

struct Bundle {
  CFBundleRef bundle = nullptr;
  const clap_plugin_entry_t* entry = nullptr;
};

std::mutex gClapMutex;
// never unloaded: plugins' exit code can crash when run at process teardown
std::map<std::string, Bundle>& bundles() { static auto* b = new std::map<std::string, Bundle>(); return *b; }

const clap_plugin_entry_t* loadEntry(const std::string& path, std::string& err) {
  std::lock_guard<std::mutex> lk(gClapMutex);
  auto& m = bundles();
  if (auto it = m.find(path); it != m.end()) return it->second.entry;
  CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr, (const UInt8*)path.c_str(), CFIndex(path.size()), true);
  CFBundleRef b = CFBundleCreate(nullptr, url);
  CFRelease(url);
  if (!b) { err = "not a bundle"; return nullptr; }
  if (!CFBundleLoadExecutable(b)) { err = "cannot load executable (architecture?)"; CFRelease(b); return nullptr; }
  auto* e = (const clap_plugin_entry_t*)CFBundleGetDataPointerForName(b, CFSTR("clap_entry"));
  if (!e || !e->init(path.c_str())) { err = "no clap_entry"; return nullptr; }
  m[path] = {b, e};
  return e;
}

// minimal host
const void* hostGetExtension(const clap_host_t*, const char*) { return nullptr; }
void hostRequest(const clap_host_t*) {}
clap_host_t makeHost() {
  clap_host_t h{};
  h.clap_version = CLAP_VERSION;
  h.name = "Easypants";
  h.vendor = "Easypants";
  h.url = "";
  h.version = EP_VERSION;
  h.get_extension = hostGetExtension;
  h.request_restart = hostRequest;
  h.request_process = hostRequest;
  h.request_callback = hostRequest;
  return h;
}
clap_host_t gHost = makeHost();

// input event list: notes and parameter changes, in time order
struct Events {
  union Ev {
    clap_event_header_t header;
    clap_event_note_t note;
    clap_event_param_value_t param;
  };
  std::vector<Ev> list;
  static uint32_t size(const clap_input_events_t* l) { return uint32_t(((Events*)l->ctx)->list.size()); }
  static const clap_event_header_t* get(const clap_input_events_t* l, uint32_t i) { return &((Events*)l->ctx)->list[i].header; }
};

// parameter changes from the UI thread to the audio thread (single producer/consumer)
struct ParamRing {
  static constexpr int N = 2048;
  struct E { clap_id id; double v; };
  E buf[N];
  std::atomic<int> head{0}, tail{0};
  bool pending() const {return head.load(std::memory_order_acquire)!=tail.load(std::memory_order_acquire);}
  bool push(clap_id id, double v) {
    int h = head.load(std::memory_order_relaxed), nh = (h + 1) % N;
    if (nh == tail.load(std::memory_order_acquire)) return false;
    buf[h] = {id, v};
    head.store(nh, std::memory_order_release);
    return true;
  }
  template <class F> void drain(F f) {
    int t = tail.load(std::memory_order_relaxed);
    while (t != head.load(std::memory_order_acquire)) {
      f(buf[t].id, buf[t].v);
      t = (t + 1) % N;
    }
    tail.store(t, std::memory_order_release);
  }
};
bool tryPush(const clap_output_events_t*, const clap_event_header_t*) { return true; }

struct MemStream {
  std::vector<uint8_t> data;
  size_t pos = 0;
  static int64_t write(const clap_ostream_t* s, const void* b, uint64_t n) {
    auto* m = (MemStream*)s->ctx;
    m->data.insert(m->data.end(), (const uint8_t*)b, (const uint8_t*)b + n);
    return int64_t(n);
  }
  static int64_t read(const clap_istream_t* s, void* b, uint64_t n) {
    auto* m = (MemStream*)s->ctx;
    uint64_t k = std::min<uint64_t>(n, m->data.size() - m->pos);
    std::memcpy(b, m->data.data() + m->pos, k);
    m->pos += k;
    return int64_t(k);
  }
};

}  // namespace

class ClapInstance : public PluginInstance {
 public:
  ClapInstance(PluginInfo info, const clap_plugin_t* p) : info_(std::move(info)), p_(p) {
    params_ = (const clap_plugin_params_t*)p_->get_extension(p_, CLAP_EXT_PARAMS);
    state_ = (const clap_plugin_state_t*)p_->get_extension(p_, CLAP_EXT_STATE);
    gui_ = (const clap_plugin_gui_t*)p_->get_extension(p_, CLAP_EXT_GUI);
    latencyExt_ = (const clap_plugin_latency_t*)p_->get_extension(p_, CLAP_EXT_LATENCY);
    ports_ = (const clap_plugin_audio_ports_t*)p_->get_extension(p_, CLAP_EXT_AUDIO_PORTS);
  }
  ~ClapInstance() override {
    closeEditor();
    if (processing_) p_->stop_processing(p_);
    if (active_) p_->deactivate(p_);
    p_->destroy(p_);
  }
  const PluginInfo& info() const override { return info_; }
  bool prepare(double sr, int maxBlock, std::string& err) override {
    if (active_) { if (processing_) p_->stop_processing(p_); p_->deactivate(p_); active_ = processing_ = false; }
    if (!p_->activate(p_, sr, 1, uint32_t(maxBlock))) { err = "activate failed"; return false; }
    active_ = true;
    processing_ = p_->start_processing(p_);
    if(!processing_) {err="start processing failed";return false;}
    sampleRate_=sr;
    outL_.assign(size_t(maxBlock), 0.f); outR_.assign(size_t(maxBlock), 0.f);
    inL_.assign(size_t(maxBlock), 0.f); inR_.assign(size_t(maxBlock), 0.f);
    events_.list.reserve(4096);
    autoEdits_.reserve(1024);
    // parameter ranges (params.get_info is main-thread only): for normalised <-> plain
    paramInfo_.clear();
    paramIndex_.clear();
    for (int i = 0, n = numParams(); i < n; ++i) {
      clap_param_info_t pi{};
      if (!params_->get_info(p_, uint32_t(i), &pi)) {paramInfo_.push_back({CLAP_INVALID_ID,0,1,false});continue;}
      paramIndex_[pi.id] = paramInfo_.size();
      paramInfo_.push_back({pi.id, pi.min_value, pi.max_value, (pi.flags & CLAP_PARAM_IS_STEPPED) != 0});
    }
    // every declared audio port gets buffers (port 0 = our stereo signal; others scratch)
    auto build = [&](bool input, std::vector<clap_audio_buffer_t>& bufs, std::vector<std::vector<float*>>& ptrs) {
      uint32_t n = ports_ ? ports_->count(p_, input) : 1;
      bufs.assign(n, clap_audio_buffer_t{});
      ptrs.assign(n, {});
      for (uint32_t i = 0; i < n; ++i) {
        clap_audio_port_info_t info{};
        uint32_t ch = 2;
        if (ports_ && ports_->get(p_, i, input, &info)) ch = info.channel_count;
        for (uint32_t c = 0; c < ch; ++c) {
          if (i == 0 && c < 2) ptrs[i].push_back(input ? (c == 0 ? inL_.data() : inR_.data()) : (c == 0 ? outL_.data() : outR_.data()));
          else { scratch_.emplace_back(size_t(maxBlock), 0.f); ptrs[i].push_back(scratch_.back().data()); }
        }
        bufs[i].data32 = ptrs[i].data();
        bufs[i].channel_count = ch;
      }
    };
    scratch_.clear();
    build(true, inBufs_, inPtrs_);
    build(false, outBufs_, outPtrs_);
    return true;
  }
  void process(const TransportInfo& ti, float* L, float* R, int n, const MidiEvent* ev, int nev) override {
    if (!processing_) return;
    std::memcpy(inL_.data(), L, size_t(n) * 4);
    std::memcpy(inR_.data(), R, size_t(n) * 4);
    if (!inBufs_.empty() && inBufs_[0].channel_count == 1)
      for (int i = 0; i < n; ++i) inL_[size_t(i)] = 0.5f * (inL_[size_t(i)] + inR_[size_t(i)]);
    auto& list = events_.list;
    list.clear();
    auto pushParam = [&](clap_id id, double v, int time) {
      if (list.size() >= list.capacity()) return;
      Events::Ev e{};
      e.param.header.size = sizeof(clap_event_param_value_t);
      e.param.header.time = uint32_t(std::clamp(time, 0, std::max(0, n - 1)));
      e.param.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
      e.param.header.type = CLAP_EVENT_PARAM_VALUE;
      e.param.param_id = id;
      e.param.note_id = -1; e.param.port_index = -1; e.param.channel = -1; e.param.key = -1;
      e.param.value = v;
      list.push_back(e);
    };
    edits_.drain([&](clap_id id, double v) { pushParam(id, v, 0);++drained_; });
    for (auto& a : autoEdits_) pushParam(a.id, a.v, a.offset);
    autoEdits_.clear();
    for (int i = 0; i < nev && list.size() < list.capacity(); ++i) {
      uint8_t st = ev[i].status & 0xF0;
      Events::Ev e{};
      e.note.header.size = sizeof(clap_event_note_t);
      e.note.header.time = uint32_t(ev[i].offset);
      e.note.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
      e.note.header.type = (st == 0x90 && ev[i].data2 > 0) ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF;
      e.note.note_id = -1; e.note.port_index = 0; e.note.channel = ev[i].status & 0x0F; e.note.key = ev[i].data1;
      e.note.velocity = ev[i].data2 / 127.0;
      list.push_back(e);
    }
    std::stable_sort(list.begin(), list.end(), [](const Events::Ev& a, const Events::Ev& b) { return a.header.time < b.header.time; });
    clap_input_events_t ie{&events_, Events::size, Events::get};
    clap_output_events_t oe{nullptr, tryPush};
    clap_event_transport_t tr{};
    tr.header.size = sizeof tr;
    tr.header.type = CLAP_EVENT_TRANSPORT;
    tr.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE | CLAP_TRANSPORT_HAS_TIME_SIGNATURE |
               (ti.playing ? CLAP_TRANSPORT_IS_PLAYING : 0);
    tr.tempo = ti.tempo;
    tr.song_pos_beats = clap_beattime(std::llround(ti.beat * CLAP_BEATTIME_FACTOR));
    tr.tsig_num = uint16_t(ti.sigNum);
    tr.tsig_denom = uint16_t(ti.sigDen);
    clap_process_t pr{};
    pr.steady_time = steady_;
    pr.frames_count = uint32_t(n);
    pr.transport = &tr;
    pr.audio_inputs = inBufs_.empty() ? nullptr : inBufs_.data();
    pr.audio_inputs_count = uint32_t(inBufs_.size());
    pr.audio_outputs = outBufs_.empty() ? nullptr : outBufs_.data();
    pr.audio_outputs_count = uint32_t(outBufs_.size());
    pr.in_events = &ie; pr.out_events = &oe;
    clap_process_status s = p_->process(p_, &pr);
    applied_.store(drained_,std::memory_order_release);
    steady_ += n;
    if (s == CLAP_PROCESS_ERROR) { ++errors_; return; }
    if (outBufs_.empty()) return;
    std::memcpy(L, outL_.data(), size_t(n) * 4);
    std::memcpy(R, outBufs_[0].channel_count > 1 ? outR_.data() : outL_.data(), size_t(n) * 4);
  }
  int latency() const override { return latencyExt_ ? int(latencyExt_->get(p_)) : 0; }
  void reset() override {
    if (active_) p_->reset(p_);
  }
  bool setState(const std::vector<uint8_t>& a, const std::vector<uint8_t>&, std::string& err) override {
    if (a.empty() || !state_) return true;
    MemStream m{a, 0};
    clap_istream_t is{&m, MemStream::read};
    if (!state_->load(p_, &is)) { err = "state load failed"; return false; }
    return true;
  }
  bool getState(std::vector<uint8_t>& a, std::vector<uint8_t>& b) override {
    if (!state_) return false;
    MemStream m;
    clap_ostream_t os{&m, MemStream::write};
    if (!state_->save(p_, &os)) return false;
    a = m.data; b.clear();
    return true;
  }
  int numParams() const override { return params_ ? int(params_->count(p_)) : 0; }
  std::string paramName(int i) const override {
    clap_param_info_t pi{};
    return params_ && params_->get_info(p_, uint32_t(i), &pi) ? pi.name : "";
  }
  Control control(int i) const override {
    clap_param_info_t pi{};
    if(!params_ || !params_->get_info(p_,uint32_t(i),&pi)) return {"",0,true,true};
    int steps=0;
    if(pi.flags & CLAP_PARAM_IS_STEPPED) steps=int(std::clamp(pi.max_value-pi.min_value,1.,1000000.));
    return {"",steps,bool(pi.flags & CLAP_PARAM_IS_READONLY),bool(pi.flags & CLAP_PARAM_IS_HIDDEN),
            pi.min_value,pi.max_value,pi.max_value>pi.min_value};
  }
  bool paramIsPatchData(int i) const override {
    clap_param_info_t pi{};
    return params_ && params_->get_info(p_,uint32_t(i),&pi) &&
      !(pi.flags & (CLAP_PARAM_IS_READONLY|CLAP_PARAM_IS_HIDDEN|CLAP_PARAM_IS_BYPASS));
  }
  std::string paramDisplayAt(int i,float v) override {return display(i,v);}
  std::string paramDisplay(int i) const override {return display(i,paramValue(i));}
  uint32_t paramId(int i) const override {
    clap_param_info_t pi{};
    return params_ && params_->get_info(p_, uint32_t(i), &pi) ? pi.id : 0;
  }
  float paramValue(int i) const override {
    if(auto it=queued_.find(i);it!=queued_.end() && it->second.first>applied_.load(std::memory_order_acquire))
      return it->second.second;
    clap_param_info_t pi{};
    double v = 0;
    if (!params_ || !params_->get_info(p_, uint32_t(i), &pi) || !params_->get_value(p_, pi.id, &v)) return 0;
    return float((v - pi.min_value) / std::max(1e-9, pi.max_value - pi.min_value));
  }
  // normalised 0..1 -> the parameter's own range, delivered as events in the next process()
  void setParamValue(int i, float v) override {
    if (i < 0 || size_t(i) >= paramInfo_.size()) return;
    auto& pi=paramInfo_[size_t(i)];
    double value=plain(pi,v);
    if(pi.id!=CLAP_INVALID_ID && edits_.push(pi.id,value))
      queued_[i]={++sent_,float((value-pi.min)/std::max(1e-9,pi.max-pi.min))};
  }
  bool editsPending() const override {return sent_>applied_.load(std::memory_order_acquire);}
  bool flushEdits() override {
    if(!editsPending()) return true;
    if(!processing_) return false;
    TransportInfo info{};info.sampleRate=sampleRate_;info.blockSize=1;
    float l=0,r=0;
    int before=errors_;
    process(info,&l,&r,1,nullptr,0);
    return before==errors_ && !editsPending();
  }
  void setParamFromAudio(uint32_t id, float v, int offset) override {
    auto it = paramIndex_.find(id);
    if (it == paramIndex_.end() || autoEdits_.size() >= autoEdits_.capacity()) return;
    autoEdits_.push_back({id, plain(paramInfo_[it->second], v), offset});
  }
  bool hasEditor() const override { return editorError_.empty() && gui_ && gui_->is_api_supported(p_, CLAP_WINDOW_API_COCOA, false); }
  std::string editorError() const override {return editorError_;}
  bool editorOpen() const override { return window_ != nil && window_.isVisible; }
  void openEditor(const std::string& title) override {
    if (window_) { [window_ makeKeyAndOrderFront:nil]; return; }
    if (!hasEditor() || !gui_->create(p_, CLAP_WINDOW_API_COCOA, false)) {
      editorError_="No Mac editor. Use the controls below.";return;
    }
    guiCreated_=true;
    uint32_t w = 640, h = 400;
    if(!gui_->get_size(p_,&w,&h) || w<16 || h<16 || w>8192 || h>8192) {
      closeEditor();editorError_="Invalid editor size. Use the controls below.";return;
    }
    window_ = [[NSWindow alloc] initWithContentRect:NSMakeRect(200, 200, w, h)
                                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                            backing:NSBackingStoreBuffered defer:NO];
    window_.title = [NSString stringWithUTF8String:title.c_str()];
    window_.releasedWhenClosed = NO;
    clap_window_t cw{};
    cw.api = CLAP_WINDOW_API_COCOA;
    cw.cocoa = (__bridge void*)window_.contentView;
    if(!gui_->set_parent(p_, &cw) || !gui_->show(p_)) {
      closeEditor();editorError_="Could not attach the plug-in editor. Use the controls below.";return;
    }
    [window_ center];
    [window_ makeKeyAndOrderFront:nil];
  }
  void closeEditor() override {
    if (guiCreated_) { gui_->hide(p_); gui_->destroy(p_); guiCreated_ = false; }
    if (window_) { [window_ close]; window_ = nil; }
  }
  int renderErrors() const override { return errors_.load(); }

 private:
  PluginInfo info_;
  const clap_plugin_t* p_;
  const clap_plugin_params_t* params_ = nullptr;
  const clap_plugin_state_t* state_ = nullptr;
  const clap_plugin_gui_t* gui_ = nullptr;
  const clap_plugin_latency_t* latencyExt_ = nullptr;
  const clap_plugin_audio_ports_t* ports_ = nullptr;
  std::vector<clap_audio_buffer_t> inBufs_, outBufs_;
  std::vector<std::vector<float*>> inPtrs_, outPtrs_;
  std::deque<std::vector<float>> scratch_;
  bool active_ = false, processing_ = false, guiCreated_ = false;
  std::vector<float> inL_, inR_, outL_, outR_;
  Events events_;
  struct ParamInfo { clap_id id; double min, max; bool stepped; };
  static double plain(const ParamInfo& p, float v) {
    double x = p.min + double(std::clamp(v, 0.f, 1.f)) * (p.max - p.min);
    return p.stepped ? std::round(x) : x;
  }
  std::string display(int i,float v) const {
    if(i<0 || size_t(i)>=paramInfo_.size() || !params_ || !params_->value_to_text) return {};
    auto& pi=paramInfo_[size_t(i)];
    char text[256]{};
    return params_->value_to_text(p_,pi.id,plain(pi,v),text,sizeof(text)-1)?text:"";
  }
  std::string editorError_;
  double sampleRate_=48000;
  // The next audio block may not run until a headless render. Expose the
  // user's last value immediately for the inspector and the undo record.
  std::unordered_map<int,std::pair<uint64_t,float>> queued_;
  uint64_t sent_=0,drained_=0;
  std::atomic<uint64_t> applied_{0};
  std::vector<ParamInfo> paramInfo_;
  std::unordered_map<clap_id, size_t> paramIndex_;
  ParamRing edits_;                                   // from the UI thread
  struct AutoEdit { clap_id id; double v; int offset; };
  std::vector<AutoEdit> autoEdits_;                   // from automation, on the audio thread
  int64_t steady_ = 0;
  NSWindow* window_ = nil;
  std::atomic<int> errors_{0};
};

PluginPtr createCLAP(const PluginInfo& info, std::string& err) {
  auto* entry = loadEntry(info.path, err);
  if (!entry) return nullptr;
  auto* f = (const clap_plugin_factory_t*)entry->get_factory(CLAP_PLUGIN_FACTORY_ID);
  if (!f) { err = "no plugin factory"; return nullptr; }
  const clap_plugin_t* p = f->create_plugin(f, &gHost, info.clapId.c_str());
  if (!p || !p->init(p)) { err = "create/init failed"; return nullptr; }
  return std::make_unique<ClapInstance>(info, p);
}

std::vector<PluginInfo> clapClasses(const std::string& path, std::string& err) {
  std::vector<PluginInfo> out;
  auto* entry = loadEntry(path, err);
  if (!entry) return out;
  auto* f = (const clap_plugin_factory_t*)entry->get_factory(CLAP_PLUGIN_FACTORY_ID);
  if (!f) return out;
  for (uint32_t i = 0; i < f->get_plugin_count(f); ++i) {
    const clap_plugin_descriptor_t* d = f->get_plugin_descriptor(f, i);
    PluginInfo p;
    p.format = "CLAP";
    p.name = d->name ? d->name : "";
    p.vendor = d->vendor ? d->vendor : "";
    p.version = d->version ? d->version : "";
    p.clapId = d->id;
    p.path = path;
    p.category = "effect";
    for (const char* const* fe = d->features; fe && *fe; ++fe)
      if (!std::strcmp(*fe, CLAP_PLUGIN_FEATURE_INSTRUMENT)) p.category = "instrument";
    out.push_back(p);
  }
  return out;
}

}  // namespace tgp
