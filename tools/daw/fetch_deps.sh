#!/bin/sh
# Fetch Easypants's third-party sources into third_party/ at pinned versions.
# All are permissively licensed (MIT / zlib / public domain). Idempotent.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
TP="$ROOT/third_party"
mkdir -p "$TP"
fetch() {  # name url tag
  if [ -d "$TP/$1/.git" ]; then echo "have $1"; return; fi
  git -c advice.detachedHead=false clone --quiet --depth 1 --branch "$3" "$2" "$TP/$1"
  echo "fetched $1 @ $3"
}
fetch imgui     https://github.com/ocornut/imgui.git                  v1.92.9b-docking   # MIT
fetch glfw      https://github.com/glfw/glfw.git                      3.4                # zlib
fetch pugixml   https://github.com/zeux/pugixml.git                   v1.15              # MIT
fetch dr_libs   https://github.com/mackron/dr_libs.git                wav-0.14.5         # public domain / MIT-0
fetch clap      https://github.com/free-audio/clap.git                1.2.7              # MIT
fetch signalsmith-stretch https://github.com/Signalsmith-Audio/signalsmith-stretch.git 1.4.0   # MIT
fetch signalsmith-linear  https://github.com/Signalsmith-Audio/linear.git 0.6.4                 # MIT (stretch dependency)
# VST 3 SDK (MIT since 3.8): only the hosting parts, not VSTGUI/examples
if [ ! -d "$TP/vst3sdk/.git" ]; then
  git -c advice.detachedHead=false clone --quiet --depth 1 --branch v3.8.1_build_84 https://github.com/steinbergmedia/vst3sdk.git "$TP/vst3sdk"
  (cd "$TP/vst3sdk" && git submodule update --init --depth 1 base pluginterfaces public.sdk cmake)
  echo "fetched vst3sdk @ v3.8.1_build_84 (base, pluginterfaces, public.sdk)"
fi
