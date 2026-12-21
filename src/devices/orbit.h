#pragma once
#include "engine/processor.h"
#include "model/model.h"

namespace tgp {
// Stable factory patch IDs. These are stored in Easypants projects.
enum class Voice { Keys, Bass, Pluck, Pad, Kit, Count };
const char* patchName(Voice voice);
DevicePtr orbitDevice(Voice voice);
ProcessorPtr makeOrbit(Device& d);
}
