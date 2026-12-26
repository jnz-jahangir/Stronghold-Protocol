cmake_minimum_required(VERSION 3.24)
project(StrongholdProtocol LANGUAGES CXX RC)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_executable(StrongholdProtocol WIN32 main.cpp local-game.cpp online-assets.cpp)
target_compile_features(StrongholdProtocol PRIVATE cxx_std_20)
target_compile_definitions(StrongholdProtocol PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
  _WIN32_WINNT=0x0A00)
target_compile_options(StrongholdProtocol PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/utf-8;/permissive->")
target_include_directories(StrongholdProtocol PRIVATE "${WEBVIEW2_SDK}/build/native/include" "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(StrongholdProtocol PRIVATE
  "${WEBVIEW2_SDK}/build/native/x64/WebView2LoaderStatic.lib"
  comctl32 dwmapi gdiplus gdi32 ole32 oleaut32 shell32 shlwapi urlmon user32 version)
target_link_options(StrongholdProtocol PRIVATE /MANIFEST:NO)

configure_file(launcher.rc.in launcher.rc @ONLY)
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/launcher.rc" PROPERTIES GENERATED TRUE)
target_sources(StrongholdProtocol PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/launcher.rc")
