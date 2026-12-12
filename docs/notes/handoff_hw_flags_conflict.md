# Handoff: new `static` telemetry key `hw_flags_conflict`

Written 2026-12-12 for `ha-linkerlabs`. **Status:** firmware done (`3a936ec`); Home Assistant open. Small change, no hurry:
no board has an eFuse identity yet, so no unit sends the key.

## What changed

The eFuse identity now records the fitted hardware (layout version 2). When a board has a valid eFuse identity and a
`factory_data` block whose hardware flags differ, the eFuse flags are used and the `static` slice says so.

| | |
| :--- | :--- |
| Key | `hw_flags_conflict` |
| Slice | `static` |
| Type | boolean, only ever `true` |
| Presence | conditional: absent when there is no conflict, like `rev_conflict` |
| Contract version | stays 3 (additive) |

## What to do in `ha-linkerlabs`

1. Run `python scripts/sync_contract.py`. It updates the contract copy among the test fixtures; `--check` reports exactly two
   additions today (the key and its `conditional` entry).
2. In `custom_components/linkerlabs/core/telemetry_pipeline.py`, add `"hw_flags_conflict"` to
   `SLICE_CONDITIONAL_KEYS[TelemetrySubpath.STATIC]`, so a later complete slice without it drops the stored value.
3. Run the test suite.

No panel or entity work is needed: `rev_conflict` is treated the same way, and both reach diagnostics with the slice.

## Not affected

The serial and diagnostic banner line `[OPENHVAC:BOOT]` gained a last field, `hw=0x..`. It is for the factory jig.
