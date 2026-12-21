#pragma once
#ifdef __OBJC__
#import <Foundation/Foundation.h>
#endif
#include <AudioToolbox/AudioToolbox.h>
#include "engine/audio_io.h"
#include "plugins/plugin.h"
#include <optional>

namespace tgp::ui {
inline bool stockEffect(const PluginInfo& p) {
  static const std::set<uint32_t> types={
    kAudioUnitSubType_NBandEQ,kAudioUnitSubType_ParametricEQ,kAudioUnitSubType_GraphicEQ,
    kAudioUnitSubType_DynamicsProcessor,kAudioUnitSubType_MultiBandCompressor,kAudioUnitSubType_PeakLimiter,
    kAudioUnitSubType_Reverb2,kAudioUnitSubType_MatrixReverb,kAudioUnitSubType_Delay,
    kAudioUnitSubType_Distortion,kAudioUnitSubType_HighPassFilter,kAudioUnitSubType_LowPassFilter};
  return p.format=="AU" && p.auManufacturer==kAudioUnitManufacturer_Apple &&
    p.auType==kAudioUnitType_Effect && types.contains(p.auSubType);
}

inline bool mixEffect(const PluginInfo& p) {
  if(p.category!="effect" || p.name.empty() || (!p.arm64 && p.format!="AU")) return false;
  return p.format!="AU" || p.auManufacturer!=kAudioUnitManufacturer_Apple || stockEffect(p);
}

// Read metadata only. Never probe a new bundle during a mix request.
inline std::vector<PluginInfo> mixEffects() {
  auto& host=PluginHost::get();
  if(!host.scanned()) host.scan();
  auto effects=host.list();
  std::optional<bool> dsp;
  std::erase_if(effects,[&](const PluginInfo& p) {
    if(!mixEffect(p)) return true;
    if(!isUadDsp(p)) return false;
    if(!dsp) dsp=AudioIO::uadDspDevicePresent();
    return !*dsp;
  });
  return effects;
}

#ifdef __OBJC__
// Keep the full inventory local. Share only stock mixing options and names
// the artist already typed. Never send bundle paths or licensing information.
inline NSDictionary* mixChoices(const std::vector<PluginInfo>& effects,NSString* question) {
  NSMutableArray* apple=[NSMutableArray array];
  NSMutableArray* matches=[NSMutableArray array];
  bool other=false;
  for(auto& p:effects) {
    NSString* name=@(p.name.c_str());
    if(!name.length || name.length>160) continue;
    if(stockEffect(p)) {
      [apple addObject:name];
    } else {
      other=true;
      if(((question.length && [question caseInsensitiveCompare:name]==NSOrderedSame) ||
          (name.length>=3 && [question localizedCaseInsensitiveContainsString:name])) &&
         matches.count<12 && ![matches containsObject:name]) [matches addObject:name];
    }
  }
  NSString* mode=other?@"ask":apple.count?@"apple":@"none";
  if(matches.count) mode=@"named";
  if([question localizedCaseInsensitiveContainsString:@"Apple only"]) mode=apple.count?@"apple":@"none";
  return @{@"apple":apple,@"named":matches,@"otherEffects":@(other),@"default":mode};
}
#endif
} // namespace tgp::ui
