cmake_minimum_required(VERSION 3.24)
project(Easypants VERSION 0.4.0 LANGUAGES C CXX OBJC OBJCXX)

# Easypants for Apple silicon. Build instructions are in BUILDING.md.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
set(CMAKE_OSX_DEPLOYMENT_TARGET 13.0)
set(EP_PUBLIC ON)
if(EP_PUBLIC)
  add_compile_definitions(EP_PUBLIC=1)
  add_compile_options("-ffile-prefix-map=${CMAKE_SOURCE_DIR}=.")
endif()

set(TP ${CMAKE_SOURCE_DIR}/third_party)
if(NOT EXISTS ${TP}/imgui/imgui.cpp)
  message(FATAL_ERROR "Run tools/daw/fetch_deps.sh first")
endif()

# ---- third party -------------------------------------------------------------------
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(${TP}/glfw ${CMAKE_BINARY_DIR}/glfw EXCLUDE_FROM_ALL)

add_library(imgui STATIC
  ${TP}/imgui/imgui.cpp ${TP}/imgui/imgui_draw.cpp ${TP}/imgui/imgui_tables.cpp
  ${TP}/imgui/imgui_widgets.cpp ${TP}/imgui/imgui_demo.cpp
  ${TP}/imgui/backends/imgui_impl_glfw.cpp ${TP}/imgui/backends/imgui_impl_metal.mm)
target_include_directories(imgui PUBLIC ${TP}/imgui ${TP}/imgui/backends)
target_link_libraries(imgui PUBLIC glfw)
target_compile_options(imgui PRIVATE -fobjc-arc)

add_library(pugixml STATIC ${TP}/pugixml/src/pugixml.cpp)
target_include_directories(pugixml PUBLIC ${TP}/pugixml/src)

# VST 3 SDK hosting sources (MIT since 3.8). Only what a host needs.
set(VST3 ${TP}/vst3sdk)
add_library(vst3host STATIC
  ${VST3}/base/source/fobject.cpp ${VST3}/base/source/fstring.cpp ${VST3}/base/source/updatehandler.cpp
  ${VST3}/base/source/fdebug.cpp ${VST3}/base/source/baseiids.cpp ${VST3}/base/source/fbuffer.cpp
  ${VST3}/base/source/fstreamer.cpp ${VST3}/base/thread/source/flock.cpp ${VST3}/base/thread/source/fcondition.cpp
  ${VST3}/pluginterfaces/base/coreiids.cpp ${VST3}/pluginterfaces/base/funknown.cpp
  ${VST3}/pluginterfaces/base/ustring.cpp ${VST3}/pluginterfaces/base/conststringtable.cpp
  ${VST3}/public.sdk/source/common/commoniids.cpp ${VST3}/public.sdk/source/common/threadchecker_mac.mm
  ${VST3}/public.sdk/source/common/memorystream.cpp
  ${VST3}/public.sdk/source/common/commonstringconvert.cpp
  ${VST3}/public.sdk/source/vst/hosting/module.cpp ${VST3}/public.sdk/source/vst/hosting/module_mac.mm
  ${VST3}/public.sdk/source/vst/hosting/plugprovider.cpp ${VST3}/public.sdk/source/vst/hosting/hostclasses.cpp
  ${VST3}/public.sdk/source/vst/hosting/connectionproxy.cpp ${VST3}/public.sdk/source/vst/hosting/eventlist.cpp
  ${VST3}/public.sdk/source/vst/hosting/parameterchanges.cpp ${VST3}/public.sdk/source/vst/hosting/processdata.cpp
  ${VST3}/public.sdk/source/vst/hosting/pluginterfacesupport.cpp
  ${VST3}/public.sdk/source/vst/utility/stringconvert.cpp
  ${VST3}/public.sdk/source/vst/vstinitiids.cpp)
