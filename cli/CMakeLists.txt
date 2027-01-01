# transcribepsy2-cli: one self-contained executable per platform.
#
#   * qvac-fabric-speech.cpp (Parakeet engine only) and the fabric ggml are
#     built here as STATIC libraries and linked into the executable.
#   * MSVC static CRT (/MT) on Windows: no VC++ redistributable.
#   * Metal shaders embedded (GGML_METAL_EMBED_LIBRARY): no .metallib file.
#   * OpenMP off: no libomp / vcomp140.dll; ggml uses its own thread pool.
#   * Backend DL off: no ggml backend plug-in libraries to ship or sign.
#
# Only OS-provided libraries stay dynamic: libSystem/libc++ and Apple
# frameworks on macOS; Windows system DLLs on Windows.
#
# macOS universal: scripts/build_cli.py configures once per architecture and
# scripts/ci_config.py assemble runs lipo. A single "arm64;x86_64" configure is
# avoided because ggml selects per-architecture SIMD flags at configure time.
cmake_minimum_required(VERSION 3.24)

set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "Minimum macOS (ggml-metal baseline)")
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
cmake_policy(SET CMP0091 NEW)
cmake_policy(SET CMP0077 NEW)
cmake_policy(SET CMP0135 NEW)

project(transcribepsy2-cli VERSION 21.0.0 LANGUAGES C CXX)
if(APPLE)
  enable_language(OBJC OBJCXX)
endif()

# ------------------------------------------------------------------ pins -----
# Immutable source archives, verified by SHA-256 before extraction. To build
# offline, pre-extract the same revisions and pass
# -DFETCHCONTENT_SOURCE_DIR_QVAC_SPEECH=... -DFETCHCONTENT_SOURCE_DIR_FABRIC_LLM=...
include(FetchContent)
set(FETCHCONTENT_QUIET ON)

# qvac-fabric-speech.cpp, commit of 2026-11-26 (update deliberately; see docs/decisions.md).
FetchContent_Declare(qvac_speech
  URL https://github.com/tetherto/qvac-fabric-speech.cpp/archive/931b63be72e825671e3adc996139dd3a755d39a6.tar.gz
  URL_HASH SHA256=e7587fc306bfb56727f46a0091f215be6fffe0e9206b24437a4a1985a111e278
  SOURCE_SUBDIR _populate_only_)

# Fabric ggml: the revision engines/parakeet/scripts/setup-ggml.sh pins at that commit.
FetchContent_Declare(fabric_llm
  URL https://github.com/tetherto/qvac-fabric-llm.cpp/archive/3cefcca8107194a372f015b13f27cd1aac301b67.tar.gz
  URL_HASH SHA256=639ed92f7358ac33a5a059413abd6594ec536a795740c947b139dc9dc75f7b3c
  SOURCE_SUBDIR _populate_only_)

FetchContent_MakeAvailable(qvac_speech fabric_llm)

# ------------------------------------------------------------------ ggml -----
set(BUILD_SHARED_LIBS   OFF)
set(GGML_STATIC         ON)
set(GGML_BACKEND_DL     OFF)
set(GGML_NATIVE         OFF)
set(GGML_OPENMP         OFF)
set(GGML_BUILD_TESTS    OFF)
set(GGML_BUILD_EXAMPLES OFF)
set(GGML_CCACHE         OFF)
if(APPLE)
  set(GGML_METAL               ON)
  set(GGML_METAL_EMBED_LIBRARY ON)
  set(GGML_BLAS                ON)
  set(GGML_ACCELERATE          ON)
else()
  set(GGML_METAL OFF)
  set(GGML_BLAS  OFF)
endif()
add_subdirectory(${fabric_llm_SOURCE_DIR}/ggml ${CMAKE_BINARY_DIR}/ggml EXCLUDE_FROM_ALL)

