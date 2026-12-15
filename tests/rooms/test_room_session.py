"""Session state over real sockets: sequence-numbered game state frames,
deterministic lockstep, and lag-tolerant mode with input delay.

Each test runs a scripted two-peer simulation: both peers capture inputs on
a shared 127.0.0.1 session and every assertion is made against the frames
the two independent socket threads actually committed.
"""
import time

from conftest import wait_until

LAG = dict(mode='lag', input_delay=2, step_deadline=0.15)


def _exchange_state_frames(sa, sb, last):
    """Both peers must hold each other's state frame for every sequence."""
    wait_until(lambda: all(sa.peer_states.get(sb.peer_id, {}).get(seq) == sa.state_frames[seq]
                           for seq in range(1, last + 1)),
               message='state frames from bob')
    wait_until(lambda: all(sb.peer_states.get(sa.peer_id, {}).get(seq) == sb.state_frames[seq]
                           for seq in range(1, last + 1)),
               message='state frames from alice')


def assert_agree(sa, sb, timeout=3.0):
    """Wait for the two sessions to catch up with each other, then compare
    the committed prefix (race-free even if another bundle lands mid-check)."""
    wait_until(lambda: sa.last_seq == sb.last_seq, timeout=timeout,
               message='both sessions committed the same frame count')
    for seq in range(1, min(sa.last_seq, sb.last_seq) + 1):
        assert sa.state_frames[seq] == sb.state_frames[seq], f'state diverged at frame {seq}'
        assert sa.applied[seq] == sb.applied[seq], f'inputs diverged at frame {seq}'


def test_lockstep_scripted_two_peer_simulation(room_factory):
    peers, room, sessions = room_factory(('alice', 'bob'))
    sa, sb = sessions
    assert (sa.role, sb.role) == ('host', 'member')
    for frame in range(1, 13):
        sa.submit_input(f'a{frame}')
        sb.submit_input(f'b{frame}')
        wait_until(lambda f=frame: min(sa.last_seq, sb.last_seq) >= f, message=f'frame {frame}')
    # Deterministic lockstep: identical state frames for every sequence.
    assert sa.last_seq == sb.last_seq == 12
    assert sa.state_frames == sb.state_frames
    assert all(sa.state_frames[seq] == sb.state_frames[seq] for seq in range(1, 13))
    # Both sides stepped only when both inputs for that frame had arrived.
    assert sa.applied[5] == {'p1': 'a5', 'p2': 'b5'}
    assert sb.applied[5] == sa.applied[5]
    _exchange_state_frames(sa, sb, 12)


def test_state_frames_carry_sequence_numbers(room_factory):
    peers, room, sessions = room_factory(('alice', 'bob'))
    sa, sb = sessions
    for frame in range(1, 6):
        sa.submit_input(f'a{frame}')
        sb.submit_input(f'b{frame}')
        wait_until(lambda f=frame: min(sa.last_seq, sb.last_seq) >= f, message=f'frame {frame}')
    assert sorted(sa.state_frames) == [1, 2, 3, 4, 5]
    _exchange_state_frames(sa, sb, 5)
    # Peer state frames are keyed by the same sequence numbers, per peer.
    assert sorted(sa.peer_states[sb.peer_id]) == [1, 2, 3, 4, 5]
    assert sorted(sb.peer_states[sa.peer_id]) == [1, 2, 3, 4, 5]


def test_lockstep_stalls_until_both_inputs_arrive(room_factory):
    peers, room, sessions = room_factory(('alice', 'bob'))
    sa, sb = sessions
    for frame in range(1, 3):
        sa.submit_input(f'a{frame}')
        sb.submit_input(f'b{frame}')
        wait_until(lambda f=frame: min(sa.last_seq, sb.last_seq) >= f, message=f'frame {frame}')
    # Bob withholds frame 3: neither side may step.
    sa.submit_input('a3')
    time.sleep(0.4)
    assert sa.last_seq == sb.last_seq == 2
    assert sa.counts['steps'] == sb.counts['steps'] == 2
    sb.submit_input('b3')
    wait_until(lambda: min(sa.last_seq, sb.last_seq) >= 3, message='resume after withheld input')
    assert sa.applied[3] == {'p1': 'a3', 'p2': 'b3'}
    assert sa.state_frames == sb.state_frames


def test_lockstep_rejects_incomplete_step_bundle(room_factory):
    peers, room, sessions = room_factory(('alice', 'bob'))
    sa, sb = sessions
    sb.on_step({'room': room, 'seq': 1, 'generation': sa.generation, 'mode': 'lockstep',
                'inputs': [['p1', 'a1']], 'members': ['p1', 'p2'], 'substituted': []})
    assert sb.last_seq == 0
    assert sb.counts['rejected'] == 1
    assert sb.counts['steps'] == 0


