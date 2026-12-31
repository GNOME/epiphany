# AGENTS.md

GNOME Web (Epiphany), a C/GTK4/libadwaita browser using WebKitGTK 6.0, built with Meson.
`HACKING.md` has the authoritative coding-style and architecture notes; keep this file in sync with it.

## Build and verify

- Configure with `meson setup build -Ddeveloper_mode=true -Dprofile=Devel -Dunit_tests=enabled`, then `ninja -C build`.
  - `-Ddeveloper_mode=true` is required to run from the build tree: it points GSettings, the profile migrator, and the web process extension at the build directory. Without it, edits under `embed/web-process-extension/` are ignored.
  - `-Dprofile=Devel` appends `.Devel` to the application ID, avoiding the stable app's profile/state.
  - Epiphany requires recent development versions of GLib, GTK, libadwaita, and WebKitGTK; check `meson.build` for the exact minimums. `org.gnome.Epiphany.json` is the Flatpak manifest used by CI.
- Run all tests with `meson test -C build --print-errorlogs`; run one with `meson test -C build --print-errorlogs "Shell test"` (use `--list` for exact test names).
  - Tests rely on environment variables defined in `tests/meson.build` (in-memory GSettings, build-dir schemas, `GDK_DEBUG=no-portals`, etc.); prefer `meson test` over invoking test binaries directly.
  - If WebKit sandboxing fails in a container, CI disables it with `WEBKIT_DISABLE_SANDBOX_THIS_IS_DANGEROUS=1`.
- Code style check: `bash data/check-code-style` (requires `uncrustify` and `blueprint-compiler`; optional `colordiff`). It checks `.c` and `.blp` files under `embed/`, `lib/`, `src/`, `tests/` (not headers), prints a diff, and writes an applicable patch to `/tmp/`. The real config is `data/uncrustify.cfg` plus `data/lineup-parameters`.
- Translation check: `bash data/check-potfiles`. Any new `.c`/`.blp` file containing translatable strings must be added to `po/POTFILES.in`.
- Meson source lists are explicit: new `.c` files must be added to the appropriate `meson.build`; new `.blp` files must be added to the `blueprints` target in `src/meson.build`.
- Debug logging: configure with `developer_mode`, then set `EPHY_LOG_MODULES=all` (or `file.c:other.c`) to enable `LOG()`. `EPHY_DEBUG_BREAK=stack|suspend|trap` controls warning behavior.

## Architecture

See `HACKING.md` for the full architecture, object model, and layering explanation. Key things:

- Layering is enforced by include paths: `src/` may use `embed/` and `lib/`; lower layers access upper layers only through delegate interfaces. `embed/`-accessible global state belongs in `EphyEmbedShell`, not `EphyShell`.
- Always use the singleton `WebKitWebContext` from `EphyEmbedShell`; never pass `NULL` or call `webkit_web_context_get_default()`.
- Profile migrations: append the new function to `migrators[]` in `src/profile-migrator/ephy-profile-migrator.c` and bump `EPHY_PROFILE_MIGRATION_VERSION` in `lib/ephy-profile-utils.h`.
- Encode untrusted data injected into web content with `lib/ephy-output-encoding.h` to prevent XSS.
- WebExtension JS APIs are documented in `src/webextension/README.md`.

## Conventions

- Follow the coding-style rules in `HACKING.md` (indentation, braces, callback naming, GLib type choices, include order, explicit NULL/TRUE/FALSE comparisons). Also follow space-before-paren style (`foo (bar)`, `if (!x)`) and no space after casts (`(int *)foo`). `bash data/check-code-style` enforces formatting on `.c` and `.blp` files; headers are not checked.
- CI runs `data/check-code-style` and scan-build (skipped on stable `gnome-XX` branches), plus `data/check-potfiles` and Flatpak builds/tests.
- Web content bugs belong in WebKit Bugzilla, not this project's issue tracker (see `CONTRIBUTING.md`).
