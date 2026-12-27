# SAM router interoperability (issue #330)

Follow-up to `SAM_REGRESSIONS.md` (#364), which left the router-specific
symptoms open.

## What was wrong

| Symptom in #330 | Cause | Change |
| --- | --- | --- |
| Java I2P: the SAM tunnel closes a few minutes after creation | The client offers SAM 3.3. For 3.2 and later, Java I2P sends `PING` after 3 minutes without input on the control socket and ends the session with `PONG timeout` 3 minutes later (`READ_TIMEOUT` in `SAMv3Handler.java`). Nothing read the control socket after `SESSION CREATE`. | `SamClient` keeps a control thread for the lifetime of the session and answers `PING`. |
| i2pd: `Identity: Buffer length 45 is too small`, nothing is sent | i2pd before 2.59 only accepts a base64 destination in the UDP header. It decodes `<52 characters>.b32.i2p` as base64, which gives 45 bytes, and drops the datagram. | `SamClient` resolves `.i2p` names with `NAMING LOOKUP` first and caches the result. Each lookup has its own connection: i2pd handles only the first of several commands that are waiting on a connection and drops the rest. |
| i2pd: datagrams are not received | i2pd forwards datagrams as `$destination\n$payload`. It never adds `FROM_PORT`, not even in 3.0.0, but `datagram_parse()` required it. | The ports are optional and exposed as `from_port`/`to_port`. |
| i2pd: `SAM: Read error: End of file` on exit | Closing the control socket is how a client ends its SAM session. | None, this is harmless. |

If the router cannot find the peer yet, `datagram_send()` looks it up again
every 20 seconds and throws after 200 seconds. Peer B no longer has to be running
first: starting it within a minute of A is enough. The time is that long because
Java I2P stops searching for an address for up to two minutes after three
failures, even if the peer is online by then. `neroshopd` tries once per query,
because one offline peer must not hold up the others. This does not help if B was
stopped within the last ten minutes, see below.

## Restarting one side

Start B first, then A. If B is restarted, restart A as well.

If B is restarted while A keeps running, A's datagrams get lost for about nine
minutes (Java I2P 2.14.1 and 2.10.0, i2pd 3.0.0). A's router keeps B's old lease
set until it expires and does not look for a new one when sending fails. This is
the same with the client from before this change. Looking the name up again before
every datagram or closing the session properly on exit made no difference.

Datagrams get through again within seconds if A is restarted too. On Java I2P it is
also enough if B sends something to A first, because that carries the new lease set.

Do not start A first if B was stopped a moment ago. A still finds the old lease set,
so a program that sends only one datagram has to be started again.

With i2pd 2.56.0, wait ten seconds before starting a program again. After three
seconds the router answered `RESULT=OK`, but the new session never received anything.

Messages that do not mean the session timed out:

- `DUPLICATED_DEST` or `DUPLICATED_ID`: the router has not cleaned up yet after a
  client that was just stopped. i2pd 3.0.0 answered this when a client was started
  again 3 seconds later. `session_create()` tries again for about 12 seconds. If it
  still fails, another program is using the same `i2p.key` or session ID.
- `The I2P router closed the SAM session`: the router was stopped or restarted.
  There is no automatic reconnect, restart the program.

`neroshopd` built and parsed datagrams itself in `node.cpp`. It now goes
through `SamClient`, so it gets the same fixes.

## Offline tests

```sh
python3 tests/sam_control_regression.py
python3 tests/sam_client_regression.py
```

TCP port 7656 and UDP port 7655 must be free. The router is scripted, no I2P
network is used.

## Testing with real routers

`sam_router_peer.cpp` only needs OpenSSL:

```sh
g++ -std=c++17 -pthread -Isrc/core/network src/core/network/sam_client.cpp tests/sam_router_peer.cpp -lcrypto -o sam_router_peer
mkdir -p /tmp/a /tmp/b
(cd /tmp/a && /path/to/sam_router_peer)                       # prints "RESULT ready <address>"
(cd /tmp/b && /path/to/sam_router_peer <address> 1200)        # 20 minutes idle between two rounds
```

Every payload contains `\0` and `\n` bytes and has to come back unchanged from
the expected address. The exit status is 0 if both rounds succeeded. Append
`9000` to the second command if a router runs on macOS, which does not let it
forward larger datagrams.
