# Overlay of the built-in x64-windows-static, with two changes.
#
# The /guard flags match what Directory.Build.targets asks of our own sources.
# Control Flow Guard only checks calls in code compiled with it, so a port
# built without /guard:cf makes its indirect calls unchecked even in a guarded
# image. Without /guard:ehcont the linker only has conservative EH
# continuation metadata for a port's objects (LNK4291).
#
# quickjs-ng's debug build is its release build. It is C, so nothing crosses
# the CRT's STL ABI, and consumers link it with /NODEFAULTLIB:LIBCMT — see
# Directory.Build.props. The release-CRT policy has vcpkg's post-build check
# expect /MT from both libraries instead of flagging the debug one. Every
# other port keeps the stock debug flags, so a C++ one added later matches
# our own _ITERATOR_DEBUG_LEVEL.
#
# Overriding CMAKE_BUILD_TYPE rather than the debug flags: the port appends
# /Od from its own `if(CMAKE_BUILD_TYPE MATCHES "Debug")` branch, after
# anything a triplet can set, and the last optimization flag wins.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE static)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_PROVIDED_FORTRAN ON)
set(VCPKG_C_FLAGS_RELEASE "/guard:cf /guard:ehcont")
set(VCPKG_CXX_FLAGS_RELEASE "/guard:cf /guard:ehcont")

if(PORT STREQUAL "quickjs-ng")
    set(VCPKG_CMAKE_CONFIGURE_OPTIONS "-DCMAKE_BUILD_TYPE=Release")
    set(VCPKG_POLICY_ONLY_RELEASE_CRT enabled)
endif()
