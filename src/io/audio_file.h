// Audio file decoding (WAV/AIFF/FLAC/MP3 via dr_libs; anything else via the platform
// decoder) and offline high-quality sample-rate conversion.
#pragma once
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace tgp {

size_t physicalMemory();
void* allocateSamples(size_t);
void freeSamples(void*) noexcept;
template<class T> struct SampleAllocator {
  using value_type=T;
  T* allocate(size_t n) {
    if(n>PTRDIFF_MAX/sizeof(T)) throw std::bad_array_new_length();
    return static_cast<T*>(allocateSamples(n*sizeof(T)));
  }
  void deallocate(T* p,size_t) noexcept {freeSamples(p);}
  bool operator==(const SampleAllocator&) const = default;
};
using Samples=std::vector<float,SampleAllocator<float>>;
inline constexpr size_t maxFrames=PTRDIFF_MAX/sizeof(float);
struct AudioMetadata {uint64_t frames;int rate,channels;};
AudioMetadata probeAudio(const std::string& path);


struct DecodedAudio {
  int rate = 0;
  int channels = 0;
  Samples L, R;   // mono files are duplicated, as Live plays them on both sides
  size_t frames() const { return L.size(); }
};
using AudioPtr = std::shared_ptr<const DecodedAudio>;

std::shared_ptr<DecodedAudio> decodeFile(const std::string& path, std::string* error = nullptr);
bool decodeWithPlatform(const std::string& path, DecodedAudio& out, std::string* error);  // platform/mac

// Windowed-sinc resampler (Kaiser, 64 taps, anti-aliased when downsampling).
std::shared_ptr<DecodedAudio> resample(const DecodedAudio& in, int newRate);

// Decoded files at a given engine rate, shared by every clip that uses them.
class AudioFileCache {
 public:
  AudioPtr get(const std::string& path, int rate, std::string* error = nullptr);
  void clear();
  size_t bytes() const;

 private:
  mutable std::mutex m_;
  std::unordered_map<std::string, AudioPtr> files_;
};

}  // namespace tgp
