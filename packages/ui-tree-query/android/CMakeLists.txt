cmake_minimum_required(VERSION 3.13)
project(uitreequery CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# JSI from react-android's prefab, for the trace recorder's `global.__uitqTrace` binding.
find_package(ReactAndroid REQUIRED CONFIG)

add_library(uitreequery SHARED
  ../cpp/Json.cpp
  ../cpp/Layers.cpp
  ../cpp/Query.cpp
  ../cpp/Styles.cpp
  ../cpp/Fps.cpp
  ../cpp/Trace.cpp
  ../cpp/TraceAnalysis.cpp
  ../cpp/TraceJsi.cpp
  src/main/cpp/UiTreeQueryJni.cpp
)
target_include_directories(uitreequery PRIVATE ../cpp)
target_link_libraries(uitreequery ReactAndroid::jsi)
target_link_options(uitreequery PRIVATE "-Wl,-z,max-page-size=16384")
