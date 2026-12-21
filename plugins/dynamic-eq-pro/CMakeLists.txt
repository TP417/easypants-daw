# Dynamic EQ Pro VST3, built from the shared core in src/dsp/dynamic_eq_core.h.
#   XCODE_VERSION=14.3 cmake -S plugins/dynamic-eq-pro -B build/plugin-verify/dynamic-eq-pro/vst3 -G Ninja \
#     -DCMAKE_BUILD_TYPE=Release -DXCODE_VERSION=14.3   # XCODE_VERSION: Command Line Tools only (no xcodebuild)
#   cmake --build build/plugin-verify/dynamic-eq-pro/vst3
# Output: <build>/VST3/Release/DynamicEQPro.vst3 (not installed). The Steinberg validator is built alongside
# (<build>/bin/Release/validator). Needs third_party/vst3sdk (tools/daw/fetch_deps.sh).
cmake_minimum_required(VERSION 3.25)
project(DynamicEQPro VERSION 0.0.4 LANGUAGES C CXX OBJCXX)
set(CMAKE_OBJCXX_STANDARD 17)
set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "" FORCE)
set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(VST3_SDK "${REPO_ROOT}/third_party/vst3sdk" CACHE PATH "VST3 SDK checkout")
set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES ON CACHE BOOL "" FORCE)   # builds the validator
set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)              # never link into ~/Library/Audio/Plug-Ins
set(SMTG_RUN_VST_VALIDATOR OFF CACHE BOOL "" FORCE)
add_subdirectory(${VST3_SDK} ${CMAKE_BINARY_DIR}/sdk)
set(public_sdk_SOURCE_DIR ${VST3_SDK}/public.sdk)

smtg_add_vst3plugin(DynamicEQPro Plugin.cpp Editor.mm Editor.h params.h ${REPO_ROOT}/src/dsp/dynamic_eq_core.h)
set_source_files_properties(Editor.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
target_include_directories(DynamicEQPro PRIVATE ${REPO_ROOT}/src)
target_compile_features(DynamicEQPro PRIVATE cxx_std_17)
# No fused multiply-add contraction: the VST3 must match the core built by the checks sample for sample.
target_compile_options(DynamicEQPro PRIVATE -ffp-contract=off)
target_compile_definitions(DynamicEQPro PRIVATE DYNAMIC_EQ_PRO_VERSION="${PROJECT_VERSION}")
target_link_libraries(DynamicEQPro PRIVATE sdk "-framework AppKit")
smtg_target_set_bundle(DynamicEQPro BUNDLE_IDENTIFIER "com.easypants.dynamiceqpro" COMPANY_NAME "Easypants")
set_target_properties(DynamicEQPro PROPERTIES MACOSX_BUNDLE_GUI_IDENTIFIER "com.easypants.dynamiceqpro"
                                              MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
                                              MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
                                              MACOSX_BUNDLE_BUNDLE_NAME "Dynamic EQ Pro")
