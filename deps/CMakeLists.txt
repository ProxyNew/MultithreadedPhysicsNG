# Builds and installs CommonLibSSE-NG into the shared cache (build.ps1), with the options the plugin used when it built
# CommonLib inside its own tree: AE layout only, no tests, CommonLib's source paths trimmed.
cmake_minimum_required(VERSION 3.25)
project(CrowdLODDeps LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CROWD_COMMONLIB_ROOT "" CACHE PATH "CommonLibSSE-NG checkout at 896f6d02e465576b6d044b36fd441835aa9c8bf6")
if(NOT CROWD_COMMONLIB_ROOT)
    message(FATAL_ERROR "CROWD_COMMONLIB_ROOT is required")
endif()

# AE always; SE and VR too for the mods under mods\ (one DLL for VR 1.4.15, 1.5.97 and 1.6), not for CrowdLOD.dll.
set(CROWD_SKYRIM_SE OFF CACHE BOOL "Also build CommonLibSSE-NG for SE 1.5.97 and VR 1.4.15")
set(ENABLE_SKYRIM_SE ${CROWD_SKYRIM_SE} CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR ${CROWD_SKYRIM_SE} CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
# std::source_location (CommonLib's patch checks and failures) records each source path: keep it relative.
file(TO_NATIVE_PATH "${CROWD_COMMONLIB_ROOT}" commonlib_native)
add_compile_options("/d1trimfile:${commonlib_native}")
add_subdirectory("${CROWD_COMMONLIB_ROOT}" commonlibsse-ng)
# VR: CommonLib links openvr_api.lib by its checkout path; no mod here calls OpenVR, so the installed target drops it.
get_target_property(commonlib_links CommonLibSSE INTERFACE_LINK_LIBRARIES)
list(FILTER commonlib_links EXCLUDE REGEX "openvr_api")
set_target_properties(CommonLibSSE PROPERTIES INTERFACE_LINK_LIBRARIES "${commonlib_links}")

# CommonLibSSEConfig.cmake includes CommonLibSSE.cmake, which the checkout does not install.
install(FILES "${CROWD_COMMONLIB_ROOT}/cmake/CommonLibSSE.cmake" DESTINATION lib/cmake/CommonLibSSE)
# VR: CommonLib's headers include openvr.h from its openvr submodule (git submodule update --init), not installed.
if(CROWD_SKYRIM_SE)
    install(FILES "${CROWD_COMMONLIB_ROOT}/extern/openvr/headers/openvr.h" DESTINATION include)
endif()
