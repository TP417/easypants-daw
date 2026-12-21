#pragma once
#include "public.sdk/source/vst/vsteditcontroller.h"

namespace easypants::faces::vst3 { class MeterInbox; }

namespace easypants::dynamic_eq {
// Non-automatable transport. Slots 0–7 hold the magnitude of the gain change
// on each band, with direction supplied by that band's range control.
enum MeterSlot { PeakLeft=8,PeakRight,Rate,Sidechain,MeterCount };
Steinberg::IPlugView* createEditor(Steinberg::Vst::EditController* controller,Steinberg::FIDString name,
    const faces::vst3::MeterInbox* meters);
}
