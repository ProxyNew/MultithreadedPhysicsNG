cmake_minimum_required(VERSION 3.22)

if (EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/local-env.cmake)
	include(${CMAKE_CURRENT_SOURCE_DIR}/local-env.cmake)
else ()
	message(
			FATAL_ERROR
			"local-env.cmake not found. This holds the paths of your local build setup. See `local-env-TEMPLATE.cmake` for details"
	)
endif ()

# Presets without a toolchain file (Windows) use the vcpkg from local-env.cmake. Must be set before project()
if (NOT DEFINED CMAKE_TOOLCHAIN_FILE AND DEFINED ENV{VCPKG_ROOT})
	file(TO_CMAKE_PATH "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" _vcpkg_toolchain)
	set(CMAKE_TOOLCHAIN_FILE "${_vcpkg_toolchain}" CACHE FILEPATH "")
endif ()

# -------------- Project Setup -----------------------

set(NAME "MultithreadedPhysicsNG")
set(AUTHOR "ProxyNew")
set(VERSION 1.2.3)

project(
	${NAME}
	VERSION ${VERSION}
	LANGUAGES C CXX
)

option(MEASURE "Build with the measuring instruments of src/measure.cpp (never released)" OFF)
option(MPNG_TESTS "Build the offline tests in test/" OFF)

configure_file(
	${CMAKE_CURRENT_SOURCE_DIR}/cmake/Version.h.in
	${CMAKE_CURRENT_BINARY_DIR}/include/Version.h
	@ONLY
)

configure_file(
	${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.rc.in
	${CMAKE_CURRENT_BINARY_DIR}/version.rc
	@ONLY
)

if("${PROJECT_SOURCE_DIR}" STREQUAL "${PROJECT_BINARY_DIR}")
	message(FATAL_ERROR "in-source builds are not allowed")
endif()

# ---- Dependencies ----

set(CommonLibName "CommonLibSSE")

if (DEFINED CLIB_PATH AND NOT ${CLIB_PATH} STREQUAL "" AND IS_DIRECTORY ${CLIB_PATH})
	add_subdirectory(${CLIB_PATH} ${CommonLibName} EXCLUDE_FROM_ALL)
else ()
	message(
			FATAL_ERROR
			"Variable CLIB_PATH is not found. Value is ${CLIB_PATH}"
	)
endif()

# The /W4 /WX in CMAKE_CXX_FLAGS (presets) reaches every target; keep warnings-as-errors for this project's only
foreach(_third_party_target ${CommonLibName} commonlib-shared)
	if (TARGET ${_third_party_target})
		get_target_property(_is_imported ${_third_party_target} IMPORTED)
		if (NOT _is_imported)
			target_compile_options(${_third_party_target} PRIVATE /WX-)
		endif()
	endif()
endforeach()

# ---- Create DLL ----

add_library(
	${PROJECT_NAME}
	SHARED
		src/plugin.cpp
		src/install.cpp
		src/patch.cpp
		src/step.cpp
		src/worker_callbacks.cpp
		src/handover.cpp
		src/job_routing.cpp
		src/thread_tables.cpp
		src/schema_slots.cpp
		src/solver_overflow.cpp
		src/game_fixes.cpp
		src/menu.cpp
		$<$<BOOL:${MEASURE}>:src/measure.cpp>
		${CMAKE_CURRENT_BINARY_DIR}/version.rc
)

target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_23)
target_compile_definitions(${PROJECT_NAME} PRIVATE _UNICODE $<$<BOOL:${MEASURE}>:MPNG_MEASURE>)

target_include_directories(
	${PROJECT_NAME}
	PRIVATE
		${CMAKE_CURRENT_BINARY_DIR}/include
		${CMAKE_CURRENT_SOURCE_DIR}/src
)

find_package(xbyak CONFIG REQUIRED)
target_link_libraries(${PROJECT_NAME} PRIVATE ${CommonLibName}::${CommonLibName} xbyak::xbyak)
target_precompile_headers(${PROJECT_NAME} PRIVATE src/PCH.h)

target_compile_options(
	${PROJECT_NAME}
	PRIVATE
		/sdl	# Enable Additional Security Checks
		/utf-8	# Set Source and Executable character sets to UTF-8
		/Zc:__cplusplus	# Enable updated __cplusplus macro
)

target_link_options(
	${PROJECT_NAME}
	PRIVATE
		/WX	# Treat Linker Warnings as Errors
		/INCREMENTAL:NO
		/OPT:REF
		/OPT:ICF
		/DEBUG:FULL
)

# Offline tests (build.ps1 -Test): no game needed
if (MPNG_TESTS)
	enable_testing()
	add_executable(hook_test test/hook_test.cpp src/patch.cpp)
	target_compile_features(hook_test PRIVATE cxx_std_23)
	target_compile_definitions(hook_test PRIVATE ENABLE_COMMONLIBSSE_TESTING)  # REL::Module::mock
	target_include_directories(hook_test PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src)
	target_link_libraries(hook_test PRIVATE ${CommonLibName}::${CommonLibName} xbyak::xbyak)
	target_precompile_headers(hook_test PRIVATE src/PCH.h)
	target_compile_options(hook_test PRIVATE /utf-8 /Zc:__cplusplus)
	add_test(NAME hook_test COMMAND hook_test)
endif()
