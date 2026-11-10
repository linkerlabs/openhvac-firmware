# OpenHVAC Production & Manufacturing Toolchain

This directory contains the proprietary LinkerLabs manufacturing, testing, and release pipeline for **OpenHVAC**.

> **Note for Open-Source Contributors**: This directory is used exclusively by LinkerLabs factory test jigs and CI/CD automated release bots. If you are building firmware for personal use or contributing brand integrations, please refer to the root repository documentation and standard ESPHome build tools.

---

## 🏭 Industrial Capabilities

1. **Pogo-Pin Test Jig Provisioning**:
   - Automated programming of cold-boot tokens (`0x48564143`), factory calibration VREF, and hardware revision straps directly into NVS at partition offsets dynamically computed from `yaml/board/partitions.csv`.
2. **Binary Header & Silicon Verification (`--verify` / `--inspect`)**:
   - Inspects compiled ESP-IDF binaries, parses `esp_app_desc_t` headers, decodes hardware Rainbow Table contracts, and validates cold boot eFuse tokens.
3. **Automated Monorepo Release Orchestrator (`--release`)**:
   - Manages independent brand release cycles, SemVer tag generation, and non-destructive manifest merging (`dist/release_manifest.json`) for Home Assistant OTA update fleets.
4. **High-Throughput Docker Compilation**:
   - Multi-brand batch compilation using `ghcr.io/esphome/esphome` with persistent Docker named volumes (`openhvac_cache:/cache`) and `ccache` optimization.

---

## 🚀 Common Commands

```bash
# Validate target syntax without compiling
python build_production.py --brand mitsubishi -a config

# Compile single brand for production Rev 1.0 hardware
python build_production.py --brand mitsubishi

# Batch compile all brands for factory jig flashing
python build_production.py --brand all

# Inspect embedded ESP-IDF & OpenHVAC identity header in a binary
python build_production.py --inspect dist/mitsubishi/openhvac-mitsubishi-*.factory.bin

# Validate silicon eFuse payload or cold boot token
python build_production.py --verify 434156480100001a2d016132

# Automated release workflow (SemVer bump, compile gating, changelog, and tag)
python build_production.py --release patch
python build_production.py --release patch --dry-run
```

---

## 📦 Manufacturing & QA Documentation

- [`docs/manufacturing.md`](docs/manufacturing.md) — Bed-of-nails pogo jig layout, flash offsets, and calibration specs.
- [`docs/versioning_and_pipeline_architecture.md`](docs/versioning_and_pipeline_architecture.md) — Independent brand SemVer architecture and release gating.
- [`docs/home_assistant_ota_triage.md`](docs/home_assistant_ota_triage.md) — Fleet OTA validation and triage.
