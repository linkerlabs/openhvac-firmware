# Handoff from the firmware repo: encrypted diagnostics (TCP 8888)

Written 2026-12-03. **Status: built in the firmware and checked on the bench board with `aioesphomeapi`
(spec section 11).** Full definition: `indepth/diag_encryption_spec.md` (sections 2 to 4 are what a client needs).

## Owner's decision (2026-12-03)

8888 is encrypted once Home Assistant has set the API key, and stays plain while there is none. This replaces "8888 stays plain" in
`ha-linkerlabs/docs/encryption_handoff.md` (decisions table and section 6). Wanted before the testers' release candidate.

## What a client does

1. No key: read plain text, as today. A keyed unit sends nothing, then `Encryption required` in a reject frame.
2. Key: send the handshake frame first. Require `0x01` as the first byte back, else report "no encryption offered". Never fall back.
3. Prologue `OpenHVACDiag` + `0x00 0x01`; `aioesphomeapi.noise.NoiseHandshake(psk, prologue)`; frames as in the OTA client.
   **Right after the handshake send one encrypted frame** (`\n`): the device serves nothing before it. Handshake and this frame
   must arrive within 2 s of the connect. Reference client: `openhvac-firmware/toolchain/diag_link.py`.
4. Decrypt each frame and join the plaintext; it is the same byte stream as today. Split lines only after joining.
5. Send keep-alives and `q` as encrypted frames of at most 32 plaintext bytes.
6. Read the key fresh for every connection; never log or store it.
7. `port=0` in the `[OPENHVAC:WIFI_ONLINE]` marker means the port is not open (Safe Recovery).

## Per repository

| Repository | Work |
| :--- | :--- |
| `ha-linkerlabs` | handoff written there (`docs/notes/diag_encryption_handoff.md`): `net/terminal.py` (terminal and support bundle capture) with the key from `core/esphome_key.py`; reuse the framing of `net/ota_noise.py`; reconnect when the key changes; wording for wrong key and for "encryption required". It must reach users before or with the firmware |
| `openhvac-factory-jig` | the TCP recorder and the preflight banner check; install `aioesphomeapi`; key from an environment variable |
| `openhvac-production` | `ota_stress_test.py` and `test_rollback_bench.py` read 8888 plain (and upload plain) |
| workspace `AGENTS.md` | name the `aioesphomeapi` exception to "standard library only" for the tools that use it |

Until a client is updated it keeps working on unkeyed units only.
