# OpenHVAC Firmware — Versioning Philosophy & Lifecycle Guide

## 1. Executive Summary

OpenHVAC employs a strict implementation of **Semantic Versioning 2.0.0 (SemVer)** tailored for safety-critical IoT and HVAC firmware.

In traditional software, bad versioning can cause dependency resolution warnings. In connected HVAC hardware, invalid versioning causes **bricked field updates, false update notifications in Home Assistant, or OTA rejections**.

This document establishes the mathematical rules, cognitive models, and automated toolchain behaviors governing all OpenHVAC releases.

---

## 2. The Core Principle: Pre-Releases are Upper-Bounded Targets

The single most common cognitive trap in versioning is:
> *"We released `0.1.0`, and now we are doing some alpha testing on it, so let's call it `0.1.0-alpha.1`."*

Under **SemVer 2.0.0 (§9 & §11)** and standard package managers, this is **mathematically backwards**.

### A. Mathematical Ordering (SemVer §11)

$$\text{0.1.0-alpha.1} < \text{0.1.0-alpha.2} < \text{0.1.0-beta.1} < \text{0.1.0-rc.1} < \mathbf{0.1.0}$$

A pre-release version has **lower precedence** than the associated normal version.
- The base numbers `X.Y.Z` in `X.Y.Z-alpha.1` represent the **future target milestone** being built towards, **never** the previous baseline you branched from.
- `0.1.0-alpha.1` means: *"This is test iteration #1 of what will eventually become `0.1.0`."*

```
                       [MILESTONE: 0.1.0]
------------------------------------------------------------------->
  0.1.0-alpha.1   ->   0.1.0-alpha.2   ->   0.1.0-rc.1   ->   0.1.0 (Stable)
 (QA Bench Test)      (Bench Bug Fix)      (Field Trial)     (Fleet Production)
```

### B. The OTA Fleet Hazard of Violating Precedence

Home Assistant, ESPHome, and standard fleet OTA servers evaluate updates monotonically:
$$\text{Install Update IF } \text{Target Version} > \text{Current Running Version}$$

If you release `v0.1.0` to users, and subsequently tag `v0.1.0-alpha.1` for bug hunting:
1. Every device running `0.1.0` evaluates `0.1.0-alpha.1 < 0.1.0`.
2. The device perceives the update as a **downgrade** and suppresses the update notification.
3. If forced via manual flashing, Home Assistant reports a negative version delta.

> [!IMPORTANT]
> Once a stable version `X.Y.Z` is tagged and published, **no pre-release tagged with that same `X.Y.Z` may ever be created again**. Any new pre-release testing cycle must target the *next* milestone (e.g. `X.Y.{Z+1}-alpha.1`).

---

## 3. The Three Release Dimensions

When evolving a firmware target, the developer operates across three distinct vectors:

```
                  ┌───────────────────────────────┐
                  │ Active Version: 0.1.0-alpha.1 │
                  └───────────────┬───────────────┘
                                  │
          ┌───────────────────────┼────────────────────────┐
          │ (Same Milestone)      │ (Stage Transition)     │ (Milestone Shift)
          ▼                       ▼                        ▼
  [Next Iteration]       [Promote Stage]          [Advance Target]
  0.1.0-alpha.2          0.1.0-beta.1             0.1.1-alpha.1 (prepatch)
                         0.1.0-rc.1               0.2.0-alpha.1 (preminor)
                         0.1.0 (finalize)
```

### Dimension 1: Iteration Bump (`alpha.1` $\rightarrow$ `alpha.2`)
- **Scope:** The feature set and intended target remain unchanged (`0.1.0`).
- **Use Case:** A bug was discovered during factory testing or hardware bench validation. A fix was applied, and the bench must re-test the exact same feature scope.
- **CLI Bump Type:** the current stage (`alpha`, `beta`, `rc`), or `prerelease` for whichever stage is current

### Dimension 2: Stage Promotion (`alpha` $\rightarrow$ `beta` $\rightarrow$ `rc` $\rightarrow$ `finalize`)
- **Scope:** Moving through QA maturity gates.
- **Stages:**
  1. `alpha`: Internal laboratory, test bench, hardware test fixture validation.
  2. `beta`: Field testing in real HVAC indoor units with beta testers.
  3. `rc` (Release Candidate): Staging environment; exact release candidate binary. Zero new features allowed, only critical regressions.
  4. `finalize` / `stable`: Pre-release suffix is stripped. The binary is promoted to official production release.
- **CLI Bump Type:** `beta`, `rc`, `finalize` (or `stable`)
- **Never backwards:** asking for a lower stage than the current one moves to the next patch (`0.1.0-rc.1` $\rightarrow$ `0.1.1-alpha.1`), because `0.1.0-alpha.1` would sort below `0.1.0-rc.1`.

