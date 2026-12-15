"""Host migration: when the session host leaves or dies, the earliest
remaining member takes over and the session continues.

All three peers run their own UDP socket and thread on 127.0.0.1; the host
is killed mid-session exactly like a crashed process (socket closed, no
LEAVE), and the surviving peers keep committing frames past the point of
death.
"""
import rooms.wire as wire

from conftest import wait_until


def _drive(sessions, first, last, timeout=3.0):
    for frame in range(first, last + 1):
        for session in sessions:
            if session.last_seq < frame:
                session.submit_input(f'{session.peer_id}-{frame}')
        wait_until(lambda f=frame: all(s.last_seq >= f for s in sessions),
                   timeout=timeout, message=f'frame {frame}')


def test_host_death_three_peers_session_continues(server, room_factory):
    peers, room, sessions = room_factory(('alice', 'bob', 'carol'))
    alice, bob, carol = peers
    sa, sb, sc = sessions
    assert sa.role == 'host'
    _drive(sessions, 1, 5)
    wait_until(lambda: server._peers[alice.peer_id].last_seq == 5,
               message='server has seen the host commit frame 5')
    at_death = min(sb.last_seq, sc.last_seq)
    alice.kill()                                     # the host dies mid-session
    body, _ = bob.wait_for(wire.PEER_LEFT, timeout=5.0)
    assert body['peer'] == alice.peer_id
    assert body['reason'] == 'timeout'
    changed, _ = bob.wait_for(wire.HOST_CHANGED, timeout=5.0)
    assert changed['host'] == bob.peer_id            # earliest remaining member
    assert changed['generation'] == 2
    # The session continues past the crash.
    _drive((sb, sc), 6, 10)
    assert min(sb.last_seq, sc.last_seq) > at_death
    assert sb.state_frames == sc.state_frames
    assert sb.generation == 2
    assert sb.role == 'host' and sc.role == 'member'


def test_migration_keeps_states_agreed_across_the_boundary(server, room_factory):
    peers, room, sessions = room_factory(('alice', 'bob', 'carol'))
    alice, bob, carol = peers
    sa, sb, sc = sessions
    _drive(sessions, 1, 4)
    wait_until(lambda: server._peers[alice.peer_id].last_seq == 4,
               message='server has seen the host commit frame 4')
    alice.kill()
    bob.wait_for(wire.HOST_CHANGED, timeout=5.0)
    _drive((sb, sc), 5, 12)
    # One continuous state chain across the migration point on both survivors.
    frames = sorted(sb.state_frames)
    assert frames == list(range(1, 13))
    assert sb.state_frames == sc.state_frames
    for seq in range(1, 13):
        assert sb.applied[seq] == sc.applied[seq]


def test_migration_on_clean_host_leave(server, room_factory):
    peers, room, sessions = room_factory(('alice', 'bob', 'carol'))
    alice, bob, carol = peers
    sa, sb, sc = sessions
    _drive(sessions, 1, 4)
    alice.leave()                                    # polite exit, not a crash
    body, _ = bob.wait_for(wire.PEER_LEFT)
    assert body['reason'] == 'leave'
    changed, _ = bob.wait_for(wire.HOST_CHANGED)
    assert changed['host'] == bob.peer_id
    assert changed['generation'] == 2
    _drive((sb, sc), 5, 9)
    assert sb.state_frames == sc.state_frames
    assert sb.role == 'host'


def test_migration_election_is_deterministic(server, peer_factory):
    names = ['alpha', 'bravo', 'charlie', 'delta']
    peers = peer_factory(*names)
    room = peers[0].create_room('election', 4)['room']
    for peer in peers[1:]:
        peer.join(room)
    assert [p.peer_id for p in peers] == ['p1', 'p2', 'p3', 'p4']
    peers[0].kill()
    body, _ = peers[1].wait_for(wire.HOST_CHANGED, timeout=5.0)
    assert body['host'] == 'p2'                      # earliest join order wins
    assert body['generation'] == 2
    _, cursor = peers[2].wait_for(wire.HOST_CHANGED, timeout=5.0)
    peers[1].kill()
    body, _ = peers[2].wait_for(wire.HOST_CHANGED, timeout=5.0, after=cursor)
    assert body['host'] == 'p3'
    assert body['generation'] == 3