def test_step_guards_reject_stale_and_foreign_frames(room_factory):
    peers, room, sessions = room_factory(('alice', 'bob'))
    sa, sb = sessions
    for frame in range(1, 3):
        sa.submit_input(f'a{frame}')
        sb.submit_input(f'b{frame}')
        wait_until(lambda f=frame: min(sa.last_seq, sb.last_seq) >= f, message=f'frame {frame}')
    bundle = {'room': room, 'seq': 2, 'generation': sa.generation, 'mode': 'lockstep',
              'inputs': [['p1', 'a2'], ['p2', 'b2']], 'members': ['p1', 'p2'], 'substituted': []}
    sb.on_step(dict(bundle))                                  # duplicate
    assert sb.counts['duplicates'] == 1
    ahead = dict(bundle, seq=9)
    sb.on_step(ahead)                                         # gap: not next in line
    assert sb.counts['out_of_order'] == 1
    stale = dict(bundle, seq=3, generation=sa.generation + 7)
    sb.on_step(stale)                                         # foreign generation
    assert sb.counts['generation_mismatch'] == 1
    assert sb.last_seq == 2 and sb.state_frames == sa.state_frames


def test_lag_mode_input_delay_applies_inputs_later(room_factory):
    peers, room, sessions = room_factory(('alice', 'bob'), **LAG)
    sa, sb = sessions
    delay = sa.input_delay
    # From a known base frame a capture is tagged base + 1 + delay: the input
    # really executes delay frames later than the frame it was captured at.
    first_a = sa.submit_input('a1')
    first_b = sb.submit_input('b1')
    assert first_a == first_b == 1 + delay
    assert sa.last_capture == (first_a, 0)
    # Every capture applies at exactly the frame it was tagged for.
    tagged = [(first_a, 'a1', 'p1'), (first_b, 'b1', 'p2')]
    for frame in range(2, 10):
        seq_a = sa.submit_input(f'a{frame}')
        seq_b = sb.submit_input(f'b{frame}')
        tagged.append((seq_a, f'a{frame}', 'p1'))
        tagged.append((seq_b, f'b{frame}', 'p2'))
        assert seq_a - sa.last_capture[1] >= 1 + delay
        assert seq_b - sb.last_capture[1] >= 1 + delay
    for session in (sa, sb):
        targets = sorted({seq for seq, _, _ in tagged})
        wait_until(lambda ts=targets, s=session: all(seq in s.applied for seq in ts),
                   message='tagged frames committed')
    for seq, data, peer_id in tagged:
        assert sa.applied[seq][peer_id] == data
        assert sb.applied[seq][peer_id] == data
    assert_agree(sa, sb)
    assert min(sa.counts['steps'], sb.counts['steps']) >= 9 + delay


def test_lag_mode_keeps_stepping_when_peer_lags(room_factory):
    peers, room, sessions = room_factory(('alice', 'bob'), **LAG)
    sa, sb = sessions
    for frame in range(1, 5):
        sa.submit_input(f'a{frame}')
        sb.submit_input(f'b{frame}')
        wait_until(lambda f=frame: min(sa.last_seq, sb.last_seq) >= f, message=f'frame {frame}')
    before = min(sa.last_seq, sb.last_seq)
    substituted_before = sa.counts['substituted']
    # Bob stops sending for a while; frames must keep advancing on the deadline.
    for frame in range(5, 12):
        sa.submit_input(f'a{frame}')
        time.sleep(0.05)
    time.sleep(0.4)
    assert sa.last_seq > before + 1, 'lag-tolerant session stalled on a late peer'
    assert sa.counts['substituted'] > substituted_before
    assert_agree(sa, sb)
    # Bob rejoins the pipeline: both sides converge again and keep matching.
    for frame in range(12, 18):
        sa.submit_input(f'a{frame}')
        sb.submit_input(f'b{frame}')
        wait_until(lambda f=frame: min(sa.last_seq, sb.last_seq) >= f, message=f'frame {frame}')
    assert_agree(sa, sb)


def test_lag_mode_drops_late_inputs_without_reapplying(room_factory):
    peers, room, sessions = room_factory(('alice', 'bob'), **LAG)
    sa, sb = sessions
    for frame in range(1, 7):
        sa.submit_input(f'a{frame}')
        sb.submit_input(f'b{frame}')
        wait_until(lambda f=frame: min(sa.last_seq, sb.last_seq) >= f, message=f'frame {frame}')
    committed = dict(sa.state_frames)
    late_seq = min(sa.last_seq, sb.last_seq) - 2
    sb.submit_input('late-input', seq=late_seq)                # already committed
    wait_until(lambda: sa.counts['late'] >= 1, message='late input counted')
    assert_agree(sa, sb)
    assert sa.counts['late'] >= 1
    # The late input never rewrote history on either side.
    for session in (sa, sb):
        for seq, digest in committed.items():
            assert session.state_frames[seq] == digest
        assert session.applied[late_seq].get('p2') != 'late-input'
