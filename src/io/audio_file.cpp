#include "io/audio_file.h"

#include <cmath>
#include <stdexcept>
#include <cstring>
#include <filesystem>

#define DR_WAV_IMPLEMENTATION
#include "dr_wav.h"
#define DR_FLAC_IMPLEMENTATION
#include "dr_flac.h"
#define DR_MP3_IMPLEMENTATION
#include "dr_mp3.h"

namespace tgp {

// Decode in bounded blocks. A file header is a hint, not permission to
// allocate an arbitrarily large interleaved buffer in the GUI process.
template<class Read>
static bool readSamples(DecodedAudio& out, unsigned ch, unsigned rate, uint64_t frames, Read read) {
  if(ch<1 || ch>2 || rate<1000 || rate>768000) throw std::runtime_error("Expected mono or stereo audio with a valid sample rate");
  if(frames>maxFrames) throw std::runtime_error("Audio exceeds addressable sample storage.");
  out.rate=int(rate);out.channels=int(ch);
  out.L.reserve(size_t(frames));out.R.reserve(size_t(frames));
  std::vector<float> buf(4096*ch);
  for(;;) {
    auto count=read(buf.data(),4096);
    if(!count) break;
    if(count>4096 || count+out.frames()>maxFrames) throw std::runtime_error("Audio file too long");
    for(size_t i=0;i<count;++i) {
      out.L.push_back(buf[i*ch]);
      out.R.push_back(buf[i*ch+(ch>1)]);
    }
  }
  if(frames && out.frames()!=frames) throw std::runtime_error("Incomplete audio data. Check the source file.");
  return out.frames()>0;
}

std::shared_ptr<DecodedAudio> decodeFile(const std::string& path, std::string* error) {
  if(error) error->clear();
  try {
    auto out=std::make_shared<DecodedAudio>();
    std::string ext=std::filesystem::path(path).extension().string();
    for(char& c:ext) c=char(std::tolower(static_cast<unsigned char>(c)));
    bool ok=false;
    if(ext==".wav" || ext==".aif" || ext==".aiff" || ext==".aifc") {
      drwav file;
      if(drwav_init_file(&file,path.c_str(),nullptr)) {
        std::unique_ptr<drwav,decltype(&drwav_uninit)> close(&file,drwav_uninit);
        ok=readSamples(*out,file.channels,file.sampleRate,file.totalPCMFrameCount,
            [&](float* buf,size_t n){return drwav_read_pcm_frames_f32(&file,n,buf);});
      }
    } else if(ext==".flac") {
      std::unique_ptr<drflac,decltype(&drflac_close)> file(drflac_open_file(path.c_str(),nullptr),drflac_close);
      if(file) ok=readSamples(*out,file->channels,file->sampleRate,file->totalPCMFrameCount,
          [&](float* buf,size_t n){return drflac_read_pcm_frames_f32(file.get(),n,buf);});
    } else if(ext==".mp3") {
      drmp3 file;
      if(drmp3_init_file(&file,path.c_str(),nullptr)) {
        std::unique_ptr<drmp3,decltype(&drmp3_uninit)> close(&file,drmp3_uninit);
        ok=readSamples(*out,file.channels,file.sampleRate,0,
            [&](float* buf,size_t n){return drmp3_read_pcm_frames_f32(&file,n,buf);});
      }
    }
    if(!ok) ok=decodeWithPlatform(path,*out,error);
    if(!ok) {
      if(error && error->empty()) *error="Cannot decode "+path;
      return nullptr;
    }
    for(size_t i=0;i<out->frames();++i)
      if(!std::isfinite(out->L[i]) || !std::isfinite(out->R[i]))
        throw std::runtime_error("Invalid floating-point audio. Check the source file.");
    return out;
  } catch(const std::exception& e) {
    if(error) *error=e.what();
    return nullptr;
  }
}

AudioMetadata probeAudio(const std::string& path) {
  drwav file{};
  if(drwav_init_file(&file,path.c_str(),nullptr)) {
    std::unique_ptr<drwav,decltype(&drwav_uninit)> close(&file,drwav_uninit);
    if(!file.totalPCMFrameCount || file.totalPCMFrameCount>maxFrames ||
       file.channels<1 || file.channels>2 || file.sampleRate<1000 || file.sampleRate>768000)
      throw std::runtime_error("Expected readable mono or stereo audio");
    auto bytes=std::filesystem::file_size(path);
    if(file.dataChunkDataPos>bytes || file.dataChunkDataSize>bytes-file.dataChunkDataPos)
      throw std::runtime_error("Incomplete audio data");
    return {file.totalPCMFrameCount,int(file.sampleRate),int(file.channels)};
  }
  std::string error;
  auto a=decodeFile(path,&error);
  if(!a) throw std::runtime_error(error);
  return {a->frames(),a->rate,a->channels};
}

// ---- resampler ----------------------------------------------------------------------
static double besselI0(double x) {
  double s = 1, t = 1;
  for (int k = 1; k < 40; ++k) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; }
  return s;
}

