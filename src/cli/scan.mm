// The download needs an isolated plug-in probe, never the development CLI.
#import <Foundation/Foundation.h>
#include "plugins/plugin.h"
#include <cstdio>
#include <unistd.h>
namespace tgp {
std::vector<PluginInfo> vst3Classes(const std::string&,std::string&);
std::vector<PluginInfo> clapClasses(const std::string&,std::string&);
std::string pluginInfoLine(const PluginInfo&);
}
int main(int argc,char** argv) {
  @autoreleasepool {
    if(argc!=3) return 2;
    std::string op=argv[1],error;
    if(op!="vst3-classes" && op!="clap-classes") return 2;
    try {
      auto list=op=="vst3-classes"?tgp::vst3Classes(argv[2],error):tgp::clapClasses(argv[2],error);
      for(auto& p:list) std::fputs(tgp::pluginInfoLine(p).c_str(),stdout);
      std::fflush(stdout);
      _exit(list.empty()?3:0);
    } catch(...) {return 1;}
  }
}
