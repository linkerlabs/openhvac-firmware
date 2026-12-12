# Handoff: user-facing release notes in `channels.json`

Written 2026-12-12 from the `ha-linkerlabs` side. **Since 2026-12-12 the note files are ignored by git:** `channels.json` and the GitHub release keep the text.
**Status:** **built 2026-12-12**: production reads `data/release_notes/<brand>/<version>.md`; no release made with it yet.
The code to change is in `openhvac-production`; the note files would live here.

## Why

The panel now shows "what you get" before an update starts. Until now the only text was the GitHub release body, which is the
commit list ("Reset versions", "refactor: ..."). Users cannot decide anything from that. The integration no longer reads the
release body at all.

## The field

Every release entry in `channels.json` (`brands.<brand>.stable`, `.prerelease` and each item of `.history`) may carry:

```json
"notes": "Reconnects faster after a Wi-Fi drop\nFixes the room temperature freezing after a restart"
```

* Plain text, one point per line. A leading `- ` or `* ` is accepted and removed. No Markdown, no HTML: it is shown as text.
* Written for the owner of the adapter: what changes for them. No commit hashes, class names or internal work.
* Two to five short lines. Optional: an entry without it shows "No notes for this version."
* Notes are per brand and version. When an update skips versions, the panel lists each version's notes, newest first, so a
  release does not need to repeat the earlier ones.

## Proposed change

1. **Source files (this repository):** `data/release_notes/<brand>/<version>.md`, for example
   `data/release_notes/hisense/0.1.0-rc.2.md`. They are reviewed with the change they describe.
2. **Catalog (`openhvac-production`, `openhvac_production/channels.py`, `generate_channels_manifest`):** just before the brand
   views are built (step 5), set `entry["notes"]` from the file for every entry that has one. Doing it there matters: step 3
   replaces an entry with a new one from `build_release_entry`, which would drop a note set earlier. The head pointers and
   `history` share the same objects, so one assignment covers both.
3. **Release (`openhvac_production/release.py`, `github_client.py`):** use the same file as the GitHub release body instead of
   `get_commits_since_last_tag`, and stop a release whose note file is missing.
4. **Backfill:** write notes for `hisense/0.1.0-rc.1` and `mitsubishi/0.1.0-rc.1`, then regenerate `channels.json`.

## Done when

* `channels.json` carries `notes` for a new release and keeps the notes of older entries after a rebuild.
* The GitHub release body shows the same text.
* A release without a note file is refused.

No firmware image or event contract change is needed: the panel reads this from the catalog.
