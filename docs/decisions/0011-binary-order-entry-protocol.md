# 0011 — Compact binary order-entry protocol (Phase 3B)

- **Status:** accepted
- **Date:** 2026-09-08
- **Phase:** 3B

## Context

Phase 3A (ADR 0010) built the TCP order-entry gateway around a **deliberately
throwaway line-oriented text protocol**, with every gateway header carrying a
"TEMPORARY (Phase 3A)" banner and the explicit instruction that *"The Phase 3B
ADR is required to delete this format."*

Phase 3B is that ADR. It replaces the text codec with an explicit,
portable, length-prefixed **binary protocol, version 1**, and deletes the text
parser, the newline framing, the text response serializer, their tests, the
`--max-line` / `max_line_bytes` knob, and the text protocol documentation. There
is no debug text path left; the two protocols are not both enabled.

The surrounding networking architecture from ADR 0010 is unchanged: two
libraries (`mercury_order_entry` with no Asio, `mercury_gateway` with Asio), a
single-threaded `io_context` (matching stays serialized), `shared_ptr`-owned
`Session`s with a `weak_ptr` registry, a bounded per-connection write queue, a
bounded session count, and graceful shutdown. `mercury_core` gains no
dependency and is not touched. Concurrency remains Phase 3C.

## Design principles

The protocol is deterministic, architecture-independent, and explicit about byte
order, field widths and framing. It is robust to partial reads and to multiple
frames per read, bounded against malicious lengths, testable without sockets,
and independent of C++ struct layout / padding / ABI. Raw structs are never
serialized; there is no `reinterpret_cast` / `memcpy` of aggregates as the wire
format, and no dependence on host endianness or `sizeof(enum)`.

## Wire specification

### Conventions

- **Byte order: big-endian (network byte order)** for every multi-byte integer.
- **Signed `i64`** fields are a 64-bit two's-complement bit pattern, transmitted
  big-endian. The reference decoder (`wire::get_i64`) reconstructs the value by
  arithmetic with every intermediate in range — no out-of-range unsigned→signed
  conversion, no `memcpy`, no type punning:

  ```
  u  = big-endian uint64 read from the 8 bytes
  if u < 2^63:  value = u
  else:         value = (u - 2^63) as int64, then + INT64_MIN
  ```

  Verified exact for `0`, `-1`, `INT64_MIN` (`80 00 00 00 00 00 00 00`),
  `INT64_MAX` (`7F FF FF FF FF FF FF FF`). Encoding is
  `put_u64(static_cast<uint64_t>(v))` — signed→unsigned is well-defined and
  modular for every input.
- Only assumption about the host: `CHAR_BIT == 8` (`static_assert`).

### Frame

Every frame, both directions:

```
+------------------- 12-byte header -------------------+---------- payload ----------+
| version | msg_type | flags | payload_len | corr_id  | fixed, per message type     |
+---------+----------+-------+-------------+-----------+-----------------------------+
```

| Offset | Size | Field | Encoding | Meaning |
| -----: | ---: | ----- | -------- | ------- |
| 0 | 1 | `version` | u8 | Protocol version. `0x01` for v1. Other → `REJECT` PROTOCOL `UNSUPPORTED_VERSION`, close. |
| 1 | 1 | `msg_type` | u8 | Message type code (below). |
| 2 | 2 | `flags` | u16 BE | Reserved. MUST be `0x0000` in v1; non-zero → `REJECT` PROTOCOL `BAD_FLAGS`, close. |
| 4 | 4 | `payload_len` | u32 BE | Payload byte count. Inbound: MUST be ≤ 25 (`kMaxInboundPayloadSize`), else `FRAME_TOO_LARGE`; and MUST equal the exact size for `msg_type`, else `BAD_PAYLOAD_LENGTH`. |
| 8 | 4 | `correlation_id` | u32 BE | Opaque client tag. The server never inspects or validates it (any value, `0` included, is legal) and echoes it verbatim on **every** frame produced by that request. |

`frame_size = 12 + payload_len`.

