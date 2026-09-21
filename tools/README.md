# tools/

Developer utilities. Nothing here is built or linked by CMake.

## `mercury_client.py`

A tiny reference client for the Mercury **v1 binary order-entry protocol**
(`docs/decisions/0011-binary-order-entry-protocol.md`). Python 3, standard
library only (`socket`, `struct`, `argparse`).

It encodes and decodes the wire format independently of the C++ codec in
`backend/gateway/` — so a successful round trip is a genuine cross-implementation
check, not a tautology.

```sh
# start the server
./build/backend/gateway/mercury_server --port 9001 --instrument 1

# in another shell
python3 tools/mercury_client.py --port 9001 \
    new 1 buy 10050 100  new 2 sell 10050 40  cancel 1
```

Expected output:

```
-> NEW      cid=1 (25 payload bytes)
   <- ACK       cid=1 order=1 RESTED filled=0 resting=100
-> NEW      cid=2 (25 payload bytes)
   <- EXECUTION cid=2 maker=1 taker=2 price=10050 qty=40 aggressor=SELL
   <- ACK       cid=2 order=2 FILLED filled=40 resting=0
-> CANCEL   cid=3 (8 payload bytes)
   <- ACK       cid=3 order=1 CANCELLED filled=0 resting=0
```

(The second `NEW` fills 40 of order 1's 100, leaving 60 resting; `CANCEL 1` then
removes that remainder.)

Commands:

| Command | Arguments |
| ------- | --------- |
| `new`     | `<order_id> <buy\|sell> <price> <quantity>` |
| `cancel`  | `<order_id>` |
| `replace` | `<order_id> <price> <quantity>` |
