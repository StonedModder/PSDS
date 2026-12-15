"""Room protocol over real 127.0.0.1 UDP sockets: creation, discovery,
join/leave with clean mid-session handoff, and room lists with counts."""
import pytest

import rooms.wire as wire
from rooms import RoomError

from conftest import wait_until


def test_create_room_with_name_and_capacity(peer_factory):
    (alice,) = peer_factory('alice')
    info = alice.create_room('speedrun-lab', 3)
    assert info['name'] == 'speedrun-lab'
    assert info['capacity'] == 3
    assert info['count'] == 1
    assert info['host'] == alice.peer_id
    assert info['generation'] == 1


def test_room_list_reports_counts(server, peer_factory):
    alice, bob, carol = peer_factory('alice', 'bob', 'carol')
    room = alice.create_room('lab', 4)['room']
    listed = alice.list_rooms()
    assert [(r['name'], r['count'], r['capacity']) for r in listed] == [('lab', 1, 4)]
    bob.join(room)
    carol.join(room)
    listed = bob.list_rooms()
    assert [(r['room'], r['count']) for r in listed] == [(room, 3)]
    bob.leave()
    wait_until(lambda: any(r['count'] == 2 for r in alice.list_rooms()), message='count drops on leave')


def test_peer_discovery_reports_members_and_addresses(server, peer_factory):
    alice, bob = peer_factory('alice', 'bob')
    room = alice.create_room('lab', 4)['room']
    bob.join(room)
    peers = {p['peer']: p for p in bob.discover(room)}
    assert set(peers) == {alice.peer_id, bob.peer_id}
    assert peers[alice.peer_id]['addr'] == f'{server.addr[0]}:{alice.addr[1]}'
    assert peers[alice.peer_id]['host'] is True
    assert peers[bob.peer_id]['host'] is False


def test_join_full_room_rejected(peer_factory):
    alice, bob, carol = peer_factory('alice', 'bob', 'carol')
    room = alice.create_room('tiny', 2)['room']
    bob.join(room)
    with pytest.raises(RoomError) as excinfo:
        carol.join(room)
    assert excinfo.value.code == 'room_full'
    assert any(r['count'] == 2 for r in carol.list_rooms())


def test_join_unknown_room_rejected(peer_factory):
    (alice,) = peer_factory('alice')
    with pytest.raises(RoomError) as excinfo:
        alice.join('r99')
    assert excinfo.value.code == 'no_room'


def test_duplicate_join_is_idempotent(peer_factory):
    alice, bob = peer_factory('alice', 'bob')
    room = alice.create_room('lab', 4)['room']
    bob.join(room)
    again = bob.join(room)
    assert len(again['peers']) == 2
    assert any(r['count'] == 2 for r in alice.list_rooms())


def test_leave_mid_session_hands_off_cleanly(server, room_factory):
    peers, room, sessions = room_factory(('alice', 'bob', 'carol'))
    alice, bob, carol = peers
    sa, sb, sc = sessions
    for frame in range(1, 4):
        for session in sessions:
            session.submit_input(f'{session.peer_id}-{frame}')
        wait_until(lambda f=frame: all(s.last_seq >= f for s in sessions), message=f'frame {frame}')
    wait_until(lambda: server._peers[carol.peer_id].last_seq == 3,
               message='server has seen carol commit frame 3')
    carol.leave()
    body, _ = bob.wait_for(wire.PEER_LEFT)
    assert body['peer'] == carol.peer_id
    assert body['reason'] == 'leave'
    assert body['handoff']['last_seq'] == 3
    # The session continues without the departed peer: frame 4 completes now.
    for frame in range(4, 7):
        sa.submit_input(f'a{frame}')
        sb.submit_input(f'b{frame}')
        wait_until(lambda f=frame: min(sa.last_seq, sb.last_seq) >= f, message=f'frame {frame}')
    assert all(sa.state_frames[f] == sb.state_frames[f] for f in range(1, 7))
    wait_until(lambda: any(r['count'] == 2 for r in alice.list_rooms()), message='count drops after leave')


def test_peer_drop_mid_session_hands_off_on_timeout(server, room_factory):
    peers, room, sessions = room_factory(('alice', 'bob', 'carol'))
    alice, bob, carol = peers
    sa, sb, sc = sessions
    for frame in range(1, 4):
        for session in sessions:
            session.submit_input(f'{session.peer_id}-{frame}')
        wait_until(lambda f=frame: all(s.last_seq >= f for s in sessions), message=f'frame {frame}')
    wait_until(lambda: server._peers[carol.peer_id].last_seq == 3,
               message='server has seen carol commit frame 3')
    carol.kill()                                   # crash: no LEAVE, heartbeats stop
    body, _ = bob.wait_for(wire.PEER_LEFT, timeout=5.0)
    assert body['peer'] == carol.peer_id
    assert body['reason'] == 'timeout'
    assert body['handoff']['last_seq'] == 3
    # Clean handoff: lockstep resumes without the dead peer's input.
    for frame in range(4, 7):
        sa.submit_input(f'a{frame}')
        sb.submit_input(f'b{frame}')
        wait_until(lambda f=frame: min(sa.last_seq, sb.last_seq) >= f, message=f'frame {frame}')
    assert all(sa.state_frames[f] == sb.state_frames[f] for f in range(1, 7))
    assert sa.counts['handoffs'] >= 1 and sb.counts['handoffs'] >= 1


def test_timeout_removal_updates_room_counts(server, peer_factory):
    alice, bob = peer_factory('alice', 'bob')
    room = alice.create_room('lab', 4)['room']
    bob.join(room)
    bob.kill()
    wait_until(lambda: any(r['count'] == 1 for r in alice.list_rooms()),
               timeout=5.0, message='dead peer removed from counts')
    assert server.stats['timeout_removals'] >= 1


def test_empty_room_disappears(server, peer_factory):
    alice = peer_factory('alice')[0]
    room = alice.create_room('solo', 2)['room']
    assert [r['room'] for r in alice.list_rooms()] == [room]
    alice.leave()
    wait_until(lambda: alice.list_rooms() == [], message='empty room removed')
