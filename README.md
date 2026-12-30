# MacishType

MacishType is an input method for macOS, Windows, and Linux that feels
native on each, with Array 行列 and Dayi 大易 built in. Engines written in
JavaScript follow one contract and run unmodified on all three platforms.

- **macOS** — built on InputMethodKit, with a candidate window in the
  system's own style and drop-in `.cin` tables
- **Windows** — built on TSF, following Fluent Design across its interface
- **Linux** — built on fcitx5, with every engine as an input method of its
  own

## Repository layout

- [`macos/`](macos/) — the macOS input method: InputMethodKit host, candidate
  window, Settings UI, and build system
- [`windows/`](windows/) — the Windows input method: TSF text service,
  per-user host process with the candidate window and engines, settings app,
  installer, and build system
- [`fcitx5/`](fcitx5/) — the Linux input method: fcitx5 addon, Find Input Code
  window, and build system
- [`jshost/`](jshost/) — the platform-independent QuickJS engine host that the
  fcitx5 addon and the Windows host process embed; owns the quickjs-ng
  submodule, and Windows takes the same release through vcpkg
- [`shared/`](shared/) — the platform-independent library every host links
  (log facade, ICU grapheme cache, UTF-8 validation, associated-phrase
  dictionary) plus [`js/globals.js`](shared/js/globals.js), the contract
  globals every host evaluates before an engine
- [`engines/`](engines/) — cross-platform JavaScript engines and the engine
  contract ([`README.md`](engines/README.md), mirrored in TypeScript by
  [`utils/MacishType.d.ts`](engines/utils/MacishType.d.ts))
- [`scripts/`](scripts/) — the shared external-resources pipeline;
  `make prepare` (`.\make.ps1 prepare` on Windows) downloads the pinned data
  tables into `tables/` at the repo root (gitignored)

## Start here

- Installing or developing on macOS: [`macos/README.md`](macos/README.md)
- Installing or developing on Windows: [`windows/README.md`](windows/README.md)
- Installing or developing on Linux: [`fcitx5/README.md`](fcitx5/README.md)
  (note: building needs the quickjs-ng submodule — clone with `--recurse-submodules`)
- Writing an engine: [`engines/README.md`](engines/README.md)

## Acknowledgments

Data tables downloaded and bundled by `make prepare` (each upstream's license,
if any, ships alongside its data):

- **Associated-phrase** and **per-character frequency** tables — derived from
  the phrase corpus of
  [McBopomofo](https://github.com/openvanilla/McBopomofo), under its
  [MIT License](https://github.com/openvanilla/McBopomofo/blob/master/LICENSE.txt).
- **Symbol-name** table — derived from
  [Unicode CLDR](https://github.com/unicode-org/cldr-json) annotations, under
  the
  [Unicode License](https://github.com/unicode-org/cldr-json/blob/main/LICENSE).
- **Array30 code tables** — derived from
  [gontera/array30](https://github.com/gontera/array30), under its license for
  use by third-party input methods.
- **Dayi code table** — unmodified, from
  [chinese-opendesktop/cin-tables](https://github.com/chinese-opendesktop/cin-tables),
  licensed by 太易資訊 for use in other input methods as long as no code is
  changed; its notice is in the file.

## License

See [LICENSE](LICENSE).
