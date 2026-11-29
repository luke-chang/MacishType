# jshost/ — the shared QuickJS engine host

The QuickJS engine host shared by platform components that embed one: the
engine host (QuickJS runtime, contract bridge globals, fetch pipeline,
localStorage, watchdog), the manifest parser, and the ICU-backed `Intl`
bindings. It is an implementation detail of the embedding JS engine —
nothing else in a platform depends on it. macOS has its own
JavaScriptCore host and does not use it.

## Layout

- [`include/MacishType/`](include/MacishType/) — public headers. The host
  seams are the platform boundary:
  - [`HostSeams.h`](include/MacishType/HostSeams.h) — `Logger`,
    `ResourceLocator`, `PlatformInfo`, `Translator`,
    `FontCoverageProvider`, installed process-wide via `setHostServices()`;
    a provider that follows font changes announces them with
    `JsEngineHost::notifyFontCoverageChanged()`
  - [`HostEventLoop.h`](include/MacishType/HostEventLoop.h) —
    `HostEventLoop`, injected per engine host at `load()` time
- [`js/hostglue.js`](js/hostglue.js) — glue for **QuickJS hosts only**,
  evaluated before `globals.js`. Defines the bridge globals that are easier
  to express in JS than through the QuickJS C API, plus the `Intl` polyfill
  quickjs-ng does not ship. JavaScriptCore hosts (macOS) register the
  equivalents natively and never load this file
- `src/` — implementation
- [`../shared/`](../shared/) — the platform-independent library this one
  links `PUBLIC`; `Logger` and the `MACISHTYPE_*` facade live there, and
  `setHostServices()` forwards the seam's logger into it
- [`external/quickjs-ng/`](external/quickjs-ng/) — the JS interpreter,
  pinned as the repo's only git submodule; Windows takes the same release
  through vcpkg ([`windows/vcpkg.json`](../windows/vcpkg.json))
- [`CMakePresets.json`](CMakePresets.json) — build presets; this directory
  is a standalone CMake project (`cmake --preset linux-release` from here),
  mirroring how each platform directory is self-sufficient. The CMake
  project serves Linux; on Windows the solution builds the same sources as
  its `JsHost` and `JsHostCli` projects. `linux-sanitize` builds it with
  ASan and UBSan, and with quickjs-ng's GC stress (a full GC before each
  object allocation, for refcount errors), as a Debug build so assertions
  run; the contract tests take it with `--cli
  jshost/build/linux-sanitize/macishtype-jshost-cli`

## Consumers

- `windows/` builds it as the `JsHost` project of
  [`windows/MacishType.slnx`](../windows/MacishType.slnx), its sources
  listed one by one to match `CMakeLists.txt`, and links it into the host
  and the settings app; the host's seam implementations live in
  `windows/MacishTypeHost/JavaScriptEngine/`.
- `fcitx5/` adds this directory with `add_subdirectory` and links
  `macishtype-jshost` into the addon `.so`; its seam implementations live in
  the addon source.
- The headless CLI (this directory) drives the same library for contract
  tests on any platform.

## Threading and error conventions

- Single loop thread: every jshost API and every seam callback runs on the
  embedder's loop thread. The only thread-safe entries are
  `HostEventLoop::post` (marshal onto the loop thread) and, defensively,
  `Logger::write`. The host's internal worker threads (async fetch: one for
  stats, one for body reads; and one at a time rechecking the paths fetches
  failed to resolve) never touch the JS context.
- Worker threads are detached, never joined: one stuck on an unresponsive
  file system (NFS, FUSE) must not hold up the loop, not even when its host
  is destroyed. So a worker may outlive its host and the embedder alike. It
  touches only what it carries (copies, and state it shares ownership of),
  never logs or calls another seam, and reaches the loop only through
  `HostEventLoop::post`, which the host's destructor cuts off.
- No exceptions across the jshost boundary: failures come back as return
  values (`nullptr` / `std::nullopt` / empty path), `std::filesystem` is
  used through `error_code` overloads, and C++ exceptions never cross a
  QuickJS C stack frame.
- Strings are UTF-8 `std::string` throughout. Host executables on Windows
  should opt into the UTF-8 active code page via their application
  manifest so `std::filesystem::path` round-trips stay lossless.
