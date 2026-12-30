# Nyxstrel LaunchPad

A custom, native C++17 Minecraft launcher built to run **Minecraft: Java Edition**, **Bedrock Edition** (on Linux), and **Horizon (Rust Edition)** from a single unified CLI and optional GTK3 interface.

[Website](https://celestialglitch88.github.io/Nyxstrel-LaunchPad) · [Official Releases](https://github.com/CelestialGlitch88/Nyxstrel-LaunchPad/releases) · [Security Policy](SECURITY.md) · [Privacy Policy](PRIVACY.md) · [License](https://www.gnu.org/licenses/gpl-3.0.en.html)

## Main Features

* **Three Editions, One Launcher:** Launch **Java Edition**, **Horizon (Rust Edition)**, and **Bedrock Edition** (Linux via `mcpelauncher`) without juggling separate launchers or Electron bloat.
* **Azure v2 Microsoft Sign-In:** Standalone device-code login through Microsoft, Xbox Live, XSTS, and Minecraft Services, storing only the refresh token with `0600` permissions in `~/.config/nyxstrel-launchpad/account.json`.
* **Full Java & Mod Loader Support:** Runs every Mojang manifest release (modern and legacy) with automatic Mojang Java runtimes, isolated instances for **Vanilla, Fabric, Quilt, Forge, and NeoForge**, and smart RAM/G1GC auto-tuning.
* **Modrinth & CurseForge Manager:** Search, install, update, toggle, and remove mods, datapacks, resource packs, shaders, plugins, and Modrinth modpacks with dependency resolution and SHA-1 verification.
* **Version-Aware `options.txt` Profiles:** Define named graphics/performance profiles once and apply them across Minecraft versions with automatic key translation.
* **Horizon (Rust) Version Selector & Smart Updater:** Browse and switch between playable `horizon-rust/horizon` GitHub releases in isolated `horizon/builds/<tag>/` folders with `SHA256SUMS` checks—auto-updating on Major releases while letting you choose when to move ahead on Minor updates.
* **Native Bedrock on Linux:** Build `mcpelauncher` and Google Play tools from source, download your owned Android copy or import local APK/XAPK/APKS splits, and manage ELF-validated `x86_64` `.so` mods.
* **Shared CLI + Optional GTK3 GUI:** Both `nyxstrel-launchpad` and `nyxstrel-launchpad-gui` share the same core, reuse `~/.minecraft`, and detect Prism, PolyMC, and MultiMC instances.

## Build From Source

Requires a C++17 compiler, `CMake 3.16+`, `nlohmann_json 3.2+`, and `libcurl`. Install `libgtk-3-dev` to also build the optional GTK3 front end (`nyxstrel-launchpad-gui`).

```bash
git clone https://github.com/CelestialGlitch88/Nyxstrel-LaunchPad.git
cd Nyxstrel-LaunchPad
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

## Quick Start

```bash
# Sign in once with Microsoft (Azure v2 device code)
./build/nyxstrel-launchpad login

# Launch vanilla Java Edition or create a modded instance
./build/nyxstrel-launchpad launch latest
./build/nyxstrel-launchpad instance create fabric26 26.3 fabric
./build/nyxstrel-launchpad mods install sodium --instance fabric26
./build/nyxstrel-launchpad instance launch fabric26

# Play Horizon (Rust Edition) with GitHub release selection
./build/nyxstrel-launchpad horizon versions
./build/nyxstrel-launchpad horizon nightly

# Build and play Bedrock Edition on Linux
./build/nyxstrel-launchpad bedrock build
./build/nyxstrel-launchpad bedrock play
```

## Security & Privacy

* **Security Policy ([`SECURITY.md`](SECURITY.md)):** Details supported versions, private vulnerability reporting (GitHub Security Advisories or Discord `@CelestialGlitch91`), Safe Harbor, contributor security rules, and verifying official releases via `checksums.txt`.
* **Privacy Policy ([`PRIVACY.md`](PRIVACY.md)):** Zero telemetry or analytics, no developer-operated backend settings stay strictly on your device and connect directly over HTTPS only to the official services you invoke (I can't afford to take your data bruh).

## License

```text
A custom minecraft launcher built to run Minecraft Java, Bedrock and Rust edition.
Copyright (C) 2026  GalacticLagg19
```

Licensed under the **GNU General Public License v3.0 or later (`GPL-3.0-or-later`)**. See [LICENSE](https://www.gnu.org/licenses/gpl-3.0.en.html) for the full text.

*Not an official Minecraft product. Not approved by or associated with Mojang or Microsoft.*