# -------------------------------------------------------------- parakeet -----
set(PARAKEET_BUILD_LIBRARY     ON)
set(PARAKEET_BUILD_EXECUTABLES OFF)
set(PARAKEET_BUILD_TESTS       OFF)
set(PARAKEET_BUILD_EXAMPLES    OFF)
set(PARAKEET_INSTALL           OFF)
set(PARAKEET_USE_SYSTEM_GGML   OFF)
set(PARAKEET_CCACHE            OFF)
set(PARAKEET_OPENMP            OFF)
set(PARAKEET_COREML            OFF)
add_subdirectory(${qvac_speech_SOURCE_DIR}/engines/parakeet ${CMAKE_BINARY_DIR}/parakeet EXCLUDE_FROM_ALL)

# ------------------------------------------------------- engine-free core ----
# Protocol, JSON, option parsing and segmentation: unit-tested without a model.
add_library(transcribepsy2-core STATIC
  src/json.cpp
  src/protocol.cpp
  src/options.cpp
  src/segmenter.cpp)
target_include_directories(transcribepsy2-core PUBLIC src)
target_compile_features(transcribepsy2-core PUBLIC cxx_std_17)
set_target_properties(transcribepsy2-core PROPERTIES CXX_EXTENSIONS OFF)

# ------------------------------------------------------------ executable -----
add_executable(transcribepsy2-cli
  main.cpp
  src/audio.cpp
  src/engine.cpp
  src/session.cpp)
target_compile_features(transcribepsy2-cli PRIVATE cxx_std_17)
set_target_properties(transcribepsy2-cli PROPERTIES CXX_EXTENSIONS OFF)
# miniaudio: the single-header copy vendored by the pinned engine (examples/).
target_include_directories(transcribepsy2-cli PRIVATE ${qvac_speech_SOURCE_DIR}/engines/parakeet/examples)
target_link_libraries(transcribepsy2-cli PRIVATE transcribepsy2-core qvac::parakeet ggml)

if(APPLE)
  target_sources(transcribepsy2-cli PRIVATE src/permission_mac.mm)
  set_source_files_properties(src/permission_mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  target_link_libraries(transcribepsy2-cli PRIVATE
    "-framework AVFoundation" "-framework CoreAudio" "-framework AudioToolbox"
    "-framework AudioUnit" "-framework CoreFoundation" "-framework Foundation")
  # Embedded Info.plist: bundle identifier and NSMicrophoneUsageDescription for
  # direct Terminal use. Under 4D, TCC reads the host application's Info.plist.
  configure_file(platform/macos/Info.plist.in ${CMAKE_BINARY_DIR}/Info.plist @ONLY)
  target_link_options(transcribepsy2-cli PRIVATE
    "LINKER:-sectcreate,__TEXT,__info_plist,${CMAKE_BINARY_DIR}/Info.plist"
    "LINKER:-dead_strip")
elseif(WIN32)
  target_sources(transcribepsy2-cli PRIVATE src/permission_win.cpp platform/windows/transcribepsy2-cli.rc)
  target_compile_definitions(transcribepsy2-cli PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX
    TRANSCRIBEPSY2_VERSION_RC=${PROJECT_VERSION_MAJOR},${PROJECT_VERSION_MINOR},${PROJECT_VERSION_PATCH},0)
  if(MSVC)
    target_compile_options(transcribepsy2-cli PRIVATE /utf-8 /W3)
    target_compile_options(transcribepsy2-core PRIVATE /utf-8 /W3)
    target_link_options(transcribepsy2-cli PRIVATE /MANIFEST:NO /OPT:REF /OPT:ICF)
  else()
    target_link_options(transcribepsy2-cli PRIVATE -municode -static)
  endif()
  target_link_libraries(transcribepsy2-cli PRIVATE ole32 avrt winmm advapi32)
else()
  # Developer convenience only, not a shipped target: miniaudio is restricted
  # to Core Audio and WASAPI, so only the file and stdin sources work here.
  target_sources(transcribepsy2-cli PRIVATE src/permission_win.cpp)
  target_link_libraries(transcribepsy2-cli PRIVATE pthread dl m)
endif()

# ------------------------------------------------------------------ tests ----
enable_testing()
add_executable(transcribepsy2-cli-tests tests/unit_tests.cpp)
target_link_libraries(transcribepsy2-cli-tests PRIVATE transcribepsy2-core)
if(MSVC)
  target_compile_options(transcribepsy2-cli-tests PRIVATE /utf-8)
endif()
add_test(NAME unit COMMAND transcribepsy2-cli-tests)
