#!/usr/bin/env python3
"""Minimal reference client for the Mercury v1 binary order-entry protocol.

Standard library only. This is an independent implementation of the wire format
in docs/decisions/0011-binary-order-entry-protocol.md - it shares no code with
the C++ codec and is used as a cross-implementation check.

Usage:
    python3 tools/mercury_client.py [--host H] [--port P] CMD [CMD ...]

    CMD is one of:
        new  <order_id> <buy|sell> <price> <quantity>
        cancel  <order_id>
        replace <order_id> <price> <quantity>

Each command is sent as one frame with an auto-incrementing correlation id; the
client then reads frames until the terminal ACK/REJECT for that request and
prints every frame it sees.

Example:
    python3 tools/mercury_client.py --port 9001 \\
        new 1 buy 10050 100  new 2 sell 10050 40  cancel 1
"""

import argparse
import socket
import struct
import sys

VERSION = 0x01
HEADER = struct.Struct(">BBHII")  # version, type, flags, payload_len, correlation_id
HEADER_SIZE = 12

# message type codes
T_NEW, T_CANCEL, T_REPLACE = 0x01, 0x02, 0x03
T_EXECUTION, T_ACK, T_REJECT = 0x11, 0x12, 0x13

TYPE_NAME = {
    T_NEW: "NEW", T_CANCEL: "CANCEL", T_REPLACE: "REPLACE",
    T_EXECUTION: "EXECUTION", T_ACK: "ACK", T_REJECT: "REJECT",
}
ACK_STATUS = {0: "RESTED", 1: "PARTIALLY_FILLED", 2: "FILLED", 3: "CANCELLED", 4: "NOT_FOUND"}
REJECT_CATEGORY = {0: "BUSINESS", 1: "PROTOCOL"}
REJECT_REASON = {
    0x01: "INVALID_ORDER", 0x02: "DUPLICATE_ID", 0x03: "ENGINE_REJECTED",
    0x40: "UNSUPPORTED_VERSION", 0x41: "UNKNOWN_MSG_TYPE", 0x42: "BAD_PAYLOAD_LENGTH",
    0x43: "FRAME_TOO_LARGE", 0x44: "MALFORMED_ENUM", 0x45: "BAD_FLAGS",
}
SIDE = {"buy": 0, "sell": 1}


def encode_frame(msg_type, correlation_id, payload):
    return HEADER.pack(VERSION, msg_type, 0, len(payload), correlation_id) + payload


def encode_new(order_id, side, price, quantity):
    return struct.pack(">QqqB", order_id, price, quantity, SIDE[side])


def encode_cancel(order_id):
    return struct.pack(">Q", order_id)


def encode_replace(order_id, price, quantity):
    return struct.pack(">Qqq", order_id, price, quantity)


def recv_exact(sock, n):
    buf = b""
    while len(buf) < n:
        chunk = sock.recv(n - len(buf))
        if not chunk:
            raise ConnectionError("peer closed while %d/%d bytes read" % (len(buf), n))
        buf += chunk
    return buf


def read_frame(sock):
    header = recv_exact(sock, HEADER_SIZE)
    version, msg_type, flags, payload_len, correlation_id = HEADER.unpack(header)
    payload = recv_exact(sock, payload_len) if payload_len else b""
    return version, msg_type, flags, correlation_id, payload


def describe(msg_type, correlation_id, payload):
    name = TYPE_NAME.get(msg_type, "0x%02x" % msg_type)
    if msg_type == T_ACK:
        order_id, status, filled, resting = struct.unpack(">QBqq", payload)
        return "ACK       cid=%d order=%d %s filled=%d resting=%d" % (
            correlation_id, order_id, ACK_STATUS.get(status, status), filled, resting)
    if msg_type == T_REJECT:
        order_id, reason, category, _reserved = struct.unpack(">QBBH", payload)
        return "REJECT    cid=%d order=%d %s/%s" % (
            correlation_id, order_id, REJECT_CATEGORY.get(category, category),
            REJECT_REASON.get(reason, "0x%02x" % reason))
    if msg_type == T_EXECUTION:
        maker, taker, price, qty, aggressor = struct.unpack(">QQqqB", payload)
        return "EXECUTION cid=%d maker=%d taker=%d price=%d qty=%d aggressor=%s" % (
            correlation_id, maker, taker, price, qty, "BUY" if aggressor == 0 else "SELL")
    return "%s cid=%d payload=%s" % (name, correlation_id, payload.hex())


def parse_commands(tokens):
    """Turn the CLI token stream into (msg_type, payload) frames."""
    frames = []
    i = 0
    while i < len(tokens):
        verb = tokens[i].lower()
        if verb == "new":
            oid, side, price, qty = tokens[i + 1:i + 5]
            frames.append((T_NEW, encode_new(int(oid), side.lower(), int(price), int(qty))))
            i += 5
        elif verb == "cancel":
            frames.append((T_CANCEL, encode_cancel(int(tokens[i + 1]))))
            i += 2
        elif verb == "replace":
            oid, price, qty = tokens[i + 1:i + 4]
            frames.append((T_REPLACE, encode_replace(int(oid), int(price), int(qty))))
            i += 4
        else:
            raise SystemExit("unknown command: %r" % tokens[i])
    return frames


def main(argv):
    parser = argparse.ArgumentParser(description="Mercury v1 binary order-entry client")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=9001)
    parser.add_argument("commands", nargs=argparse.REMAINDER)
    args = parser.parse_args(argv)

    if not args.commands:
        parser.error("give at least one command (new/cancel/replace)")

    frames = parse_commands(args.commands)

    with socket.create_connection((args.host, args.port)) as sock:
        for correlation_id, (msg_type, payload) in enumerate(frames, start=1):
            sock.sendall(encode_frame(msg_type, correlation_id, payload))
            print("-> %-8s cid=%d (%d payload bytes)" % (
                TYPE_NAME[msg_type], correlation_id, len(payload)))
            while True:
                version, rtype, flags, rcid, rpayload = read_frame(sock)
                if version != VERSION:
                    raise SystemExit("server spoke version 0x%02x, expected 0x01" % version)
                print("   <- " + describe(rtype, rcid, rpayload))
                if rtype in (T_ACK, T_REJECT):
                    break
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
