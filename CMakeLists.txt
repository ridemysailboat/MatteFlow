# MatteFlow: OpenFX transition for DaVinci Resolve, with a CUDA render path.
#
# Windows (from "x64 Native Tools Command Prompt for VS 2022"):
#   cmake -S . -B build -G "Visual Studio 17 2022" -A x64
#   cmake --build build --config Release
#   cmake --install build --config Release      (run as Administrator: installs into Common Files\OFX)
#
# Without an NVIDIA card or the CUDA toolkit: add -DMATTEFLOW_CUDA=OFF (CPU render only).
cmake_minimum_required(VERSION 3.24)
project(MatteFlow LANGUAGES CXX)

option(MATTEFLOW_CUDA "Build the CUDA (NVIDIA GPU) render path" ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MATTEFLOW_CUDA)
  # "native" builds for the card in this machine; pass e.g. -DCMAKE_CUDA_ARCHITECTURES="75;86;89;120" to cover more.
  if(NOT DEFINED CMAKE_CUDA_ARCHITECTURES)
    set(CMAKE_CUDA_ARCHITECTURES native)
  endif()
  enable_language(CUDA)
  set(CMAKE_CUDA_STANDARD 17)
  set(CMAKE_CUDA_RUNTIME_LIBRARY Static)   # no cudart DLL to ship
endif()

# ---- dependencies (pinned)
# third_party/ holds copies of the same commits, so no Git or network is needed. Delete it to fetch instead.
include(FetchContent)
if(EXISTS "${CMAKE_SOURCE_DIR}/third_party/openfx/include/ofxCore.h" AND NOT DEFINED FETCHCONTENT_SOURCE_DIR_OPENFX)
  set(FETCHCONTENT_SOURCE_DIR_OPENFX "${CMAKE_SOURCE_DIR}/third_party/openfx")
endif()
if(EXISTS "${CMAKE_SOURCE_DIR}/third_party/stb/stb_image.h" AND NOT DEFINED FETCHCONTENT_SOURCE_DIR_STB)
  set(FETCHCONTENT_SOURCE_DIR_STB "${CMAKE_SOURCE_DIR}/third_party/stb")
endif()
FetchContent_Declare(openfx
  GIT_REPOSITORY https://github.com/AcademySoftwareFoundation/openfx.git
  GIT_TAG 51de5a7e26d2e1c47c14fa28785a5216158d2199
  SOURCE_SUBDIR do-not-build)   # we only want the headers and Support library sources
FetchContent_Declare(stb
  GIT_REPOSITORY https://github.com/nothings/stb.git
  GIT_TAG 21866938dc8288aec83f31bb02e655a0d3847cd7
  SOURCE_SUBDIR do-not-build)
FetchContent_MakeAvailable(openfx stb)

file(GLOB OFX_SUPPORT_SOURCES ${openfx_SOURCE_DIR}/Support/Library/ofxs*.cpp)

set(SOURCES
  src/MatteFlowPlugin.cpp
  src/MatteStore.cpp
  src/BrowserLauncher.cpp
  ${OFX_SUPPORT_SOURCES})
if(MATTEFLOW_CUDA)
  list(APPEND SOURCES src/MatteFlowCuda.cu)
endif()

add_library(MatteFlow MODULE ${SOURCES})
target_include_directories(MatteFlow PRIVATE
  src
  ${openfx_SOURCE_DIR}/include
  ${openfx_SOURCE_DIR}/Support/include
  ${openfx_SOURCE_DIR}/Support/Library
  ${stb_SOURCE_DIR})
set_target_properties(MatteFlow PROPERTIES PREFIX "" SUFFIX ".ofx")

if(MATTEFLOW_CUDA)
  target_compile_definitions(MatteFlow PRIVATE MF_WITH_CUDA)
  target_compile_options(MatteFlow PRIVATE $<$<COMPILE_LANGUAGE:CUDA>:-O3 --use_fast_math>)
endif()

if(WIN32)
  target_compile_definitions(MatteFlow PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
  target_compile_options(MatteFlow PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/O2 /utf-8 /EHsc /MP>)
  target_link_libraries(MatteFlow PRIVATE shell32 ole32 user32)
  set(MF_ARCH Win64)
  set(MF_OFX_ROOT "C:/Program Files/Common Files/OFX/Plugins")
elseif(APPLE)
  set(MF_ARCH MacOS)
  set(MF_OFX_ROOT "/Library/OFX/Plugins")
else()
  target_link_libraries(MatteFlow PRIVATE dl pthread)
  set(MF_ARCH Linux-x86-64)
  set(MF_OFX_ROOT "/usr/OFX/Plugins")
endif()

# ---- install as an OFX bundle, with the browser app inside it
set(MF_BUNDLE "${MF_OFX_ROOT}/MatteFlow.ofx.bundle/Contents/${MF_ARCH}")
install(TARGETS MatteFlow LIBRARY DESTINATION "${MF_BUNDLE}" RUNTIME DESTINATION "${MF_BUNDLE}")
if(EXISTS "${CMAKE_SOURCE_DIR}/browser/dist/MatteFlowBrowser")
  install(DIRECTORY "${CMAKE_SOURCE_DIR}/browser/dist/MatteFlowBrowser" DESTINATION "${MF_BUNDLE}")
endif()
