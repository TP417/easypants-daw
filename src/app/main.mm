// Easypants application entry: GLFW window, Metal renderer, Dear ImGui frame loop.
// Everything DAW-specific lives in ui::App; this file is the platform shell (macOS/Metal).
#include <unistd.h>
#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_metal.h"

#define GLFW_INCLUDE_NONE
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#import <Cocoa/Cocoa.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>

#import <ImageIO/ImageIO.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "ui/app.h"
#include "connect/endpoint.h"

// Developer hook: TGP_SCREENSHOT=<file.png> saves the app's own rendered frame (after
// TGP_SCREENSHOT_FRAME frames, default 120) and quits. Captures only Easypants's window.
static void saveTexture(id<MTLDevice> dev, id<MTLCommandQueue> q, id<MTLTexture> tex, const char* path) {
  MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:tex.pixelFormat
                                                                                width:tex.width height:tex.height mipmapped:NO];
  d.storageMode = MTLStorageModeShared;
  d.usage = MTLTextureUsageShaderRead;
  id<MTLTexture> cpu = [dev newTextureWithDescriptor:d];
  id<MTLCommandBuffer> cb = [q commandBuffer];
  id<MTLBlitCommandEncoder> bl = [cb blitCommandEncoder];
  [bl copyFromTexture:tex toTexture:cpu];
  [bl endEncoding];
  [cb commit];
  [cb waitUntilCompleted];
  size_t w = tex.width, h = tex.height, row = w * 4;
  std::vector<uint8_t> px(row * h);
  [cpu getBytes:px.data() bytesPerRow:row fromRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0];
  CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
  CGContextRef ctx = CGBitmapContextCreate(px.data(), w, h, 8, row, cs, CGBitmapInfo(kCGImageAlphaPremultipliedFirst) | kCGBitmapByteOrder32Little);
  CGImageRef img = CGBitmapContextCreateImage(ctx);
  CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr, (const UInt8*)path, (CFIndex)strlen(path), false);
  CGImageDestinationRef dst = CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, nullptr);
  CGImageDestinationAddImage(dst, img, nullptr);
  CGImageDestinationFinalize(dst);
  CFRelease(dst); CFRelease(url); CGImageRelease(img); CGContextRelease(ctx); CGColorSpaceRelease(cs);
}

static void glfwError(int error, const char* description) { std::fprintf(stderr, "GLFW %d: %s\n", error, description); }

static tgp::ui::App* gApp = nullptr;
// Finder can deliver the initial document while GLFW is still launching.
static std::string launchDocument;
@interface EPDocumentReceiver : NSObject
@end
@implementation EPDocumentReceiver
- (void)reopen:(NSAppleEventDescriptor*)event reply:(NSAppleEventDescriptor*)reply {
  if(gApp) gApp->reveal();
}
- (void)open:(NSAppleEventDescriptor*)event reply:(NSAppleEventDescriptor*)reply {
  auto docs=[event paramDescriptorForKeyword:keyDirectObject];
  NSURL* url=[docs descriptorAtIndex:1].fileURLValue;
  if(!url.isFileURL || ![url.pathExtension.lowercaseString isEqual:@"easypants"]) return;
  if(!gApp) launchDocument=url.path.UTF8String;
  else {
    gApp->reveal();
    gApp->onFileDropped(url.path.UTF8String);
  }
}
@end
static void dropCallback(GLFWwindow*, int count, const char** paths) {
  for (int i = 0; i < count; ++i) if (gApp) gApp->onFileDropped(paths[i]);
}

