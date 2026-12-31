# Thin entry points over CMake, mirroring the macOS repo's workflow. The
# real build system is CMake; see README.md.

BUILD_DIR := build
# Build parallelism; empty lets ninja decide. Low-memory machines want
# JOBS=2 — full parallelism can starve the compiler into a crash.
JOBS ?=
# Passed on every configure: CMake's own default only applies to an empty
# cache, so a build dir configured once as Debug would keep that type for
# every later build. BUILD_TYPE=Debug gives an unoptimized build on purpose.
BUILD_TYPE ?= RelWithDebInfo
# Engine folders from ../engines to install alongside the addon, space- or
# comma-separated, or `all` for every folder with a manifest
# (`make install BUILT_IN_ENGINES="array30 example"`, and the same for
# `make package`). Empty ships the addon alone. Passed on every configure for the reason above: a build dir
# that once carried engines would keep installing them.
BUILT_IN_ENGINES ?=
USER_LIB := $(HOME)/.local/lib/fcitx5
USER_SHARE := $(HOME)/.local/share/fcitx5
# The user's hicolor theme (XDG data home, not fcitx's own data directory):
# the addon links engine icons there at runtime, and dev-install puts the
# addon's own icons there.
USER_HICOLOR := $(if $(XDG_DATA_HOME),$(XDG_DATA_HOME),$(HOME)/.local/share)/icons/hicolor
USER_APPLICATIONS := $(if $(XDG_DATA_HOME),$(XDG_DATA_HOME),$(HOME)/.local/share)/applications
# The Find Input Code window, which the addon runs from libexec/ beside its
# own library, and the desktop file named after its app id.
FIND_INPUT_CODE := macishtype-find-input-code
FIND_INPUT_CODE_DESKTOP := net.lukechang.inputmethod.MacishType.FindInputCode.desktop
# MacishType's app icon, which the window shows.
APP_ICONS := $(notdir $(wildcard icons/apps/*.svg))
SYSTEM_LIB := $(shell test/SystemAddonDir.sh)
# FCITX_ADDON_DIRS replaces fcitx5's default addon search path, so the
# system directory must stay listed.
ADDON_DIRS := $(USER_LIB):$(SYSTEM_LIB)
# Where `make dev-env` persists ADDON_DIRS for login sessions (systemd reads
# environment.d under the XDG config home).
ENV_CONF := $(if $(XDG_CONFIG_HOME),$(XDG_CONFIG_HOME),$(HOME)/.config)/environment.d/90-fcitx5-macishtype.conf
# Build stamp for `make package`, computed by scripts/VersionStamp.sh (date plus
# commit, `.dirty.<HHMM>` when the tree carries uncommitted changes). Handed
# to the build as an environment variable so the binary and the package share
# one value; other builds compute their own at build time. Override
# VERSION_STAMP to change or omit it.
VERSION_STAMP ?= $(shell scripts/VersionStamp.sh)

.PHONY: help prepare update-resources build test debug restart dev-install \
	dev-uninstall dev-env install-engines uninstall-engines install uninstall \
	remove-icon-links package clean clean-resources log log-js log-history
.DEFAULT_GOAL := help

# Window for `make log-history`, systemd time syntax (override:
# LOG_SHOW_LAST=24h).
LOG_SHOW_LAST = 1h
# Every launch path lands in the user journal: the session-autostarted
# fcitx5 under its desktop identifier, `make restart` under systemd-cat's,
# and the one kwin launches as its Wayland input method under kwin's own
# identifier, which only the process name tells apart from kwin's lines.
LOG_MATCH = SYSLOG_IDENTIFIER=fcitx5 SYSLOG_IDENTIFIER=org.fcitx.Fcitx5.desktop \
	+ _COMM=fcitx5
# fcitx5 log lines carry their source file; matching this repo's sources
# scopes the stream to the addon (the moral equivalent of the macOS
# Makefile's subsystem filter). Derived from src/, so new files join
# automatically.
empty :=
space := $(empty) $(empty)
# The seam forwards each MACISHTYPE_* call site, so host and shared lines name
# their own file rather than the adapter's; all three source directories have
# to be in scope. sort drops the duplicate FontCoverage.cpp.
LOG_SOURCES = $(sort $(notdir $(wildcard src/*.cpp ../jshost/src/*.cpp \
                                         ../shared/src/*.cpp)))
LOG_SOURCES_RE = $(subst $(space),|,$(strip $(LOG_SOURCES)))
# A fcitx log record starts at a level+timestamp header; a multi-line message
# (a JS stack trace) wraps onto following lines that carry no prefix. Keep a
# record together with those continuation lines, gated on the header naming one
# of this repo's sources (or, for -js, an engine tag) — a plain per-line grep
# would drop the stack frames. perl (not awk): mawk block-buffers stdin, which
# stalls the `make log` follow stream; perl with $| stays line-buffered.
LOG_SCOPE = perl -ne 'BEGIN{$$|=1} if(/^[A-Z][0-9]{4}-[0-9]{2}-[0-9]{2} /){$$k=/($(LOG_SOURCES_RE)):[0-9]+\]/} print if $$k'
LOG_SCOPE_JS = perl -ne 'BEGIN{$$|=1} if(/^[A-Z][0-9]{4}-[0-9]{2}-[0-9]{2} /){$$k=/\] \[[a-z0-9_-]+\]/} print if $$k'
# `-o cat` drops the journal prefix (its date/host/pid duplicate what the fcitx
# line already carries). Rewrite the fcitx prefix to a balanced, brace-matched
# form, trimming the timestamp to month-day + time:
# "I2026-... enginehost.cpp:86]" -> "[07-19 04:22:33.418 I] enginehost.cpp:86".
LOG_SIMPLIFY = sed -u -E 's/^([A-Z])[0-9]{4}-([0-9]{2}-[0-9]{2} [0-9]{2}:[0-9]{2}:[0-9]{2}\.[0-9]{3})[0-9]* ([A-Za-z0-9_]+\.cpp:[0-9]+)\]/[\2 \1] \3/'

help:
	@echo "fcitx5-macishtype - Available Commands:"
	@echo ""
	@echo "  make prepare           - Sync external resources to lock state (incremental; auto-run by builds)"
	@echo "  make update-resources  - Bump pinned upstream SHAs in lock and re-prepare"
	@echo "  make build             - CMake configure + build (BUILD_TYPE=Debug for an unoptimized build)"
	@echo "  make test              - Acceptance suite against an isolated fcitx5"
	@echo "  make debug             - prepare + build + dev-install + restart"
	@echo "  make restart           - Restart the live fcitx5 (LOG_DEBUG=1 enables per-key Debug logging)"
	@echo "  make dev-install       - Install into ~/.local (no restart)"
	@echo "  make dev-uninstall     - Remove the ~/.local install (keeps engines)"
	@echo "  make dev-env           - Keep the ~/.local install loaded across logins (run once)"
	@echo "  make install-engines   - Install engines from ../engines/ as copies or symlinks"
	@echo "  make uninstall-engines - Remove engines from ~/.local (symlinks leave their source)"
	@echo "  make install           - Production install into /usr (sudo) + restart"
	@echo "  make uninstall         - Remove the production install + restart"
	@echo "  make package           - Build a native package (deb/rpm); BUILT_IN_ENGINES=\"array30\" or =all to build engines in"
	@echo "  make clean             - Clean build artifacts"
	@echo "  make clean-resources   - Remove downloaded external resources and cache/stamp"
	@echo "  make log               - Follow the addon's log (user journal)"
	@echo "  make log-js            - Follow engine console.* output only"
	@echo "  make log-history       - Recent addon log (default $(LOG_SHOW_LAST), use LOG_SHOW_LAST=24h to override)"
	@echo ""
	@echo "Quick Start:"
	@echo "  make debug"
	@echo "  make install-engines"
	@echo "  Then add the input methods in fcitx5-configtool"

# Module data tables (wordFrequency / symbolNames), pinned in the repo-level
# scripts/ExternalResources.lock and shared with the other platforms.
prepare:
	@../scripts/ExternalResources.py --prepare

update-resources:
	@../scripts/ExternalResources.py --update

build: prepare
	cmake -B $(BUILD_DIR) -G Ninja -DCMAKE_BUILD_TYPE=$(BUILD_TYPE) \
	    -DMACISHTYPE_BUILT_IN_ENGINES="$(BUILT_IN_ENGINES)"
	cmake --build $(BUILD_DIR) -j $(JOBS)

# Acceptance suite against an isolated fcitx5; safe to run any time. The
# scripts install the addon themselves when run on their own; here it is
# installed once up front instead.
test: export MACISHTYPE_TEST_INSTALLED := 1
test: build
	@$(MAKE) -s dev-install > /dev/null
	test/Acceptance.sh
	test/Navigation.sh
	test/Modifier.sh
	test/Reload.sh
	test/Storage.sh
	test/Settings.sh
	test/Orientation.sh
	test/Segmenter.sh
	test/DateTime.sh
	test/Number.sh
	test/Plural.sh
	test/Collator.sh
	test/ErrorStack.sh
	test/ConstructorFailure.sh
	test/KeptInstance.sh
	test/FullWidth.sh
	test/CompositionEnd.sh
	test/Associated.sh
	test/AssociatedKeys.sh
	test/Grapheme.sh
	test/Contract.sh
	test/Languages.sh
	test/AsyncFetch.sh
	test/Toggle.sh
	test/Menu.sh
	test/MenuBad.sh
	test/MenuUi.sh
	test/Discovery.sh
	test/EntryFields.sh
	test/RestartAction.sh
	test/FoundEngine.sh
	test/MovedFolder.sh
	test/TextCodec.sh
	test/ReverseLookup.sh
	test/Modules.sh
	test/IconTheme.sh
	test/Message.sh
	test/Beep.sh
	test/HeldText.sh
	test/TextArguments.sh
	test/CandidateArguments.sh
	test/IntegerOptions.sh
	test/WindowConfig.sh
	test/Cin.sh
	test/DefaultLanguage.sh

# Development install into ~/.local plus a fcitx5 restart. Restarting
# interrupts typing in the current session — run this yourself.
debug:
	$(MAKE) build
	$(MAKE) dev-install
	$(MAKE) restart

# Restarts the LIVE fcitx5 with the user-dir addon visible — interrupts
# typing, so run it yourself. Output goes to the user journal (see `make
# log`), same as a session-autostarted fcitx5. Per-key Debug logging is
# off by default; enable with LOG_DEBUG=1. An fcitx5 that kwin launched is
# killed for kwin to relaunch, which sees the user-dir addon only when
# `make dev-env` was in place at login.
restart:
	@LOG_DEBUG="$(LOG_DEBUG)" scripts/Restart.sh "$(ADDON_DIRS)" "$(USER_LIB)"

# User-dir install; no root needed. Engine folders go into
# ~/.local/share/fcitx5/macishtype/engines/<name>/. The freshness check keeps
# stale data tables from being copied silently (`make prepare` to sync).
#
# Next to a system install it needs `make dev-env`: fcitx5 finds the scripts
# below in ~/.local ahead of /usr, but the library only through
# FCITX_ADDON_DIRS, so a login session without it pairs the system library
# with these scripts.
dev-install:
	@if { [ -f $(SYSTEM_LIB)/libmacishtype.so ] || \
	    [ -f /usr/share/fcitx5/addon/macishtype.conf ]; } && \
	    ! grep -qxF 'FCITX_ADDON_DIRS=$(ADDON_DIRS)' $(ENV_CONF) 2> /dev/null; then \
	    echo "A system install exists, and login sessions would pair its" >&2; \
	    echo "library with the dev install's scripts. Run \`make dev-env\`" >&2; \
	    echo "and log in again, or remove the system install first." >&2; \
	    exit 1; \
	fi
	@../scripts/ExternalResources.py --check
	install -D -m 755 $(BUILD_DIR)/src/libmacishtype.so $(USER_LIB)/libmacishtype.so
	install -D -m 755 $(BUILD_DIR)/findinputcode/$(FIND_INPUT_CODE) \
	    $(USER_LIB)/libexec/$(FIND_INPUT_CODE)
	@mkdir -p $(USER_APPLICATIONS)
	sed 's|^Exec=.*|Exec=$(USER_LIB)/libexec/$(FIND_INPUT_CODE)|' \
	    $(BUILD_DIR)/findinputcode/$(FIND_INPUT_CODE_DESKTOP) \
	    > $(USER_APPLICATIONS)/$(FIND_INPUT_CODE_DESKTOP)
	install -D -m 644 $(BUILD_DIR)/src/macishtype-addon.conf $(USER_SHARE)/addon/macishtype.conf
	install -D -m 644 ../shared/js/globals.js $(USER_SHARE)/macishtype/globals.js
	install -D -m 644 ../jshost/js/hostglue.js $(USER_SHARE)/macishtype/hostglue.js
	@rm -f $(USER_SHARE)/macishtype/runtime.js  # globals.js's name before 0.3
	@mkdir -p $(USER_SHARE)/macishtype/engines
	@for mo in $(BUILD_DIR)/po/*.mo; do \
	    lang=$$(basename $$mo .mo); \
	    install -D -m 644 $$mo \
	        $(HOME)/.local/share/locale/$$lang/LC_MESSAGES/fcitx5-macishtype.mo; \
	done
	@for t in AssociatedDictionary.zh-Hant.txt WordFrequency.zh-Hant.txt \
	    SymbolNames.zh-Hant.txt McBopomofo.LICENSE.txt CLDR.LICENSE.txt; do \
	    install -D -m 644 ../tables/$$t $(USER_SHARE)/macishtype/tables/$$t; \
	done
	@# A new file in a directory toolkits already scanned goes unseen until
	@# the theme directory's mtime moves (see IconLinks::refreshNow). Only a
	@# real change moves it: every move makes the whole desktop rescan.
	@changed=; for icon in icons/*.svg icons/apps/*.svg; do \
	    case $$icon in \
	        icons/apps/*) dest=$(USER_HICOLOR)/scalable/apps/$${icon#icons/apps/} ;; \
	        *) dest=$(USER_HICOLOR)/scalable/status/$${icon#icons/} ;; \
	    esac; \
	    cmp -s $$icon $$dest && continue; \
	    install -D -m 644 $$icon $$dest || exit 1; changed=1; \
	done; \
	[ -z "$$changed" ] || touch $(USER_HICOLOR) $(dir $(USER_HICOLOR))

# Reverses dev-install but keeps user data (the engines folder). Run this
# before switching to `make install`: user-dir files shadow the system
# install, so a stale dev copy would keep winning. The FCITX_ADDON_DIRS
# entry `make dev-env` writes is not an install artifact and stays.
dev-uninstall:
	rm -f $(USER_LIB)/libmacishtype.so
	rm -f $(USER_LIB)/libexec/$(FIND_INPUT_CODE)
	@rmdir $(USER_LIB)/libexec 2> /dev/null || true
	rm -f $(USER_APPLICATIONS)/$(FIND_INPUT_CODE_DESKTOP)
	rm -f $(USER_SHARE)/addon/macishtype.conf
	rm -f $(USER_SHARE)/macishtype/globals.js
	rm -f $(USER_SHARE)/macishtype/hostglue.js
	# runtime.js was globals.js's name before 0.3; drop a stale dev copy.
	rm -f $(USER_SHARE)/macishtype/runtime.js
	rm -rf $(USER_SHARE)/macishtype/tables
	rm -f $(HOME)/.local/share/locale/*/LC_MESSAGES/fcitx5-macishtype.mo
	rm -f $(USER_HICOLOR)/scalable/status/macishtype.*.svg
	rm -f $(addprefix $(USER_HICOLOR)/scalable/apps/,$(APP_ICONS))
	@# A user icon-theme.cache (xdg-icon-resource writes one) would keep
	@# pointing at the removed files until the theme directory moves past it.
	@touch -c $(USER_HICOLOR) $(dir $(USER_HICOLOR))
	@rmdir $(USER_SHARE)/macishtype/engines $(USER_SHARE)/macishtype \
	    2> /dev/null || true

# Persists ADDON_DIRS for login sessions. Without it the session-autostarted
# fcitx5 comes up unable to see the dev install and prunes its input methods
# from the profile on save. Read at the next login; until then `make restart`
# passes the same value itself, except to an fcitx5 that kwin launched.
dev-env:
	@mkdir -p $(dir $(ENV_CONF))
	@printf 'FCITX_ADDON_DIRS=%s\n' "$(ADDON_DIRS)" > $(ENV_CONF)
	@echo "Wrote $(ENV_CONF):"
	@cat $(ENV_CONF)

# Interactive engine installer: lists the engine folders in ../engines/ and
# installs the picked ones into the user engines directory, as copies or as
# symlinks. Independent of the addon build — engines are user data, installed
# and removed on their own.
install-engines:
	@scripts/InstallEngines.py

# Its counterpart: removes picked entries from the user engines directory,
# engines from elsewhere too. The system layer is left to `make uninstall`.
uninstall-engines:
	@scripts/InstallEngines.py --uninstall

# Production install (addon .so, confs, shared runtime, and the prepared
# module data). The distro fcitx5 only loads addons from /usr, so the
# install prefix must be /usr — /usr/local would be ignored.
#
# The system engines directory is cleared first, so it ends up holding
# exactly what BUILT_IN_ENGINES asked for: cmake's install only ever adds,
# while dpkg already drops files a new version no longer carries.
install:
	@if [ -f $(USER_LIB)/libmacishtype.so ] || \
	    [ -f $(USER_SHARE)/addon/macishtype.conf ]; then \
	    echo "A dev install exists in ~/.local and would shadow the" >&2; \
	    echo "system install. Run \`make dev-uninstall\` first (engine" >&2; \
	    echo "folders are kept)." >&2; \
	    exit 1; \
	fi
	$(MAKE) prepare
	cmake -B $(BUILD_DIR) -G Ninja -DCMAKE_BUILD_TYPE=$(BUILD_TYPE) \
	    -DCMAKE_INSTALL_PREFIX=/usr \
	    -DMACISHTYPE_BUILT_IN_ENGINES="$(BUILT_IN_ENGINES)"
	cmake --build $(BUILD_DIR) -j $(JOBS)
	sudo rm -rf /usr/share/fcitx5/macishtype/engines
	sudo cmake --install $(BUILD_DIR)
	$(MAKE) restart

# Every path `make install` writes, all named after this addon. Keep it in
# step with the install() rules in CMakeLists.txt, src/CMakeLists.txt,
# findinputcode/CMakeLists.txt and po/CMakeLists.txt.
SYSTEM_PATHS = $(SYSTEM_LIB)/libmacishtype.so \
	$(SYSTEM_LIB)/libexec/$(FIND_INPUT_CODE) \
	/usr/share/applications/$(FIND_INPUT_CODE_DESKTOP) \
	/usr/share/fcitx5/addon/macishtype.conf \
	/usr/share/fcitx5/macishtype \
	/usr/share/locale/*/LC_MESSAGES/fcitx5-macishtype.mo \
	/usr/share/icons/hicolor/scalable/status/macishtype.*.svg \
	$(addprefix /usr/share/icons/hicolor/scalable/apps/,$(APP_ICONS)) \
	/usr/share/doc/fcitx5-macishtype

# Removes a production install and restarts fcitx5 so the removal takes
# effect — fcitx5 then drops this addon's entries from the profile, which is
# the correct cleanup for a real removal. Switching to a dev install
# instead? Run `make dev-env`, log in again, then `make debug` first so the
# addon never disappears and the profile keeps its entries.
#
# Removal goes by the fixed paths in SYSTEM_PATHS, so it works without a
# build directory and also takes what an older version (built-in engines
# included) left behind. A package's files are left to its package manager.
# The user-layer engines directory in ~/.local/share is never touched.
uninstall:
	@for path in $(SYSTEM_LIB)/libmacishtype.so \
	    /usr/share/fcitx5/addon/macishtype.conf; do \
	    if package=$$(rpm -qf --qf '%{NAME}\n' "$$path" 2> /dev/null) || \
	        package=$$(dpkg -S "$$path" 2> /dev/null); then \
	        echo "$$path belongs to the $${package%%:*} package; remove it" >&2; \
	        echo "with the package manager instead." >&2; \
	        exit 1; \
	    fi; \
	done
	@for path in $(SYSTEM_PATHS); do \
	    [ -e "$$path" ] && exit 0; \
	done; \
	echo "No system install found." >&2; \
	exit 1
	sudo rm -rf $(SYSTEM_PATHS)
	@# Same reason as the cache refresh in CMakeLists.txt: deleting files
	@# leaves the theme directory's mtime, and so a stale cache, as it was.
	@# A failure only warns: the restart and link cleanup below still run.
	@theme=/usr/share/icons/hicolor; \
	[ -f $$theme/icon-theme.cache ] || exit 0; \
	tool=$$(command -v gtk-update-icon-cache || \
	    command -v gtk4-update-icon-cache); \
	[ -n "$$tool" ] && sudo "$$tool" --quiet --force $$theme || \
	    echo "Could not rebuild $$theme/icon-theme.cache; it still lists" \
	        "the removed icons." >&2
	$(MAKE) restart
	@# A kwin-launched fcitx5 is killed rather than shut down, so the addon
	@# never removes its icon links; with no dev install left, nothing
	@# serves them anymore.
	@[ -f $(USER_LIB)/libmacishtype.so ] || $(MAKE) -s remove-icon-links

# Crash backstop. The addon removes its own icon theme links when it shuts
# down after being uninstalled out from under a running fcitx5; this target
# covers a crash or SIGKILL where that destructor never ran, and `uninstall`
# runs it for the same reason. Only symlinks are removed, matching the
# addon's own sweep rule.
#
# Never run this against a live install: the addon serves panels the theme
# NAME, so deleting the links makes every panel show a missing icon — worse
# than before, and the next reload recreates them anyway.
remove-icon-links:
	@find $(USER_HICOLOR) -maxdepth 3 -mindepth 3 -type l \
	    -name 'macishtype-*' -delete 2> /dev/null || true

# Native package for the current environment: deb on Debian-family, rpm on
# RPM-family (run inside a matching container to produce the other format).
package:
	$(MAKE) prepare
	cmake -B $(BUILD_DIR) -G Ninja -DCMAKE_BUILD_TYPE=$(BUILD_TYPE) \
	    -DCMAKE_INSTALL_PREFIX=/usr \
	    -DMACISHTYPE_BUILT_IN_ENGINES="$(BUILT_IN_ENGINES)"
	VERSION_STAMP="$(VERSION_STAMP)" cmake --build $(BUILD_DIR) -j $(JOBS)
	@gen=$$(. /etc/os-release 2> /dev/null; \
	    case "$$ID $$ID_LIKE" in \
	        *debian*) echo DEB ;; \
	        *fedora*|*rhel*|*suse*) echo RPM ;; \
	        *) echo TGZ ;; \
	    esac); \
	set -x; \
	cpack -G $$gen --config $(BUILD_DIR)/CPackConfig.cmake -B $(BUILD_DIR) \
	    || exit 1; \
	{ set +x; } 2> /dev/null; \
	case "$$gen" in \
	    DEB) glob='*.deb' ;; \
	    RPM) glob='*.rpm' ;; \
	    *) glob='*.tar.gz' ;; \
	esac; \
	pkg=$$(ls -t $(BUILD_DIR)/$$glob 2> /dev/null | head -1); \
	if [ -n "$(BUILT_IN_ENGINES)" ] && [ -n "$$pkg" ]; then \
	    case "$$pkg" in \
	        *.tar.gz) marked="$${pkg%.tar.gz}.with-engines.tar.gz" ;; \
	        *) marked="$${pkg%.*}.with-engines.$${pkg##*.}" ;; \
	    esac; \
	    mv "$$pkg" "$$marked" && pkg="$$marked"; \
	fi; \
	echo; \
	echo "Package: $$pkg"; \
	echo "Engines: $(if $(BUILT_IN_ENGINES),$(BUILT_IN_ENGINES),none)"

clean:
	rm -rf $(BUILD_DIR)

clean-resources:
	@../scripts/ExternalResources.py --clean

# Live addon log stream from the user journal, both launch paths included.
# For the full fcitx5 stream use journalctl directly.
log:
	@journalctl --user -f -o cat $(LOG_MATCH) | $(LOG_SCOPE) | $(LOG_SIMPLIFY)

# JS-originated lines only: engine console.* arrives via the host's log
# bridge, prefixed with the engine id in brackets.
log-js:
	@journalctl --user -f -o cat $(LOG_MATCH) | $(LOG_SCOPE_JS) \
	    | $(LOG_SIMPLIFY) | sed -u -E 's/ [A-Za-z0-9_]+\.cpp:[0-9]+//'

log-history:
	@journalctl --user --since "-$(LOG_SHOW_LAST)" -o cat $(LOG_MATCH) \
	    | $(LOG_SCOPE) | $(LOG_SIMPLIFY) || true
