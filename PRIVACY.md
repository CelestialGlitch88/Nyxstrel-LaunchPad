# Privacy Policy

**Last Updated:** December 20, 2026

## Overview

**Nyxstrel LaunchPad** (maintained by **GalacticLagg19** — GitHub: `CelestialGlitch88`, Discord: `@CelestialGlitch91` — and licensed under `GPL-3.0-or-later`) is a local-first, open-source Minecraft launcher.

**Nyxstrel LaunchPad collects no telemetry, analytics, crash reports, advertising identifiers, or personal data.** There is no developer-operated backend, tracking server, or telemetry endpoint anywhere in the application.

## Data Stored Locally on Your Device

Everything Nyxstrel LaunchPad needs to run is stored strictly on your own machine:

| File / Folder | Purpose | Permissions / Notes |
| :--- | :--- | :--- |
| `~/.config/nyxstrel-launchpad/account.json` | Stores your Microsoft OAuth refresh token after `nyxstrel-launchpad login`. | Created with `0600` (owner read/write only) via atomic rename. |
| `~/.config/nyxstrel-launchpad/settings.json` | Stores global JVM memory, arguments, Java path, window size, and default options profile. | Local configuration only. |
| `<.minecraft>/nyxstrel-launchpad/curseforge.key` | Optional personal CurseForge API key (only if you set one via `mods curseforge-key`). | Created owner-readable only. |
| `<.minecraft>/nyxstrel-launchpad/bedrock/gplay/` | Optional Google Play authentication cache (only if you run `bedrock login`). | Local only; never sent to Nyxstrel LaunchPad maintainers. |
| `<.minecraft>/nyxstrel-launchpad/` | Instances, `option_profiles/`, caches, Mojang Java runtimes, Horizon builds, and Bedrock files. | Local game and launcher data. |

## Third-Party Network Connections

Nyxstrel LaunchPad connects directly from your device to official third-party services over **HTTPS** (with TLS certificate verification and HTTPS-only redirects) solely to perform actions you initiate:

* **Microsoft & Xbox Live** (`login.microsoftonline.com`, `user.auth.xboxlive.com`, `xsts.auth.xboxlive.com`): Used during `login`, `auth`, and `launch` to authenticate your Microsoft account via Azure v2 device-code OAuth.
* **Mojang / Minecraft Services** (`api.minecraftservices.com`, `piston-meta.mojang.com`, and official Mojang asset/runtime hosts): Used to verify game ownership, fetch version manifests, and download Minecraft files and Java runtimes.
* **Mod Loaders & Content APIs** (`api.modrinth.com`, optional CurseForge API, and Fabric/Quilt/Forge/NeoForge metadata servers): Used when creating modded instances or searching/installing mods, packs, and shaders. Requests to Modrinth identify the client with the `GalacticLagg19/nyxstrel-launchpad/0.10` User-Agent as requested by Modrinth's API guidelines.
* **GitHub** (`api.github.com`, `github.com`): Used to list playable `horizon-rust/horizon` releases, check for Major/Minor Horizon updates, verify `SHA256SUMS`, and clone open-source build dependencies when running `bedrock build`.
* **Google Play**: Contacted only if you explicitly run `bedrock login` or `bedrock download` to fetch your own Android copy of Bedrock Edition.

Each of these services operates under its own privacy policy. Nyxstrel LaunchPad never proxies your credentials or tokens through any intermediary server.

## Project Website

The official project website (`https://celestialglitch88.github.io/Nyxstrel-LaunchPad`) is a static site hosted on **GitHub Pages**. Nyxstrel LaunchPad adds no analytics scripts, tracking pixels, or cookies to the site. Standard HTTP access logs are handled by GitHub under the [GitHub Privacy Statement](https://www.google.com/search?q=https%3A%2F%2Fdocs.github.com%2Fen%2Fsite-policy%2Fprivacy-policies%2Fgithub-general-privacy-statement).

## Data Retention & Deletion

Because all credentials and settings live locally on your computer, you have complete control over them at any time:

* **Sign out / remove Microsoft token:** Delete `~/.config/nyxstrel-launchpad/account.json`.
* **Remove optional API keys:** Delete `<.minecraft>/nyxstrel-launchpad/curseforge.key` or `<.minecraft>/nyxstrel-launchpad/bedrock/gplay/token_cache.conf`.
* **Remove all launcher data:** Delete `~/.config/nyxstrel-launchpad/` and `<.minecraft>/nyxstrel-launchpad/`.

## Changes to This Policy

If a future version of Nyxstrel LaunchPad introduces any new network integration or local data storage, this `PRIVACY.md` will be updated in the repository alongside that release.

## Contact

Questions or privacy concerns can be raised via [GitHub Issues](https://www.google.com/search?q=https%3A%2F%2Fgithub.com%2FCelestialGlitch88%2FNyxstrel-LaunchPad%2Fissues), GitHub Private Security Advisories, or directly on Discord at **`@CelestialGlitch91`**.
