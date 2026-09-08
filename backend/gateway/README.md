# Mercury gateway (Phase 3A)

A minimal TCP **order-entry gateway** in front of `MatchingEngine`. Phase 3A is
about the networking architecture — session lifecycle, message boundaries,
error handling, shutdown — not about a wire protocol. The command format here
is **temporary and disposable**; Phase 3B replaces it with the real compact
binary protocol. See `docs/decisions/0010-tcp-order-entry-gateway.md`.

## Targets

| Target | Layer | Depends on |
|---|---|---|
| `mercury_order_entry` | application: `Command` / `Response`, text codec, `OrderEntryService` | `mercury::core` only — **no Asio** |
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
`--max-line N` (default 512), `--max-queue N` (default 1048576),
`--max-sessions N` (default 256), `--quiet`.

`SIGINT` / `SIGTERM` shuts down gracefully: the acceptor and every live session
are closed, in-flight responses are flushed, `io_context::run()` returns.

## Exercise it manually

```sh
printf 'NEW 1 BUY 10050 100\nNEW 2 SELL 10050 40\nREPLACE 1 10050 30\nCANCEL 1\n' \
  | nc 127.0.0.1 9001
```

```
OK NEW 1 RESTING 100
FILL 1 2 10050 40
OK NEW 2 FILLED 40
OK REPLACE 1 REPLACED RESTING 30
OK CANCEL 1 CANCELLED
```

## The temporary protocol

One command per line, `\n`-terminated (`\r\n` tolerated), space-separated.
Integers are base-10, unsigned, no `+`.

```
NEW     <order-id> <BUY|SELL> <price> <quantity>
CANCEL  <order-id>
REPLACE <order-id> <price> <quantity>
```

Responses — each line `\n`-terminated; any `FILL` lines come before the `OK`
line for that command:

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

`ERR` reason tokens: `empty_line`, `unknown_verb`, `wrong_arity`,
`not_an_integer`, `integer_out_of_range`, `bad_side` (parser); `invalid_order`
(a domain type rejected the value), `duplicate_id` (id already resting),
`line_too_long` (connection then closes).

The instrument is implicit — the engine handles one instrument, so the wire
grammar cannot name another.

## Semantics that carry over from the engine unchanged

Matching runs on a single-threaded `io_context`, so it is serialized across all
connections. FIFO time priority, maker-price execution, cancel/replace
semantics, duplicate-id rejection and determinism are entirely
`MatchingEngine`'s (the gateway adds no matching logic). A `CANCEL` / `REPLACE`
for an unknown id is `NOTFOUND`, not an error.

## Tests

`mercury_gateway_tests` (run via `ctest`):

- `command_parser_test` — the text grammar, in isolation.
- `framing_test` — `extract_lines`: fragments, several-per-buffer, `\r\n`,
  overflow.
- `response_format_test` — `serialize_response` output.
- `order_entry_service_test` — the adapter against a real `MatchingEngine`,
  plus a determinism check and a differential check against a bare engine.
- `server_loopback_test` — the real server over an ephemeral loopback port:
  sequential/pipelined/fragmented commands, malformed input, over-long lines,
  disconnect/reconnect, clean shutdown, multiple clients.

Loopback tests use ephemeral ports and blocking-client round trips for
synchronisation — no sleeps.
