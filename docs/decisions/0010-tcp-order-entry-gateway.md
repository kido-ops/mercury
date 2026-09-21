# 0010 — TCP order-entry gateway (Phase 3A)

- **Status:** accepted (networking architecture); the temporary text protocol it
  defines was **superseded by ADR 0011** (Phase 3B, 2026-09-08)
- **Date:** 2026-09-07
- **Phase:** 3A

> **Phase 3B note.** The networking architecture in this record — two libraries,
> single-threaded `io_context`, `shared_ptr`/`weak_ptr` session ownership,
> bounded write queue and session count, graceful shutdown, `OrderEntryService`
> as the sole engine caller — is current and unchanged. The **line-oriented text
> command format** described below is gone: ADR 0011 replaced it with the v1
> compact binary protocol and Phase 3B deleted the text parser, newline framing,
> text serializer, their tests, and the `--max-line` / `max_line_bytes` knob.
> Where this document says "text", "line", `parse_command`, `serialize_response`,
> `extract_lines` or `ERR ...`, read `wire::decode_payload`,
> `wire::encode_response`, `wire::extract_frames` and the binary `REJECT` frame.

## Context

Through Phase 2C the matching core is complete and heavily tested (163 tests),
but it has no I/O: the only way to drive `MatchingEngine` is to call it from a
test or a benchmark in the same process. Phase 3 turns Mercury into a
network-accessible service. Phase 3A is the networking *architecture* step —
connection/session lifecycle, message boundaries, error handling, and the
integration seam with the engine — using a deliberately trivial, throwaway
command format so the transport can be exercised end to end. Phase 3B replaces
that format with the real compact binary protocol; Phase 3C introduces
concurrency. Neither is in scope here.

The hard constraint (CLAUDE.md, `docs/architecture.md`, ADR 0001) is unchanged:
**the matching engine must not acquire socket, Asio, or protocol concerns.**
`mercury_core` gains no dependency in this phase.

## Decisions

### Layering: two new libraries, boundary enforced by the linker

```
mercury_server  (executable: argv, io_context, signal handling, wiring)
      |
      v
mercury_gateway        transport layer - TcpServer (Asio acceptor) + Session
      |   depends on mercury::order_entry + mercury::asio
      v
mercury_order_entry    application layer - Command / Response value types, the
      |   temporary text codec (parser + framing + serializer), and
      |   OrderEntryService (the only caller of MatchingEngine).
      |   Depends on mercury::core ONLY.
      v
mercury_core           MatchingEngine - UNCHANGED
```

`mercury_order_entry` does not link Asio and cannot include it. "The application
layer has no socket concerns" is therefore a link-time fact, not a convention.
The socket-free tests (parser, framing, adapter, differential) build against
`mercury_order_entry` alone.

### Asio: standalone Asio via FetchContent, not Boost.Asio

`backend/gateway/cmake/asio.cmake` fetches `chriskohlhoff/asio` at the pinned
tag `asio-1-38-2` and exposes it as an `INTERFACE` target `mercury::asio`
(`ASIO_STANDALONE`, `ASIO_NO_DEPRECATED`, include dir attached `SYSTEM`,
`Threads::Threads` linked). Only `mercury_gateway`, `mercury_server` and
`mercury_gateway_tests` depend on it.

The design brief asked to prefer Boost.Asio unless repository/tooling evidence
gives a strong reason otherwise. It does:

| Option | Pinned/reproducible | CI cost | Fits the repo | Verdict |
|---|---|---|---|---|
| **Standalone Asio, FetchContent, pinned tag** | yes — identical mechanism to GoogleTest / Google Benchmark | small header-only checkout | yes — ADR 0001's "no submodule or package-manager dependency" | **chosen** |
| Boost.Asio via system `find_package(Boost)` + apt in CI | version drifts across machines / images; not pinned in tree | small | no — introduces a system/package-manager dependency the project has deliberately avoided | rejected |
| Boost.Asio via FetchContent of the Boost superproject | yes | large — pulls Boost + Asio's submodule cone on every clean configure | disproportionate for one header-only library | rejected for 3A |

Phase 3A needs exactly one header-only networking library and no other Boost
component. Standalone Asio provides the identical programming model
(`io_context`, `ip::tcp::acceptor`, `ip::tcp::socket`, `async_read_some`,
`async_write`, `signal_set`). The gateway includes Asio only through
`mercury/gateway/asio.hpp`, which aliases `namespace mercury::gateway::net =
::asio;`. Moving to Boost.Asio later (e.g. for Boost.Beast / WebSockets) is a
change to that one `.cmake` file and that one alias — no `.cpp` outside the
transport layer names `asio::`.

### The Phase-3A command format is line-oriented text, and disposable

One command per line, `\n`-terminated (`\r\n` tolerated), space-separated
tokens:

```
NEW     <order-id> <BUY|SELL> <price> <quantity>
CANCEL  <order-id>
REPLACE <order-id> <price> <quantity>
```

