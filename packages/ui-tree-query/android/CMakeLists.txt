cmake_minimum_required(VERSION 3.13)
project(uitreequery CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Release builds carry the no-op module (src/noop), which loads no native code: build nothing but
# an empty target, so the release APK has no libuitreequery.so.
if(UITQ_NOOP)
  add_custom_target(uitreequery)
  return()
endif()

# JSI from react-android's prefab, for the trace recorder's `global.__uitqTrace` binding.
find_package(ReactAndroid REQUIRED CONFIG)
# Fabric's headers include fbjni (a react-android dependency, shipped with its prefab).
find_package(fbjni REQUIRED CONFIG)

add_library(uitreequery SHARED
  ../cpp/Json.cpp
  ../cpp/Layers.cpp
  ../cpp/Gesture.cpp
  ../cpp/Query.cpp
  ../cpp/Styles.cpp
  ../cpp/Fps.cpp
  ../cpp/Frames.cpp
  ../cpp/Trace.cpp
  ../cpp/TraceAnalysis.cpp
  ../cpp/TraceJsi.cpp
  ../cpp/ReactWalk.cpp
  ../cpp/FiberWalk.cpp
  ../cpp/Perf.cpp
  ../cpp/PerfAnalyze.cpp
  ../cpp/PerfWire.cpp
  ../cpp/PerfSpool.cpp
  ../cpp/PerfJsi.cpp
  ../cpp/PerfFabric.cpp
  ../cpp/Startup.cpp
  src/main/cpp/UiTreeQueryJni.cpp
)
target_include_directories(uitreequery PRIVATE ../cpp)
# Fabric (libreactnative) for the native React walk: the committed shadow trees and their layout.
target_link_libraries(uitreequery ReactAndroid::jsi ReactAndroid::reactnative fbjni::fbjni)
# The flags libreactnative is built with: its C++ types (Props, ShadowNode) must have the same layout.
target_compile_options(uitreequery PRIVATE -fexceptions -frtti -DFOLLY_NO_CONFIG=1)
target_compile_definitions(uitreequery PRIVATE RN_SERIALIZABLE_STATE HERMES_V1_ENABLED=1)
target_link_options(uitreequery PRIVATE "-Wl,-z,max-page-size=16384")
# Debug app builds compile at -O0; the core runs while the app does and is about ten times faster optimised.
target_compile_options(uitreequery PRIVATE -O2)
