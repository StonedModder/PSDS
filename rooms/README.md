# rooms/ — PSDS local play and rooms

UDP room protocol and session state for local play, tested with two or
three real peer threads on 127.0.0.1 sockets (`tests/rooms/`, run with
`make -C tests/rooms -f Makefile.rooms run`).

## Wire format

One UDP datagram is one message:

| offset | size | field |
| --- | --- | --- |
| 0 | 4 | magic `PSDR` |
| 4 | 1 | version (1) |
| 5 | 1 | message type |
| 6 | 2 | body length in bytes (uint16 big-endian) |
| 8 | n | body: one UTF-8 JSON object |

Cap: 1200 bytes per datagram (`wire.MAX_DATAGRAM`). Rejection is
whole-packet: bad magic, version, unknown type, a length field that
disagrees with the datagram, a body that is not a UTF-8 JSON object (NaN and
Infinity included), or a datagram over the cap is dropped with no reply and
no state change. A well-framed message with a missing, mistyped or
over-length field gets an `ERROR` reply (`code`: `bad_field`, `oversize`,
`no_room`, `room_full`, `room_limit`, `server_full`, `in_room`,
`not_in_room`) and again changes no state.

### Message catalogue

Client → server: `HELLO {name}`, `CREATE {name, capacity}`, `LIST {}`,
`JOIN {room}`, `LEAVE {room}`, `PING {t, seq}`, `DISCOVER {room}`.

Server → client: `WELCOME {peer, name}`, `ROOM_INFO` / `JOINED` (room,
name, capacity, count, host, generation, peers[{peer, name, addr, host}]),
`ROOMS {rooms}`, `LEFT {room}`, `PONG {t, seq}`, `PEERS {room, peers}`,
`ERROR {code, detail}`.

Server notices: `PEER_JOINED`, `PEER_LEFT {peer, reason: leave|timeout,
handoff: {last_seq, generation}}`, `HOST_CHANGED {host, addr, generation,
last_seq}`, `ROOM_CLOSED`.

Session traffic (peer ↔ peer, through the session host peer): `INPUT {room,
seq, data}`, `STATE {room, seq, from, hash}`, `STEP {room, seq, generation,
mode, inputs: [[peer, data]], members, substituted}`.

Sequence numbers are per-session frame numbers starting at 1. Peers
heartbeat `PING` with their committed frame so the server can hand a dropped
peer off cleanly (`handoff.last_seq`) and elect a new session host.

## Roles

* `RoomServer` (rooms/server.py): room creation (name + capacity), room list
  with counts, membership, peer discovery, join/leave, liveness reaping and
  host election. Never sees session frames.
* `Session` (rooms/session.py): the frame machine. The session host peer
  collects `INPUT` frames and broadcasts `STEP` bundles; every peer applies
  only complete, next-in-line bundles, so all sides compute identical state
  frames (`sha256` chain) and exchange them per sequence number as `STATE`.
* `Peer` (rooms/peer.py): one socket + one thread per player.

## Session modes

* **lockstep** — the host emits frame N only when every active member's
  input for N has arrived: both sides step only when both inputs for that
  frame arrived, and a missing input stalls until it arrives or its sender
  drops (clean handoff completes the frame without it).
* **lag** — a capture made while the simulation is at frame L is tagged for
  frame L + 1 + `input_delay` and applies exactly there. Frames also advance
  on a deadline; a missing input is substituted with that member's last
  known input, recorded in the bundle, so both sides apply the identical
  bundle and a late peer never stalls the room. Late inputs are counted and
  dropped; history is never rewritten.

## Host migration

Every member sees every STEP bundle, so any member can resume the host role
from its own committed frame. When the host leaves or dies (heartbeat
timeout), the server elects the earliest remaining member (`HOST_CHANGED`,
generation + 1); the new host re-collects its own pending inputs and members
re-send theirs, and the session continues past the point of death.

## What cross-network play would still need

* The `RoomServer` is a single rendezvous on one machine: internet play
  needs a directory service with authentication, or distributed discovery.
* No NAT traversal (STUN/ICE/relay), no MTU discovery beyond the 1200-byte
  cap, no encryption or authentication of peers, no replay protection.
* Loopback is assumed lossless and mostly ordered; there is no
  retransmission, ack, or congestion control — `STEP`/`STATE` are fire and
  forget and a lost bundle strands a member until migration or restart.
* No host-migration consensus: survivors can disagree about the last
  committed frame for one bundle in flight (they resync at the next
  generation boundary); no anti-cheat or input validation beyond size caps.
* No rate limiting per peer beyond message/field caps, no keepalive for the
  room itself, no version negotiation beyond a hard version byte.
