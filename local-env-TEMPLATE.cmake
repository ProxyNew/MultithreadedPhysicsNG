# NOTICE: This is a template for the local paths needed to build
# Copy this file, rename it to `local-env.cmake` and fill in the paths. Use forward slashes on Windows too
# *Do not check the local-env.cmake file into git*

# CLIB-NG path (eg C:/SKSEMods/CommonLibSSE-NG), the `ng` branch of alandtse/CommonLibVR with its submodules
# (1.2.3 was built on its tag v20.1.0)
set(CLIB_PATH "/path/to/CommonLibSSE-NG/" CACHE PATH "")

# VCPKG ROOT (eg C:/vcpkg)
set(ENV{VCPKG_ROOT} "/path/to/vcpkg/")
