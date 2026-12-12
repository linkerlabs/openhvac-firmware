# 9. Build, test and bench

> **In one minute.** `python build.py --test` runs the Python toolchain tests and the host C++ suite (software-in-the-loop, in
> Docker). Release-grade images are built from the production repository. Behaviour that only a real board shows (crashes,
> rollback timing) is proved on the bench board through the factory jig.

| I want to... | Do |
| :--- | :--- |
| Run the unit tests | `python build.py --test` (525 C++ cases and 169 Python tests on 2026-12-11) |
| Build an image | `python build.py --brand <brand>` (DIY) or `python build_production.py -b <brand>` in `openhvac-production` |
| Check the docs | `python scripts/check_docs.py` (links, paths, stale names, orphans) |
| Learn the test method | [`indepth/unit_testing_guide.md`](indepth/unit_testing_guide.md), coverage in [`indepth/test_coverage_matrix.md`](indepth/test_coverage_matrix.md) |
| Run the fail-safe on the bench | [`guides/bench/fault_bench_runbook.md`](guides/bench/fault_bench_runbook.md), tools in `guides/bench/tools/` |
| Run the OTA bench | [`indepth/ota_bench_cases.md`](indepth/ota_bench_cases.md) |
| Understand the guards in the build | [`indepth/build_guards.md`](indepth/build_guards.md) |
| Compose and flash locally | [`guides/development.md`](guides/development.md); command and module reference in [`guides/toolchain.md`](guides/toolchain.md) |
| Read the console | [`reference/console_reference.md`](reference/console_reference.md); memory numbers in [`reference/resource_budget.md`](reference/resource_budget.md) |
| Find the cause of a symptom | [`guides/troubleshooting.md`](guides/troubleshooting.md) |

Rules for contributors are in the [development guide](guides/development.md).

---

**Back:** [8. Brands and recipes](08-brands-and-recipes.md)  ·  **Next:** [10. Quality and open items](10-quality-and-open-items.md)  ·  [Map](README.md)
