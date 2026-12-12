# Specification: Encrypted Diagnostics (TCP 8888)

> The diagnostic stream follows the same rule as the rest of the unit: plain while there is no API key, Noise once there is
> one. Client support is in `ha-linkerlabs` and `build.py --sniff`. Tests: `test_diag_link` (fake cipher and sockets).

## 1. Rule

| API server state | 8888 behaviour |
| :--- | :--- |
| Saved key not loaded yet | connections are closed at once |
| Loaded, no key | plain |
| Loaded, key set | Noise only; no diagnostic byte before the handshake succeeds |

The state is read every loop tick from the API server (`is_ready()`, `get_noise_ctx()`), as the OTA lock does. On any change of
state, **or of the key itself**, both the active and the pending connection are closed. To notice a replaced key, the server keeps a
4-byte fingerprint of it, never a copy.

A build without `USE_API_NOISE` keeps the plain server.

## 2. Wire format (keyed unit)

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
carry no meaning; a line may span frames. Client input keeps its plain-mode meaning: any input refreshes the 10 s watchdog, a first byte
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

## 3. Connections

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

**No per-address penalty and no global handshake rate limit**: a global limit could be used up by a flooder.

**Accepted limits:** several LAN addresses can keep both pending slots busy and so keep others from connecting. A client behind the
same address as a flooder can be pushed out of its slot. Attempts with a wrong key consume ESPHome's spare ephemeral key, which
the API server then recomputes (from source reading; no harm seen in the flood check).

## 4. Sending

In plain mode partial sends are allowed and a full TCP window drops the rest. A cipher frame cannot be cut or re-encrypted, so in keyed mode:

- There is one outgoing frame buffer (1,043 bytes, member, not on a stack).
- A frame once encrypted is always sent completely; the loop tick continues a partial one.
- While a frame is pending, new data is dropped **before** encryption (live path) or waits within the existing stall budget
  (connect-time text). Dropped plaintext bytes are counted as today.
- The boot log replay (`send_chunk_nonblocking`) returns the number of plaintext bytes taken into a frame, or 0 while one is pending.
- The live path stays strictly non-blocking.

All sends must come from the loop task: concurrent callers would corrupt the nonce order.

## 5. Safe Recovery

Keyed or not:

- In Safe Recovery the port is not opened.
- The Wi-Fi marker keeps its format and reads `port=0` while the port is not open; the `Out-of-Band Diag` line says it is off in
  Safe Recovery.

## 6. Code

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

## 7. `build.py --sniff`

- The key comes from the environment variable `OPENHVAC_NOISE_PSK` (base64, as Home Assistant stores it); `--key-env NAME` selects
  another one. Never a command-line value, never printed.
- Key set: encrypted and strict. A variable named with `--key-env` that is missing or empty is an error.
- `--plain` ignores the key, for unkeyed units.
- `aioesphomeapi` is imported only when a key is used, with a clear install hint if missing. Plain sniffing, building, testing and
  flashing stay standard library only.
- A reject reason is shown to the user; an `Encryption required` answer names the environment variable.

## 8. Verified on a board

On a keyed unit: plain and wrong-key clients are refused without seeing any text, the right key gets banner, boot capture and
live frames, a replayed handshake gets no stream, a newer authenticated client replaces the older one, and a 60 s flood from
one address neither reset the unit nor blocked the API or OTA ports. **Not run:** an unkeyed unit, a key set while a client
is connected, Safe Recovery, a flood during a boot or from a second address.
