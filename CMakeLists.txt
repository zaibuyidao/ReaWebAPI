cmake_minimum_required(VERSION 3.24)
if(CMAKE_HOST_APPLE AND NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET)
  set(CMAKE_OSX_DEPLOYMENT_TARGET "13.0" CACHE STRING "Minimum macOS version")
endif()
project(ReaWebAPI VERSION 0.3.10.26 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
option(REAWEB_BUILD_EXTENSION "Build the REAPER extension" ON)
option(REAWEB_EXTERNAL_CLIENTS "Include the optional External Clients module" ON)
option(BUILD_TESTING "Build regression tests (included in source)" OFF)
include(FetchContent)

# Use the small official release archive instead of cloning the full Git history.
# This is the same 3.11.3 release as commit 9cca280a4d0ccf0c08f47a99aa71d1b0e52f8d03.
FetchContent_Declare(json
  URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
  URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
  DOWNLOAD_EXTRACT_TIMESTAMP FALSE)
FetchContent_MakeAvailable(json)

FetchContent_Declare(ebur128
  GIT_REPOSITORY https://github.com/jiixyj/libebur128.git
  GIT_TAG 67b33abe1558160ed76ada1322329b0e9e058b02
  SOURCE_SUBDIR reaweb-static)
FetchContent_MakeAvailable(ebur128)
add_library(reaweb_loudness STATIC "${ebur128_SOURCE_DIR}/ebur128/ebur128.c")
target_include_directories(reaweb_loudness SYSTEM PUBLIC "${ebur128_SOURCE_DIR}/ebur128")
target_include_directories(reaweb_loudness SYSTEM PRIVATE "${ebur128_SOURCE_DIR}/ebur128/queue")
target_compile_definitions(reaweb_loudness PRIVATE _USE_MATH_DEFINES)
if(UNIX)
  target_link_libraries(reaweb_loudness PRIVATE m)
endif()

# MIME lookup, mapped resources and isolated App loopback origins.
FetchContent_Declare(httplib
  GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
  GIT_TAG 278c2979e8c68468960c3073e28e1c51b098d6a4)
set(HTTPLIB_USE_OPENSSL_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_ZLIB_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_BROTLI_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_ZSTD_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_NON_BLOCKING_GETADDRINFO OFF CACHE BOOL "" FORCE)
set(HTTPLIB_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(httplib)

FetchContent_Declare(lunasvg
  GIT_REPOSITORY https://github.com/sammycage/lunasvg.git
  GIT_TAG 83c58df8103dc7dca423dfd824992af94d49bed6)
set(LUNASVG_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LUNASVG_DISABLE_LOAD_SYSTEM_FONTS ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(lunasvg)
set_property(DIRECTORY "${lunasvg_SOURCE_DIR}" PROPERTY EXCLUDE_FROM_ALL TRUE)

# The vendored REAPER SDK revision and file hashes are recorded in src/vendor/reaper-sdk/source.json.
set(reaper_sdk_SOURCE_DIR "${CMAKE_CURRENT_BINARY_DIR}/sdk-layout")
set(sdk_headers "${CMAKE_CURRENT_SOURCE_DIR}/src/vendor/reaper-sdk/sdk")
file(GLOB sdk_files CONFIGURE_DEPENDS "${sdk_headers}/*.h")
foreach(header IN LISTS sdk_files)
  get_filename_component(name "${header}" NAME)
  configure_file("${header}" "${reaper_sdk_SOURCE_DIR}/sdk/${name}" COPYONLY)
endforeach()

set(js_archive "${CMAKE_CURRENT_SOURCE_DIR}/src/vendor/quickjs-ng-0.15.1.tar.gz")
file(SHA256 "${js_archive}" js_hash)
if(NOT js_hash STREQUAL "c4e813951b7c46845096a948e978c620b11ab4cf5fd622ca09c727ec31f42623")
  message(FATAL_ERROR "QuickJS-NG archive checksum mismatch")
endif()
set(native_js_SOURCE_DIR "${CMAKE_CURRENT_BINARY_DIR}/_deps/quickjs-0.15.1")
if(NOT EXISTS "${native_js_SOURCE_DIR}/.extracted")
  file(ARCHIVE_EXTRACT INPUT "${js_archive}" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/_deps")
  file(TOUCH "${native_js_SOURCE_DIR}/.extracted")
endif()
find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
set(engine_source "${CMAKE_CURRENT_BINARY_DIR}/generated/quickjs.c")
add_custom_command(OUTPUT "${engine_source}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/quickjs_limits.py"
    "${native_js_SOURCE_DIR}/quickjs.c" "${engine_source}"
  DEPENDS tools/quickjs_limits.py "${native_js_SOURCE_DIR}/quickjs.c" VERBATIM)
add_library(reaweb_quickjs STATIC
  "${engine_source}" "${native_js_SOURCE_DIR}/dtoa.c"
  "${native_js_SOURCE_DIR}/libunicode.c" "${native_js_SOURCE_DIR}/libregexp.c")
set_target_properties(reaweb_quickjs PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON C_VISIBILITY_PRESET hidden)
target_include_directories(reaweb_quickjs SYSTEM PUBLIC "${native_js_SOURCE_DIR}")
target_compile_definitions(reaweb_quickjs PRIVATE _GNU_SOURCE)
if(MSVC)
  target_compile_options(reaweb_quickjs PRIVATE /utf-8)
  target_compile_definitions(reaweb_quickjs PRIVATE __STDC_NO_ATOMICS__=1 _CRT_SECURE_NO_WARNINGS)
endif()
FetchContent_Declare(wdl
  GIT_REPOSITORY https://github.com/justinfrankel/WDL.git
  GIT_TAG 8f4d783de745126ac8c201455dc30818c8613324)
FetchContent_MakeAvailable(wdl)
# The official SDK uses a sibling ../WDL include.
file(COPY "${wdl_SOURCE_DIR}/WDL/" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/sdk-layout/WDL")

set(REAWEB_REFERENCE_DIR "" CACHE PATH "Directory containing a prebuilt API reference and its manifest")
if(REAWEB_REFERENCE_DIR)
  get_filename_component(REAWEB_REFERENCE_DIR "${REAWEB_REFERENCE_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
  set(reference_args --verify)
else()
  set(REAWEB_REFERENCE_DIR "${CMAKE_CURRENT_BINARY_DIR}/api-reference")
endif()
add_custom_target(reaweb_api_reference ALL
  COMMAND "${Python3_EXECUTABLE}" tools/api_reference.py --output "${REAWEB_REFERENCE_DIR}" ${reference_args}
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
  VERBATIM)
find_package(Threads REQUIRED)
set(REAWEB_BRIDGE_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated/bridge_script.hpp")
add_custom_command(OUTPUT "${REAWEB_BRIDGE_HEADER}"
  COMMAND "${Python3_EXECUTABLE}" tools/bridge_script.py --output "${REAWEB_BRIDGE_HEADER}"
          runtime/reaper.js
  DEPENDS tools/bridge_script.py runtime/reaper.js
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" VERBATIM)
add_custom_target(reaweb_bridge_script DEPENDS "${REAWEB_BRIDGE_HEADER}")
set(html_entities_header "${CMAKE_CURRENT_BINARY_DIR}/generated/html_entities.hpp")
add_custom_command(OUTPUT "${html_entities_header}"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/html_entities.py" "${html_entities_header}"
  DEPENDS tools/html_entities.py VERBATIM)
add_library(reaweb_core STATIC
  "${html_entities_header}"
  src/core/core.cpp
  src/core/binary.cpp
  src/core/runtime_calls.cpp
  src/core/worker.cpp
  src/runtime/services.cpp
  src/core/token.cpp
  src/runtime/diagnostics.cpp
  src/runtime/app.cpp
  src/runtime/audio.cpp
  src/runtime/drag_drop.cpp
  src/runtime/icon.cpp
  src/runtime/fs.cpp
  src/runtime/known_folders.cpp
  src/runtime/file_writer.cpp
  src/runtime/system.cpp
  src/runtime/theme.cpp
  src/web/web_resources.cpp)
target_include_directories(reaweb_core PUBLIC src)
add_dependencies(reaweb_core reaweb_bridge_script)
target_include_directories(reaweb_core SYSTEM PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/sdk-layout/sdk")
target_include_directories(reaweb_core SYSTEM PRIVATE "${lunasvg_SOURCE_DIR}/plutovg/source")
target_compile_definitions(reaweb_core PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
if(NOT WIN32)
  target_sources(reaweb_core PRIVATE src/web/loopback_origin.cpp)
  target_compile_definitions(reaweb_core PRIVATE SWELL_PROVIDED_BY_APP)
endif()
target_include_directories(reaweb_core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_link_libraries(reaweb_core PUBLIC nlohmann_json::nlohmann_json Threads::Threads PRIVATE httplib::httplib lunasvg::lunasvg)
target_compile_definitions(reaweb_core PUBLIC REAWEB_VERSION="${PROJECT_VERSION}")
if(WIN32)
  target_link_libraries(reaweb_core PRIVATE bcrypt dwmapi shell32 ole32 uuid)
elseif(APPLE)
  enable_language(OBJCXX)
  set_target_properties(reaweb_core PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
  set_source_files_properties(src/runtime/known_folders.cpp PROPERTIES LANGUAGE OBJCXX COMPILE_FLAGS "-fobjc-arc")
  target_link_libraries(reaweb_core PRIVATE "-framework Foundation")
endif()

# Share the same session implementation between the plugin and native tests.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS runtime/jsfx/bridge.jsfx)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/runtime/jsfx/bridge.jsfx" REAWEB_JSFX_BRIDGE_SOURCE)
configure_file(src/runtime/jsfx_channel_source.hpp.in generated/jsfx_channel_source.hpp @ONLY)
set(native_registry "${CMAKE_CURRENT_BINARY_DIR}/generated/native_registry.inc")
add_custom_command(OUTPUT "${native_registry}" "${CMAKE_CURRENT_BINARY_DIR}/generated/native-api.json"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/native_registry.py"
          "${sdk_headers}/reaper_plugin_functions.h" "${CMAKE_CURRENT_BINARY_DIR}/generated"
  DEPENDS tools/native_registry.py tools/native_policy.py tools/native_config_fields.py "${sdk_headers}/reaper_plugin_functions.h" VERBATIM)
add_library(reaweb_runtime STATIC
  "${native_registry}"
  src/runtime/native_api.cpp
  src/runtime/native_bridge.cpp
  src/runtime/native_media_save.cpp
  src/runtime/native_registration.cpp
  src/runtime/native_menu_adapter.cpp src/runtime/native_peak_adapter.cpp
  src/runtime/native_run.cpp
  src/runtime/native_stream.cpp
  src/runtime/native_tasks.cpp
  src/runtime/audio_analysis.cpp
  src/runtime/loudness_meter.cpp
  src/runtime/aggregate_source.cpp
  src/runtime/native_producers.cpp
  src/runtime/native_track_mixer.cpp
  src/runtime/native_track_cache.cpp
  src/runtime/video.cpp
  src/video/internal.cpp
  src/video/scheduler.cpp
  src/runtime/realtime.cpp
  src/runtime/track_controls.cpp
  src/runtime/realtime_scheduler.cpp
  src/runtime/stream_transport.cpp
  "${wdl_SOURCE_DIR}/WDL/sha.cpp"
  src/runtime/host_service.cpp
  src/runtime/native_monitor.cpp
  src/runtime/service_router.cpp
  src/runtime/runtime.cpp
  src/runtime/jsfx_webui.cpp
  src/runtime/jsfx_enum.cpp
  src/runtime/jsfx_runtime.cpp
  src/runtime/jsfx_channel.cpp
  src/runtime/jsfx_schema.cpp
  src/runtime/jsfx_native.cpp
  src/runtime/jsfx_control.cpp
  src/runtime/jsfx_transfer.cpp
  src/runtime/window.cpp
  src/runtime/events.cpp
  src/runtime/messages.cpp
  src/runtime/frames.cpp
  src/runtime/lifecycle.cpp
  src/runtime/debug.cpp
  src/runtime/transaction.cpp)
target_link_libraries(reaweb_runtime PUBLIC reaweb_core PRIVATE reaweb_loudness reaweb_quickjs)
if(APPLE)
  target_sources(reaweb_runtime PRIVATE src/runtime/native_track_mixer_mac.cpp src/video/layout_mac.cpp)
  target_link_libraries(reaweb_runtime PRIVATE "-framework CoreFoundation")
endif()
if(UNIX AND NOT APPLE)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(reaweb_runtime PRIVATE src/runtime/native_track_mixer_linux.cpp src/video/layout_linux.cpp)
  endif()
  target_link_libraries(reaweb_runtime PRIVATE dl)
endif()
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$" AND NOT MSVC)
  set_source_files_properties(src/runtime/native_api.cpp src/runtime/native_registration.cpp src/runtime/native_peak_adapter.cpp src/runtime/native_menu_adapter.cpp PROPERTIES COMPILE_OPTIONS "-fsigned-char")
endif()
target_include_directories(reaweb_runtime PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(reaweb_runtime SYSTEM PRIVATE "${wdl_SOURCE_DIR}/WDL")
target_include_directories(reaweb_runtime SYSTEM PRIVATE "${reaper_sdk_SOURCE_DIR}/sdk")
if(WIN32)
  target_sources(reaweb_runtime PRIVATE src/runtime/native_track_mixer_win.cpp src/video/layout_win.cpp)
  target_link_libraries(reaweb_runtime PRIVATE ws2_32)
endif()
if(REAWEB_EXTERNAL_CLIENTS)
  add_subdirectory(src/external_clients)
  target_link_libraries(reaweb_runtime PUBLIC reaweb_external_clients)
endif()

if(WIN32 AND (REAWEB_BUILD_EXTENSION OR BUILD_TESTING))
  # Keep cold shader compilation off the first playback burst. A minimal
  # Windows SDK can still use D3DCompile when its offline compiler is absent.
  set(video_hlsl "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/windows/video.hlsl")
  set(shader_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/video_shaders")
  file(MAKE_DIRECTORY "${shader_dir}")
  add_library(reaweb_video_shaders INTERFACE)
  target_include_directories(reaweb_video_shaders INTERFACE "${shader_dir}")
  find_program(REAWEB_FXC fxc HINTS
    "$ENV{WindowsSdkDir}/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64"
    "[HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows Kits\\Installed Roots;KitsRoot10]/bin/${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}/x64")
  if(REAWEB_FXC)
    set(shader_headers)
    foreach(entry videoVertex presentI420 presentRGB)
      if(entry STREQUAL "videoVertex")
        set(profile vs_5_0)
      else()
        set(profile ps_5_0)
      endif()
      set(header "${shader_dir}/${entry}.h")
      add_custom_command(OUTPUT "${header}" DEPENDS "${video_hlsl}"
        COMMAND "${REAWEB_FXC}" /nologo /Ges /O1 /T "${profile}" /E "${entry}"
          /Vn "${entry}" /Fh "${header}" "${video_hlsl}" VERBATIM)
      list(APPEND shader_headers "${header}")
    endforeach()
    add_custom_target(reaweb_video_bytecode DEPENDS ${shader_headers})
    add_dependencies(reaweb_video_shaders reaweb_video_bytecode)
    target_compile_definitions(reaweb_video_shaders INTERFACE REAWEB_PRECOMPILED_VIDEO=1)
  else()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${video_hlsl}")
    file(READ "${video_hlsl}" video_shader_source)
    file(GENERATE OUTPUT "${shader_dir}/video_shader_source.h"
      CONTENT "constexpr char shaders[] = R\"HLSL(${video_shader_source})HLSL\";\n")
    target_link_libraries(reaweb_video_shaders INTERFACE d3dcompiler)
  endif()
endif()

if(REAWEB_BUILD_EXTENSION)

  add_library(reawebapi MODULE src/plugin/plugin.cpp src/plugin/preferences.cpp src/platform/shared/jsfx_editor.cpp src/platform/shared/jsfx_enum.cpp)
  add_dependencies(reawebapi reaweb_api_reference)
  target_link_libraries(reawebapi PRIVATE reaweb_runtime)
  target_compile_definitions(reawebapi PRIVATE NOMINMAX)
  target_include_directories(reawebapi PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_include_directories(reawebapi SYSTEM PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/sdk-layout/sdk")
  target_include_directories(reawebapi SYSTEM PRIVATE "${wdl_SOURCE_DIR}/WDL")
  set_target_properties(reawebapi PROPERTIES PREFIX "")

  if(WIN32)
    if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
      message(FATAL_ERROR "Windows builds require the MSVC x64 toolchain")
    endif()
    FetchContent_Declare(webview2
      URL https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/1.0.3405.78
      URL_HASH SHA256=d035807b2aaba871e8c014759626f566e96934e6ce6f0587056ee81d5228c373
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(webview2)
    target_sources(reawebapi PRIVATE src/platform/windows/platform_win.cpp src/platform/windows/win_video_presenter.cpp src/plugin/preferences.rc)
    target_include_directories(reawebapi PRIVATE "${webview2_SOURCE_DIR}/build/native/include")
    target_link_libraries(reawebapi PRIVATE
      "${webview2_SOURCE_DIR}/build/native/x64/WebView2LoaderStatic.lib"
      ole32 oleaut32 user32 gdi32 shlwapi shell32 version advapi32 uuid comctl32 d3d11 dxgi dcomp reaweb_video_shaders)
    target_compile_definitions(reawebapi PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN)
    set_target_properties(reawebapi PROPERTIES OUTPUT_NAME reaper_reawebapi-x64)
  elseif(APPLE)
    set_target_properties(reawebapi PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
    target_compile_definitions(reawebapi PRIVATE SWELL_PROVIDED_BY_APP)
    target_sources(reawebapi PRIVATE src/platform/macos/platform_mac.mm src/platform/macos/mac_video_presenter.mm src/platform/shared/swell_window.cpp "${wdl_SOURCE_DIR}/WDL/swell/swell-modstub.mm")
    set_source_files_properties(src/platform/macos/platform_mac.mm src/platform/macos/mac_video_presenter.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_link_libraries(reawebapi PRIVATE "-framework Cocoa" "-framework WebKit" "-framework QuartzCore" "-framework Metal" "-framework ApplicationServices")
    if(CMAKE_OSX_ARCHITECTURES)
      set(REAWEB_ARCH "${CMAKE_OSX_ARCHITECTURES}")
    else()
      set(REAWEB_ARCH "${CMAKE_SYSTEM_PROCESSOR}")
    endif()
    if(NOT REAWEB_ARCH MATCHES "^(arm64|x86_64)$")
      message(FATAL_ERROR "Build one macOS architecture at a time: arm64 or x86_64")
    endif()
    set_target_properties(reawebapi PROPERTIES OUTPUT_NAME "reaper_reawebapi-${REAWEB_ARCH}" SUFFIX .dylib)
  else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(WEBKIT REQUIRED IMPORTED_TARGET webkit2gtk-4.1>=2.40)
    pkg_check_modules(WEBKIT_EXTENSION REQUIRED IMPORTED_TARGET webkit2gtk-web-extension-4.1>=2.40)
    find_package(X11 REQUIRED COMPONENTS Xext Xi Xrandr)
    add_executable(reaweb_webkit src/platform/linux/linux_webkit.cpp)
    target_link_libraries(reaweb_webkit PRIVATE reaweb_core PkgConfig::WEBKIT X11::X11 X11::Xrandr)
    target_compile_definitions(reawebapi PRIVATE SWELL_PROVIDED_BY_APP)
    target_include_directories(reawebapi SYSTEM PRIVATE ${X11_INCLUDE_DIR})
    target_sources(reawebapi PRIVATE src/platform/linux/platform_linux.cpp src/platform/linux/linux_overlay.cpp src/platform/shared/swell_window.cpp
      "${wdl_SOURCE_DIR}/WDL/swell/swell-modstub-generic.cpp")
    target_link_libraries(reawebapi PRIVATE ${CMAKE_DL_LIBS} X11::X11 X11::Xext X11::Xi)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
      set(REAWEB_ARCH aarch64)
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
      set(REAWEB_ARCH x86_64)
    else()
      message(FATAL_ERROR "Unsupported Linux architecture: ${CMAKE_SYSTEM_PROCESSOR}")
    endif()
    set_target_properties(reawebapi PROPERTIES OUTPUT_NAME "reaper_reawebapi-${REAWEB_ARCH}")
    set_target_properties(reaweb_webkit PROPERTIES OUTPUT_NAME "reawebapi-webview-${REAWEB_ARCH}")
    add_library(reaweb_video_web_extension MODULE src/platform/linux/video_web_extension.cpp)
    target_link_libraries(reaweb_video_web_extension PRIVATE PkgConfig::WEBKIT_EXTENSION Threads::Threads)
    set_target_properties(reaweb_video_web_extension PROPERTIES PREFIX "" OUTPUT_NAME "reawebapi-video-${REAWEB_ARCH}"
      LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/reawebapi-video-${REAWEB_ARCH}")
    add_dependencies(reaweb_webkit reaweb_video_web_extension)
    add_dependencies(reawebapi reaweb_webkit)
    target_compile_definitions(reaweb_webkit PRIVATE REAWEB_VIDEO_MODULE_DIR="reawebapi-video-${REAWEB_ARCH}")
    install(TARGETS reaweb_video_web_extension LIBRARY DESTINATION "UserPlugins/reawebapi-video-${REAWEB_ARCH}")
    target_compile_definitions(reawebapi PRIVATE REAWEB_HELPER_NAME="reawebapi-webview-${REAWEB_ARCH}")
    install(TARGETS reaweb_webkit RUNTIME DESTINATION UserPlugins)
    set(REAWEB_WEBKIT_RUNTIME "" CACHE PATH "Private WebKitGTK runtime built by tools/build_webkit_runtime.py")
    if(REAWEB_WEBKIT_RUNTIME)
      if(NOT EXISTS "${REAWEB_WEBKIT_RUNTIME}/runtime.json")
        message(FATAL_ERROR "REAWEB_WEBKIT_RUNTIME does not contain runtime.json")
      endif()
      install(DIRECTORY "${REAWEB_WEBKIT_RUNTIME}/" DESTINATION "UserPlugins/reawebapi-webkit-${REAWEB_ARCH}"
        USE_SOURCE_PERMISSIONS)
    endif()
  endif()
  install(TARGETS reawebapi LIBRARY DESTINATION UserPlugins RUNTIME DESTINATION UserPlugins)
  install(DIRECTORY examples/main-demo/ examples/backends/ examples/integrations/ examples/windows/
    DESTINATION Scripts/ReaWebAPI/Example
    PATTERN ".reawebapi" EXCLUDE PATTERN "app.json" EXCLUDE)
  # A single packager keeps installed docs, the standalone SDK and release bundles identical.
  install(CODE "
    execute_process(COMMAND \"${Python3_EXECUTABLE}\" \"${CMAKE_CURRENT_SOURCE_DIR}/tools/package_sdk.py\"
      --stage \"\${CMAKE_INSTALL_PREFIX}\" --reference \"${REAWEB_REFERENCE_DIR}\" RESULT_VARIABLE sdk_result)
    if(NOT sdk_result EQUAL 0)
      message(FATAL_ERROR \"SDK/documentation staging failed\")
    endif()
  ")
  install(FILES "${httplib_SOURCE_DIR}/LICENSE" DESTINATION ReaWebAPI/licenses RENAME cpp-httplib.txt)
  install(FILES "${json_SOURCE_DIR}/LICENSE.MIT" DESTINATION ReaWebAPI/licenses RENAME nlohmann-json.txt)
  install(FILES "${ebur128_SOURCE_DIR}/COPYING" DESTINATION ReaWebAPI/licenses RENAME libebur128.txt)
  install(FILES "${ebur128_SOURCE_DIR}/doc/license/queue.txt" DESTINATION ReaWebAPI/licenses RENAME libebur128-queue.txt)
  install(FILES "${lunasvg_SOURCE_DIR}/LICENSE" DESTINATION ReaWebAPI/licenses RENAME lunasvg.txt)
  install(FILES "${lunasvg_SOURCE_DIR}/plutovg/LICENSE" DESTINATION ReaWebAPI/licenses RENAME plutovg.txt)
  install(FILES src/runtime/licenses/FTL.TXT src/runtime/licenses/stb.txt DESTINATION ReaWebAPI/licenses)
  install(FILES src/runtime/licenses/loudness_meter.txt DESTINATION ReaWebAPI/licenses)
  install(FILES src/runtime/jsfx_engine_api.hpp DESTINATION ReaWebAPI/licenses)
  install(FILES "${reaper_sdk_SOURCE_DIR}/sdk/reaper_plugin.h" DESTINATION ReaWebAPI/licenses)
  install(FILES "${native_js_SOURCE_DIR}/LICENSE" DESTINATION ReaWebAPI/licenses RENAME quickjs-ng.txt)
  install(FILES "${CMAKE_CURRENT_BINARY_DIR}/generated/native-api.json" DESTINATION ReaWebAPI)
  install(FILES "${wdl_SOURCE_DIR}/WDL/swell/swell.h" DESTINATION ReaWebAPI/licenses)
  if(WIN32)
    install(FILES "${webview2_SOURCE_DIR}/LICENSE.txt" DESTINATION ReaWebAPI/licenses RENAME WebView2.txt OPTIONAL)
    install(FILES "${webview2_SOURCE_DIR}/NOTICE.txt" DESTINATION ReaWebAPI/licenses RENAME WebView2-NOTICE.txt OPTIONAL)
  endif()
endif()

if(MSVC)
  target_compile_options(reaweb_core PRIVATE /W4 /utf-8)
  target_compile_options(reaweb_runtime PRIVATE /W4 /utf-8)
  set_property(SOURCE src/runtime/native_api.cpp APPEND PROPERTY COMPILE_OPTIONS /bigobj)
  if(TARGET reawebapi)
    target_compile_options(reawebapi PRIVATE /W4 /utf-8)
  endif()
else()
  target_compile_options(reaweb_core PRIVATE -Wall -Wextra -Wpedantic)
  target_compile_options(reaweb_runtime PRIVATE -Wall -Wextra -Wpedantic)
  if(TARGET reawebapi)
    target_compile_options(reawebapi PRIVATE -Wall -Wextra)
  endif()
endif()

if(BUILD_TESTING)
  if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
    message(FATAL_ERROR "Missing regression test sources. Restore tests/ or configure with -DBUILD_TESTING=OFF.")
  endif()
  include(CTest)
  add_subdirectory(tests)
endif()
