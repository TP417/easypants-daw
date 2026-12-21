#pragma once
#include "devices/orbit.h"

namespace tgp {
TrackPtr makeTrack(const LiveSet& set, TrackType type, const std::string& name);
std::shared_ptr<LiveSet> makeProject(bool demo, const std::string& percussion = {});
}
