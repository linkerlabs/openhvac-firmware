# Handoff: the catalog no longer carries port labels

Written 2026-12-12 for `ha-linkerlabs` and `openhvac-factory-jig`. **Status:** firmware and production are done (not
committed); HA and the jig are open.

**Do not push the new `channels.json` before HA is updated and released.** The current integration fills a missing
`protocol_port` with `UART` and shows "Uses the UART port".

## Decision

Ports, connectors and electrical levels belong to the compatibility matrix
(`https://github.com/LinkerLabs/openhvac/blob/main/docs/compatibility.md`), not to the firmware or the release catalog.

## What changed

| Where | Before | Now |
| :--- | :--- | :--- |
| `channels.json`, per brand | `brand_name`, `display_name`, `protocol_port` | `brand_name` only |
| Release manifest (`dist/<brand>/manifest.json`, `release_manifest.json`) | the same three | `brand_name` only |
| Hisense `brand_name` | `Hisense` | `Hisense Druidblack` |
| Brand key, tags, URLs, `uart`, `recipes` | | unchanged |

`schema_version` stays 1.

## `ha-linkerlabs`

* `net/github/models.py`: drop `protocol_port` and `display_name` from `BrandChannelData` and `BrandDescriptor`; `label`
  is `brand_name`. Today a missing `display_name` falls back to the title-cased key, so Hisense would read "Hisense".
* `net/github/downloader.py`, `net/github_client.py`: the same for the release manifest path.
* `core/node_health.py` (`serialize_catalog`), `core/node_releases.py`: stop sending the port to the panel.
* Panel text that names a port: `BrandPicker.tsx`, `BrandConfirm.tsx`, `ChangeAcDialog.tsx`, `DeviceDetail.tsx`,
  `copy.ts` (`brandLine`). Where the user has to wire something, link to the compatibility matrix instead.
* `BrandChip.tsx`: the split on `" ("` and its test are no longer needed.
* `dev.tsx`, `types.ts` and the test fixtures.

## `openhvac-factory-jig`

* `host/src/jig_host/firmware/models.py`: the same two fields and `label`.
* `github_provider.py` builds release names from `display_name`; use `brand_name`.
* Test fixtures that carry `protocol_port`.

## Done when

* No code in either repository reads `protocol_port` or a brand `display_name`.
* The panel and the jig show "Hisense Druidblack" and name no port.
