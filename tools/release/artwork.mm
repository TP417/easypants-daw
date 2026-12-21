// Original Easypants app mark. Draw each scale independently so the strokes
// still separate in small Finder thumbnails. No fonts or external assets.
#import <AppKit/AppKit.h>

#include <initializer_list>
static NSColor *ink(unsigned hex, double opacity=1.) {
  return [NSColor colorWithSRGBRed:((hex>>16)&255)/255. green:((hex>>8)&255)/255. blue:(hex&255)/255. alpha:opacity];
}
static void glow(double x, double y, double r, unsigned rgb, double intensity) {
  NSGradient *g=[[NSGradient alloc] initWithStartingColor:ink(rgb,intensity) endingColor:ink(rgb,0)];
  [g drawFromCenter:NSMakePoint(x,y) radius:0 toCenter:NSMakePoint(x,y) radius:r options:0];
}
static void draw(int size) {
  NSRect box=NSMakeRect(92,92,840,840);
  NSBezierPath *tile=[NSBezierPath bezierPathWithRoundedRect:box xRadius:196 yRadius:196];
  [NSGraphicsContext saveGraphicsState];
  NSShadow *shadow=[NSShadow new];
  shadow.shadowColor=ink(0x071027,.38);
  shadow.shadowOffset=NSMakeSize(0,-18);shadow.shadowBlurRadius=25.*size/1024;
  [shadow set]; [ink(0x03132b) setFill];[tile fill];
  [NSGraphicsContext restoreGraphicsState];
  [tile addClip];
  NSGradient *sky=[[NSGradient alloc] initWithColors:@[ink(0x244875),ink(0x0d2144),ink(0x061027)]];
  [sky drawInRect:box angle:-72];
  glow(290,780,520,0x397abe,.48);
  glow(657,315,550,0x4546d9,.33);
  glow(522,506,350,0x17bcea,.26);
  if(size>48) {
    [NSGraphicsContext saveGraphicsState];
    NSAffineTransform *rotation=[NSAffineTransform transform];
    [rotation translateXBy:512 yBy:512];[rotation rotateByDegrees:22];[rotation concat];
    for(int i=0;i<3;++i) {
      NSBezierPath *ring=[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(-422.-i*81,-210.-i*40,844.+i*162,420.+i*80)];
      ring.lineWidth=i?2.5:4.;
      [ink(0x8ccaff,i?.11:.37) setStroke]; [ring stroke];
    }
    [NSGraphicsContext restoreGraphicsState];
    for(const auto &s: {NSMakePoint(316,820),NSMakePoint(223,628),NSMakePoint(814,421),NSMakePoint(644,220)}) {
      [ink(0xbbecff,.94) setFill];[[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(s.x-5,s.y-5,10,10)] fill];
    }
    glow(804,768,72,0x69d8ff,.56);
    [ink(0xf1faff) setFill];[[NSBezierPath bezierPathWithOvalInRect:NSMakeRect(782,746,44,44)] fill];
  }
  // Five sloping strokes match the Studio title bar.
  const double bars[][4]={{230,474,289,592},{325,368,493,707},{439,293,647,715},{605,358,738,627},{752,411,802,512}};
  int i=0;
  for(const auto& b:bars) {
    NSBezierPath *wave=[NSBezierPath bezierPath];
    [wave moveToPoint:NSMakePoint(b[0],b[1])];[wave lineToPoint:NSMakePoint(b[2],b[3])];
    wave.lineWidth=size>32?76:81; wave.lineCapStyle=NSLineCapStyleRound;
    [NSGraphicsContext saveGraphicsState];
    if(size>32) {
      shadow.shadowColor=ink(0x060e25,.6);
      shadow.shadowOffset=NSMakeSize(0,-9);shadow.shadowBlurRadius=14.*size/1024;
      [shadow set];
    }
    unsigned colours[]={0xa8ffee,0x78faff,0x60ddff,0x66b6ff,0xb0b2ff};
    [ink(colours[i++]) setStroke];[wave stroke];
    [NSGraphicsContext restoreGraphicsState];
  }
  tile.lineWidth=6;[ink(0xb8d9ff,.35) setStroke];[tile stroke];
}
int main(int argc, char **argv) {
  @autoreleasepool {
    if(argc!=2)return 1;
    NSString *folder=[NSString stringWithUTF8String:argv[1]];
    for(int logical: {16,32,128,256,512}) for(int scale: {1,2}) {
      int n=logical*scale;
      NSBitmapImageRep *canvas=[[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nil pixelsWide:n pixelsHigh:n
        bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSCalibratedRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
      [NSGraphicsContext saveGraphicsState];
      NSGraphicsContext.currentContext=[NSGraphicsContext graphicsContextWithBitmapImageRep:canvas];
      CGContextScaleCTM(NSGraphicsContext.currentContext.CGContext,n/1024.,n/1024.);
      draw(n);
      [NSGraphicsContext restoreGraphicsState];
      NSString *name=[NSString stringWithFormat:@"icon_%dx%d%@.png",logical,logical,scale==2?@"@2x":@""];
      if(![[canvas representationUsingType:NSBitmapImageFileTypePNG properties:@{}]
           writeToFile:[folder stringByAppendingPathComponent:name] atomically:YES])return 2;
    }
  }
}