int main(int argc, char** argv) {
  @autoreleasepool {
    bool headless=false,privateSession=false;
    for(int i=1;i<argc;++i) {
      if(std::string(argv[i])=="--headless") headless=true;
      if(std::string(argv[i])=="--private") privateSession=true;
    }
    tgp::connect::Owner owner;
    std::string problem;
    if(!owner.acquire(problem)) {
      if(headless) return 2;
      if(tgp::connect::owner()) {
        auto response=tgp::connect::exchange(@{@"type":@"reveal"},false,3);
        if(!response[@"error"]) return 0;
        fprintf(stderr,"%s\n",problem.c_str());
        return 2;
      }
      // Keep local music editing available if Application Support is read-only.
      fprintf(stderr,"%s\n",problem.c_str());
    }
    auto receiver=[EPDocumentReceiver new];
    tgp::ui::App app;
    if(headless) {
      [NSApplication sharedApplication];
      [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
      gApp=&app;
      // Register with Launch Services before exposing the socket. Otherwise
      // Finder sees a process but cannot send it a reopen or document event.
      [NSApp finishLaunching];
      auto events=NSAppleEventManager.sharedAppleEventManager;
      [events setEventHandler:receiver andSelector:@selector(reopen:reply:) forEventClass:kCoreEventClass andEventID:kAEReopenApplication];
      [events setEventHandler:receiver andSelector:@selector(open:reply:) forEventClass:kCoreEventClass andEventID:kAEOpenDocuments];
      if(!app.initHeadless(privateSession)) return 2;
      while(!app.wantsQuit()) {
        @autoreleasepool {
          if(app.pumpHeadless()) break;
          auto event=[NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:.012]
                                         inMode:NSDefaultRunLoopMode dequeue:YES];
          if(event) [NSApp sendEvent:event];
        }
      }
      [events removeEventHandlerForEventClass:kCoreEventClass andEventID:kAEReopenApplication];
      if(app.wantsQuit()) {app.shutdown();std::fflush(nullptr);_exit(0);}
      [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    }
    auto listener=[NSNotificationCenter.defaultCenter addObserverForName:NSApplicationWillFinishLaunchingNotification
      object:nil queue:nil usingBlock:^(NSNotification* note){
        [NSAppleEventManager.sharedAppleEventManager setEventHandler:receiver andSelector:@selector(open:reply:)
          forEventClass:kCoreEventClass andEventID:kAEOpenDocuments];
      }];
    glfwSetErrorCallback(glfwError);
    // Keep command-line Set and .origin paths relative to the caller. Cocoa
    // otherwise changes directory when the WebKit resource bundle exists.
    glfwInitHint(GLFW_COCOA_CHDIR_RESOURCES, GLFW_FALSE);
    if (!glfwInit()) return 1;
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    int initialWidth=1600,initialHeight=960;
    const char* testSize=getenv("TGP_SCREENSHOT")?getenv("EP_CHECK_SIZE"):nullptr;
    if(getenv("TGP_SCREENSHOT")) {
      glfwWindowHint(GLFW_FOCUSED, GLFW_FALSE);
      glfwWindowHint(GLFW_FOCUS_ON_SHOW, GLFW_FALSE);
    }
    if(testSize) std::sscanf(testSize,"%dx%d",&initialWidth,&initialHeight);
    else glfwWindowHint(GLFW_MAXIMIZED, GLFW_TRUE);
    GLFWwindow* window = glfwCreateWindow(initialWidth, initialHeight, "Easypants  ·  Classic", nullptr, nullptr);
    if (!window) return 1;
    glfwSetWindowSizeLimits(window,860,540,GLFW_DONT_CARE,GLFW_DONT_CARE);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
    io.IniFilename = nullptr;   // the app manages its own layout

    id<MTLDevice> device = MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue = [device newCommandQueue];
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplMetal_Init(device);

    NSWindow* nswin = glfwGetCocoaWindow(window);
    CAMetalLayer* layer = [CAMetalLayer layer];
    layer.device = device;
    layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    const char* shot = getenv("TGP_SCREENSHOT");
    int shotFrame = getenv("TGP_SCREENSHOT_FRAME") ? atoi(getenv("TGP_SCREENSHOT_FRAME")) : 120;
    // Integration tests can finish their last RPC before the diagnostic window
    // closes, independent of the display refresh rate or the client's speed.
    std::string shotReady=shot && shotFrame==0?std::string(shot)+".ready":"";
    if (shot) layer.framebufferOnly = NO;
    nswin.contentView.layer = layer;
    nswin.contentView.wantsLayer = YES;
    MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor new];

    gApp = &app;
    glfwSetDropCallback(window, dropCallback);
    app.init(argc, argv, (__bridge void*)nswin);

    if(!launchDocument.empty()) app.onFileDropped(launchDocument);
    int frameNo = 0;
    while (!app.wantsQuit()) {
      @autoreleasepool {
        glfwPollEvents();
        if (glfwWindowShouldClose(window)) {
          if (app.confirmQuit()) break;
          glfwSetWindowShouldClose(window, GLFW_FALSE);
        }
        app.pump();
        if (!nswin.visible || glfwGetWindowAttrib(window, GLFW_ICONIFIED)) { glfwWaitEventsTimeout(0.012); continue; }
        int w, h;
        glfwGetFramebufferSize(window, &w, &h);
        layer.drawableSize = CGSizeMake(w, h);
        id<CAMetalDrawable> drawable = [layer nextDrawable];
        if (!drawable) continue;
        id<MTLCommandBuffer> cmd = [queue commandBuffer];
        pass.colorAttachments[0].clearColor = MTLClearColorMake(0.09, 0.09, 0.10, 1.0);
        pass.colorAttachments[0].texture = drawable.texture;
        pass.colorAttachments[0].loadAction = MTLLoadActionClear;
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> enc = [cmd renderCommandEncoderWithDescriptor:pass];

        ImGui_ImplMetal_NewFrame(pass);
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
        app.frame();
        ImGui::Render();
        ImGui_ImplMetal_RenderDrawData(ImGui::GetDrawData(), cmd, enc);

        [enc endEncoding];
        if (shot && (++frameNo==shotFrame || (!shotReady.empty() && !access(shotReady.c_str(),F_OK)))) {
          [cmd commit];
          [cmd waitUntilCompleted];
          saveTexture(device, queue, drawable.texture, shot);
          break;
        }
        [cmd presentDrawable:drawable];
        [cmd commit];
      }
    }
    app.shutdown();
    [NSNotificationCenter.defaultCenter removeObserver:listener];
    [NSAppleEventManager.sharedAppleEventManager removeEventHandlerForEventClass:kCoreEventClass andEventID:kAEOpenDocuments];
    gApp = nullptr;
    ImGui_ImplMetal_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
  }
  // Plugins are destroyed and the audio device closed (app.shutdown). Skip the static
  // destructors of plugin libraries still mapped: some crash there (Analog Lab V AU).
  // Whatever a plugin holds outside the process (UAD's Apollo DSP) is freed when the
  // process ends.
  std::fflush(nullptr);
  _exit(0);
}