**Receiver framing rules.** With < 12 buffered bytes the header is incomplete —
wait. With ≥ 12, validate the header in this order: `version`, `msg_type`
(inbound set), `flags == 0`, `payload_len ≤ 25`, `payload_len == expected(type)`.
On the first failure emit the mapped protocol `REJECT` (echoing the offending
header's `correlation_id`), discard the rest of the buffer, and close once the
reject has flushed. Otherwise, if < `frame_size` bytes are buffered the payload
is incomplete — wait. Otherwise consume exactly `frame_size` bytes as one frame
and repeat. A partial frame present when the peer disconnects is dropped with no
response.

This is a **per-frame** bound. The receive accumulator legitimately holds many
concatenated complete frames (e.g. 100 `CANCEL`s in one read); every complete
one is drained and only a partial trailing frame is retained. Overall memory is
bounded by the fixed 4096-byte socket read buffer, this framing, the
write-queue cap (`max_write_queue_bytes`, default 1 MiB) and the session cap
(`max_sessions`, default 256).

### Message type codes

| Code | Direction | Message |
| ---- | --------- | ------- |
| `0x01` | client → server | `NEW` |
| `0x02` | client → server | `CANCEL` |
| `0x03` | client → server | `REPLACE` |
| `0x11` | server → client | `EXECUTION` |
| `0x12` | server → client | `ACK` |
| `0x13` | server → client | `REJECT` |

Inbound `msg_type` outside `{0x01, 0x02, 0x03}` (including the response codes) →
`REJECT` PROTOCOL `UNKNOWN_MSG_TYPE`, close.

### Size table (single source of truth)

| Message | `msg_type` | Payload | Frame |
| ------- | ---------- | ------: | ----: |
| `NEW`       | `0x01` | 25 | 37 |
| `CANCEL`    | `0x02` |  8 | 20 |
| `REPLACE`   | `0x03` | 24 | 36 |
| `EXECUTION` | `0x11` | 33 | 45 |
| `ACK`       | `0x12` | 25 | 37 |
| `REJECT`    | `0x13` | 12 | 24 |

Constants (`wire.hpp`), all internally consistent with the table:

```
kHeaderSize            = 12
kNewPayloadSize        = 25   kCancelPayloadSize  = 8    kReplacePayloadSize = 24
kExecutionPayloadSize  = 33   kAckPayloadSize     = 25   kRejectPayloadSize  = 12
kMaxInboundPayloadSize = 25   (= NEW; the only bound extract_frames enforces)
kMaxInboundFrameSize   = 37   (= 12 + 25)
kMaxPayloadSize        = 33   (= EXECUTION; client/test buffer sizing only)
kMaxFrameSize          = 45   (= 12 + 33)
```

`kMaxPayloadSize` (33) is never applied to an inbound frame: a `NEW` header
declaring `payload_len = 33` is rejected `FRAME_TOO_LARGE` (33 > 25).

## Inbound payloads

### `NEW` — `msg_type 0x01`, payload_len 25

| Offset | Size | Field | Encoding | Meaning |
| -----: | ---: | ----- | -------- | ------- |
| 0  | 8 | `order_id` | u64 BE | Client order id. Domain rule: non-zero. |
| 8  | 8 | `price` | i64 BE | Limit price, integer ticks. Domain rule: `> 0`. |
| 16 | 8 | `quantity` | i64 BE | Order size. Domain rule: `> 0`. |
| 24 | 1 | `side` | u8 | `0` = BUY, `1` = SELL. Other → `REJECT` PROTOCOL `MALFORMED_ENUM`, close. |

### `CANCEL` — `msg_type 0x02`, payload_len 8

| Offset | Size | Field | Encoding | Meaning |
| -----: | ---: | ----- | -------- | ------- |
| 0 | 8 | `order_id` | u64 BE | Resting order to remove. Domain rule: non-zero. |

### `REPLACE` — `msg_type 0x03`, payload_len 24

| Offset | Size | Field | Encoding | Meaning |
| -----: | ---: | ----- | -------- | ------- |
| 0  | 8 | `order_id` | u64 BE | Resting order to amend (keeps its id). Domain rule: non-zero. |
| 8  | 8 | `new_price` | i64 BE | New limit price, ticks. Domain rule: `> 0`. |
| 16 | 8 | `new_quantity` | i64 BE | New size. Domain rule: `> 0`. |

**Domain vs protocol.** `order_id == 0`, `price ≤ 0`, `quantity ≤ 0` are
*business* rejects — the frame is well-formed; `OrderEntryService` surfaces the
domain type's `std::invalid_argument` as `REJECT` BUSINESS `INVALID_ORDER` and
the connection stays open. Only a bad `side` byte and header-level failures are
*protocol* errors that close the connection. Instrument is implicit: the engine
is single-instrument and the wire grammar cannot name another (unchanged from
Phase 3A).

## Outbound payloads

### `EXECUTION` — `msg_type 0x11`, payload_len 33

One per fill. Zero or more precede the terminal `ACK` for a `NEW` / `REPLACE`,
in the order the matching engine produced them.

| Offset | Size | Field | Encoding | Meaning |
| -----: | ---: | ----- | -------- | ------- |
| 0  | 8 | `maker_order_id` | u64 BE | Resting order that was hit. |
| 8  | 8 | `taker_order_id` | u64 BE | Incoming aggressor. |
| 16 | 8 | `price` | i64 BE | Trade price = maker's resting price. |
| 24 | 8 | `quantity` | i64 BE | Matched size, always `> 0`. |
| 32 | 1 | `aggressor_side` | u8 | Taker's side: `0` = BUY, `1` = SELL. |

### `ACK` — `msg_type 0x12`, payload_len 25

Exactly one per accepted request, emitted **after** any `EXECUTION` frames for
that request.

| Offset | Size | Field | Encoding | Meaning |
| -----: | ---: | ----- | -------- | ------- |
| 0  | 8 | `order_id` | u64 BE | The request's order id, echoed. |
| 8  | 1 | `status` | u8 | Status code (below). |
| 9  | 8 | `filled_qty` | i64 BE | Total quantity filled by this request (0 if none). |
| 17 | 8 | `resting_qty` | i64 BE | Quantity from this request now resting (0 if none / n/a). |

| Status | Name | For | Meaning |
| ------ | ---- | --- | ------- |
| `0x00` | `RESTED` | NEW, REPLACE | No fill; full quantity rests. |
| `0x01` | `PARTIALLY_FILLED` | NEW, REPLACE | Some filled; remainder rests. |
| `0x02` | `FILLED` | NEW, REPLACE | Fully filled; nothing rests. |
| `0x03` | `CANCELLED` | CANCEL | A resting order was removed. |
| `0x04` | `NOT_FOUND` | CANCEL, REPLACE | Target id not resting — a normal business outcome, delivered as an `ACK` (not a `REJECT`), `filled_qty = resting_qty = 0`. |

### `REJECT` — `msg_type 0x13`, payload_len 12

| Offset | Size | Field | Encoding | Meaning |
| -----: | ---: | ----- | -------- | ------- |
| 0  | 8 | `order_id` | u64 BE | The request's order id if known, else `0`. |
| 8  | 1 | `reason_code` | u8 | Reason (below). |
| 9  | 1 | `category` | u8 | `0` = BUSINESS (connection stays open), `1` = PROTOCOL (connection closes after this frame flushes). |
| 10 | 2 | `reserved` | u16 BE | `0x0000`. |

| Reason | Category | Name | Cause |
| ------ | -------- | ---- | ----- |
| `0x01` | business | `INVALID_ORDER` | A domain type rejected a value (zero id, non-positive price/qty). |
| `0x02` | business | `DUPLICATE_ID` | `NEW` with an id already resting. `order_id` carries the offending id. |
| `0x03` | business | `ENGINE_REJECTED` | `MatchingEngine` threw `std::invalid_argument` unexpectedly (defensive). |
| `0x40` | protocol | `UNSUPPORTED_VERSION` | Header `version != 0x01`. |
| `0x41` | protocol | `UNKNOWN_MSG_TYPE` | Header `msg_type` not an inbound type. |
| `0x42` | protocol | `BAD_PAYLOAD_LENGTH` | `payload_len` ≤ 25 but ≠ the exact size for the type. |
| `0x43` | protocol | `FRAME_TOO_LARGE` | inbound `payload_len` > 25. |
| `0x44` | protocol | `MALFORMED_ENUM` | `side` byte outside `{0, 1}`. |
| `0x45` | protocol | `BAD_FLAGS` | Header `flags != 0`. |

## Correlation id

Included, `u32`, in the header, opaque and echoed. The server never inspects or
validates it. It covers what `OrderId` cannot: a `REJECT` before an `OrderId` is
semantically valid, pipelined frames on one connection, and any future
out-of-order processing. The full 12-byte header is read before any validation,
so the id is always available for a protocol `REJECT`.

## Ordering

For one applied request the server emits `EXECUTION`* then exactly one terminal
`ACK` (or a single `REJECT`). Executions come first, then the terminal frame —
identical to the Phase 3A text contract ("FILL lines precede the OK line"). A
client reads `EXECUTION` frames until it sees the `ACK` / `REJECT` bearing the
matching `correlation_id`; that frame means "request complete".

## Error / connection-close semantics

| Condition | Frame | Connection |
| --------- | ----- | ---------- |
| bad version / unknown type / non-zero flags / wrong exact length / inbound `payload_len > 25` | `REJECT` PROTOCOL (mapped reason) | close after flush |
| `side` byte ∉ `{0,1}` | `REJECT` PROTOCOL `MALFORMED_ENUM` | close after flush |
| partial frame, then peer disconnects | none | close |
| zero id / non-positive price or quantity | `REJECT` BUSINESS `INVALID_ORDER` | stays open |
| duplicate resting id | `REJECT` BUSINESS `DUPLICATE_ID` | stays open |
| CANCEL / REPLACE id not resting | `ACK` `NOT_FOUND` | stays open |
| `MatchingEngine` throws `std::invalid_argument` unexpectedly | `REJECT` BUSINESS `ENGINE_REJECTED` | stays open |
| `std::bad_alloc` or any other exception | none | close (unchanged Phase 3A fatal path) |

On any protocol error the rest of the receive buffer is discarded and no
further frames are decoded, even though fixed-length frames make the stream
position technically known — conservative about desynchronisation, matching the
Phase 3A treatment of `line_too_long`. Treating a bad `side` enum as a protocol
(close) error rather than a business (open) reject is deliberate: a malformed
enum signals a client encoder that disagrees with the wire contract. It is a
one-line change to relax later.

## Versioning

v1 = `0x01`, one byte at offset 0 of every frame, both directions (responses are
stamped `version = 1`). The server accepts only version 1; anything else is
`REJECT` PROTOCOL `UNSUPPORTED_VERSION` then close. No negotiation, no
capability handshake. A future v2 is a new ADR; the reserved `flags` field and
the disjoint type ranges are the room left for it.

## Annotated hex examples

**`NEW 1 BUY 10050 100`, correlation id 7** (37 bytes):

```
01 01 0000 00000019 00000007   header: v1, NEW, flags 0, len 25, cid 7
0000000000000001               order_id  = 1
0000000000002742               price     = 10050
0000000000000064               quantity  = 100
00                             side      = BUY
```

**Server reply — `ACK` RESTED, correlation id 7** (37 bytes):

```
01 12 0000 00000019 00000007   header: v1, ACK, flags 0, len 25, cid 7
0000000000000001               order_id     = 1
00                             status       = RESTED
0000000000000000               filled_qty   = 0
0000000000000064               resting_qty  = 100
```

**Server reply — one `EXECUTION` then `ACK` FILLED for a crossing `NEW 2 SELL
10050 40`, correlation id 9** (45 + 37 bytes):

```
01 11 0000 00000021 00000009   EXECUTION header: len 33, cid 9
0000000000000001               maker_order_id  = 1
0000000000000002               taker_order_id  = 2
0000000000002742               price           = 10050
0000000000000028               quantity        = 40
01                             aggressor_side  = SELL
01 12 0000 00000019 00000009   ACK header: len 25, cid 9
0000000000000002               order_id     = 2
02                             status       = FILLED
0000000000000028               filled_qty   = 40
0000000000000000               resting_qty  = 0
```

**Protocol `REJECT` for an unsupported version, correlation id 0xAABBCCDD**
(24 bytes):

```
01 13 0000 0000000C AABBCCDD   REJECT header: len 12, cid echoed
0000000000000000               order_id    = 0
40                             reason      = UNSUPPORTED_VERSION
01                             category    = PROTOCOL
0000                           reserved
```

These examples are cross-checked by hand, by `tools/mercury_client.py`, and by
the C++ codec (`backend/gateway/tests/wire_test.cpp` holds the same byte
sequences as hand-written literals).

## Implementation

- `backend/gateway/include/mercury/gateway/wire.hpp` / `src/wire.cpp` — the
  whole codec, standard library only (`<span>`, `<array>`, `<charconv>`,
  `<limits>`), no Asio. Three socket-free steps: `extract_frames()` (running
  byte buffer → `InboundFrame`s + a `FrameError`), `decode_payload()` (one
  payload → `Command`, or `MalformedSide`), `encode_response()` /
  `encode_protocol_reject()` (→ frame bytes).
- `Command` / `Response` (`command.hpp` / `response.hpp`) are unchanged in
  shape and stay wire-format-independent, except `FillLine` gained a
  `Side aggressor` field: the Phase 3A text `FILL` line dropped the aggressor,
  the binary `EXECUTION` frame carries it, and `OrderEntryService` already had
  it in hand from `Execution::aggressor()`.
- `Session` swaps its newline accumulator for `wire::extract_frames` +
  `wire::decode_payload` + `wire::encode_response`; the `line_too_long` path
  becomes the protocol-`REJECT`-then-close path. `TcpServer`, the ownership
  model, the write queue, `ServerConfig` (minus `max_line_bytes`), the shutdown
  path and `OrderEntryService` logic are untouched.
- No new external dependency. `std::span` / `std::byte` are C++20, already the
  project baseline (GCC 13, Clang; both fully support them).

## Rejected alternatives

- **Magic bytes** — a single-purpose order-entry socket, not a multiplexed or
  on-disk format; a mis-connected client fails `version`/`msg_type` on byte 0–1.
  Overhead on every ~20–45 byte frame for negligible safety.
- **8-byte header** (drop `flags`, `correlation_id` → u16) — saves 4 bytes/frame
  but removes the correlation-id headroom and the reserved-bits story; there is
  no latency budget this phase.
- **Explicit `instrument_id` on the wire** — +4 bytes for a field with one legal
  value in 3B; invites routing logic that is out of scope. Multi-instrument is a
  v2 header change.
- **Variable-length `REJECT` detail string** — a `reason_code` enum is the
  binary equivalent of the Phase 3A token; free text is not worth the
  variable-length frame.
- **Bad `side` enum as a business (open) reject** — the stream could resync
  (fixed-length frames), but a bad enum means the client encoder disagrees with
  the contract; close is conservative.
- **A `Framing` / `Codec` policy templated on `Session`** — ADR 0010 flagged it
  as a possible 3B option; still not warranted. Two free functions plus one call
  site is the whole change surface.
- **`memcpy` of a `uint64` into an `int64` for signed decode** — well-defined,
  but the arithmetic reconstruction does not even depend on the C++20
  two's-complement representation guarantee.

## Consequences

- Deleted: `command_parser.{hpp,cpp}`, `framing.{hpp,cpp}`, `response.cpp` (text
  serializer), `command_parser_test.cpp`, `framing_test.cpp`,
  `response_format_test.cpp`. Removed: `ServerConfig::max_line_bytes` and the
  `--max-line` CLI flag.
- Added: `wire.{hpp,cpp}`, `wire_test.cpp`,
  `backend/gateway/tests/support/binary_protocol.hpp` (a hand-rolled,
  codec-independent frame builder/parser for the loopback tests),
  `tools/mercury_client.py`, `tools/README.md`, this ADR.
- The 163 `mercury_core` tests are unchanged and still pass.
  `order_entry_service_test.cpp` is kept (one line changed: it compared
  `Response`s via the deleted `serialize_response`; it now compares the
  values directly).
- No new dependency; the codec is standard-library-only.

## Deliberately deferred

Frame checksums / CRC (TCP already checksums; frames are tiny), sequence numbers
/ replay / heartbeats / idle timeouts, explicit instrument id / multi-instrument
routing, multi-threaded `io_context` / strands / worker pools / lock-free queues
(Phase 3C), TLS, authentication, WebSockets, REST, market-data broadcast,
persistence, UI, compression, any latency work or claim, variable-length wire
fields.
