# Build Easypants on Apple silicon

Use macOS 13 or later with Xcode Command Line Tools (including Swift), Git, Python 3.10+, CMake 3.25+ and Ninja. Start at the root of a fresh clone. The dependency script downloads pinned upstream versions into the ignored `third_party` directory.

```sh
./tools/daw/fetch_deps.sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=arm64
cmake --build build --target check --parallel 3
open build/Easypants.app
```

The check target builds the app and runs offline tests for project editing and rendering, synthetic .als copy and UAD name checks, Wisdom, assistant setup in a temporary home and EQ processing. It needs no music library, account or extra plug-ins. For subsequent app-only builds use `cmake --build build --target Easypants --parallel 3`. Local builds share the installed app’s data folder. Back up your projects and preferences before experimenting.

## Make your first change

Edit the demo in `src/model/starter.cpp` or Studio styling in `experiments/constellation/studio.css`. Rebuild and try Night Ferry. The audio engine is in `src/engine`, file adapters in `src/io`, the Classic interface in `src/ui` and plug-in hosts in `src/plugins`.

## Optional Dynamic EQ Pro

After fetching dependencies, build the separate VST3 effect and run the SDK validator.

```sh
XCODE_VERSION=14.3 cmake -S plugins/dynamic-eq-pro -B build/eq -G Ninja -DCMAKE_BUILD_TYPE=Release -DXCODE_VERSION=14.3
cmake --build build/eq --target DynamicEQPro validator --parallel 3
build/eq/bin/Release/validator build/eq/VST3/Release/DynamicEQPro.vst3
```

The Xcode version flag lets the SDK configure with Command Line Tools alone. These commands leave the plug-in in the build directory. See [installation instructions](Install-EQ.txt) for the downloadable version.