Responses (each line `\n`-terminated; `FILL` lines precede the `OK` line for
that command):

```
FILL <maker-id> <taker-id> <price> <qty>
OK NEW     <id> RESTING <qty>
OK NEW     <id> FILLED  <qty>
OK NEW     <id> PARTIAL <filled> RESTING <rem>
OK CANCEL  <id> CANCELLED | NOTFOUND
OK REPLACE <id> NOTFOUND
OK REPLACE <id> REPLACED (RESTING <rem> | FILLED <filled> | PARTIAL <filled> RESTING <rem>)
ERR <reason-token> [detail]
```

Deliberate properties: feature-frozen (three verbs, fixed arity), unversioned,
no extension points, instrument implicit (the engine is single-instrument, so a
foreign instrument is not expressible on the wire). Every gateway header
carries a "TEMPORARY (Phase 3A)" banner. The Phase 3B ADR is required to delete
this format.

> **Done: ADR 0011.** This text format, its parser, framing, serializer and
> tests were removed in Phase 3B and replaced by the v1 binary protocol. The
> "instrument implicit" decision was kept.

Integer fields are parsed for *syntax* only (base-10, no sign, fits the target
width). Domain validity — non-zero id, strictly positive price/quantity — is
enforced by `OrderId` / `Price` / `Quantity` construction inside
`OrderEntryService`, which is the "order ingestion boundary" `mercury/types.hpp`
already anticipates.

### How Phase 3B replaces the codec without touching TCP / session / app

> **Done: ADR 0011.** It played out as predicted. `parse_command` →
> `wire::decode_payload`, `serialize_response` → `wire::encode_response`,
> `extract_lines` → `wire::extract_frames` (one call site in
> `Session::handle_input`). `Command` / `Response` kept their shapes (`FillLine`
> gained one domain field, `aggressor`). `TcpServer`, `OrderEntryService`,
> ownership, write queue and shutdown were untouched. The `Framing` policy
> template was again considered and again rejected.

Only three things know the wire format, all small:

1. `parse_command(std::string_view) -> ParseResult` — free function in
   `mercury_order_entry`.
2. `serialize_response(const Response&) -> std::string` — free function in
   `mercury_order_entry`.
3. `extract_lines(std::string& buffer, std::size_t max)` — the framing step,
   one call site in `Session::handle_input`.

`Command` and `Response` are plain structs with no Asio and no wire-format
assumptions. Phase 3B adds binary `parse_command` / `serialize_response`
overloads over the *same* structs and swaps `extract_lines` for a
length-prefixed frame extractor of the same shape (in: byte buffer; out:
complete messages + a status). `TcpServer`, `OrderEntryService`,
`ServerConfig`, the ownership model, the write queue, the shutdown path and
test layers A/C are untouched. A `Framing` policy templated on `Session` was
considered and rejected as over-engineering for a disposable text format;
Phase 3B may introduce it if the binary path wants a cleaner seam.

### Application boundary: `OrderEntryService`

```cpp
class OrderEntryService {
  explicit OrderEntryService(MatchingEngine& engine) noexcept; // borrows
  Response apply(const Command& command);
};
```

`apply` is the *only* code that calls `MatchingEngine`. It calls exactly
`process()` / `cancel()` / `replace()` and reads `engine.book().contains()` for
a precise `duplicate_id` pre-check; it never touches `OrderBook` internals and
adds no matching logic. The resting/partial/filled classification is derived
arithmetically (`resting = ordered − filled`), so no post-call book walk is
needed for any of NEW / CANCEL / REPLACE.

Error separation:

- **Expected, per-command domain error** — bad syntax, `Price{0}` etc.,
  `MatchingEngine::process`'s documented `std::invalid_argument` (wrong
  instrument, duplicate resting id): converted to an `ErrorResponse`
  (`ERR ...` line). The connection stays open. The engine is unchanged (these
  fail at or before ingestion).
- **Unexpected / fatal** — `std::bad_alloc` (e.g. mid-match, per ADR 0004) or
  any other exception: **not** caught by `apply`. It propagates to the
  `Session` completion handler, which logs it and closes *that* connection.
  It is never rendered as ordinary client input.

### Ownership / lifetime

`main` (or a test fixture) owns everything by value, and declaration order is
the lifetime contract:

```
io_context  ->  MatchingEngine  ->  OrderEntryService  ->  TcpServer  ->  signal_set
(destroyed last)                                          (destroyed first of these)
```

- `MatchingEngine`, `OrderEntryService`: borrowed by reference below; they
  outlive `io_context::run()` by construction.
- `TcpServer`: owns the `acceptor`, holds `io_context&` / `OrderEntryService&`
  / `ServerConfig` (by value). Its accept handler captures a bare `this`,
  which is safe because the server is destroyed only after `run()` returns.
