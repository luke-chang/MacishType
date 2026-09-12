# Overlay of the built-in x64-windows-static: identical except that release
# builds carry /guard:ehcont, matching what Directory.Build.targets asks of
# our own sources. Without it the linker only has conservative EH
# continuation metadata for the port's objects (LNK4291), which weakens the
# mitigation over that code.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE static)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_PROVIDED_FORTRAN ON)
set(VCPKG_C_FLAGS_RELEASE "/guard:ehcont")
set(VCPKG_CXX_FLAGS_RELEASE "/guard:ehcont")
