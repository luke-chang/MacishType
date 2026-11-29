#pragma once

// Single source for the product version: code includes this header, and
// the VERSIONINFO resource scripts include it for their version fields.
#define MACISHTYPE_VERSION "0.4.0"
#define MACISHTYPE_VERSION_MAJOR 0
#define MACISHTYPE_VERSION_MINOR 4
#define MACISHTYPE_VERSION_PATCH 0

// The build stamp comes from BuildInfo.h, which Directory.Build.targets
// generates into $(IntDir); include it alongside this header before using
// the full version.
#define MACISHTYPE_VERSION_FULL MACISHTYPE_VERSION "+" MACISHTYPE_BUILD_STAMP