### Dimension 3: Milestone Advance (`prepatch`, `preminor`, `premajor`)
- **Scope:** Shifting the target ceiling while remaining in a pre-release testing state.
- **Use Case 1 (From Pre-Release):** You are on `0.1.0-alpha.1`, but realize the changes include an additional protocol fix meant for `0.1.1` or a major new HVAC brand parser meant for `0.2.0`.
  - `prepatch`: `0.1.0-alpha.1` $\rightarrow$ `0.1.1-alpha.1`
  - `preminor`: `0.1.0-alpha.1` $\rightarrow$ `0.2.0-alpha.1`
- **Use Case 2 (From Stable):** You are on stable `0.1.0` and want to begin development and alpha testing on the upcoming patch or minor release.
  - `prepatch`: `0.1.0` $\rightarrow$ `0.1.1-alpha.1`
  - `preminor`: `0.1.0` $\rightarrow$ `0.2.0-alpha.1`
  - `alpha`, `beta`, `rc`: next patch in that stage (`rc`: `0.1.0` $\rightarrow$ `0.1.1-rc.1`)

Explicit version strings are taken as given; the ordering rules apply only to the named bump types.

---

## 4. Special Clause: The `0.y.z` Initial Development Phase

Under SemVer 2.0.0 §4:
> *"Major version zero (`0.y.z`) is for initial development. Anything MAY change at any time. The public API SHOULD NOT be considered stable."*

For OpenHVAC firmware:
- `0.1.0`: The genesis production baseline (initial hardware test support and first brand driver).
- `0.1.x` (Patch Bumps): Incremental driver stabilization, timing tweaks, bug fixes for existing supported brands.
- `0.x.0` (Minor Bumps): Introducing new HVAC brand integration profiles (e.g. adding Daikin or Carrier), architectural refactoring, or hardware board revisions.
- `1.0.0`: The commercial general availability release with frozen UART protocol APIs and long-term OTA stability.

---

## 5. Monorepo Brand Independence

OpenHVAC is an automated monorepo containing multiple independent HVAC brand integrations (`mitsubishi`, `hisense`, etc.).

### Precedence Hierarchy (`resolve_firmware_version`)
1. **Brand Git Tag (`brand/vX.Y.Z`):** Highest precedence. Reflects official signed releases pushed to GitHub.
2. **Brand YAML Profile (`yaml/brands/<brand>.yaml`):** Intermediate precedence. Declares local working version.
3. **Root Baseline (`./VERSION`):** Fallback default for newly introduced brand profiles.

When releasing target `mitsubishi`:
- Only `mitsubishi`'s version is bumped and tagged (`mitsubishi/v0.1.1-alpha.1`).
- Sibling entries in `channels.json` (such as `hisense` at `v1.0.0`) are **strictly preserved**, preventing false-positive OTA alerts in Home Assistant.

---

## 6. Comprehensive Transition Matrix

| Current Version | Bump Command | Next Version | SemVer Action / Intent |
| :--- | :--- | :--- | :--- |
| **`0.1.0-alpha.1`** | `alpha` | `0.1.0-alpha.2` | Increment iteration on current target |
| **`0.1.0-alpha.1`** | `beta` | `0.1.0-beta.1` | Promote to beta field trials |
| **`0.1.0-alpha.1`** | `rc` | `0.1.0-rc.1` | Promote to release candidate |
| **`0.1.0-alpha.1`** | `finalize` / `patch` | `0.1.0` | Finalize pre-release to stable milestone |
| **`0.1.0-alpha.1`** | `prepatch` | `0.1.1-alpha.1` | Advance target patch milestone, keep alpha |
| **`0.1.0-alpha.1`** | `preminor` | `0.2.0-alpha.1` | Advance target minor milestone, keep alpha |
| **`0.1.0-alpha.1`** | `premajor` | `1.0.0-alpha.1` | Advance target major milestone, keep alpha |
| **`0.1.0-rc.1`** | `rc` / `prerelease` | `0.1.0-rc.2` | Increment release candidate |
| **`0.1.0-rc.1`** | `alpha` | `0.1.1-alpha.1` | Lower stage: move to the next patch |
| **`0.1.0-rc.1`** | `beta` | `0.1.1-beta.1` | Lower stage: move to the next patch |
| **`0.1.0`** (Stable) | `patch` | `0.1.1` | Direct stable patch release |
| **`0.1.0`** (Stable) | `minor` | `0.2.0` | Direct stable minor release |
| **`0.1.0`** (Stable) | `major` | `1.0.0` | Direct stable major release |
| **`0.1.0`** (Stable) | `prepatch` / `alpha` | `0.1.1-alpha.1` | Start next patch cycle in alpha |
| **`0.1.0`** (Stable) | `preminor` | `0.2.0-alpha.1` | Start next minor cycle in alpha |
| **`0.1.0`** (Stable) | `beta` | `0.1.1-beta.1` | Start next patch cycle in beta |
| **`0.1.0`** (Stable) | `rc` | `0.1.1-rc.1` | Start next patch cycle as release candidate |
| **`0.0.0`** (Genesis) | `alpha` | `0.1.0-alpha.1` | Seed initial development milestone |
| **`0.0.0`** (Genesis) | `rc` | `0.1.0-rc.1` | Seed initial milestone as release candidate |
