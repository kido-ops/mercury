# Mercury gateway

A minimal TCP **order-entry gateway** in front of `MatchingEngine`. The
networking architecture — session lifecycle, message boundaries, error handling,
shutdown — is from Phase 3A (`docs/decisions/0010-tcp-order-entry-gateway.md`).
The wire protocol is the Phase 3B **compact binary protocol, version 1**
(`docs/decisions/0011-binary-order-entry-protocol.md`). The Phase 3A temporary
text protocol has been removed.

## Targets

| Target | Layer | Depends on |
|---|---|---|
| `mercury_order_entry` | application: `Command` / `Response`, the binary codec (`wire.*`), `OrderEntryService` | `mercury::core` only — **no Asio** |
| `mercury_gateway` | transport: `TcpServer`, `Session` | `mercury::order_entry`, `mercury::asio` |
| `mercury_server` | executable | `mercury::gateway` |
| `mercury_gateway_tests` | tests | above + GoogleTest |

Standalone Asio is fetched (pinned `asio-1-38-2`) by
`backend/gateway/cmake/asio.cmake`. `mercury_core` gains no dependency.

Built by default (`-DMERCURY_BUILD_GATEWAY=ON`).

## Run the server

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build --target mercury_server
./build/backend/gateway/mercury_server --port 9001 --instrument 1
```

Flags (all optional): `--port N` (0 = OS-assigned, the default),
`--bind ADDR` (default `127.0.0.1`), `--instrument N` (default 1),
`--max-queue N` (default 1048576), `--max-sessions N` (default 256), `--quiet`.

`SIGINT` / `SIGTERM` shuts down gracefully: the acceptor and every live session
are closed, in-flight responses are flushed, `io_context::run()` returns.

## Exercise it

```sh
python3 tools/mercury_client.py --port 9001 \
    new 1 buy 10050 100  new 2 sell 10050 40  cancel 1
```

```
-> NEW      cid=1 (25 payload bytes)
   <- ACK       cid=1 order=1 RESTED filled=0 resting=100
-> NEW      cid=2 (25 payload bytes)
   <- EXECUTION cid=2 maker=1 taker=2 price=10050 qty=40 aggressor=SELL
   <- ACK       cid=2 order=2 FILLED filled=40 resting=0
-> CANCEL   cid=3 (8 payload bytes)
   <- ACK       cid=3 order=1 CANCELLED filled=0 resting=0
```

(The second `NEW` fills 40 of order 1's 100; `CANCEL 1` removes the 60 that
remained resting.) `tools/mercury_client.py` is standard-library-only and
re-implements the wire format independently of the C++ codec.

## The binary protocol (v1) — summary

Full byte-level spec: `docs/decisions/0011-binary-order-entry-protocol.md`.

**Frame** = 12-byte header + a fixed payload. All multi-byte integers big-endian;
signed `i64` is a 64-bit two's-complement pattern.

| Offset | Size | Field | Meaning |
|---:|---:|---|---|
| 0 | 1 | `version` | `0x01` |
| 1 | 1 | `msg_type` | see below |
| 2 | 2 | `flags` | reserved, `0x0000` |
| 4 | 4 | `payload_len` | payload byte count |
| 8 | 4 | `correlation_id` | opaque client tag, echoed on every response frame |

| Type | Code | Direction | Payload |
|---|---|---|---:|
| `NEW`       | `0x01` | client → server | 25 (`order_id` u64, `price` i64, `quantity` i64, `side` u8) |
| `CANCEL`    | `0x02` | client → server | 8 (`order_id` u64) |
| `REPLACE`   | `0x03` | client → server | 24 (`order_id` u64, `new_price` i64, `new_quantity` i64) |
| `EXECUTION` | `0x11` | server → client | 33 (`maker` u64, `taker` u64, `price` i64, `quantity` i64, `aggressor_side` u8) |
| `ACK`       | `0x12` | server → client | 25 (`order_id` u64, `status` u8, `filled_qty` i64, `resting_qty` i64) |
| `REJECT`    | `0x13` | server → client | 12 (`order_id` u64, `reason` u8, `category` u8, `reserved` u16) |

`ACK.status`: `0` RESTED, `1` PARTIALLY_FILLED, `2` FILLED, `3` CANCELLED,
`4` NOT_FOUND (an unknown CANCEL/REPLACE is a normal `ACK`, not a `REJECT`).

`REJECT.category`: `0` BUSINESS (connection stays open), `1` PROTOCOL (connection
closes after the frame flushes). `reason`: business `0x01` INVALID_ORDER,
`0x02` DUPLICATE_ID, `0x03` ENGINE_REJECTED; protocol `0x40` UNSUPPORTED_VERSION,
`0x41` UNKNOWN_MSG_TYPE, `0x42` BAD_PAYLOAD_LENGTH, `0x43` FRAME_TOO_LARGE,
`0x44` MALFORMED_ENUM, `0x45` BAD_FLAGS.

Per request the server emits `EXECUTION`* then one terminal `ACK` (or one
`REJECT`), every frame carrying the request's `correlation_id`.

**Framing bounds.** A complete inbound frame is at most 37 bytes
(`kMaxInboundFrameSize`); `payload_len` must be ≤ 25 and exactly the size for its
type. The receive accumulator may hold many concatenated frames — each is drained
in order, only a partial trailing frame is retained. There is no configurable
large-frame allowance.

## Semantics that carry over from the engine unchanged

Matching runs on a single-threaded `io_context`, so it is serialized across all
connections. FIFO time priority, maker-price execution, cancel/replace
semantics, duplicate-id rejection and determinism are entirely
`MatchingEngine`'s. A `CANCEL` / `REPLACE` for an unknown id is `NOT_FOUND`, not
an error. `std::bad_alloc` and other unexpected exceptions close that one
connection and are never rendered as a client error.

## Tests

`mercury_gateway_tests` (run via `ctest`):

- `wire_test` — byte-exact binary codec + framing, no socket. Expected byte
  sequences are hand-written, never produced by the encoder under test.
- `order_entry_service_test` — the adapter against a real `MatchingEngine`, plus
  a determinism check and a differential check against a bare engine.
- `server_loopback_test` — the real server over an ephemeral loopback port:
  every request type, crossing, fragmentation (byte-at-a-time, split header,
  split payload), batching, protocol/business rejects, reconnect, multiple
  clients, clean shutdown, backpressure. Uses `support/binary_protocol.hpp`, a
  hand-rolled frame builder/parser independent of the production codec.

Loopback tests use ephemeral ports and blocking-client round trips for
synchronisation — no sleeps.
