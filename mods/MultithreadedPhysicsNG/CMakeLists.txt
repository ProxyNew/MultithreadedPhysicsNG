cmake_minimum_required(VERSION 3.25)
project(MultithreadedPhysicsNG LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The CommonLibSSE-NG cache CrowdLOD's build.ps1 builds and names (../../deps/CMakeLists.txt); build this folder with
# ../../build.ps1 -Project mods/MultithreadedPhysicsNG, which passes it.
set(CROWD_DEPS "" CACHE PATH "Cache folder holding commonlib/ and vcpkg_installed/ (../../build.ps1)")
if(NOT CROWD_DEPS)
    message(FATAL_ERROR "CROWD_DEPS is required: build with ../../build.ps1 -Project mods/MultithreadedPhysicsNG")
endif()
list(APPEND CMAKE_PREFIX_PATH "${CROWD_DEPS}/commonlib" "${CROWD_DEPS}/vcpkg_installed/x64-windows-static-md")
find_package(directxtk CONFIG REQUIRED)  # CommonLibSSEConfig.cmake finds only spdlog
find_package(CommonLibSSE CONFIG REQUIRED)

# std::source_location (CommonLib's patch checks and failures) records each source path: keep it relative.
file(TO_NATIVE_PATH "${CROWD_DEPS}/commonlib" commonlib_native)
file(TO_NATIVE_PATH "${CMAKE_CURRENT_SOURCE_DIR}" mod_native)
add_compile_options("/d1trimfile:${commonlib_native}" "/d1trimfile:${mod_native}")

add_library(MultithreadedPhysicsNG SHARED
    src/plugin.cpp src/install.cpp src/patch.cpp src/step.cpp src/worker_callbacks.cpp src/handover.cpp src/job_routing.cpp src/thread_tables.cpp src/schema_slots.cpp
    src/solver_overflow.cpp src/game_fixes.cpp src/menu.cpp)
target_link_libraries(MultithreadedPhysicsNG PRIVATE CommonLibSSE::CommonLibSSE)
# The DLL records only the PDB file name, not the build machine's path.
target_link_options(MultithreadedPhysicsNG PRIVATE "/PDBALTPATH:%_PDB%")
# Measuring instruments (src/measure.cpp, define MPNG_MEASURE): only a build.ps1 -Measure build has them, never a release.
option(MEASURE "Measuring instruments (build.ps1 -Measure); never in a release DLL" OFF)
if(MEASURE)
    target_sources(MultithreadedPhysicsNG PRIVATE src/measure.cpp)
    target_compile_definitions(MultithreadedPhysicsNG PRIVATE MPNG_MEASURE)
endif()
