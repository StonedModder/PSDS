"""Shared helpers for the rooms suite.

Every test drives real UDP sockets on 127.0.0.1: one RoomServer thread and
two or three Peer threads. Nothing is mocked and no packet is injected into
a live session except where a test is explicitly about malformed input.
"""
import time

import pytest

from rooms import Peer, RoomServer


def wait_until(fn, timeout=3.0, message='condition'):
    """Poll fn() until truthy or fail with a useful message."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if fn():
            return
        time.sleep(0.005)
    raise AssertionError(f'timed out after {timeout}s waiting for {message}')


@pytest.fixture
def server():
    # Fast heartbeats so timeout-driven tests stay quick but still generous
    # against CI scheduling noise.
    srv = RoomServer(heartbeat=0.05, peer_timeout=0.25)
    try:
        yield srv
    finally:
        srv.close()


@pytest.fixture
def peer_factory(server):
    made = []

    def factory(*names):
        out = []
        for name in names:
            peer = Peer(name, server.addr, heartbeat=0.05)
            peer.hello()
            made.append(peer)
            out.append(peer)
        return out

    yield factory
    for peer in made:
        peer.close()


@pytest.fixture
def room_factory(server, peer_factory):
    """Open a room with N peers and started sessions: (peers, room_id, sessions)."""

    def factory(names, mode='lockstep', capacity=None, **session_kwargs):
        peers = peer_factory(*names)
        room = peers[0].create_room('test-room', capacity or max(4, len(names)))['room']
        for peer in peers[1:]:
            peer.join(room)
        sessions = [peer.start_session(mode=mode, **session_kwargs) for peer in peers]
        return peers, room, sessions

    yield factory
