add_library(reaweb_external_clients STATIC
  settings.cpp
  native.cpp
  http.cpp
  external_client.cpp
  external_transport.cpp
  lan.cpp)
target_link_libraries(reaweb_external_clients PUBLIC reaweb_core)
target_include_directories(reaweb_external_clients SYSTEM PRIVATE "${wdl_SOURCE_DIR}/WDL")
target_compile_definitions(reaweb_external_clients PUBLIC REAWEB_EXTERNAL_CLIENTS=1)
if(WIN32)
  target_link_libraries(reaweb_external_clients PRIVATE ws2_32 iphlpapi)
endif()
if(MSVC)
  target_compile_options(reaweb_external_clients PRIVATE /W4 /utf-8)
else()
  target_compile_options(reaweb_external_clients PRIVATE -Wall -Wextra -Wpedantic)
endif()
