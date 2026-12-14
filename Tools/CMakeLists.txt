# Open Grid engine tests - no JUCE needed (the Resonator module is stubbed out).
#   Windows:       Tools\run_tests.bat
#   Linux / macOS: Tools/run_tests.sh
#   by hand:       cmake -S Tools -B build-tests -DCMAKE_BUILD_TYPE=Release
#                  cmake --build build-tests --config Release --parallel
#                  ctest --test-dir build-tests -C Release --output-on-failure
# OPEN_GRID_STRICT_PERF=1 makes the CPU-time checks fail instead of warn (use it on a known machine).
cmake_minimum_required(VERSION 3.20)
project(OpenGridTests LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

file(GLOB OG_CORE_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../Source/Core/*.cpp)
list(FILTER OG_CORE_SOURCES EXCLUDE REGEX "SGModulesV27\\.cpp$")   # compiled inside SGEngine.cpp
list(FILTER OG_CORE_SOURCES EXCLUDE REGEX "SGModulesV33\\.cpp$")   # compiled inside SGEngine.cpp
list(FILTER OG_CORE_SOURCES EXCLUDE REGEX "SGModulesV44\\.cpp$")   # compiled inside SGEngine.cpp
list(FILTER OG_CORE_SOURCES EXCLUDE REGEX "SGModulesGraph\\.cpp$") # compiled inside SGEngine.cpp
list(FILTER OG_CORE_SOURCES EXCLUDE REGEX "SGModulesMatrix10\\.cpp$") # compiled inside SGEngine.cpp
list(FILTER OG_CORE_SOURCES EXCLUDE REGEX "SGMorphEngine\\.cpp$") # SGMorphEngineImpl.h in SGModulesSpectral.cpp
list(FILTER OG_CORE_SOURCES EXCLUDE REGEX "SGResonator\\.cpp$")
add_library(og_core STATIC ${OG_CORE_SOURCES} ${CMAKE_CURRENT_SOURCE_DIR}/test_stub_resonator.cpp)
target_include_directories(og_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/../Source/Core)
target_compile_definitions(og_core PUBLIC _USE_MATH_DEFINES NOMINMAX)
find_package(Threads REQUIRED)
target_link_libraries(og_core PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
if(WIN32)
  target_link_libraries(og_core PUBLIC advapi32)      # ARM64 CPU name from the registry
endif()
if(MSVC)
  target_compile_options(og_core PUBLIC /bigobj /W1 /utf-8 /EHsc)
else()
  target_compile_options(og_core PUBLIC -w)
endif()

enable_testing()
file(GLOB OG_TESTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/sg_test_*.cpp)
foreach(src ${OG_TESTS})
  get_filename_component(name ${src} NAME_WE)
  add_executable(${name} ${src})
  target_link_libraries(${name} PRIVATE og_core)
  target_compile_definitions(${name} PRIVATE OG_TOOLS_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES TIMEOUT 1800)
endforeach()
if(MSVC)
  # The graph exploration test nests multiple large engine fixtures.
  target_link_options(sg_test_dsp_lab PRIVATE /STACK:16777216)
endif()
set_tests_properties(sg_test_vulkan_research PROPERTIES SKIP_RETURN_CODE 77)
# the stress test also runs a long version on demand: ctest -L long
add_test(NAME sg_test_stress_long COMMAND sg_test_stress 3000)
option(OG_LONG_TESTS "Run the extended stress test" OFF)
set_tests_properties(sg_test_stress_long PROPERTIES TIMEOUT 7200 LABELS long)
if(NOT OG_LONG_TESTS)
  set_tests_properties(sg_test_stress_long PROPERTIES DISABLED TRUE)
endif()

add_executable(sg_bench ${CMAKE_CURRENT_SOURCE_DIR}/sg_bench.cpp)
target_link_libraries(sg_bench PRIVATE og_core)

