// VST3 controller that receives real-time meter readings, independent of the editor.
#pragma once

#include "meter_exchange.h"

#include "pluginterfaces/vst/ivstdataexchange.h"
#include "public.sdk/source/vst/vsteditcontroller.h"

namespace easypants::faces::vst3 {

template <class Base = Steinberg::Vst::EditController>
class MeterController : public Base, public Steinberg::Vst::IDataExchangeReceiver {
 public:
  MeterController() : receiver_(this) {}

  Steinberg::tresult PLUGIN_API notify(Steinberg::Vst::IMessage* message) override {
    return receiver_.onMessage(message) ? Steinberg::kResultTrue : Base::notify(message);
  }

  // IDataExchangeReceiver: blocks come on a background thread; MeterInbox is thread safe.
  void PLUGIN_API queueOpened(Steinberg::Vst::DataExchangeUserContextID, Steinberg::uint32,
                              Steinberg::TBool& dispatchOnBackgroundThread) override {
    dispatchOnBackgroundThread = true;
  }
  void PLUGIN_API queueClosed(Steinberg::Vst::DataExchangeUserContextID) override {}
  void PLUGIN_API onDataExchangeBlocksReceived(Steinberg::Vst::DataExchangeUserContextID, Steinberg::uint32 numBlocks,
                                               Steinberg::Vst::DataExchangeBlock* blocks, Steinberg::TBool) override {
    for (Steinberg::uint32 i = 0; i < numBlocks; ++i) meters_.receive(blocks[i].data, blocks[i].size);
  }

  const MeterInbox& meters() const { return meters_; }

  // OBJ_METHODS, spelled out: the SDK macro names FObject unqualified, which a template's
  // dependent base does not provide.
  static Steinberg::FClassID getFClassID() { return "MeterController"; }
  Steinberg::FClassID isA() const override { return getFClassID(); }
  bool isA(Steinberg::FClassID s) const override { return isTypeOf(s, false); }
  bool isTypeOf(Steinberg::FClassID s, bool askBaseClass = true) const override {
    return Steinberg::FObject::classIDsEqual(s, getFClassID()) || (askBaseClass && Base::isTypeOf(s, true));
  }
  DEFINE_INTERFACES
    DEF_INTERFACE(Steinberg::Vst::IDataExchangeReceiver)
  END_DEFINE_INTERFACES(Base)
  REFCOUNT_METHODS(Base)

 protected:
  MeterInbox meters_;

 private:
  Steinberg::Vst::DataExchangeReceiverHandler receiver_;
};

}  // namespace easypants::faces::vst3
