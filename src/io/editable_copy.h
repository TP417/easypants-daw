#pragma once
#include "io/als_writer.h"

namespace tgp {
// Desktop Save As never replaces an existing file or publishes a partial
// document. Patches existing notes in place so unknown Live data survives.
bool saveEditableCopy(LiveSet& set, const std::string& path, const PluginStateFn& state,
                      SaveReport& report, std::string& error);
}
