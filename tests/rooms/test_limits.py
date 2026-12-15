"""Abuse limits and malformed input: max rooms, max peers per room and in
total, message size caps, and rejection of malformed packets without any
state corruption. Real server and peers on 127.0.0.1 throughout; raw
sockets are used only to attack the server with datagrams no honest client
would send.
"""
import random
import socket

import pytest

import rooms.wire as wire
from rooms import Limits, Peer, RoomError, RoomServer

from conftest import wait_until


@pytest.fixture
def small_server():
    srv = RoomServer(heartbeat=0.05, peer_timeout=0.25,
                     limits=Limits(max_rooms=2, max_peers_per_room=2, max_peers_total=3,
                                   max_name_len=8, max_input_len=16))
    try:
        yield srv
    finally:
        srv.close()


@pytest.fixture
def raw():
    """A socket that is not registered with any server."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(('127.0.0.1', 0))
    try:
        yield sock
    finally:
        sock.close()


def test_max_rooms_enforced(small_server):
    peers = [Peer(f'p{i}', small_server.addr, heartbeat=0.05) for i in range(3)]
    try:
        for peer in peers:
            peer.hello()
        peers[0].create_room('one', 2)
        peers[1].create_room('two', 2)
        with pytest.raises(RoomError) as excinfo:
            peers[2].create_room('three', 2)
        assert excinfo.value.code == 'room_limit'
        assert len(small_server._rooms) == 2
    finally:
        for peer in peers:
            peer.close()


def test_capacity_clamped_to_max_peers_per_room(small_server):
    peers = [Peer(f'p{i}', small_server.addr, heartbeat=0.05) for i in range(3)]
    try:
        for peer in peers:
            peer.hello()
        with pytest.raises(RoomError) as excinfo:
            peers[0].create_room('greedy', 8)          # over max_peers_per_room=2
        assert excinfo.value.code == 'bad_field'
        room = peers[0].create_room('small', 2)['room']
        peers[1].join(room)
        with pytest.raises(RoomError) as excinfo:
            peers[2].join(room)                        # room_full at capacity 2
        assert excinfo.value.code == 'room_full'
    finally:
        for peer in peers:
            peer.close()


def test_max_peers_total(small_server):
    peers = [Peer(f'p{i}', small_server.addr, heartbeat=0.05) for i in range(3)]
    try:
        for peer in peers:
            peer.hello()
        late = Peer('late', small_server.addr, heartbeat=0.05)
        with pytest.raises(RoomError) as excinfo:
            late.hello()
        assert excinfo.value.code == 'server_full'
        late.close()
    finally:
        for peer in peers:
            peer.close()


def test_name_and_input_caps(small_server):
    alice = Peer('p0', small_server.addr, heartbeat=0.05, limits=small_server.limits)
    try:
        alice.hello()
        with pytest.raises(RoomError) as excinfo:
            alice.create_room('a-very-long-room-name', 2)
        assert excinfo.value.code == 'oversize'
        room = alice.create_room('ok', 2)['room']
        alice.join(room)
        session = alice.start_session(mode='lockstep')
        with pytest.raises(ValueError):
            session.submit_input('x' * 100)             # over max_input_len=16
        assert session.last_seq == 0
    finally:
        alice.close()


def test_host_caps_oversize_input_over_the_wire(small_server):
    # The sender's own cap is generous; the host's session cap must reject it
    # on receipt, with no state change on either side.
    alice = Peer('p0', small_server.addr, heartbeat=0.05, limits=small_server.limits)
    bob = Peer('p1', small_server.addr, heartbeat=0.05)
    try:
        alice.hello()
        bob.hello()
        room = alice.create_room('lab', 2)['room']
        bob.join(room)
        sa = alice.start_session(mode='lockstep')
        sb = bob.start_session(mode='lockstep')
        sb.submit_input('x' * 100)                      # passes bob's local cap
        wait_until(lambda: sa.counts['dropped'] >= 1, message='host dropped oversize input')
        assert sa.last_seq == sb.last_seq == 0
        assert sa.state_frames == {}
    finally:
        alice.close()
        bob.close()


def test_oversize_datagram_dropped_without_state_change(small_server, raw):
    (alice,) = [Peer('p0', small_server.addr, heartbeat=0.05)]
    try:
        alice.hello()
        room = alice.create_room('lab', 2)['room']
        before = small_server.stats['packets']
        raw.sendto(b'Z' * 5000, small_server.addr)      # over MAX_DATAGRAM
        raw.sendto(wire.encode(wire.LIST, {}), small_server.addr)   # unknown sender
        wait_until(lambda: small_server.stats['packets'] >= before + 2,
                   message='both datagrams counted')
        assert small_server.stats['oversize'] == 1
        assert [(r['room'], r['count']) for r in alice.list_rooms()] == [(room, 1)]
        assert small_server.stats['packets'] >= 2       # server still alive
    finally:
        alice.close()


def test_malformed_packets_leave_state_intact(server, raw, peer_factory):
    (alice,) = peer_factory('alice')
    room = alice.create_room('lab', 4)['room']
    bob = None
    malformed = [
        b'',
        b'x',
        b'PSD',
        b'XXXX\x01\x01\x00\x00',                        # bad magic
        b'PSDR\x02\x0b\x00\x02tt',                      # bad version
        b'PSDR\x01\xff\x00\x02tt',                      # unknown type
        b'PSDR\x01\x0b\x00\x05tt',                      # length mismatch
        b'PSDR\x01\x0b\x00\x02[]',                      # body not an object
        b'PSDR\x01\x0b\x00\x04null',                    # body null
        b'PSDR\x01\x0b\x00\x03\xff\xfe\xfd',            # not UTF-8
        b'PSDR\x01\x0b\x00\x06{"a":',                   # truncated JSON
        b'PSDR\x01\x0b\x00\x09{"a":NaN}',               # non-finite number
    ]
    before = server.stats['malformed']
    for packet in malformed:
        raw.sendto(packet, server.addr)
    wait_until(lambda: server.stats['malformed'] >= before + len(malformed),
               message='all malformed datagrams rejected')
    assert server.stats['malformed'] == before + len(malformed)
    # Nothing changed: the room still lists exactly the honest members.
    assert [(r['room'], r['count']) for r in alice.list_rooms()] == [(room, 1)]
    bob = peer_factory('bob')[0]
    bob.join(room)
    assert len(alice.discover(room)) == 2


def test_fuzzed_packets_do_not_corrupt_state(server, raw, peer_factory):
    (alice,) = peer_factory('alice')
    room = alice.create_room('lab', 4)['room']
    seed = random.Random(20261215)
    valid = wire.encode(wire.CREATE, {'name': 'fuzz', 'capacity': 2})
    before = server.stats['packets']
    for _ in range(200):
        packet = bytearray(valid)
        for _ in range(seed.randint(1, 3)):
            index = seed.randrange(len(packet))
            packet[index] = seed.randrange(256)
        if seed.random() < 0.3:
            packet = packet[:seed.randrange(len(packet))]
        raw.sendto(bytes(packet), server.addr)
    raw.sendto(valid, server.addr)                      # valid frame, unknown sender
    wait_until(lambda: server.stats['packets'] >= before + 201, message='fuzz processed')
    alice.list_rooms()                                  # fresh round trip: still alive
    assert len(server._rooms) == 1                      # no fuzzed room was created
    assert [(r['room'], r['count']) for r in alice.list_rooms()] == [(room, 1)]
    # The server still serves honest clients afterwards.
    bob = peer_factory('bob')[0]
    bob.join(room)
    assert any(r['count'] == 2 for r in alice.list_rooms())


def test_bad_session_fields_do_not_corrupt_the_session(server, peer_factory):
    alice, bob = peer_factory('alice', 'bob')
    room = alice.create_room('lab', 4)['room']
    bob.join(room)
    sa = alice.start_session(mode='lockstep')
    sb = bob.start_session(mode='lockstep')
    sa.submit_input('a1')
    sb.submit_input('b1')
    wait_until(lambda: min(sa.last_seq, sb.last_seq) >= 1, message='frame 1')
    hostile = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    hostile.bind(('127.0.0.1', 0))
    try:
        host_addr = alice.addr
        # Hostile INPUT/STATE datagrams from an unregistered socket.
        hostile.sendto(wire.encode(wire.INPUT, {'room': room, 'seq': 5000000, 'data': 'x'}), host_addr)
        hostile.sendto(wire.encode(wire.INPUT, {'room': room, 'seq': -1, 'data': 'x'}), host_addr)
        hostile.sendto(wire.encode(wire.INPUT, {'room': room, 'seq': 'soon', 'data': 'x'}), host_addr)
        hostile.sendto(wire.encode(wire.STATE, {'room': room, 'seq': 1, 'from': 'ghost', 'hash': '0' * 64}), host_addr)
        wait_until(lambda: sa.counts['dropped'] >= 3, message='hostile inputs dropped')
    finally:
        hostile.close()
    # The session is untouched and still runs.
    assert sa.last_seq == sb.last_seq == 1
    sa.submit_input('a2')
    sb.submit_input('b2')
    wait_until(lambda: min(sa.last_seq, sb.last_seq) >= 2, message='frame 2')
    assert sa.state_frames == sb.state_frames
