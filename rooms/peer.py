"""Room peer: one UDP socket and one thread, driving rooms and sessions.

The peer talks to a RoomServer for rooms, membership and discovery, and to
the session host peer for game frames (see rooms/session.py). Heartbeats
carry the peer's committed session sequence so the server can hand off a
dropped peer cleanly and elect a new session host when needed.
"""
import queue
import socket
import threading
import time

from .limits import Limits
from .session import Session
from .wire import (CREATE, DISCOVER, ERROR, HELLO, HOST_CHANGED, INPUT, JOIN,
                   JOINED, LEAVE, LEFT, LIST, PING, PONG, PEER_JOINED, PEER_LEFT,
                   PEERS, ROOM_INFO, ROOMS, STATE, STEP, WELCOME, WireError,
                   decode, encode, parse_addr, type_name)


class RoomError(Exception):
    """The server answered ERROR."""
    def __init__(self, code, detail=''):
        super().__init__(f'{code}: {detail}')
        self.code = code
        self.detail = detail


class Peer:
    """Client side of the room protocol."""

    def __init__(self, name, server_addr, limits=None, heartbeat=0.5, request_timeout=3.0):
        self.name = name
        self.limits = limits or Limits()
        self.server_addr = tuple(server_addr)
        self.heartbeat = heartbeat
        self.request_timeout = request_timeout
        self.peer_id = None
        self.room = None
        self.session = None
        self.notices = []                     # every notice body, in arrival order
        self._members = {}                    # peer_id -> (host, port) in the current room
        self._host_id = None
        self._generation = 1
        self._lock = threading.RLock()
        self._pending = None                  # (expect, Event, box) request in flight
        self._events = queue.Queue()
        self._sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self._sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self._sock.bind(('127.0.0.1', 0))
        self._sock.settimeout(0.02)
        self.addr = self._sock.getsockname()
        self._last_ping = 0.0
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._run, name=f'peer-{name}', daemon=True)
        self._thread.start()

    def close(self):
        if not self._stop.is_set() and self.room is not None:
            try:
                self.leave()
            except (RoomError, TimeoutError, OSError):
                pass
        self._stop.set()
        self._thread.join(timeout=2.0)
        self._sock.close()

    def kill(self):
        """Drop off the network without saying goodbye: a crashed peer."""
        self._stop.set()
        self._thread.join(timeout=2.0)
        self._sock.close()

    # ---- socket loop ------------------------------------------------------

    def _run(self):
        while not self._stop.is_set():
            # Heartbeat and session deadlines run every iteration: a steady
            # packet stream must never starve the frame clock or the liveness
            # heartbeats.
            self._heartbeat(time.monotonic())
            self._pump_session()
            try:
                data, src = self._sock.recvfrom(65535)
            except socket.timeout:
                continue
            except OSError:
                break
            self._handle(data, src)

    def _heartbeat(self, now):
        if self.peer_id is None or now - self._last_ping < self.heartbeat:
            return
        self._last_ping = now
        seq = self.session.last_seq if self.session is not None else 0
        self._send(PING, {'t': int(now * 1000) & 0xFFFFFFFF, 'seq': seq}, self.server_addr)

    def _pump_session(self):
        session = self.session
        if session is not None:
            session._maybe_emit(time.monotonic())

    def _handle(self, data, src):
        try:
            mtype, body = decode(data)
        except WireError:
            return
        if mtype in (INPUT, STATE, STEP):
            self._handle_session(mtype, body, src)
            return
        if mtype == ERROR:
            self._finish_wait(None, error=RoomError(body.get('code', 'error'),
                                                    str(body.get('detail', ''))))
            return
        if mtype in (WELCOME, ROOM_INFO, ROOMS, JOINED, LEFT, PEERS, PONG):
            self._handle_response(mtype, body)
            return
        if mtype in (PEER_JOINED, PEER_LEFT, HOST_CHANGED):
            self._handle_notice(mtype, body)
            return

    def _handle_session(self, mtype, body, src):
        session = self.session
        if session is None:
            return
        if mtype == INPUT:
            session.on_input(body, src)
        elif mtype == STATE:
            session.on_state(body)
        elif mtype == STEP:
            session.on_step(body)

    def _handle_response(self, mtype, body):
        if mtype == PONG:
            return
        if mtype in (ROOM_INFO, JOINED):
            self._adopt_room(body)
        if mtype == LEFT:
            with self._lock:
                self.room = None
                self._members = {}
        self._finish_wait(mtype, result=body)

    def _handle_notice(self, mtype, body):
        with self._lock:
            self.notices.append((mtype, body))
        self._events.put((mtype, body))
        session = self.session
        if mtype == PEER_JOINED and body.get('room') == self.room:
            addr = parse_addr(body.get('addr', ''))
            self._members[body.get('peer')] = addr
            if session is not None:
                session.on_peer_joined(body.get('peer'), addr)
        elif mtype == PEER_LEFT and body.get('room') == self.room:
            peer_id = body.get('peer')
            self._members.pop(peer_id, None)
            if session is not None:
                session.on_peer_left(peer_id, body.get('reason', 'timeout'), body.get('handoff'))
        elif mtype == HOST_CHANGED and body.get('room') == self.room:
            addr = parse_addr(body.get('addr', ''))
            self._host_id = body.get('host')
            self._generation = body.get('generation', self._generation + 1)
            if session is not None:
                session.on_host_changed(body.get('host'), addr,
                                        body.get('generation', self._generation),
                                        body.get('last_seq'))

    def _adopt_room(self, body):
        with self._lock:
            self.room = body.get('room')
            self._host_id = body.get('host')
            self._generation = body.get('generation', 1)
            self._members = {}
            for entry in body.get('peers', []):
                self._members[entry.get('peer')] = parse_addr(entry.get('addr', ''))
            if self.peer_id is not None:
                self._members.setdefault(self.peer_id, self.addr)

    def _finish_wait(self, mtype, result=None, error=None):
        with self._lock:
            pending = self._pending
        if pending is None:
            return
        expect, event, box = pending
        if mtype is not None and mtype != expect:
            return
        box['result'] = result
        box['error'] = error
        event.set()

    # ---- requests ----------------------------------------------------------

    def request(self, mtype, body, expect):
        done = threading.Event()
        box = {'result': None, 'error': None}
        with self._lock:
            self._pending = (expect, done, box)
        self._send(mtype, body, self.server_addr)
        ok = done.wait(self.request_timeout)
        with self._lock:
            self._pending = None
        if not ok:
            raise TimeoutError(f'{type_name(mtype)} got no {type_name(expect)} in time')
        if box['error'] is not None:
            raise box['error']
        return box['result']

    def hello(self):
        reply = self.request(HELLO, {'name': self.name}, WELCOME)
        self.peer_id = reply.get('peer')
        return self.peer_id

    def create_room(self, name, capacity):
        return self.request(CREATE, {'name': name, 'capacity': capacity}, ROOM_INFO)

    def list_rooms(self):
        return self.request(LIST, {}, ROOMS).get('rooms', [])

    def join(self, room_id):
        reply = self.request(JOIN, {'room': room_id}, JOINED)
        self._adopt_room(reply)
        return reply

    def leave(self):
        reply = self.request(LEAVE, {'room': self.room}, LEFT)
        with self._lock:
            self.room = None
            self._members = {}
        return reply

    def discover(self, room_id):
        return self.request(DISCOVER, {'room': room_id}, PEERS).get('peers', [])

    # ---- session -----------------------------------------------------------

    def start_session(self, mode='lockstep', input_delay=0, step_deadline=0.25, default_input=''):
        if self.room is None:
            raise RoomError('not_in_room', 'join a room first')
        # Authoritative membership from the server: async PEER_JOINED notices may
        # still be in flight after a join returns, and a session must never start
        # with a stale member set.
        members = {}
        host_id = None
        for entry in self.discover(self.room):
            members[entry.get('peer')] = parse_addr(entry.get('addr', ''))
            if entry.get('host'):
                host_id = entry.get('peer')
        with self._lock:
            generation = self._generation
            if not members:
                members = dict(self._members)
                host_id = self._host_id
        members.setdefault(self.peer_id, self.addr)
        session = Session(self.peer_id, self.room, members=members, host_id=host_id,
                          generation=generation, mode=mode, input_delay=input_delay,
                          step_deadline=step_deadline, send=self._send,
                          default_input=default_input,
                          max_input_len=self.limits.max_input_len,
                          max_seq=self.limits.max_seq)
        self.session = session
        return session

    # ---- notices -----------------------------------------------------------

    def wait_for(self, mtype, timeout=3.0, after=0):
        """Block until a notice of mtype arrives (after skipping `after` earlier ones)."""
        deadline = time.monotonic() + timeout
        seen = after
        while True:
            with self._lock:
                for index in range(seen, len(self.notices)):
                    kind, body = self.notices[index]
                    if kind == mtype:
                        return body, index + 1
                seen = len(self.notices)
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError(f'no {mtype} notice in {timeout}s')
            time.sleep(0.01)

    # ---- transport -----------------------------------------------------------

    def _send(self, mtype, body, addr):
        try:
            self._sock.sendto(encode(mtype, body), addr)
        except (OSError, WireError):
            pass
