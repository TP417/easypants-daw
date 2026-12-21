// Dynamic EQ Pro · a native VST3 editor. The controller is the single source
// of parameter values. Drawing uses the same filter design as the processor.
#import <AppKit/AppKit.h>
#include "params.h"
#include "Editor.h"
#include "../faces/vst3/meter_exchange.h"
#include <cstring>
#include <vector>

namespace dq=easypants::dynamic_eq;
using Inbox=easypants::faces::vst3::MeterInbox;
using Controller=Steinberg::Vst::EditController;
using Values=std::array<double,dq::kParams>;

namespace {
constexpr int kWidth=860,kHeight=542,kMinW=704,kMinH=462;
constexpr int kSlots[]={dq::Frequency,dq::Q,dq::StaticGain,dq::DynamicRange,dq::Threshold,dq::Attack,
                        dq::Release,dq::KeyLow,dq::KeyHigh};
constexpr int kOptions[]={dq::Shape,dq::Placement,dq::Detector};
NSColor* ink(unsigned color,CGFloat opacity=1) {
  return [NSColor colorWithSRGBRed:((color>>16)&255)/255. green:((color>>8)&255)/255.
    blue:(color&255)/255. alpha:opacity];
}
NSColor* accent(int band,CGFloat opacity=1) {
  static constexpr unsigned palette[]={0x57defb,0x70edca,0xb2ed86,0xffd477,0xff9b72,0xff83ae,0xd896ff,0x95a4ff};
  return ink(palette[band],opacity);
}
void box(NSRect r,NSColor* color,CGFloat radius=0) {
  [color setFill];[[NSBezierPath bezierPathWithRoundedRect:r xRadius:radius yRadius:radius] fill];
}
void rule(CGFloat x,CGFloat y,CGFloat w,CGFloat h,NSColor* color) {
  box(NSMakeRect(round(x),round(y),w,h),color);
}
void caption(NSString* text,CGFloat x,CGFloat y,NSColor* color,CGFloat size,CGFloat alignment=0,
             NSFontWeight weight=NSFontWeightMedium,bool mono=false) {
  NSFont* font=mono?[NSFont monospacedDigitSystemFontOfSize:size weight:weight]:
                    [NSFont systemFontOfSize:size weight:weight];
  auto attributes=@{NSFontAttributeName:font,NSForegroundColorAttributeName:color};
  x-=[text sizeWithAttributes:attributes].width*alignment;
  [text drawAtPoint:NSMakePoint(round(x),round(y)) withAttributes:attributes];
}
NSString* number(int slot,double normalized) {
  double value=dq::toPlain(slot,normalized);
  switch(slot) {
    case dq::Q:return [NSString stringWithFormat:@"%.3f",value];
    case dq::Frequency: case dq::KeyLow: case dq::KeyHigh:
      return [NSString stringWithFormat:@"%.0f Hz",value];
    case dq::Attack: case dq::Release:return [NSString stringWithFormat:@"%.2f ms",value];
    default:return [NSString stringWithFormat:@"%+.1f dB",value];
  }
}
struct Plot {
  NSRect frame;
  double upper;
  double x(double hz) const {
    return NSMinX(frame)+frame.size.width*dq::clamp01(std::log(hz/20.)/std::log(upper/20.));
  }
  double hz(double x) const {return 20*std::pow(upper/20.,dq::clamp01((x-NSMinX(frame))/frame.size.width));}
  double y(double db) const {return NSMidY(frame)-std::clamp(db,-18.,18.)*frame.size.height/36.;}
  double db(double y) const {return std::clamp((NSMidY(frame)-y)*36./frame.size.height,-18.,18.);}
};
}

@class EPDynamicEQView;
@interface EPDynamicEQSlider : NSSlider
@property(nonatomic,weak) EPDynamicEQView* panel;
@end

@interface EPDynamicEQView : NSView <NSTextFieldDelegate> {
  Controller* controller_;
  const Inbox* inbox_;
  Values values_;
  int band_;
  bool dragging_,onPoint_,fine_,keyConnected_;
  NSPoint anchor_;
  double baseHz_,baseGain_,rate_;
  float activity_[8],left_,right_;
  NSMutableArray<EPDynamicEQSlider*>* sliders_;
  NSMutableArray<NSTextField*>* numbers_;
  NSMutableArray<NSPopUpButton*>* menus_;
  NSButton* enabled_;
  NSButton* reset_;
  NSTimer* timer_;
  std::vector<int> editing_;
}
- (instancetype)initWithController:(Controller*)controller meters:(const Inbox*)meters size:(NSSize)size;
- (void)detach;
- (void)beginSlider:(NSInteger)slot;
- (void)endGesture;
@end

