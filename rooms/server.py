"""Room server: the local-play rendezvous for one machine's rooms.

Runs one UDP socket and one thread on 127.0.0.1. It owns room creation
(name + capacity), membership with counts, peer discovery, join/leave, and
the room list. Peers heartbeat with their committed session sequence; when
a peer stops answering it is removed with a clean handoff notice, and when
the removed peer was the session host the earliest remaining member is
elected in its place (generation + 1) so the session can continue.

Session INPUT/STATE/STEP traffic never touches this server; it flows peer to
peer through the session host (see rooms/session.py).

Every limit in rooms/limits.py is enforced before any state changes: bad
framing is dropped silently, bad fields earn an ERROR reply, and neither
leaves a trace in the room state.
"""
import socket
import threading
import time
from dataclasses import dataclass, field

from .limits import Limits
from .wire import (CREATE, DISCOVER, ERROR, HELLO, HOST_CHANGED, JOIN, JOINED,
                   LEAVE, LEFT, LIST, Oversize, PING, PONG, ROOM_INFO, ROOMS,
                   PEER_JOINED, PEER_LEFT, PEERS, WELCOME, WireError,
                   decode, encode, format_addr, need_int, need_str)


@dataclass
class _Peer:
    peer_id: str
    name: str
    addr: tuple
    join_order: int
    last_seen: float = field(default_factory=time.monotonic)
    last_seq: int = 0
    room: str = None


@dataclass
class _Room:
    room_id: str
    name: str
    capacity: int
    host_id: str
    join_order: int
    generation: int = 1
    members: list = field(default_factory=list)   # peer ids in join order


