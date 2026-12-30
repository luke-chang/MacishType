#!/bin/sh
# Emits a preprocessor header consumed by INFOPLIST_PREPROCESS, so Info.plist can
# embed the git commit hash and the built-in engines' input modes at processing
# time. This replaces a post-build script that edited the processed Info.plist:
# the build system re-runs ProcessInfoPlistFile on incremental builds when it
# sees that output was modified, which clobbered the edit. Injecting through the
# preprocessor keeps the values part of the generated plist, so they survive
# re-processing.
#
# Runs on every build (the phase opts out of dependency analysis) so the values
# track the current git state and engine folders. Works identically for Xcode
# and xcodebuild/make.
#
# CFBundleVersion is intentionally not handled here: GENERATE_INFOPLIST_FILE owns
# it via CURRENT_PROJECT_VERSION, which the Makefile sets to a build date.
set -e

header="${DERIVED_FILE_DIR}/BuildInfo.h"
mkdir -p "${DERIVED_FILE_DIR}"

# Same form as the fcitx5 and Windows stamps: a 7-digit hash, plus `.dirty.<HHMM>`
# for uncommitted changes. A dirty tree keeps the same commit and build date
# across a day of rebuilds, so the local build time tells one such build from
# the next.
if git_hash=$(git -C "${PROJECT_DIR}" rev-parse --short=7 HEAD 2>/dev/null); then
    if ! git -C "${PROJECT_DIR}" diff --quiet HEAD 2>/dev/null; then
        git_hash="${git_hash}.dirty.$(date +%H%M)"
    fi
else
    git_hash=unknown
fi

# Bare token (no quotes): the preprocessor substitutes it verbatim into the plist
# string value, e.g. <string>GIT_COMMIT_HASH</string> -> <string>abc123</string>.
# The input modes of the built-in engines follow, as two more macros.
{
    printf '#define GIT_COMMIT_HASH %s\n' "${git_hash}"
    "${PROJECT_DIR}/Scripts/BuiltInEngines.py"
} > "${header}.new"
mv "${header}.new" "${header}"
