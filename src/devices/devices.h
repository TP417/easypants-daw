// Device processors built from the document: racks, native Ableton devices, plugins.
#pragma once
#include <functional>
#include <string>

#include "engine/processor.h"
#include "model/model.h"

namespace tgp {

// Creates the processor for any document device (recursively for racks). Plugins are
// instantiated through PluginHost (main thread) and their saved state restored.
// `log` receives a human-readable note when the device cannot run as saved.
ProcessorPtr makeDeviceProcessor(Device& d, double sampleRate, int maxBlock, std::string& log);

// Same, but first takes a processor kept from the previous graph for this device (set by
// Engine::rebuild so structural edits never reload plugins).
ProcessorPtr makeDeviceProcessorReuse(Device& d, double sampleRate, int maxBlock, std::string& log);
using ReusePool = std::vector<std::pair<Device*, ProcessorPtr>>;
void setReusePool(ReusePool* pool);

// Native devices rebuilt so far. Returns null
// for devices not rebuilt yet.
ProcessorPtr makeNativeProcessor(Device& d);

// Display name of a native device class ("Eq8" -> "EQ Eight").
std::string nativeDeviceName(const std::string& cls);

}  // namespace tgp
