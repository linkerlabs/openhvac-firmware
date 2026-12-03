# Specification: encrypted diagnostics (TCP 8888)

> **Status (2026-12-03): built in the firmware, uncommitted, and checked on the bench board (section 11).**
> ESPHome and `aioesphomeapi` behaviour here comes from reading their source (ESPHome 2026.10.2 as generated in `.build/`, and
> the client use in `ha-linkerlabs`). Client side handoff: `../diag_encryption_handoff.md`.

## 1. Owner decisions (2026-12-03)

- Goal: 8888 follows the same security rule as the rest of the unit. This replaces "8888 stays plain" (2026-12-02).
- Built before the testers' release candidate, so the one full bench run covers it.
- This work is in `openhvac-firmware` only. A new Python library for scripts is accepted. Other repositories get a handoff.
- Safe Recovery: 8888 is off (section 6).

## 2. Rule

| API server state | 8888 behaviour |
| :--- | :--- |
| Saved key not loaded yet | connections are closed at once |
| Loaded, no key | plain, exactly as today |
| Loaded, key set | Noise only; no diagnostic byte before the handshake succeeds |

The state is read every loop tick from the API server (`is_ready()`, `get_noise_ctx()`), as the OTA lock does. On any change of
state, **or of the key itself**, both the active and the pending connection are closed. To notice a replaced key, the server keeps a
4-byte fingerprint of it, never a copy.

A build without `USE_API_NOISE` keeps today's plain server.

## 3. Wire format (keyed unit)

`Noise_NNpsk0_25519_ChaChaPoly_SHA256`, pre-shared key = the ESPHome API key. The framing is ESPHome's.

| Item | Value |
| :--- | :--- |
| Frame | `0x01` \| payload length (16 bit, big-endian) \| payload |
| Prologue | the ASCII bytes `OpenHVACDiag` followed by `0x00 0x01` (protocol version 1) |
| Order | the **client** speaks first; the device sends nothing on accept |
| Client handshake frame | status `0x00` \| Noise message 1 |
| Device handshake frame | status `0x00` \| Noise message 2 |
| Reject frame (plain) | status `0x01` \| ASCII reason, then close |
| Confirmation | the client's first transport frame (for example `\n`); the device serves nothing before it |
| Transport, device to client | one frame = ciphertext of 1 to 1024 bytes of plaintext (plus 16 byte MAC) |
| Transport, client to device | one frame = ciphertext of 1 to 32 bytes of plaintext (plus MAC) |

The decrypted device stream is byte for byte the plain stream: same banner, boot log replay, frames and tokens. Frame boundaries
carry no meaning; a line may span frames. Client input keeps today's meaning: any input refreshes the 10 s watchdog, a first byte
of `q`, `Q`, `0x03` or `0x04` quits.

Reject reasons:

