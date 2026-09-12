# See x64-windows-static.cmake for why these overlays exist. The built-in
# arm64 variant is a community triplet and carries no Fortran declaration.
set(VCPKG_TARGET_ARCHITECTURE arm64)
set(VCPKG_CRT_LINKAGE static)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_C_FLAGS_RELEASE "/guard:ehcont")
set(VCPKG_CXX_FLAGS_RELEASE "/guard:ehcont")