std::shared_ptr<DecodedAudio> resample(const DecodedAudio& in, int newRate) {
  auto out = std::make_shared<DecodedAudio>();
  out->rate = newRate;
  out->channels = in.channels;
  if (in.rate == newRate || in.frames() == 0) {
    out->L = in.L; out->R = in.R;
    return out;
  }
  const double ratio = double(newRate) / in.rate;
  const double cutoff = std::min(1.0, ratio) * 0.97;   // of the input Nyquist
  const int half = 32;                                   // taps each side (at the input rate, scaled when downsampling)
  const double beta = 9.0;
  const int phases = 1024;
  const int width = int(std::ceil(half / std::min(1.0, ratio)));
  // polyphase table of the windowed sinc
  std::vector<float> table(size_t(phases + 1) * (2 * width));
  const double i0b = besselI0(beta);
  for (int p = 0; p <= phases; ++p) {
    double frac = double(p) / phases;
    for (int k = -width + 1; k <= width; ++k) {
      double x = k - frac;                     // distance in input samples
      double w = x / width;
      double win = std::fabs(w) >= 1 ? 0 : besselI0(beta * std::sqrt(1 - w * w)) / i0b;
      double s = x == 0 ? 1.0 : std::sin(M_PI * cutoff * x) / (M_PI * cutoff * x);
      table[size_t(p) * (2 * width) + size_t(k + width - 1)] = float(cutoff * s * win);
    }
  }
  if(!std::isfinite(ratio) || ratio<=0 || in.frames()*ratio>=maxFrames)
    throw std::runtime_error("Resampled audio exceeds addressable storage");
  size_t n = size_t(std::llround(in.frames() * ratio));
  out->L.resize(n);
  out->R.resize(n);
  const float* L = in.L.data();
  const float* R = in.R.data();
  const long N = long(in.frames());
  for (size_t j = 0; j < n; ++j) {
    double pos = j / ratio;
    long i0 = long(std::floor(pos));
    double frac = pos - i0;
    int p = int(frac * phases + 0.5);
    const float* t = &table[size_t(p) * (2 * width)];
    double accL = 0, accR = 0;
    for (int k = -width + 1; k <= width; ++k) {
      long i = i0 + k;
      if (i < 0 || i >= N) continue;
      float c = t[k + width - 1];
      accL += c * L[i];
      accR += c * R[i];
    }
    out->L[j] = float(accL);
    out->R[j] = float(accR);
  }
  return out;
}

AudioPtr AudioFileCache::get(const std::string& path, int rate, std::string* error) {
  std::string key = path + "@" + std::to_string(rate);
  {
    std::lock_guard<std::mutex> lk(m_);
    if (auto it = files_.find(key); it != files_.end()) return it->second;
  }
  AudioPtr raw = decodeFile(path, error);
  if (!raw) return nullptr;
  if(double(raw->frames())*rate/raw->rate > maxFrames) {
    if(error) *error="Audio file too long at the selected output rate";
    return nullptr;
  }
  AudioPtr res = raw->rate == rate ? raw : AudioPtr(resample(*raw, rate));
  std::lock_guard<std::mutex> lk(m_);
  // Long unwarped stems already have a resident playback buffer. Bound the
  // additional decoded copies, and never evict another worker's live reference.
  const size_t limit = physicalMemory()/32;
  const auto bytes = [](const AudioPtr& a) { return (a->L.capacity()+a->R.capacity())*sizeof(float); };
  if (bytes(res) > limit) return res;
  if (auto it = files_.find(key); it != files_.end()) return it->second;
  size_t cost = bytes(res);
  for (auto& [name, file] : files_) cost += bytes(file);
  for (auto it = files_.begin(); it != files_.end() && cost > limit;) {
    if (it->second.use_count() > 1) { ++it; continue; }
    cost -= bytes(it->second);
    it = files_.erase(it);
  }
  if (cost <= limit) files_[key] = res;
  return res;
}

void AudioFileCache::clear() {
  std::lock_guard<std::mutex> lk(m_);
  files_.clear();
}

size_t AudioFileCache::bytes() const {
  std::lock_guard<std::mutex> lk(m_);
  size_t b = 0;
  for (auto& [k, v] : files_) b += v->frames() * 2 * sizeof(float);
  return b;
}

}  // namespace tgp