| Reason | When |
| :--- | :--- |
| `Handshake MAC failure` | wrong key (ESPHome's string, `noise::reject_reason_for()`) |
| `Encryption required` | first byte is not `0x01`, or no complete handshake frame within 2 s of the accept |
| other `noise::reject_reason_for()` text | any other handshake error |

A transport frame with a bad header, a length outside the limits or a failed MAC closes the connection with nothing further sent.

**How a client tells the modes apart:** an unkeyed unit starts sending text at once. A client that holds a key sends its handshake
frame and requires `0x01` as the first byte back; anything else means "this unit offers no encryption". A client with a key never
falls back to plain.

## 4. Connections

- One **active** session (authenticated, or plain on an unkeyed unit) and, on a keyed unit, **two pending** ones.
- Plain mode: a new connection supersedes the active one, as before.
- **A client is authenticated only after its handshake and one valid encrypted frame.** The first handshake message alone can be
  recorded and replayed, so it must neither drop a session nor start the stream. Only then does it supersede the active session
  (newest wins).
- Pending slots: one per source address (a new connection replaces that address's own older one); with no slot free the oldest
  is closed. 2 s from accept to the confirming frame.
- At most one accept and one handshake computation per loop tick.
- Handshake state is allocated when the first complete frame has arrived. Refusals are logged at most once per 10 s.
- Sockets are registered with ESPHome (1 listener, 3 connections), so diagnostics do not take sockets from the API or OTA.

**No per-address penalty and no global handshake rate limit** (simplified set, 2026-12-03; the owner may revisit): a global limit could be used up by a flooder.

**Accepted limits:** several LAN addresses can keep both pending slots busy and so keep others from connecting. A client behind the
same address as a flooder can be pushed out of its slot. Attempts with a wrong key consume ESPHome's spare ephemeral key, which
the API server then recomputes (from source reading; no harm seen in the flood check).

## 5. Sending

Today partial sends are allowed and a full TCP window drops the rest. A cipher frame cannot be cut or re-encrypted, so in keyed mode:

- There is one outgoing frame buffer (1,043 bytes, member, not on a stack).
- A frame once encrypted is always sent completely; the loop tick continues a partial one.
- While a frame is pending, new data is dropped **before** encryption (live path) or waits within the existing stall budget
  (connect-time text). Dropped plaintext bytes are counted as today.
- The boot log replay (`send_chunk_nonblocking`) returns the number of plaintext bytes taken into a frame, or 0 while one is pending.
- The live path stays strictly non-blocking.

All sends must come from the loop task: concurrent callers would corrupt the nonce order. This is to be verified for every caller,
including the log listener and the tokens emitted inside the OTA handler.

## 6. Safe Recovery

Today the port opens when Wi-Fi connects but is never served there (bench finding F5). New behaviour, keyed or not:

- In Safe Recovery the port is not opened.
- When recovery clears without a reboot (30 s stable runtime), it opens on a following loop tick.
- The Wi-Fi marker keeps its format and reads `port=0` while the port is not open; the `Out-of-Band Diag` line says it is off in
  Safe Recovery.

## 7. Code

| Part | Content |
| :--- | :--- |
| `modules/telemetry/diag_wire.h` | wire constants and frame reassembly |
| `modules/telemetry/diag_transport.h` | the interfaces: sockets (`DiagNet`), security rule and cipher (`DiagSecurity`, `DiagCipher`) |
| `modules/telemetry/diag_handshake_pool.*` | the pending connections of a keyed unit |
| `modules/telemetry/diag_link.*` | listener, mode and key changes, the served client, whole-frame sending; plaintext to its caller |
| `modules/telemetry/diag_net_lwip.*` | lwIP behind `DiagNet` |
| `modules/security/diag_noise_security.*` | the rule from the API server; ESPHome's `noise::NoiseResponderHandshake` and noise-c ciphers |
| `modules/telemetry/diag_server.*` | watchdog, text batching and logging on top of the link |
| `openhvac_core.cpp`, `boot_banner.cpp` | section 6; the banner says whether the stream is encrypted |
| `toolchain/diag_link.py`, `toolchain/sniffer.py`, `build.py` | section 8 |

No own cryptography, no ESPHome fork. All sends run on the loop task: the logger queues other tasks' messages for it
(`USE_ESPHOME_TASK_LOG_BUFFER`, read in the generated sources).

## 8. `build.py --sniff`

- The key comes from the environment variable `OPENHVAC_NOISE_PSK` (base64, as Home Assistant stores it); `--key-env NAME` selects
  another one. Never a command-line value, never printed.
- Key set: encrypted and strict. A variable named with `--key-env` that is missing or empty is an error.
- `--plain` ignores the key, for unkeyed units.
- `aioesphomeapi` is imported only when a key is used, with a clear install hint if missing. Plain sniffing, building, testing and
  flashing stay standard library only.
- A reject reason is shown to the user; an `Encryption required` answer names the environment variable.

## 9. Tests

**Host (PC):**

- C++ with a fake cipher: frame reassembly over split reads, length limits, mode changes, key replacement, pending replacement and
  takeover only after success, timeouts, partial sends never cutting a frame, replay accounting, no output before authentication.
- Python: the sniffer's framing and mode detection against a fake socket and a fake handshake; no `aioesphomeapi` needed.
- Safe Recovery marker and banner (`tests/cpp/test_boot_banner.cpp`).

**Board** (the owner agrees before flashing or keying):

| ID | Check | Pass |
| :--- | :--- | :--- |
| D1 | Unkeyed unit, plain client | today's stream |
| D2 | Keyed unit, plain client (`nc`, and the sniffer without a key) | only `Encryption required`, no diagnostic text |
| D3 | Keyed unit, right key | banner, complete boot replay, live frames |
| D4 | Wrong key | `Handshake MAC failure`; a running session is unaffected |
| D5 | Second client without the key during a session | the session survives |
| D6 | Key set while a plain client is connected | that client is closed |
| D7 | Connection stress with wrong keys and idle connects, also during a boot | no reset, no data leak, trial still commits |
| D8 | Slow reader during the replay | stream decrypts to the end or drops whole lines or parts, never a MAC failure |
| H | Loop stall at the handshake, main loop stack headroom, free heap and largest block, flash and static RAM growth | stack above 1,024 B, heap above the trial gates (25,600 B and 16,384 B); values recorded |

H is a stop rule: if the handshake breaks the stack or heap limits, or the loop stall endangers the trial checks, discuss before
going on.

## 10. Not in scope

Client changes in `ha-linkerlabs`, the factory jig and production (handoff). A separate diagnostics key. TLS. The key reset button.

## 11. Results (2026-12-03)

Bench board (MAC `88:f1:55:93:63:a8`), Hisense, unofficial image from `a691818-dirty`, ELF sha `bc9e67e5`, keyed in the live HA.
Uploaded by encrypted OTA from the earlier image; the trial committed (`probation_passed` at 30 s) with diagnostic clients
connecting during it. Client: the sniffer's `toolchain/diag_link.py` with `aioesphomeapi`; serial console through the jig.

**Host:** 506 C++ cases and 169 Python tests pass (fake cipher and fake sockets; the Noise adapter and lwIP are board-only).

| ID | Result | Evidence |
| :--- | :--- | :--- |
| D1 | NOT RUN | needs the key removed |
| D2 | PASS | typing and silent plain clients get only `Encryption required` (silent: after 2.0 s) |
| D3 | PASS | banner, boot capture and live frames; handshake 32 ms seen from the PC; `build.py --sniff` works |
| D4 | PASS | `Handshake MAC failure`; the running session continued |
| D5 | PASS | session continued |
| Replay | PASS | a recorded first message got the 52 byte reply and nothing else; the session continued |
| Takeover | PASS | a newer authenticated client replaced the older one |
| D6 | NOT RUN | needs the key removed and set again |
| D7 | PASS, limited | 60 s from one PC: 375 wrong keys, 257 idle connects, 247 replays; the running session survived, ports 6053 and 3232 accepted (worst 32 ms, 12 probes), no reset. Not run: during a boot, from a second address, a new legitimate client during the flood |
| D8 | PASS | a slow reader's stream stayed decryptable |
| Safe Recovery | NOT RUN on the board | host test of the banner only |

| Figure | Before (earlier image) | This image |
| :--- | :--- | :--- |
| OTA image | 1,012,192 B | 1,015,392 B (+3,200 B) |
| Static DRAM (memory map) | 69.4 KB | 71.2 KB (+1.8 KB); IRAM unchanged |
| lwIP sockets | 12 | 16 |
| Free heap | 167.0 KB (idle, 12 h up) | 161 to 165 KB with a client; lifetime minimum 145.1 KB |
| Largest block | 108 KB | 108 KB |
| Loop task stack free | 3,955 B | 4,019 B |
| Loop maximum | not comparable | LifeMax 56 ms after the first sessions, 75 ms after the flood; one `openhvac_core took a long time (56 ms)` warning during it |

The stop rule of section 9 was not triggered.