class RoomServer:
    """UDP room directory and membership service."""

    def __init__(self, host='127.0.0.1', port=0, limits=None, heartbeat=0.5, peer_timeout=1.5):
        self.limits = limits or Limits()
        self.heartbeat = heartbeat
        self.peer_timeout = peer_timeout
        self.stats = {'packets': 0, 'malformed': 0, 'oversize': 0, 'unknown': 0,
                      'errors': 0, 'timeout_removals': 0, 'migrations': 0}
        self._peers = {}          # peer_id -> _Peer
        self._rooms = {}          # room_id -> _Room
        self._by_addr = {}        # addr -> peer_id
        self._sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self._sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self._sock.bind((host, port))
        self._sock.settimeout(0.05)
        self.addr = self._sock.getsockname()
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, name='room-server', daemon=True)
        self._thread.start()

    def close(self):
        self._stop.set()
        self._thread.join(timeout=2.0)
        self._sock.close()

    # ---- socket loop -----------------------------------------------------

    def _run(self):
        while not self._stop.is_set():
            try:
                data, src = self._sock.recvfrom(65535)
            except socket.timeout:
                self._reap(time.monotonic())
                continue
            except OSError:
                break
            self._handle(data, src)
            self._reap(time.monotonic())

    def _handle(self, data, src):
        self.stats['packets'] += 1
        try:
            mtype, body = decode(data)
        except Oversize:
            self.stats['oversize'] += 1
            return
        except WireError:
            self.stats['malformed'] += 1
            return
        now = time.monotonic()
        try:
            self._dispatch(mtype, body, src, now)
        except WireError as exc:
            self.stats['errors'] += 1
            self._reply(ERROR, {'code': exc.code, 'detail': str(exc)}, src)

    def _dispatch(self, mtype, body, src, now):
        if mtype == HELLO:
            self._on_hello(body, src)
            return
        peer = self._peers.get(self._by_addr.get(src))
        if peer is None:
            self.stats['unknown'] += 1
            return
        peer.last_seen = now
        if mtype == PING:
            peer.last_seq = need_int(body, 'seq', 0, self.limits.max_seq, default=0)
            self._reply(PONG, {'t': need_int(body, 't', 0, 2**53, default=0),
                               'seq': peer.last_seq}, src)
        elif mtype == CREATE:
            self._on_create(peer, body)
        elif mtype == LIST:
            self._reply(ROOMS, {'rooms': [self._room_info(room) for room in self._rooms.values()]}, src)
        elif mtype == JOIN:
            self._on_join(peer, body)
        elif mtype == LEAVE:
            self._on_leave(peer, body, reason='leave')
        elif mtype == DISCOVER:
            self._on_discover(peer, body)
        else:
            self.stats['unknown'] += 1

    # ---- handlers --------------------------------------------------------

    def _on_hello(self, body, src):
        name = need_str(body, 'name', self.limits.max_name_len, default='peer')
        peer_id = self._by_addr.get(src)
        if peer_id is None:
            if len(self._peers) >= self.limits.max_peers_total:
                self._reply(ERROR, {'code': 'server_full', 'detail': 'peer limit reached'}, src)
                return
            peer_id = f'p{len(self._peers) + 1}'
            while peer_id in self._peers:
                peer_id = f'p{int(peer_id[1:]) + 1}'
            peer = _Peer(peer_id, name, src, join_order=len(self._peers) + 1)
            self._peers[peer_id] = peer
            self._by_addr[src] = peer_id
        else:
            peer = self._peers[peer_id]
        self._reply(WELCOME, {'peer': peer.peer_id, 'name': peer.name}, src)

    def _on_create(self, peer, body):
        name = need_str(body, 'name', self.limits.max_name_len)
        capacity = need_int(body, 'capacity', 1, self.limits.max_peers_per_room)
        if peer.room is not None:
            self._reply(ERROR, {'code': 'in_room', 'detail': 'leave the current room first'}, peer.addr)
            return
        if len(self._rooms) >= self.limits.max_rooms:
            self._reply(ERROR, {'code': 'room_limit', 'detail': 'room limit reached'}, peer.addr)
            return
        room_id = f'r{len(self._rooms) + 1}'
        while room_id in self._rooms:
            room_id = f'r{int(room_id[1:]) + 1}'
        room = _Room(room_id, name, capacity, peer.peer_id, join_order=len(self._rooms) + 1)
        room.members.append(peer.peer_id)
        self._rooms[room_id] = room
        peer.room = room_id
        self._reply(ROOM_INFO, self._joined_info(room, peer), peer.addr)

    def _on_join(self, peer, body):
        room_id = need_str(body, 'room', 16)
        room = self._rooms.get(room_id)
        if room is None:
            self._reply(ERROR, {'code': 'no_room', 'detail': 'unknown room'}, peer.addr)
            return
        if peer.room == room_id:
            self._reply(JOINED, self._joined_info(room, peer), peer.addr)
            return
        if peer.room is not None:
            self._reply(ERROR, {'code': 'in_room', 'detail': 'leave the current room first'}, peer.addr)
            return
        if len(room.members) >= room.capacity:
            self._reply(ERROR, {'code': 'room_full', 'detail': 'room is at capacity'}, peer.addr)
            return
        room.members.append(peer.peer_id)
        peer.room = room_id
        self._reply(JOINED, self._joined_info(room, peer), peer.addr)
        for member_id in room.members:
            if member_id != peer.peer_id:
                self._send(PEER_JOINED, {'room': room_id, 'peer': peer.peer_id,
                                         'name': peer.name, 'addr': format_addr(peer.addr)},
                           self._peers[member_id].addr)

    def _on_leave(self, peer, body, reason):
        room_id = need_str(body, 'room', 16)
        room = self._rooms.get(room_id)
        if room is None or peer.peer_id not in room.members:
            self._reply(ERROR, {'code': 'not_in_room', 'detail': 'not a member'}, peer.addr)
            return
        self._reply(LEFT, {'room': room_id}, peer.addr)
        self._drop_from_room(peer, room, reason)

    def _on_discover(self, peer, body):
        room_id = need_str(body, 'room', 16)
        room = self._rooms.get(room_id)
        if room is None:
            self._reply(ERROR, {'code': 'no_room', 'detail': 'unknown room'}, peer.addr)
            return
        self._reply(PEERS, {'room': room_id, 'peers': self._peer_list(room)}, peer.addr)

    # ---- membership bookkeeping ------------------------------------------

    def _drop_from_room(self, peer, room, reason):
        handoff = {'last_seq': peer.last_seq, 'generation': room.generation}
        room.members.remove(peer.peer_id)
        peer.room = None
        for member_id in room.members:
            self._send(PEER_LEFT, {'room': room.room_id, 'peer': peer.peer_id,
                                   'reason': reason, 'handoff': handoff},
                       self._peers[member_id].addr)
        if not room.members:
            del self._rooms[room.room_id]
            return
        if room.host_id == peer.peer_id:
            room.host_id = room.members[0]
            room.generation += 1
            self.stats['migrations'] += 1
            host = self._peers[room.host_id]
            for member_id in room.members:
                self._send(HOST_CHANGED, {'room': room.room_id, 'host': host.peer_id,
                                          'addr': format_addr(host.addr),
                                          'generation': room.generation,
                                          'last_seq': host.last_seq},
                           self._peers[member_id].addr)

    def _reap(self, now):
        for peer in list(self._peers.values()):
            if now - peer.last_seen > self.peer_timeout:
                self.stats['timeout_removals'] += 1
                room = self._rooms.get(peer.room) if peer.room else None
                if room is not None:
                    self._drop_from_room(peer, room, reason='timeout')
                del self._peers[peer.peer_id]
                self._by_addr.pop(peer.addr, None)

    # ---- replies ----------------------------------------------------------

    def _room_info(self, room):
        return {'room': room.room_id, 'name': room.name, 'capacity': room.capacity,
                'count': len(room.members), 'host': room.host_id,
                'generation': room.generation}

    def _peer_list(self, room):
        out = []
        for member_id in room.members:
            member = self._peers[member_id]
            out.append({'peer': member.peer_id, 'name': member.name,
                        'addr': format_addr(member.addr),
                        'host': member.peer_id == room.host_id})
        return out

    def _joined_info(self, room, peer):
        info = self._room_info(room)
        info['peers'] = self._peer_list(room)
        return info

    def _reply(self, mtype, body, addr):
        self._send(mtype, body, addr)

    def _send(self, mtype, body, addr):
        try:
            self._sock.sendto(encode(mtype, body), addr)
        except (OSError, WireError):
            pass