- `Session`: `std::make_shared`, `std::enable_shared_from_this`. Every
  completion handler captures `self = shared_from_this()`, so a session lives
  exactly as long as an async op is outstanding against it. `TcpServer` keeps
  only `std::weak_ptr<Session>`; the registry is pruned (expired entries
  erased) on every accept and on shutdown, so it cannot grow without bound.
- **Clean shutdown**: `signal_set` (SIGINT/SIGTERM) → `TcpServer::stop()` →
  `acceptor.close()` + `Session::stop()` on every live session. Outstanding
  `async_*` complete with `operation_aborted`; handlers see the closed flag
  and do not re-arm; the last `shared_ptr` drops and `~Session` closes the
  socket. With no work left, `run()` returns and destructors unwind in
  reverse declaration order. No `io_context::stop()` — work drains, it is not
  severed.

### Concurrency: none (single-threaded io_context)

One thread runs `io_context::run()`. No strand, no lock. Multiple clients are
served through asynchronous sessions, but every `OrderEntryService::apply`
runs to completion on that one thread before the next handler, so **matching
is serialized**. Worker pools, per-session strands, sharded books and
lock-free queues are Phase 3C.

### Backpressure / writes

Per-session `std::deque<std::string>` write queue with a `writing_` flag: at
most one `asio::async_write` (a composed, all-or-error op) is outstanding per
socket, so responses never interleave and FIFO order is preserved. Total
queued bytes are capped at `ServerConfig::max_write_queue_bytes` (default
1 MiB); a client that stops reading is closed ("slow consumer") rather than
buffered without limit. The read side keeps only one `async_read_some`
outstanding and does not issue the next read until the current bytes are
framed, parsed, dispatched and enqueued, which throttles a single connection
naturally.

### Limits / defensive bounds (`ServerConfig`)

| Field | Default | Purpose |
|---|---|---|
| `max_line_bytes` | 512 | longest command line, delimiter included; a longer line, or `>= 512` buffered bytes with no `\n`, is `ERR line_too_long` then close |
| `max_write_queue_bytes` | 1 MiB | per-connection response backlog cap |
| `max_sessions` | 256 | further connections get `ERR too_many_sessions` and are closed |

An over-long line is a *transport* failure (the stream cannot be
resynchronised — we do not know where the next command starts), so the
connection is closed after the error line is flushed. A malformed but
bounded line is an *application* error and the connection stays open.

## Rejected alternatives

- **Boost.Asio** — see the table above. Rejected on the repo's
  pinned-in-tree, no-package-manager dependency policy; standalone Asio is the
  same programming model at a fraction of the fetch/build cost, behind a
  one-line namespace alias for a later swap.
- **One combined `mercury_gateway` library** — rejected: a separate
  `mercury_order_entry` with no Asio link makes "the application layer has no
  socket concerns" a compile/link fact rather than a review rule, and gives
  the socket-free tests a target to build against.
- **A `Framing` / `Codec` policy templated on `Session` now** — rejected as
  premature for a disposable text format; two free functions plus one framing
  call site is a small enough 3B change surface. Noted as a 3B option.
- **Folding the gateway tests into `mercury_core_tests`** — rejected: keeps
  Asio out of the core test binary's link.
- **`io_context::stop()` for shutdown** — rejected in favour of closing the
  acceptor and sessions and letting `run()` drain, so in-flight responses are
  flushed.
- **Multi-threaded `io_context` / worker pool** — Phase 3C, explicitly out of
  scope.

## Consequences

- New dependency: standalone Asio (`asio-1-38-2`), pinned via FetchContent,
  header-only, attached only to the networking targets.
- New option `MERCURY_BUILD_GATEWAY` (default `ON`). `backend/gateway` is
  added after `backend/tests` so `mercury_gateway_tests` can reuse the fetched
  GoogleTest targets and `backend/tests/support/book_testing.*`.
- New targets: `mercury_order_entry`, `mercury_gateway`, `mercury_server`,
  `mercury_gateway_tests`. `mercury_core`, `mercury_core_tests` and the
  benchmarks gain nothing.
- `.clang-tidy` `HeaderFilterRegex` extended to the gateway include/src trees.
- 64 new tests (`command_parser` 20, `framing` 11, `response_format` 8,
  `order_entry_service` 18, `server_loopback` 7 — see the report); the 163
  core tests are unchanged and still pass, under normal and ASan+UBSan builds.
- The temporary text protocol is a maintenance liability by design and must be
  removed in Phase 3B.

## Deliberately deferred

- **Phase 3B**: the compact binary protocol; length-prefixed framing; deletion
  of the text codec.
- **Phase 3C**: worker pools, per-session strands, multi-threaded matching,
  sharded books, lock-free queues.
- **Out of scope entirely for Phase 3**: WebSockets, market-data publisher,
  UI, PostgreSQL, WAL/snapshots, authentication, TLS, custom allocators,
  kernel-bypass / io_uring, idle-connection timeouts, read deadlines, any
  gateway latency optimisation (no benchmark, no claims).
