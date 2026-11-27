#!/bin/sh
# Prints the system fcitx5 addon directory. fcitx5's pkg-config file knows
# its library directory (the development package every build needs ships
# it); a compiler triple can differ from the multiarch name (i686 against
# i386). Without pkg-config: the Debian multiarch shape first, then the
# RPM-family lib64 and plain-lib shapes, falling back to the multiarch path
# so a bare environment still gets a plausible default.
libdir=$(pkg-config --variable=libdir Fcitx5Core 2> /dev/null)
if [ -n "$libdir" ] && [ -d "$libdir/fcitx5" ]; then
    printf '%s\n' "$libdir/fcitx5"
    exit 0
fi
multiarch="/usr/lib/$(gcc -dumpmachine 2> /dev/null || echo x86_64-linux-gnu)/fcitx5"
for candidate in "$multiarch" /usr/lib64/fcitx5 /usr/lib/fcitx5; do
    if [ -d "$candidate" ]; then
        printf '%s\n' "$candidate"
        exit 0
    fi
done
printf '%s\n' "$multiarch"
