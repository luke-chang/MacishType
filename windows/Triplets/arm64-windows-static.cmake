# See x64-windows-static.cmake for what these overlays change and why only
# quickjs-ng gets release flags in a debug build. The built-in arm64 variant
# is a community triplet and carries no Fortran declaration.
set(VCPKG_TARGET_ARCHITECTURE arm64)
set(VCPKG_CRT_LINKAGE static)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_C_FLAGS_RELEASE "/guard:cf /guard:ehcont /guard:signret")
set(VCPKG_CXX_FLAGS_RELEASE "/guard:cf /guard:ehcont /guard:signret")

if(PORT STREQUAL "quickjs-ng")
    set(VCPKG_CMAKE_CONFIGURE_OPTIONS "-DCMAKE_BUILD_TYPE=Release")
    set(VCPKG_POLICY_ONLY_RELEASE_CRT enabled)
endif()