target_include_directories(vst3host PUBLIC ${VST3})
target_compile_definitions(vst3host PUBLIC RELEASE=1)
target_compile_options(vst3host PRIVATE -fobjc-arc -w)
target_link_libraries(vst3host PUBLIC "-framework CoreFoundation" "-framework Foundation")

# ---- Easypants core (no UI) ----------------------------------------------------------
file(GLOB TGP_CORE CONFIGURE_DEPENDS
  src/model/*.cpp src/io/*.cpp src/engine/*.cpp src/devices/*.cpp src/plugins/*.cpp
  src/platform/mac/*.mm src/plugins/*.mm)
add_library(tgpcore STATIC ${TGP_CORE})
target_compile_definitions(tgpcore PUBLIC EP_VERSION="${PROJECT_VERSION}")
target_include_directories(tgpcore PUBLIC src ${TP}/dr_libs ${TP}/clap/include
  ${TP}/signalsmith-stretch/include ${TP}/signalsmith-linear/include ${TP}/signalsmith-linear)
target_link_libraries(tgpcore PUBLIC pugixml vst3host z
  "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit" "-framework AVFoundation"
  "-framework CoreAudioKit" "-framework Cocoa" "-framework CoreMIDI" "-framework Accelerate"
  "-framework UniformTypeIdentifiers")
target_compile_options(tgpcore PRIVATE -Wall -Wno-unused-parameter $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)

# ---- the app ------------------------------------------------------------------------
# Wisdom stays outside the render graph. Only CryptoKit's authenticated
# encryption boundary uses Swift. Apple ships the runtime on supported Macs.
execute_process(COMMAND xcrun --sdk macosx --show-sdk-path OUTPUT_VARIABLE APPLE_SDK OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
set(WISDOM_CRYPTO "${CMAKE_CURRENT_BINARY_DIR}/WisdomArchive.o")
add_custom_command(OUTPUT "${WISDOM_CRYPTO}" COMMAND xcrun --sdk macosx swiftc -O -parse-as-library
  -module-cache-path "${CMAKE_CURRENT_BINARY_DIR}/SwiftModules"
  -file-prefix-map "${CMAKE_SOURCE_DIR}=." -module-name WisdomArchive
  -target "${CMAKE_SYSTEM_PROCESSOR}-apple-macosx13.0" -emit-object
  "${CMAKE_SOURCE_DIR}/src/wisdom/Archive.swift" -o "${WISDOM_CRYPTO}"
  DEPENDS src/wisdom/Archive.swift VERBATIM)
add_library(wisdom STATIC src/wisdom/store.mm src/wisdom/service.mm src/wisdom/rules.mm src/wisdom/backup.mm)
add_custom_target(archive-crypto DEPENDS "${WISDOM_CRYPTO}")
add_dependencies(wisdom archive-crypto)
target_sources(wisdom INTERFACE "${WISDOM_CRYPTO}")
target_include_directories(wisdom PUBLIC src)
target_compile_options(wisdom PRIVATE -Wall -fobjc-arc)
target_link_options(wisdom PUBLIC "-L${APPLE_SDK}/usr/lib/swift" "-Wl,-no_objc_category_merging")
target_link_libraries(wisdom PUBLIC sqlite3 "-framework Foundation" "-framework Security")
add_executable(wisdom-test EXCLUDE_FROM_ALL tests/wisdom.mm)
target_compile_options(wisdom-test PRIVATE -Wall -fobjc-arc)
target_link_libraries(wisdom-test PRIVATE wisdom)
file(GLOB TGP_UI CONFIGURE_DEPENDS src/ui/*.cpp src/ui/*.mm src/app/*.mm src/app/*.cpp)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(CLIENTS ${CMAKE_SOURCE_DIR}/tools/clients)
set(SKILL ${CLIENTS}/skills/easypants/SKILL.md)
file(GLOB KNOWLEDGE CONFIGURE_DEPENDS ${CLIENTS}/skills/easypants/references/*.md)
set(ASSISTANT_ZIP "${CMAKE_CURRENT_BINARY_DIR}/Easypants-ChatGPT.zip")
add_custom_command(OUTPUT ${ASSISTANT_ZIP}
  COMMAND ${Python3_EXECUTABLE} ${CLIENTS}/package.py ${ASSISTANT_ZIP} ${PROJECT_VERSION}
  DEPENDS ${CLIENTS}/package.py ${CLIENTS}/plugin.json ${CLIENTS}/mcp.json ${SKILL} ${KNOWLEDGE} VERBATIM)
set_source_files_properties(${ASSISTANT_ZIP} ${SKILL} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
set_source_files_properties(${KNOWLEDGE} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/Knowledge)
set(SHAKER "${CMAKE_CURRENT_BINARY_DIR}/Sand.wav")
add_custom_command(OUTPUT ${SHAKER}
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/daw/starter_audio.py ${SHAKER}
  DEPENDS tools/daw/starter_audio.py VERBATIM)
set_source_files_properties(${SHAKER} PROPERTIES MACOSX_PACKAGE_LOCATION Resources GENERATED TRUE)
set(ICONSET "${CMAKE_CURRENT_BINARY_DIR}/EasyPants.iconset")
set(ICON "${CMAKE_CURRENT_BINARY_DIR}/EasyPants.icns")
add_executable(EasyPantsArtwork tools/release/artwork.mm)
target_link_libraries(EasyPantsArtwork PRIVATE "-framework AppKit")
target_compile_options(EasyPantsArtwork PRIVATE -fobjc-arc)
add_custom_command(OUTPUT ${ICON}
  COMMAND ${CMAKE_COMMAND} -E make_directory ${ICONSET}
  COMMAND EasyPantsArtwork ${ICONSET}
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/release/icon.py ${ICONSET} ${ICON}
  DEPENDS EasyPantsArtwork tools/release/icon.py VERBATIM)
set(NOTICES "${CMAKE_CURRENT_BINARY_DIR}/Third Party Notices.txt")
file(GLOB LICENSES ${TP}/*/LICENSE* ${TP}/vst3sdk/*/LICENSE*)
add_custom_command(OUTPUT "${NOTICES}"
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/release/notices.py "${NOTICES}"
  DEPENDS tools/release/notices.py ${LICENSES} VERBATIM)
set_source_files_properties(${ICON} "${NOTICES}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources GENERATED TRUE)
set(STUDIO ${CMAKE_SOURCE_DIR}/experiments/constellation)
set(PAGE ${CMAKE_CURRENT_BINARY_DIR}/Constellation.html)
set(UI_FILES window.html studio.html studio.css common.js native.js galaxy.js arrangement.js controls.js native_controls.js wisdom.js wisdom.css assistants.js preview_check.js native_build.py)
list(TRANSFORM UI_FILES PREPEND "${STUDIO}/")
add_custom_command(OUTPUT ${PAGE} COMMAND ${Python3_EXECUTABLE} ${STUDIO}/native_build.py ${PAGE} $<$<BOOL:${EP_PUBLIC}>:--public>
  DEPENDS ${UI_FILES} VERBATIM)
set_source_files_properties(${PAGE} PROPERTIES MACOSX_PACKAGE_LOCATION Resources GENERATED TRUE)
set_source_files_properties(src/ui/StudioReply.json "tools/release/Quick Start.txt" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
add_executable(EasyPantsScan src/cli/scan.mm)
add_library(connect-local STATIC src/connect/endpoint.mm src/connect/tools.mm src/connect/guide.mm)
target_link_libraries(connect-local PUBLIC tgpcore)
target_compile_options(connect-local PRIVATE -Wall -fobjc-arc)
add_executable(EasypantsConnect src/connect/main.mm)
target_link_libraries(EasypantsConnect PRIVATE connect-local)
target_compile_options(EasypantsConnect PRIVATE -Wall -fobjc-arc)
add_executable(EasypantsInstaller MACOSX_BUNDLE EXCLUDE_FROM_ALL src/connect/install.mm src/connect/setup.mm)
target_compile_options(EasypantsInstaller PRIVATE -Wall -fobjc-arc)
target_link_libraries(EasypantsInstaller PRIVATE connect-local)
set_target_properties(EasypantsInstaller PROPERTIES OUTPUT_NAME "Install Easypants"
  MACOSX_BUNDLE_GUI_IDENTIFIER "com.tgp.easypants.install" MACOSX_BUNDLE_BUNDLE_NAME "Install Easypants"
  MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}" MACOSX_BUNDLE_BUNDLE_VERSION "1")
add_executable(assistant-setup-test EXCLUDE_FROM_ALL tests/assistant_setup.mm src/connect/setup.mm)
target_compile_options(assistant-setup-test PRIVATE -Wall -fobjc-arc)
target_link_libraries(assistant-setup-test PRIVATE connect-local)
target_link_libraries(EasyPantsScan PRIVATE tgpcore)
target_compile_options(EasyPantsScan PRIVATE -fobjc-arc)
add_executable(Easypants MACOSX_BUNDLE ${TGP_UI} src/connect/setup.mm ${ASSISTANT_ZIP} ${SKILL} ${KNOWLEDGE} ${PAGE} ${SHAKER} ${ICON} "${NOTICES}" src/ui/StudioReply.json "tools/release/Quick Start.txt")
add_dependencies(Easypants EasyPantsScan EasypantsConnect)
set_property(TARGET Easypants APPEND PROPERTY LINK_DEPENDS "$<TARGET_FILE:EasyPantsScan>" "$<TARGET_FILE:EasypantsConnect>")
add_custom_command(TARGET Easypants POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:EasypantsConnect>" "$<TARGET_FILE_DIR:Easypants>/EasypantsConnect"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:EasyPantsScan>" "$<TARGET_FILE_DIR:Easypants>/EasyPantsScan")
target_link_libraries(Easypants PRIVATE tgpcore imgui wisdom connect-local "-framework WebKit" "-framework Metal" "-framework QuartzCore" "-framework ImageIO")
target_compile_options(Easypants PRIVATE -Wall -Wno-unused-parameter $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
set_target_properties(Easypants PROPERTIES
  OUTPUT_NAME "Easypants"
  MACOSX_BUNDLE_BUNDLE_NAME "Easypants"
  MACOSX_BUNDLE_GUI_IDENTIFIER "com.tgp.daw"
  MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/src/app/Info.plist.in)

# Independent native DSP prototypes and focused numerical checks.
add_executable(dynamic-eq-core-check tests/dynamic_eq_core_check.cpp)
target_include_directories(dynamic-eq-core-check PRIVATE src)
target_compile_options(dynamic-eq-core-check PRIVATE -Wall -Wextra -pedantic -UNDEBUG)

add_executable(preview-test EXCLUDE_FROM_ALL tests/preview.mm)
target_link_libraries(preview-test PRIVATE tgpcore)
target_compile_options(preview-test PRIVATE -Wall -fobjc-arc)

enable_testing()
add_executable(compatibility-test EXCLUDE_FROM_ALL tests/compatibility.cpp)
target_link_libraries(compatibility-test PRIVATE tgpcore)
add_test(NAME compatibility COMMAND compatibility-test)
add_test(NAME native-project COMMAND preview-test "${SHAKER}")
add_test(NAME wisdom COMMAND wisdom-test)
add_test(NAME assistant-setup COMMAND assistant-setup-test "$<TARGET_BUNDLE_DIR:Easypants>")
add_test(NAME eq-core COMMAND dynamic-eq-core-check)
add_custom_target(check
  COMMAND ${CMAKE_CTEST_COMMAND} --output-on-failure
  DEPENDS Easypants compatibility-test preview-test wisdom-test assistant-setup-test dynamic-eq-core-check
  USES_TERMINAL)
