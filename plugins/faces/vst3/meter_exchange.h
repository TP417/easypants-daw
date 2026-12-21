// Meter readings sent to the editor through VST3 data exchange.
#pragma once

#include "public.sdk/source/vst/utility/dataexchange.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace easypants::faces::vst3 {

constexpr uint32_t kMeterMagic = 0x45504D42;  // "EPMB"
constexpr uint16_t kMeterBlockVersion = 1;
constexpr uint16_t kMaxMeterSlots = 16;

struct MeterBlock {
  uint32_t magic = kMeterMagic;
  uint16_t version = kMeterBlockVersion;
  uint16_t count = 0;            // slots in use, from 0
  float db[kMaxMeterSlots] = {};  // signed dB: levels (0 dBFS = full scale), reductions (negative)
};
static_assert(sizeof(MeterBlock) == 72, "MeterBlock is a wire format: keep its layout");

constexpr uint32_t kBlockAlignment = 32;
constexpr uint32_t kBlockBytes = (sizeof(MeterBlock) + kBlockAlignment - 1) / kBlockAlignment * kBlockAlignment;

// ---- processor side ---------------------------------------------------------------------

class MeterSender {
 public:
  // How a slot combines readings between sends: a level keeps its highest reading, a gain
  // reduction (negative dB) its lowest, so a peak between two sends is never lost.
  enum class Hold : uint8_t { Highest, Lowest };

  explicit MeterSender(Steinberg::Vst::IAudioProcessor* processor, double sendsPerSecond = 30)
      : perSecond_(sendsPerSecond),
        handler_(processor, [](Steinberg::Vst::DataExchangeHandler::Config& c, const Steinberg::Vst::ProcessSetup&) {
          // std::aligned_alloc (the SDK's fallback on macOS) returns nothing unless the size is
          // a multiple of the alignment, so the block is padded to it.
          c.alignment = kBlockAlignment;
          c.blockSize = kBlockBytes;
          c.numBlocks = 8;
          return true;
        }) {
    reset();
  }

  void setHold(uint16_t slot, Hold h) {
    if (slot < kMaxMeterSlots) hold_[slot] = h;
  }

  void onConnect(Steinberg::Vst::IConnectionPoint* other, Steinberg::FUnknown* hostContext) {
    handler_.onConnect(other, hostContext);
  }
  void onDisconnect(Steinberg::Vst::IConnectionPoint* other) { handler_.onDisconnect(other); }
  void onActivate(const Steinberg::Vst::ProcessSetup& setup) {
    interval_ = std::max<int64_t>(1, int64_t(setup.sampleRate / perSecond_));
    reset();
    handler_.onActivate(setup);
  }
  void onDeactivate() { handler_.onDeactivate(); }

  // Call once per process() with this buffer's readings. Real-time safe: no allocation,
  // no locks; sends when an interval has passed and a block is free, otherwise keeps holding.
  void publish(const float* db, uint16_t count, int32_t numSamples) {
    count = std::min(count, kMaxMeterSlots);
    for (uint16_t i = 0; i < count; ++i)
      held_.db[i] = hold_[i] == Hold::Highest ? std::max(held_.db[i], db[i]) : std::min(held_.db[i], db[i]);
    held_.count = std::max(held_.count, count);
    elapsed_ += numSamples;
    if (elapsed_ < interval_) return;
    auto block = handler_.getCurrentOrNewBlock();
    if (block.blockID == Steinberg::Vst::InvalidDataExchangeBlockID || block.size < sizeof(MeterBlock)) return;
    std::memcpy(block.data, &held_, sizeof(MeterBlock));
    handler_.sendCurrentBlock();
    reset();
  }

 private:
  void reset() {
    held_ = MeterBlock{};
    for (uint16_t i = 0; i < kMaxMeterSlots; ++i) held_.db[i] = hold_[i] == Hold::Highest ? -200.f : 200.f;
    elapsed_ = 0;
  }

  double perSecond_;
  int64_t interval_ = 1470, elapsed_ = 0;
  Hold hold_[kMaxMeterSlots] = {};
  MeterBlock held_;
  Steinberg::Vst::DataExchangeHandler handler_;
};

// ---- controller side --------------------------------------------------------------------

// The latest block, for the face to read. Blocks may arrive on a background thread; reads
// come from the UI thread.
class MeterInbox {
 public:
  using Clock = std::chrono::steady_clock;
  static constexpr auto kStale = std::chrono::milliseconds(600);  // no block for this long: no reading

  // Returns false (and keeps the last good block) for anything that is not a meter block
  // this face understands.
  bool receive(const void* data, uint32_t size, Clock::time_point now = Clock::now()) {
    if (!data || size < sizeof(MeterBlock)) return false;
    MeterBlock b;
    std::memcpy(&b, data, sizeof(MeterBlock));
    if (b.magic != kMeterMagic || b.version == 0 || b.version > kMeterBlockVersion || b.count > kMaxMeterSlots)
      return false;
    std::lock_guard<std::mutex> lock(mutex_);
    last_ = b;
    at_ = now;
    any_ = true;
    return true;
  }

  bool read(uint32_t slot, float& db, Clock::time_point now = Clock::now()) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!any_ || slot >= last_.count || now - at_ > kStale) return false;
    db = last_.db[slot];
    return true;
  }

 private:
  mutable std::mutex mutex_;
  MeterBlock last_;
  Clock::time_point at_{};
  bool any_ = false;
};

}  // namespace easypants::faces::vst3
