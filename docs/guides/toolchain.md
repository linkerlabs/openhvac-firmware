# Toolchain reference: `build.py`, `toolchain/`, `yaml/`

> **In one minute.** `build.py` is a standard-library-only CLI over the `toolchain/` package. It composes an ESPHome YAML for a
> brand and a board, runs ESPHome (native or in Docker), stages the artifacts into `diy/` (releases: `dist/`), runs guards, and runs the tests.
> Production imports this package (`TOOLCHAIN_API = 2`), never the other way round.

## Commands

| Command | Does |
| :--- | :--- |
| `python build.py --list` | brands and board profiles found |
| `python build.py --brand <brand> -a config` | compose and validate the YAML only |
| `python build.py --brand <brand>` | compile and stage `factory.bin` and `ota.bin` into `diy/<brand>/` |
| `python build.py --brand <brand> -a run` | compile and flash over serial (a dev board's USB; the OpenHVAC board has none: [flashing](flashing.md)) |
| `python build.py --factory-data <variant>` | write the unsigned identity sector of a self-built board into `diy/` |
| `python build.py --test` | Python toolchain tests plus the host C++ suite in Docker |
| `python build.py --size`, `--inspect <bin>` | memory and flash utilisation; descriptor of a built image |
| `python build.py --sniff` | live diagnostic stream (TCP 8888), plain or keyed (`--key-env`, `--plain`) |
| `python build.py --compat <model>` | compatibility database lookup |
| `python build.py --ide`, `--ccache`, `--ccache-clear`, `--clean` | IDE setup, compiler cache, cleanup |

## Where things are

| Path | Holds |
| :--- | :--- |
| `yaml/board/` | board profile (`esp32_4mb.yaml`) and `partitions.csv` |
| `yaml/brands/` | released brands: `mitsubishi`, `hisense` |
| `yaml/experimental/` | `daikin`, `midea`, `panasonic`, `hisense_akrabi` |
| `yaml/services/` | `common.yaml` and `core.yaml`, shared by every target |
| `yaml/fault/` | the test-only fault climate target ([`../indepth/fault_library_and_injection.md`](../indepth/fault_library_and_injection.md)) |
| `contract/` | `ha_contract.json` (events, slices, services) and `factory_data.json` (what the factory jig writes and reads: `factory_data`, eFuse identity, boot line, setup hotspot name, PCB revisions, signature scheme; `toolchain/factory_contract.py` generates it, and [`../reference/identity_layout.md`](../reference/identity_layout.md), from the sources) |
| `data/` | the recipe catalogue and `hardware_variants.json` (`release_notes/` holds local drafts, ignored by git) |
| `diy/` | output of `build.py`: self-built images and identity sectors |
| `dist/` | release outputs of the production tooling (never restored from releases) |

## The toolchain package

| Module | Role |
| :--- | :--- |
| `composer.py`, `boards.py`, `brands.py` | compose target YAML from board, brand and services; discover boards and brands |
| `docker_runner.py`, `execution.py`, `lock.py` | run ESPHome in Docker, resolve targets, one build at a time |
| `artifacts.py`, `binary_inspector.py`, `memory_analyzer.py` | stage artifacts; check the app descriptor; memory map and partition use |
| `build_guards.py` | fail the build when a change would remove a way to reach, update or recover a unit ([`../indepth/build_guards.md`](../indepth/build_guards.md)) |
| `config.py`, `git_tracker.py`, `semver.py` | version, build info header, dist roots, SemVer rules |
| `recipes.py`, `compatibility.py` | recipe catalogue validation; model lookup |
| `diag_link.py`, `sniffer.py` | the byte stream of the diagnostic port and its client |
| `pack_portal.py`, `update_svg.py` | minify and gzip the captive portal into a C++ header; keep its logos in sync |
| `test_runner_cpp.py` | the host-native C++ runner (test list registered here) |
| `ide_setup.py`, `colors.py` | clangd / VS Code setup; terminal output |

LinkerLabs' internal release tooling also uses this package; firmware unit tests run here.
