# Security Policy

## Overview

Security is a core priority for **Nyxstrel LaunchPad**. As an application launcher, Nyxstrel LaunchPad interacts directly with system environments, local files, process execution, and external resources. All potential security vulnerabilities are taken seriously, and the efforts of security researchers and the open-source community in helping keep users safe are deeply appreciated.

This project is licensed under the **GNU General Public License v3.0 (GPL-3.0)**. In accordance with the license terms, Nyxstrel LaunchPad is provided "as is," without warranty of any kind. However, the maintainer is committed to investigating and addressing verified security issues transparently.

---

## Supported Versions

Because Nyxstrel LaunchPad is actively maintained, security updates and patches are applied **only to the latest official release**. Users are strongly encouraged to keep their installations up to date.

| Version | Supported | Notes |
| :--- | :---: | :--- |
| **Latest Release (`main` / Latest Tag)** | :white_check_mark: | Actively maintained and receives security patches. |
| **Older Releases** | :x: | Unsupported. Please upgrade to the latest version. |
| **Unofficial Forks / Modified Builds** | :x: | Not supported by the upstream maintainer. |

---

## Reporting a Vulnerability

**Please do NOT report security vulnerabilities through public GitHub/GitLab issues, discussions, pull requests, or public Discord channels.** Public disclosure prior to a fix puts all users at risk.

> **Important Operational Notice:** Nyxstrel LaunchPad does **not** run an active receiving backend, automated triage webhook, or real-time notification system for vulnerability intake. Reports are monitored manually by the maintainer, so please allow reasonable time for human review and avoid sending duplicate reports across multiple channels.

### Preferred Reporting Channels
1. **GitHub Private Vulnerability Reporting (Primary / Recommended):** Use the **"Report a vulnerability"** button under the **Security** tab of this repository to open a private security advisory. This keeps sensitive exploit details restricted exclusively to you and the maintainer.
2. **Direct Contact via Discord:** You may reach out directly to the maintainer on Discord at **`@CelestialGlitch91`**.
   * *Note:* If reaching out via Discord, send an initial direct message stating you have a security report for Nyxstrel LaunchPad before pasting full exploit code or sensitive payloads, and never post vulnerability details in public servers.

### What to Include in Your Report
To help reproduce, triage, and resolve the issue efficiently once reviewed, please include:
* **Vulnerability Type:** (e.g., Remote Code Execution, Path Traversal, Privilege Escalation, Arbitrary File Write, Token/Credential Exposure, Dependency Vulnerability).
* **Affected Version(s) & Platform(s):** Specific release tag or commit hash, plus Operating System and architecture.
* **Step-by-Step Reproduction:** Clear, minimal instructions or a Proof of Concept (PoC) script demonstrating the issue.
* **Impact Assessment:** What an attacker could achieve if this vulnerability were exploited.
* **Suggested Remediation (Optional):** If you have ideas on how to fix or mitigate the issue.

### Disclosure Timeline & Response Commitments
Nyxstrel LaunchPad is maintained independently by a solo developer without automated alerting infrastructure. Response timelines reflect manual review cycles while prioritizing critical threats:
* **Initial Acknowledgment:** Within **72 hours** of manual check-in.
* **Triage & Severity Assessment:** Within **7 days**, including confirmation of whether the issue is accepted or out of scope.
* **Patch Development & Release:** Target resolution within **14 to 30 days** for High/Critical issues, depending on complexity.
* **Coordinated Disclosure:** Once a patch is released, a Security Advisory will be published crediting you (unless you prefer to remain anonymous). Please refrain from publicly disclosing the vulnerability until a fix has been released and users have had reasonable time to update (typically 7 days post-release).

---

## Scope & Launcher-Specific Threat Model

### In Scope
* Arbitrary code execution or command injection via launcher configurations, profiles, arguments, or URI handlers.
* Path traversal or arbitrary file read/write/deletion outside intended launcher directories.
* Privilege escalation triggered by the launcher binary or helper processes.
* Insecure storage, logging, or transmission of user credentials, API tokens, or session data.
* Integrity bypasses (e.g., bypassing checksums, signature checks, or TLS certificate validation during downloads/updates).
* High/Critical vulnerabilities in direct, bundled dependencies that are demonstrably exploitable through Nyxstrel LaunchPad.

### Out of Scope
* Vulnerabilities requiring physical access to an already unlocked machine or existing administrative/root privileges.
* Issues caused by malicious third-party plugins, mods, scripts, or executables intentionally launched by the user.
* Social engineering, phishing, or attacks against the maintainer's personal accounts (including Discord).
* Theoretical vulnerabilities or automated scanner outputs without a demonstrable exploit path in Nyxstrel LaunchPad.
* Denials of Service (DoS) caused solely by malformed local configuration files edited manually by the user (unless leading to memory corruption or code execution).

---

## Safe Harbor for Security Researchers

Security research conducted in good faith under this policy is considered authorized. If you make a good-faith effort to comply with this policy during your security research:
* No legal action or law enforcement complaints will be initiated against you for accidental, good-faith violations of this policy.
* The maintainer will work with you to understand and resolve the issue constructively.

To qualify for Safe Harbor, you must:
* Avoid privacy violations, destruction of data, and interruption or degradation of services.
* Only interact with accounts and systems you own or have explicit permission to test.
* Keep vulnerability details confidential until a coordinated disclosure date is reached.

---

## Security Guidelines for Contributors

As Nyxstrel LaunchPad grows and welcomes external contributors, all code, assets, and pull requests (PRs) are subject to strict security standards:

1. **Zero Trust & Mandatory Review:** All PRs—regardless of author—must undergo maintainer review before merging into protected branches (`main` / `release`).
2. **Dependency Hygiene:**
   * Do not introduce new third-party dependencies without clear justification.
   * All new dependencies must be actively maintained, free of known High/Critical CVEs, and compatible with **GPL-3.0**.
   * Lockfiles must be updated cleanly and verifiable.
3. **No Secrets or Telemetry:** Never commit API keys, tokens, credentials, private keys, or hard-coded endpoints. Unauthorized telemetry or tracking code is strictly prohibited.
4. **Input Validation & Safe Execution:**
   * All external inputs (CLI arguments, environment variables, config files, network responses, and file paths) must be strictly validated and sanitized.
   * Avoid unsafe shell execution (`shell=True`, raw string interpolation in system commands); always pass argument arrays/vectors directly to process spawners.
   * Enforce HTTPS/TLS verification on all network requests; never disable certificate validation.
5. **Licensing & Provenance (GPL-3.0):** All contributions must be original work or properly attributed under GPL-3.0-compatible licenses. By submitting a contribution, you certify that you have the legal right to submit the code under the project's GPL-3.0 license.
6. **Pre-Built Binaries Prohibited in PRs:** Contributors must never include compiled binaries, obfuscated code, or minified scripts inside pull requests. All release artifacts are built exclusively via official, reproducible CI/CD pipelines.

---

## Verifying Official Releases

To ensure you are running an authentic, untampered version of Nyxstrel LaunchPad:
* Download binaries **only** from the official **[Releases Page](https://github.com/CelestialGlitch88/Nyxstrel-LaunchPad/releases)** or **[Web Page](https://celestialglitch88.github.io/Nyxstrel-LaunchPad)**.
* Verify the cryptographic hash (`SHA-256`) of your downloaded archive against the `checksums.txt` file attached to each official release.

---

*Thank you for helping keep Nyxstrel LaunchPad and its users secure.*