@implementation EPDynamicEQSlider
- (void)mouseDown:(NSEvent*)event {
  [self.panel beginSlider:self.tag];
  [super mouseDown:event];
  [self.panel endGesture];
}
@end

@implementation EPDynamicEQView
- (BOOL)isFlipped {return YES;}
- (BOOL)acceptsFirstResponder {return YES;}
- (BOOL)isOpaque {return YES;}
- (instancetype)initWithController:(Controller*)controller meters:(const Inbox*)meters size:(NSSize)size {
  self=[super initWithFrame:NSMakeRect(0,0,size.width,size.height)];
  if(!self) return nil;
  controller_=controller;inbox_=meters;
  rate_=48000;left_=right_=-140;
  self.appearance=[NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
  self.accessibilityRole=NSAccessibilityGroupRole;
  self.accessibilityLabel=@"Easypants Dynamic EQ Pro";
  NSMutableArray* actions=[NSMutableArray array];
  __weak EPDynamicEQView* weakPanel=self;
  for(int i=0;i<8;++i) {
    auto* name=[NSString stringWithFormat:@"Select band %d",i+1];
    [actions addObject:[[NSAccessibilityCustomAction alloc] initWithName:name handler:^BOOL{
      EPDynamicEQView* panel=weakPanel;
      if(!panel || !panel->controller_) return NO;
      panel->band_=i;
      [panel refresh:YES];
      return YES;
    }]];
  }
  self.accessibilityCustomActions=actions;
  self.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
  sliders_=[NSMutableArray array];numbers_=[NSMutableArray array];menus_=[NSMutableArray array];
  for(int slot:kSlots) {
    auto* s=[[EPDynamicEQSlider alloc] initWithFrame:NSZeroRect];
    s.tag=slot;s.panel=self;s.target=self;s.action=@selector(adjust:);
    s.minValue=0;s.maxValue=1;s.continuous=YES;s.controlSize=NSControlSizeSmall;
    s.altIncrementValue=.001;
    [self addSubview:s];[sliders_ addObject:s];
    auto* field=[NSTextField textFieldWithString:@""];
    field.tag=slot;field.target=self;field.action=@selector(enter:);field.delegate=self;
    field.alignment=NSTextAlignmentRight;
    field.font=[NSFont monospacedDigitSystemFontOfSize:12 weight:NSFontWeightMedium];
    field.bordered=NO;field.drawsBackground=NO;field.focusRingType=NSFocusRingTypeExterior;
    field.toolTip=@"Type a value in the displayed units, then press Return";
    [self addSubview:field];[numbers_ addObject:field];
  }
  for(int slot:kOptions) {
    auto* menu=[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    menu.tag=slot;menu.target=self;menu.action=@selector(choose:);menu.controlSize=NSControlSizeSmall;
    for(int i=0;i<dq::listCount(slot);++i) {
      Steinberg::Vst::String128 text{};
      controller_->getParamStringByValue(slot,double(i)/(dq::listCount(slot)-1),text);
      NSUInteger n=0;while(n<128 && text[n]) ++n;
      [menu addItemWithTitle:[NSString stringWithCharacters:reinterpret_cast<const unichar*>(text) length:n]];
    }
    [self addSubview:menu];[menus_ addObject:menu];
  }
  enabled_=[NSButton checkboxWithTitle:@"Band 1" target:self action:@selector(toggle:)];
  enabled_.controlSize=NSControlSizeSmall;
  reset_=[NSButton buttonWithTitle:@"Reset band" target:self action:@selector(resetBand:)];
  reset_.controlSize=NSControlSizeSmall;
  [self addSubview:enabled_];[self addSubview:reset_];
  [self refresh:YES];
  return self;
}
- (id)accessibilityValue {
  float peak=std::max(left_,right_);
  return peak<-90?@"No reading":[NSString stringWithFormat:@"%.1f dB",peak];
}
- (void)layout {
  [super layout];
  CGFloat width=self.bounds.size.width,height=self.bounds.size.height;
  CGFloat column=(width-72)/3,controls=height-185;
  for(int j=0;j<9;++j) {
    CGFloat x=24+(j/3)*(column+12),y=controls+41+(j%3)*45;
    sliders_[j].frame=NSMakeRect(x-2,y+17,column-8,17);
    numbers_[j].frame=NSMakeRect(x+column-101,y-1,90,18);
  }
  enabled_.frame=NSMakeRect(21,controls+3,89,22);
  reset_.frame=NSMakeRect(width-119,controls+1,100,26);
  CGFloat cell=(width-232)/3;
  for(int i=0;i<3;++i) menus_[i].frame=NSMakeRect(107+i*cell+43,controls+1,cell-48,26);
}
- (void)viewDidMoveToWindow {
  [super viewDidMoveToWindow];
  [timer_ invalidate];timer_=nil;
  if(!self.window || !controller_) return;
  __weak EPDynamicEQView* panel=self;
  timer_=[NSTimer timerWithTimeInterval:1./30 repeats:YES block:^(NSTimer*){ [panel refresh:NO]; }];
  [[NSRunLoop mainRunLoop] addTimer:timer_ forMode:NSRunLoopCommonModes];
}
- (void)detach {
  [timer_ invalidate];timer_=nil;
  [self endGesture];
  controller_=nullptr;inbox_=nullptr;
  for(NSTextField* field in numbers_) {field.delegate=nil;field.target=nil;}
  for(EPDynamicEQSlider* slider in sliders_) {slider.panel=nil;slider.target=nil;}
}
- (void)refresh:(BOOL)force {
  if(!controller_) return;
  bool updated=force,redraw=false;
  for(int i=0;i<dq::kParams;++i) {
    double v=controller_->getParamNormalized(i);
    if(!std::isfinite(v)) continue;
    if(values_[i]!=v) {values_[i]=dq::clamp01(v);updated=true;}
  }
  auto meter=[&](int slot,float fallback) {
    float v=0;return inbox_ && inbox_->read(slot,v) && std::isfinite(v)?v:fallback;
  };
  double rate=meter(dq::Rate,float(rate_));
  if(rate>=8000 && rate!=rate_) {rate_=rate;redraw=true;}
  bool key=meter(dq::Sidechain,0)>0;
  if(key!=keyConnected_) {keyConnected_=key;redraw=true;}
  auto animate=[&](float& target,float value) {
    float next=target+(value-target)*(value>target?.72f:.22f);
    if(std::abs(next-target)<.02f) next=value;
    if(target!=next) {target=next;redraw=true;}
  };
  for(int i=0;i<8;++i) animate(activity_[i],meter(i,0));
  animate(left_,meter(dq::PeakLeft,-140));animate(right_,meter(dq::PeakRight,-140));
  if(updated) {
    auto b=dq::decode(values_,band_);
    bool dynamic=dq::Core::dynamicShape(b.shape);
    auto value=[&](int slot){return values_[band_*dq::kPerBand+slot];};
    enabled_.title=[NSString stringWithFormat:@"Band %d",band_+1];
    enabled_.state=b.enabled?NSControlStateValueOn:NSControlStateValueOff;
    for(int j=0;j<9;++j) {
      int slot=kSlots[j];
      auto* s=sliders_[j];auto* field=numbers_[j];
      auto* name=[NSString stringWithFormat:@"Band %d %s",band_+1,dq::slotName(slot)];
      s.accessibilityLabel=name;field.accessibilityLabel=name;
      s.toolTip=[NSString stringWithFormat:@"%@ · %@",name,number(slot,value(slot))];
      if(s.doubleValue!=value(slot)) s.doubleValue=value(slot);
      s.trackFillColor=accent(band_);
      s.enabled=slot==dq::Frequency || slot==dq::Q ||
        (dynamic && ((slot!=dq::KeyLow && slot!=dq::KeyHigh) || b.detector!=dq::Core::Detector::OwnBand));
      field.enabled=s.enabled;
      field.textColor=s.enabled?accent(band_):ink(0x687b8f);
      if(!field.currentEditor) field.stringValue=number(slot,value(slot));
    }
    for(NSPopUpButton* menu in menus_) {
      int slot=int(menu.tag);
      menu.accessibilityLabel=[NSString stringWithFormat:@"Band %d %s",band_+1,dq::slotName(slot)];
      [menu selectItemAtIndex:std::lround(value(slot)*(dq::listCount(slot)-1))];
      menu.enabled=slot!=dq::Detector || dynamic;
    }
  }
  if(redraw || updated) [self setNeedsDisplay:YES];
}

- (void)begin:(int)slot {
  if(!controller_) return;
  int index=band_*dq::kPerBand+slot;
  if(std::find(editing_.begin(),editing_.end(),index)==editing_.end()) {
    editing_.push_back(index);controller_->beginEdit(index);
  }
}
- (void)change:(int)slot to:(double)value {
  if(!controller_ || !std::isfinite(value)) return;
  int index=band_*dq::kPerBand+slot;
  value=dq::clamp01(value);
  if(value==controller_->getParamNormalized(index)) return;
  [self begin:slot];
  controller_->setParamNormalized(index,value);
  controller_->performEdit(index,value);
}
- (void)endGesture {
  while(!editing_.empty()) {
    int i=editing_.back();editing_.pop_back();
    if(controller_) controller_->endEdit(i);
  }
  dragging_=NO;
  [self refresh:YES];
}
- (void)beginSlider:(NSInteger)slot {[self begin:int(slot)];}
- (void)adjust:(NSSlider*)sender {
  bool single=editing_.empty();
  [self change:int(sender.tag) to:sender.doubleValue];
  if(single) [self endGesture];else [self refresh:NO];
}
- (void)enter:(NSTextField*)sender {
  auto* scanner=[NSScanner scannerWithString:[sender.stringValue stringByReplacingOccurrencesOfString:@"," withString:@"."]];
  double value;
  if([scanner scanDouble:&value] && std::isfinite(value)) {
    int slot=int(sender.tag);
    if((slot==dq::Frequency || slot==dq::KeyLow || slot==dq::KeyHigh) && [scanner scanString:@"k" intoString:nullptr]) value*=1000;
    [self change:slot to:dq::toNormalized(slot,value)];
  }
  [self endGesture];
  [self.window makeFirstResponder:self];
}
- (void)controlTextDidEndEditing:(NSNotification*)note { [self refresh:YES]; }
- (void)choose:(NSPopUpButton*)sender {
  [self change:int(sender.tag) to:double(sender.indexOfSelectedItem)/(sender.numberOfItems-1)];
  [self endGesture];
}
- (void)toggle:(NSButton*)sender {
  [self change:dq::Enabled to:sender.state==NSControlStateValueOn?1.:0.];
  [self endGesture];
}
- (void)resetBand:(id)sender {
  const auto defaults=dq::defaults();
  for(int slot=0;slot<dq::kPerBand;++slot) [self change:slot to:defaults[band_*dq::kPerBand+slot]];
  [self endGesture];
}
- (NSRect)bandBox:(int)i {
  CGFloat width=(self.bounds.size.width-40)/8;
  return NSMakeRect(20+width*i,54,width-5,31);
}
- (Plot)plot {
  return {NSMakeRect(58,116,self.bounds.size.width-105,self.bounds.size.height-344),std::min(20000.,rate_*.45)};
}
- (void)positionBand:(NSPoint)p {
  Plot plot=[self plot];
  bool dynamic=dq::Core::dynamicShape(dq::decode(values_,band_).shape);
  if(fine_) p=NSMakePoint(plot.x(baseHz_)+(p.x-anchor_.x)*.2,plot.y(baseGain_)+(p.y-anchor_.y)*.2);
  [self change:dq::Enabled to:1];
  [self change:dq::Frequency to:dq::invHz(plot.hz(p.x))];
  if(dynamic) [self change:dq::StaticGain to:dq::toNormalized(dq::StaticGain,plot.db(p.y))];
  [self refresh:NO];
}
- (void)mouseDown:(NSEvent*)event {
  [self.window makeFirstResponder:self];
  NSPoint p=[self convertPoint:event.locationInWindow fromView:nil];
  for(int i=0;i<8;++i) if(NSPointInRect(p,[self bandBox:i])) {
    band_=i;
    if(event.clickCount==2) {
      [self change:dq::Enabled to:values_[i*dq::kPerBand]>=.5?0:1];
      [self endGesture];
    }
    [self refresh:YES];return;
  }
  Plot plot=[self plot];
  if(!NSPointInRect(p,NSInsetRect(plot.frame,-7,-7))) return;
  double best=13;
  for(int i=0;i<8;++i) {
    auto b=dq::decode(values_,i);
    if(!b.enabled) continue;
    double distance=std::hypot(p.x-plot.x(b.frequencyHz),p.y-plot.y(dq::Core::dynamicShape(b.shape)?b.staticDb:0));
    if(distance<best) {band_=i;best=distance;}
  }
  auto b=dq::decode(values_,band_);
  onPoint_=best<13;
  if(onPoint_ && event.clickCount==2) {
    [self change:dq::Enabled to:0];[self endGesture];return;
  }
  anchor_=p;dragging_=YES;fine_=onPoint_ && (event.modifierFlags&NSEventModifierFlagShift);
  baseHz_=b.frequencyHz;baseGain_=b.staticDb;
  if(!onPoint_) [self positionBand:p];
  [self refresh:YES];
}
- (void)mouseDragged:(NSEvent*)event {
  NSPoint p=[self convertPoint:event.locationInWindow fromView:nil];
  if(dragging_ && (!onPoint_ || std::hypot(p.x-anchor_.x,p.y-anchor_.y)>1)) [self positionBand:p];
}
- (void)mouseUp:(NSEvent*)event {if(dragging_) [self endGesture];}
- (void)keyDown:(NSEvent*)event {
  NSString* characters=event.charactersIgnoringModifiers;
  if(!characters.length || (event.modifierFlags&(NSEventModifierFlagCommand|NSEventModifierFlagControl))) {
    [super keyDown:event];return;
  }
  auto ch=[characters characterAtIndex:0];
  if(ch>='1' && ch<='8') {band_=ch-'1';[self refresh:YES];return;}
  if(ch==' ') { [enabled_ performClick:nil];return; }
  bool horizontal=ch==NSLeftArrowFunctionKey || ch==NSRightArrowFunctionKey;
  if(!horizontal && ch!=NSUpArrowFunctionKey && ch!=NSDownArrowFunctionKey) { [super keyDown:event];return; }
  int sign=ch==NSLeftArrowFunctionKey || ch==NSDownArrowFunctionKey?-1:1;
  int slot=horizontal?dq::Frequency:dq::StaticGain;
  if(!horizontal && !dq::Core::dynamicShape(dq::decode(values_,band_).shape)) return;
  double step=(horizontal?.004:.5/60)*((event.modifierFlags&NSEventModifierFlagShift)?.1:1.);
  [self change:dq::Enabled to:1];
  [self change:slot to:values_[band_*dq::kPerBand+slot]+step*sign];
  [self endGesture];
}
- (void)resetCursorRects {
  [super resetCursorRects];
  Plot plot=[self plot];
  [self addCursorRect:plot.frame cursor:NSCursor.crosshairCursor];
  for(int i=0;i<8;++i) [self addCursorRect:[self bandBox:i] cursor:NSCursor.pointingHandCursor];
}

- (void)drawRect:(NSRect)dirty {
  CGFloat width=self.bounds.size.width,height=self.bounds.size.height;
  auto* secondary=ink(0x9fb4ca);
  auto* selected=accent(band_);
  box(self.bounds,ink(0x101b2c));
  auto* wash=[[NSGradient alloc] initWithStartingColor:ink(0x18283e) endingColor:ink(0x0f1b2d)];
  [wash drawInRect:self.bounds angle:90];
  for(int i=0;i<5;++i) {
    constexpr CGFloat bars[]={8,19,27,16,11};
    box(NSMakeRect(22+5*i,27-bars[i]/2,3.4,bars[i]),accent(i),1.7);
  }
  caption(@"Easypants",55,16,ink(0xffffff),17,0,NSFontWeightBold);
  caption(@"Dynamic EQ Pro",152,16,ink(0xbdcfe1),17,0,NSFontWeightMedium);
  caption([NSString stringWithFormat:@"%.1f kHz",rate_/1000.],width-275,20,secondary,11,0,NSFontWeightMedium,true);
  for(int i=0;i<2;++i) {
    float peak=i?right_:left_;
    CGFloat y=19+i*9;
    caption(i?@"R":@"L",width-207,y-3,secondary,9);
    box(NSMakeRect(width-195,y,114,5),ink(0x0a1420),2);
    box(NSMakeRect(width-195,y,114*dq::clamp01((peak+60)/63.),5),peak>0?ink(0xff6f85):ink(0x74e6c3),2);
  }
  float peak=std::max(left_,right_);
  NSString* reading=peak<-90?@"— dB":[NSString stringWithFormat:@"%+.1f dB",peak];
  caption(reading,width-22,20,peak>0?ink(0xff8694):secondary,11,1,NSFontWeightMedium,true);

  const auto current=dq::decode(values_,band_);
  for(int i=0;i<8;++i) {
    auto b=dq::decode(values_,i);
    auto cell=[self bandBox:i];
    auto* color=accent(i);
    box(cell,i==band_?accent(i,.20):b.enabled?accent(i,.10):ink(0x213249),7);
    if(i==band_) {
      [color setStroke];
      [[NSBezierPath bezierPathWithRoundedRect:NSInsetRect(cell,.5,.5) xRadius:7 yRadius:7] stroke];
    }
    box(NSMakeRect(cell.origin.x+9,64,9,9),b.enabled?color:ink(0x4a5a70),4.5);
    caption([NSString stringWithFormat:@"%d",i+1],cell.origin.x+23,61,color,13,0,NSFontWeightBold);
    NSString* freq=b.frequencyHz>=1000?[NSString stringWithFormat:@"%.1fk",b.frequencyHz/1000]:
      [NSString stringWithFormat:@"%.0f",b.frequencyHz];
    caption(b.enabled?freq:@"Off",NSMaxX(cell)-9,62,b.enabled?ink(0xe3f1ff):secondary,11,1,NSFontWeightMedium,true);
  }
  auto plot=[self plot];
  CGFloat x0=NSMinX(plot.frame),x1=NSMaxX(plot.frame);
  auto outer=NSMakeRect(20,97,width-40,height-295);
  box(outer,ink(0x081425),11);
  for(int db:{-12,-6,0,6,12}) {
    rule(x0,plot.y(db),x1-x0,1,ink(0x72b5e0,db?.13:.45));
    caption(db?[NSString stringWithFormat:@"%+d",db]:@"0",x0-10,plot.y(db)-7,secondary,10,1);
  }
  for(int f:{20,50,100,200,500,1000,2000,5000,10000,20000}) if(f<=plot.upper) {
    CGFloat x=plot.x(f);
    rule(x,NSMinY(plot.frame),1,NSHeight(plot.frame),ink(0x75acd1,.14));
    NSString* label=f<1000?[NSString stringWithFormat:@"%d",f]:[NSString stringWithFormat:@"%dk",f/1000];
    caption(label,x,NSMaxY(plot.frame)+7,secondary,10,.5);
  }

  dq::Core core;
  core.prepare(rate_);
  for(int k=1;k<=8;++k) {
    int i=(band_+k)%8;
    auto b=dq::decode(values_,i);
    if(!b.enabled) continue;
    core.setBand(i,b);
    bool dynamic=dq::Core::dynamicShape(b.shape) && std::abs(b.dynamicRangeDb)>.01;
    auto* line=[NSBezierPath bezierPath];
    auto* shade=[NSBezierPath bezierPath];
    auto* limit=[NSBezierPath bezierPath];
    constexpr int steps=350;
    for(int j=0;j<=steps;++j) {
      CGFloat x=x0+(x1-x0)*j/steps;
      double f=plot.hz(x);
      NSPoint p=NSMakePoint(x,plot.y(core.responseDb(i,f)));
      if(!j) [line moveToPoint:p];else [line lineToPoint:p];
      if(dynamic) {
        auto q=NSMakePoint(x,plot.y(core.responseDb(i,f,true)));
        if(!j) [limit moveToPoint:q];else [limit lineToPoint:q];
      }
    }
    if(dynamic) {
      [shade appendBezierPath:line];
      for(int j=steps;j>=0;--j) {
        NSPoint q[3];[limit elementAtIndex:j associatedPoints:q];[shade lineToPoint:q[0]];
      }
      [shade closePath];
      [accent(i,i==band_?.19:.06) setFill];[shade fill];
      [accent(i,i==band_?.65:.27) setStroke];[limit stroke];
    }
    [accent(i,i==band_?1:.54) setStroke];line.lineWidth=i==band_?2.5:1.6;[line stroke];
    CGFloat x=plot.x(b.frequencyHz);
    CGFloat y=plot.y(dq::Core::dynamicShape(b.shape)?b.staticDb:0);
    if(dynamic && activity_[i]>.025f) {
      CGFloat live=plot.y(b.staticDb+std::copysign(double(activity_[i]),b.dynamicRangeDb));
      rule(x,std::min(y,live),1.5,std::abs(y-live),accent(i,.8));
      box(NSMakeRect(x-4,live-4,8,8),ink(0xffffff),4);
    }
    if(i==band_) box(NSMakeRect(x-16,y-16,32,32),accent(i,.18),16);
    box(NSMakeRect(x-11,y-11,22,22),ink(0x0b1628),11);
    box(NSMakeRect(x-9,y-9,18,18),accent(i,i==band_?1:.78),9);
    caption([NSString stringWithFormat:@"%d",i+1],x,y-7,ink(0x081726),11,.5,NSFontWeightBold);
  }
  NSString* hint=@"Click to place this band     ·     Drag to shape     ·     Shift for fine control";
  if(current.enabled) {
    if(current.detector==dq::Core::Detector::External && !keyConnected_)
      hint=@"Connect a sidechain in your host to activate external detection";
    else if(!dq::Core::dynamicShape(current.shape))
      hint=@"This filter uses frequency and Q";
    else hint=[NSString stringWithFormat:@"Band %d     %.0f Hz     %+.1f dB     ·     Dynamic change %+.1f dB",band_+1,
      current.frequencyHz,current.staticDb,std::copysign(double(activity_[band_]),current.dynamicRangeDb)];
  }
  caption(hint,x0+7,NSMinY(outer)+8,selected,11);
  const CGFloat controls=height-185,cell=(width-232)/3,column=(width-72)/3;
  for(int i=0;i<3;++i)
    caption((@[ @"Filter",@"Output",@"Key" ])[i],107+i*cell+39,controls+6,secondary,11,1);
  for(int j=0;j<9;++j) {
    CGFloat x=24+(j/3)*(column+12),y=controls+41+(j%3)*45;
    caption(@(dq::slotName(kSlots[j])),x,y,sliders_[j].enabled?ink(0xd3e3f3):ink(0x7c8c9f),12);
  }
}
@end

namespace easypants::dynamic_eq {
namespace {
using namespace Steinberg;
class Editor final : public Vst::EditorView {
  const Inbox* meters_;
  EPDynamicEQView* panel_=nil;
  void detach() {
    [panel_ detach];[panel_ removeFromSuperview];panel_=nil;
  }
 public:
  Editor(Vst::EditController* c,const Inbox* meters):Vst::EditorView(c),meters_(meters) {
    setRect({0,0,kWidth,kHeight});
  }
  ~Editor() override {detach();}
  tresult PLUGIN_API isPlatformTypeSupported(FIDString type) override {
    return type && !std::strcmp(type,kPlatformTypeNSView)?kResultTrue:kResultFalse;
  }
  void attachedToParent() override {
    Vst::EditorView::attachedToParent();
    NSView* parent=(__bridge NSView*)systemWindow;
    auto r=getRect();
    panel_=[[EPDynamicEQView alloc] initWithController:getController() meters:meters_
              size:NSMakeSize(r.getWidth(),r.getHeight())];
    [parent addSubview:panel_];
  }
  void removedFromParent() override {detach();Vst::EditorView::removedFromParent();}
  tresult PLUGIN_API canResize() override {return kResultTrue;}
  tresult PLUGIN_API checkSizeConstraint(ViewRect* r) override {
    if(!r) return kInvalidArgument;
    r->right=r->left+std::clamp<int32>(r->getWidth(),kMinW,1850);
    r->bottom=r->top+std::clamp<int32>(r->getHeight(),kMinH,1080);
    return kResultTrue;
  }
  tresult PLUGIN_API onSize(ViewRect* r) override {
    if(!r) return kInvalidArgument;
    auto size=*r;checkSizeConstraint(&size);
    auto result=Vst::EditorView::onSize(&size);
    [panel_ setFrameSize:NSMakeSize(size.getWidth(),size.getHeight())];
    [panel_ setNeedsLayout:YES];
    return result;
  }
};
}
Steinberg::IPlugView* createEditor(Steinberg::Vst::EditController* controller,Steinberg::FIDString name,
                                   const faces::vst3::MeterInbox* meters) {
  if(!controller || !name || std::strcmp(name,Steinberg::Vst::ViewType::kEditor)) return nullptr;
  return new Editor(controller,meters);
}
}  // namespace easypants::dynamic_eq
