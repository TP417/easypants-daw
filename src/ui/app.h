// Easypants user interface: the whole window, drawn each frame with Dear ImGui.
#pragma once
#include <memory>
#include <string>
#include <vector>

namespace tgp {
struct LiveSet;
class Engine;
}

namespace tgp::ui {

class App {
 public:
  App();
  ~App();
  void init(int argc, char** argv, void* nativeWindow);
  bool initHeadless(bool privateSession);
  bool pumpHeadless();
  void reveal();
  void frame();
  void pump();
  void shutdown();
  bool confirmQuit();
  bool wantsQuit() const { return quit_; }
  void onFileDropped(const std::string& path);

 private:
  struct Impl;
  std::unique_ptr<Impl> d;
  bool quit_ = false;
};

}  // namespace tgp::ui
