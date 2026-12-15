# LevelUP

LevelUP is a native cloud-gaming client for handheld and desktop platforms. The Gizlet OS target is the R36S (RK3326, 640×480) running Gizlet Runtime 1. Build, packaging, controls and the platform-specific notes are in [README.md](README.md) and [docs/r36s-gizlet.md](docs/r36s-gizlet.md).

## Commands

Run these from the repository root. `./scripts/dev.sh test` must pass before each commit. Run `./scripts/dev.sh package` after changing the build, packaging, Store assets or `gizlet.toml`.

| Command | Does |
| --- | --- |
| `./scripts/dev.sh test` | Runs the host-side protocol, audio, decoder-policy, updater, search and resource/gamepad patch tests. |
| `./scripts/dev.sh package` | Builds the R36S/Gizlet `.gzl` into `dist/`. On x86_64 it needs `GIZLET_ARM64_SYSROOT` and `GIZLET_ARM64_DEPS_PREFIX`; on a native aarch64 host it uses system packages. |
| `./scripts/dev.sh run` | Starts an existing `build-gizlet`, `build-linux-arm64` or Windows build for local UI work. |
| `cmake --build build-gizlet` | Rebuilds an already configured R36S/Gizlet build tree. Configure it through the packaging flow first. |

## Gizlet rules

- `gizlet.toml` describes the app for the Store and devices, as the [format specification](https://github.com/gizlet/gizlet/blob/main/docs/gizlet-toml.md) defines. Keep `io.github.levelup.levelup`, the package target `aarch64-unknown-linux-gnu`, the `lite` tier and the save layout compatible with released versions.
- Every push to `main` publishes a development release `<version>-dev.<run number>` through CI to the Store's dev channel. The tag `v<version>` on a commit in `main` publishes the stable release, with `gizlet.toml`'s `version` matching the tag without the `v`. After a stable release, raise `version` in a pull request. Keep `gizlet.toml`'s version plain, without `-` or `+`.
- Design for the R36S's 640×480 screen and gamepad-first navigation. Every screen must be usable with the D-pad, A and B; do not depend on a mouse, touch or a physical keyboard. Confirm and back follow the Launcher's A/B setting where the platform provides it.
- Gizlet OS launches apps as an unprivileged user and its package directory is read-only. The entry point is the static ELF launcher in `tools/gizlet-launcher/launcher.c`. It invokes Runtime 1's loader with the app's bundled libraries, so keep the runtime environment exports and the recursive library bundling in `scripts/package_gizlet.py` intact. Persist personal state under the directory the platform provides; do not write into the installed package.
- The R36S package is a native ARM64 app. It does not ship a `wasm32-unknown-emscripten` package, as [README.md](README.md) explains; do not add placeholder web scripts or claim a browser build.
- Store about pages are rendered by Gizlet's simple Markdown renderer. It does not support pipe tables: a Markdown table is rendered as one paragraph of raw `|` text. Use headings, bullet lists and short paragraphs for Store pages instead of tables.
- Store art lives under `store/`. Keep `icon.png` square (at least 256×256; currently 512×512), `cover.jpg` 16:9 (at least 1280×720), screenshots 4:3 captures of at least 1024×768, and the Chinese and English `about` pages in sync. Update the `[controls]` entries in `gizlet.toml` when the lobby controls change.
- Update [PrivacyPolicy.md](PrivacyPolicy.md) and both Store about pages when network endpoints, local data or data sharing change. Do not add analytics, advertising SDKs or credential uploads without updating the policy.
- Ship only code and assets the project may redistribute. Keep upstream Borealis/Moonlight-Switch notices and the GPL-3.0-or-later licence; game names, cover art and screenshots remain the property of their respective owners.
