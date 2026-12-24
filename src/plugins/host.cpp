#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#include <unistd.h>

#include "io/paths.h"
#include "engine/audio_io.h"
#include "plugins/plugin.h"

namespace fs = std::filesystem;

namespace tgp {

std::vector<PluginInfo> scanAudioUnits();   // au_host.mm

PluginHost& PluginHost::get() {
  static PluginHost h;
  return h;
}

static std::string norm(const std::string& s) {
  std::string o;
  for(unsigned char c:s) {
    if(c>=128) o+=char(c);
    else if(std::isalnum(c)) o+=char(std::tolower(c));
  }
  return o;
}
static fs::path skipFile() {return fs::path(dataDir())/"skipped-plugins.txt";}
static std::string displayName(const std::string& name) {
  // Some AU registrations prepend "Manufacturer: " to their product name.
  auto pos=name.rfind(": ");
  return pos==std::string::npos?name:name.substr(pos+2);
}
static std::string skipKey(const std::string& name) {return norm(displayName(name));}
static bool isSkipped(const std::set<std::string>& names,const std::string& label) {
  if(names.empty()) return false;
  auto key=skipKey(label);
  return std::any_of(names.begin(),names.end(),[&](auto& name){return skipKey(name)==key;});
}
static bool isSkipped(const std::set<std::string>& names,const PluginInfo& info) {
  return isSkipped(names,info.name) ||
    (!names.empty() && !info.path.empty() && isSkipped(names,fs::path(info.path).stem().string()));
}
PluginHost::PluginHost() {
  std::ifstream in(skipFile());
  for(std::string name;std::getline(in,name);)
    if(!skipKey(name).empty() && name.size()<=1024 && !isSkipped(skippedNames_,name)) skippedNames_.insert(name);
}
std::vector<std::string> PluginHost::skipped() const {
  std::lock_guard<std::mutex> lock(m_);
  return {skippedNames_.begin(),skippedNames_.end()};
}
bool PluginHost::setSkipped(const std::string& name,bool skip) {
  if(skipKey(name).empty() || name.size()>1024 || name.find_first_of("\r\n\t")!=std::string::npos) return false;
  std::lock_guard<std::mutex> lock(m_);
  auto next=skippedNames_;
  std::erase_if(next,[&](auto& n){return skipKey(n)==skipKey(name);});
  if(skip) next.insert(displayName(name));
  auto path=skipFile();
  std::error_code ec;
  fs::create_directories(path.parent_path(),ec);
  if(ec) return false;
  auto tmp=path.string()+".tmp."+std::to_string(getpid());
  std::ofstream out(tmp,std::ios::trunc);
  for(auto& n:next) out<<n<<'\n';
  out.close();
  if(out) fs::rename(tmp,path,ec);
  if(!out || ec) {fs::remove(tmp,ec);return false;}
  skippedNames_.swap(next);
  ++generation_;
  return true;
}

static std::string hex(const std::array<uint8_t, 16>& u) {
  std::string s;
  char b[3];
  for (auto x : u) { std::snprintf(b, sizeof b, "%02X", x); s += b; }
  return s;
}
static std::array<uint8_t, 16> unhex(const std::string& s) {
  std::array<uint8_t, 16> u{};
  for (size_t i = 0; i < 16 && 2 * i + 1 < s.size(); ++i) u[i] = uint8_t(std::stoul(s.substr(2 * i, 2), nullptr, 16));
  return u;
}

// Helper output / cache line: format \t name \t vendor \t version \t category \t path \t id \t arm64 \t x86_64
static std::string toLine(const PluginInfo& p) {
  std::ostringstream o;
  o << p.format << '\t' << p.name << '\t' << p.vendor << '\t' << p.version << '\t' << p.category << '\t' << p.path << '\t'
    << (p.format == "VST3" ? hex(p.vst3Uid) : p.clapId) << '\t' << p.arm64 << '\t' << p.x86_64 << '\n';
  return o.str();
}
static bool fromLine(const std::string& line, PluginInfo& p) {
  std::vector<std::string> f;
  std::stringstream ss(line);
  std::string x;
  while (std::getline(ss, x, '\t')) f.push_back(x);
  if(f.size()!=9 || (f[0]!="VST3" && f[0]!="CLAP") || f[5].empty()) return false;
  if(f[0]=="VST3" && (f[6].size()!=32 || f[6].find_first_not_of("0123456789abcdefABCDEF")!=std::string::npos)) return false;
  p.format = f[0]; p.name = f[1]; p.vendor = f[2]; p.version = f[3]; p.category = f[4]; p.path = f[5];
  if (p.format == "VST3") p.vst3Uid = unhex(f[6]); else p.clapId = f[6];
  p.arm64 = f[7] == "1"; p.x86_64 = f[8] == "1";
  return true;
}

std::string pluginInfoLine(const PluginInfo& p) { return toLine(p); }

bool PluginHost::findDynamicEQ(PluginInfo& info) {
  return findAddon(dynamicEQKey,info);
}

static std::vector<std::string> searchDirectories(const std::string& format) {
  // Test fixtures can use a completely separate inventory, including for
  // the direct add-on route. Never fall through to this Mac's library.
  if(auto* test=getenv("TGP_PLUGIN_TEST_ROOT"))
    return fs::path(test).is_absolute()?std::vector<std::string>{(fs::path(test)/format).string()}:std::vector<std::string>{};
  std::string dir="/Library/Audio/Plug-Ins/"+format;
  std::vector<std::string> paths;
  if(auto* home=getenv("HOME");home && *home) paths.emplace_back(std::string(home)+dir);
  paths.emplace_back(dir);
  return paths;
}

// Headless sessions may probe only known add-ons at conventional locations.
// Never use a name or a path from the session as a bundle to run.
bool PluginHost::findAddon(const std::string& key,PluginInfo& info) {
  static const std::map<std::string,std::string> addons={
    {dynamicEQKey,"DynamicEQPro"},
  };
  auto known=addons.find(key);
  if(known==addons.end()) return false;
  const auto file=known->second+".vst3";
  auto matches=[&](const PluginInfo& p){
    return p.arm64 && p.format=="VST3" && p.key()==key && p.vendor=="Easypants" &&
      fs::path(p.path).filename()==file && p.category=="effect";
  };
  {
    std::lock_guard<std::mutex> lock(m_);
    if(isSkipped(skippedNames_,known->second)) return false;
    for(auto& p:plugins_) if(p.key()==key) {
      if(!matches(p) || isSkipped(skippedNames_,p)) return false;
      info=p;return true;
    }
  }
  std::string helper=helperPath();
  if(helper.empty()) return false;
  for(auto& base:searchDirectories("VST3")) {
    std::string path=base+"/"+file;
    std::error_code ec;
    if(!fs::is_directory(path,ec)) continue;
    std::string answer;
    if(runProcess({helper,"vst3-classes",path},answer,10.)!=0) continue;
    std::istringstream stream(answer);
    for(std::string line;std::getline(stream,line);) {
      PluginInfo p;
      try {
        if(!fromLine(line,p) || p.path!=path || !matches(p)) continue;
      } catch(const std::exception&) {continue;}
      std::lock_guard<std::mutex> lock(m_);
      if(isSkipped(skippedNames_,p)) return false;
      info=p;
      plugins_.push_back(std::move(p));
      ++generation_;
      return true;
    }
  }
  return false;
}

bool PluginHost::prepareAddons(const LiveSet& set) {
  if(!set.nativeProject || !set.usesPlugins || !set.master) return false;
  bool allKnown=true;
  auto prepare=[&](const TrackPtr& t) {
    PluginInfo info;
    for(auto& d:t->devices)
      if(d->kind!=DeviceKind::Native && !findAddon(d->plugin.key(),info)) allKnown=false;
  };
  prepare(set.master);
  for(auto& t:set.tracks) prepare(t);
  for(auto& t:set.returns) prepare(t);
  return allKnown;
}

static std::vector<std::string> bundlesIn(const std::vector<std::string>& dirs, const std::string& ext) {
  std::vector<std::string> out;
  std::error_code ec;
  for (auto& d : dirs) {
    if (!fs::exists(d, ec)) continue;
    for (auto it = fs::recursive_directory_iterator(d, fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec)) {
      if (ec) break;
      if (it->path().extension() == ext) { out.push_back(it->path().string()); it.disable_recursion_pending(); }

    }
  }
  std::sort(out.begin(), out.end());
  return out;
}

static std::vector<PluginInfo> scanBundles(const std::string& ext, const std::string& format, const char* helperCmd,
                                           std::vector<std::string>& log,
                                           std::vector<PluginHost::Pending>& pending,const std::set<std::string>& requested,
                                           const std::set<std::string>& skipped,
                                           const std::function<void(const std::string&)>& progress) {
  auto dirs=searchDirectories(format);
  // Explicit development-only scan root keeps experimental builds out of the
  // user's installed plugin folders while allowing an end-to-end host check.
  if(format=="VST3" && !getenv("TGP_PLUGIN_TEST_ROOT"))
    if (const char* extra = getenv("TGP_EXTRA_VST3_DIR")) dirs.emplace_back(extra);
  auto bundles = bundlesIn(dirs, ext);
  // cache: path \t mtime \t lines... Several processes scan at once (concurrent comparisons), so
  // the cache is replaced atomically (written aside, then renamed) and read leniently: a line
  // that does not parse leaves the bundle pending for manual review.
  fs::path cachePath = fs::path(dataDir()) / ("plugin-cache-" + format + ".tsv");
  std::map<std::string, std::pair<long long, std::vector<PluginInfo>>> cache;
  {
    std::ifstream f(cachePath);
    std::string line;
    while (std::getline(f, line)) {
      if (line.rfind("#B\t", 0) == 0) {
        auto t = line.find('\t', 3);
        if (t == std::string::npos) continue;
        std::string path = line.substr(3, t - 3), num = line.substr(t + 1);
        char* end = nullptr;
        long long mt = std::strtoll(num.c_str(), &end, 10);
        if (num.empty() || !end || *end) continue;
        cache[path].first = mt;
      } else {
        PluginInfo p;
        if (fromLine(line, p) && p.format==format && cache.contains(p.path)) cache[p.path].second.push_back(p);
      }
    }
  }
  std::vector<PluginInfo> out;
  std::ostringstream cf;
  std::string helper = helperPath();
  int k = 0;
  bool probed=false;
  for (auto& b : bundles) {
    ++k;
    if(b.find_first_of("\t\r\n")!=std::string::npos) continue;
    std::error_code ec;
    long long mt = (long long)fs::last_write_time(b, ec).time_since_epoch().count();
    if(ec) continue;
    std::vector<PluginInfo> got;
    auto it = cache.find(b);
    bool known=it!=cache.end() && it->second.first==mt;
    bool disabled=isSkipped(skipped,fs::path(b).stem().string()) || (it!=cache.end() &&
      std::any_of(it->second.second.begin(),it->second.second.end(),[&](auto& p){return isSkipped(skipped,p);}));
    if(disabled) {
      // Keep the old metadata intact. Allowing it later cannot trigger a scan.
      if(it!=cache.end()) {
        cf << "#B\t" << b << '\t' << it->second.first << '\n';
        for(auto& p:it->second.second) {
          cf << toLine(p);
          if(known && !isSkipped(skipped,p)) out.push_back(p);
        }
      }
      continue;
    }
    if(!requested.contains(b) || getenv("TGP_PLUGIN_CATALOG_ONLY")) {
      if(known) got=it->second.second;
      if(got.empty()) {
        pending.push_back({b,format,known});
        if(known) log.push_back(format+" "+fs::path(b).filename().string()+": previous scan failed. Retry in Plugin Manager.");
        else continue; // Never turn an untested plug-in into a failure.
      }
    } else {
      probed=true;
      if (progress) progress("Scanning " + format + " " + std::to_string(k) + "/" + std::to_string(bundles.size()) + ": " +
                             fs::path(b).filename().string());
      auto archs = binaryArchs(bundleExecutable(b));
      bool arm = std::count(archs.begin(), archs.end(), "arm64") > 0;
      bool x86 = std::count(archs.begin(), archs.end(), "x86_64") > 0;
      if (!arm) {
        PluginInfo p;
        p.format = format; p.name = fs::path(b).stem().string(); p.path = b; p.arm64 = false; p.x86_64 = x86;
        p.category = "effect";
        got.push_back(p);
        log.push_back(format + " " + p.name + ": Intel-only (needs a Rosetta bridge host, not built yet)");
      } else if (!helper.empty()) {
        std::string outText;
        int rc = runProcess({helper, helperCmd, b}, outText, 30.0);
        std::stringstream ss(outText);
        std::string line;
        while (rc==0 && std::getline(ss, line)) {
          PluginInfo p;
          if(fromLine(line,p) && p.format==format && p.path==b) { p.arm64 = true; p.x86_64 = x86; got.push_back(p); }
        }
        if (got.empty()) log.push_back(format + " " + fs::path(b).filename().string() + ": scan failed (exit " + std::to_string(rc) + ")");
      }
      if(got.empty()) pending.push_back({b,format,true});
    }
    cf << "#B\t" << b << '\t' << mt << '\n';
    for (auto& p : got) { cf << toLine(p); out.push_back(p); }
  }
  if(probed) {
    std::string tmp = cachePath.string() + ".tmp." + std::to_string(getpid());
    std::ofstream o(tmp, std::ios::trunc);
    o << cf.str();
    o.close();
    std::error_code ec;
    if (o) fs::rename(tmp, cachePath, ec);
    if(!o || ec) {fs::remove(tmp,ec);log.push_back("Could not save the "+format+" catalogue.");}
  }
  return out;
}

// The app thread owns the registry. Only the helper and its on-disk cache
// run on the worker. Refresh between batches so verified devices are usable.
void PluginHost::scanPending() {
  if(scanning()) return;
  if(!scanned_) scan();
  scanError_.clear();
  queue_.clear();
  for(auto& item:pending_) if(!item.failed) queue_.push_back(item);
  pollScan();
}
void PluginHost::pollScan(bool allow) {
  if(!allow) queue_.clear();
  if(probe_.valid()) {
    if(probe_.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
    try {scanError_=probe_.get();} catch(...) {scanError_="Could not complete plug-in scan.";}
    scan();
    if(!scanError_.empty()) queue_.clear();
  }
  if(queue_.empty()) return;
  auto format=queue_.back().format;
  std::set<std::string> jobs;
  while(!queue_.empty() && queue_.back().format==format && jobs.size()<4) {
    jobs.insert(queue_.back().path);
    queue_.pop_back();
  }
  probe_=std::async(std::launch::async,[format,jobs,skipped=skippedNames_] {
    std::vector<std::string> log;
    std::vector<Pending> pending;
    bool vst=format=="VST3";
    scanBundles(vst?".vst3":".clap",format,vst?"vst3-classes":"clap-classes",log,pending,jobs,skipped,{});
    for(auto& line:log) if(line.starts_with("Could not save")) return line;
    return std::string{};
  });
}
std::vector<PluginInfo> PluginHost::scanAU() { return scanAudioUnits(); }
void PluginHost::scan(const std::function<void(const std::string&)>& progress,const std::set<std::string>& requested) {
  if(scanning() && !requested.empty()) return;
  if(progress) progress("Reading the plug-in catalogue");
  scanLog.clear();
  pending_.clear();
  auto au=getenv("TGP_PLUGIN_TEST_ROOT")?std::vector<PluginInfo>{}:scanAU();
  auto v3=scanBundles(".vst3","VST3","vst3-classes",scanLog,pending_,requested,skippedNames_,progress);
  auto cl=scanBundles(".clap","CLAP","clap-classes",scanLog,pending_,requested,skippedNames_,progress);
  std::lock_guard<std::mutex> lk(m_);
  // Keep previously verified first-party add-ons loaded by direct ID. A
  // catalogue refresh must not make the current EQ disappear on undo.
  for(auto& entry:plugins_) if(entry.vendor=="Easypants" && entry.format=="VST3" &&
      !requested.contains(entry.path) && std::none_of(v3.begin(),v3.end(),[&](auto& item){return item.key()==entry.key();})) {
    std::error_code ec;
    if(fs::is_directory(entry.path,ec)) v3.push_back(entry);
  }
  std::erase_if(pending_,[&](auto& b){return std::any_of(v3.begin(),v3.end(),[&](auto& item){return item.path==b.path;});});
  plugins_.clear();
  plugins_.insert(plugins_.end(), au.begin(), au.end());
  plugins_.insert(plugins_.end(), v3.begin(), v3.end());
  plugins_.insert(plugins_.end(), cl.begin(), cl.end());
  std::erase_if(plugins_,[&](auto& p){return isSkipped(skippedNames_,p);});
  std::sort(plugins_.begin(), plugins_.end(), [](auto& a, auto& b) {
    return a.vendor != b.vendor ? a.vendor < b.vendor : a.name != b.name ? a.name < b.name : a.format < b.format;
  });
  scanned_ = true;
  ++generation_;
}

std::vector<PluginInfo> PluginHost::list() const {
  std::lock_guard<std::mutex> lk(m_);
  return plugins_;
}

const PluginInfo* PluginHost::findExact(const PluginRef& ref) const {
  std::lock_guard<std::mutex> lk(m_);
  if(isSkipped(skippedNames_,ref.name)) return nullptr;
  for (auto& p : plugins_) {
    if(isSkipped(skippedNames_,p)) continue;
    if (ref.format == DeviceKind::AU && p.format == "AU" && p.auType == ref.auType && p.auSubType == ref.auSubType &&
        p.auManufacturer == ref.auManufacturer) return &p;
    if (ref.format == DeviceKind::VST3 && p.format == "VST3" && p.vst3Uid == ref.vst3Uid) return &p;
    if (ref.format == DeviceKind::CLAP && p.format == "CLAP" && p.clapId == ref.clapId) return &p;
  }
  return nullptr;
}

const PluginInfo* PluginHost::find(const PluginRef& ref, bool* substituted) const {
  if (substituted) *substituted = false;
  // 1. exact identity
  if (const PluginInfo* p = findExact(ref)) return p;
  // 2. the same plugin in another format (state is format-specific: restored only when the
  //    format matches; otherwise the plugin loads with its defaults)
  std::lock_guard<std::mutex> lk(m_);
  std::string want = norm(ref.name);
  if(isSkipped(skippedNames_,ref.name)) return nullptr;
  // Do not wake an alternative format of a blocked or unlicensed bundle.
  for(auto& item:pending_) if(norm(fs::path(item.path).stem().string())==want) return nullptr;
  for (const char* fmt : {"AU", "VST3", "CLAP"})
    for (auto& p : plugins_)
      if (p.format == fmt && p.arm64 && norm(p.name) == want && !isSkipped(skippedNames_,p)) {
        if (substituted) *substituted = true;
        return &p;
      }
  return nullptr;
}

std::vector<PluginInfo> PluginHost::sameName(const std::string& name) const {
  std::lock_guard<std::mutex> lk(m_);
  std::vector<PluginInfo> out;
  for (auto& p : plugins_) if (norm(p.name) == norm(name)) out.push_back(p);
  return out;
}

bool isUadDsp(const PluginInfo& info) {
  return info.vendor == "Universal Audio" && info.name.rfind("UAD ", 0) == 0;
}

PluginPtr PluginHost::create(const PluginInfo& info, std::string& err) {
  {
    std::lock_guard<std::mutex> lock(m_);
    if(isSkipped(skippedNames_,info)) {
      err="Skipped in Plugin Manager. Saved settings are preserved.";
      return nullptr;
    }
  }
  if (isUadDsp(info) && !AudioIO::uadDspDevicePresent()) {
    err = "No Apollo connected: UAD DSP plugin bypassed. Its settings in the Set are kept.";
    return nullptr;
  }
  if (info.format == "AU") return createAU(info, err);
  if (!info.arm64) { err = "Intel-only " + info.format + ": cannot load in an arm64 process yet"; return nullptr; }
  if (info.format == "VST3") return createVST3(info, err);
  if (info.format == "CLAP") return createCLAP(info, err);
  err = "unknown format " + info.format;
  return nullptr;
}

}  // namespace tgp

namespace tgp {
DevicePtr deviceForPlugin(const PluginInfo& info) {
  auto d = std::make_shared<Device>();
  auto& r = d->plugin;
  r.name = info.name;
  r.vendor = info.vendor;
  if (info.format == "AU") {
    d->kind = r.format = DeviceKind::AU;
    d->className = "AuPluginDevice";
    r.auType = info.auType; r.auSubType = info.auSubType; r.auManufacturer = info.auManufacturer;
  } else if (info.format == "VST3") {
    d->kind = r.format = DeviceKind::VST3;
    d->className = "PluginDevice";
    r.vst3Uid = info.vst3Uid;
  } else {
    d->kind = r.format = DeviceKind::CLAP;
    d->className = "ClapPluginDevice";
    r.clapId = info.clapId;
  }
  d->displayName = info.name;
  d->isInstrument = info.category == "instrument";
  auto on = std::make_shared<Param>();
  on->path = "On"; on->name = "On"; on->kind = ParamKind::Bool; on->value = 1; on->max = 1; on->reset();
  d->on = on;
  return d;
}
}  // namespace tgp
