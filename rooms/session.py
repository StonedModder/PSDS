"""Session state: game state frames, sequence numbers, lockstep and lag-tolerant modes.

A session runs inside a room between its peers. One peer is the session
host: it collects INPUT frames from every member and broadcasts STEP
bundles. Both modes share one rule: a peer only advances its simulation
from a STEP bundle, so every side applies exactly the same inputs for a
frame and stays bit-identical.

* lockstep: the host emits frame N only when every active member's input
  for N has arrived. Both sides therefore step only when both inputs for
  that frame arrived; a missing input stalls the frame until it arrives or
  its sender drops (clean handoff: the member is removed and the frame
  completes without it).
* lag: inputs are captured for frame last_seq + 1 + input_delay, so an
  input captured while the simulation is at frame L executes at frame
  L + 1 + delay. Frames also advance on a deadline: when an input misses
  its frame the host substitutes the member's last known input, marks the
  substitution in the bundle, and both sides apply the identical bundle.

After every committed frame each peer sends a STATE frame (sequence number
+ state hash) to the host, which relays it to the other members, so peers
exchange game state frames and can compare them per sequence number.

Host migration: every member sees every STEP bundle, so any member can
resume the host role from its own committed sequence. on_host_changed()
adopts the role, re-collects its own pending inputs, and members re-send
their pending inputs to the new host.
"""
import hashlib
import threading
import time

from .wire import FieldError, INPUT, STATE, STEP, WireError, need_int, need_str

INIT_STATE = b'psds-room-session-v1'


def step_state(state, inputs):
    """Deterministic state frame: same inputs in the same order -> same hash."""
    digest = hashlib.sha256()
    digest.update(state)
    for peer_id, data in sorted(inputs):
        digest.update(peer_id.encode('utf-8'))
        digest.update(b'\x00')
        digest.update(data.encode('utf-8'))
        digest.update(b'\x00')
    return digest.digest()


class Session:
    """Per-peer session state machine. Thread-safe; driven by the peer socket."""

    def __init__(self, peer_id, room, *, members, host_id, generation=1, mode='lockstep',
                 input_delay=0, step_deadline=0.25, send=None, default_input='',
                 max_input_len=512, max_seq=1_000_000):
        if mode not in ('lockstep', 'lag'):
            raise ValueError("mode must be 'lockstep' or 'lag'")
        if input_delay < 0:
            raise ValueError('input_delay must be >= 0')
        self.peer_id = peer_id
        self.room = room
        self.mode = mode
        self.input_delay = input_delay
        self.step_deadline = step_deadline
        self.default_input = default_input
        self.max_input_len = max_input_len
        self.max_seq = max_seq
        self._send = send or (lambda mtype, body, addr: None)
        self._lock = threading.RLock()

        self.members = dict(members)            # peer_id -> (host, port)
        self.active = set(self.members)         # members expected to provide inputs
        self.host_id = host_id
        self.host_addr = self.members[host_id]
        self.generation = generation
        self.role = 'host' if host_id == peer_id else 'member'

        self.last_seq = 0                       # committed frames
        self.state = INIT_STATE
        self.state_frames = {}                  # seq -> hex state hash I computed
        self.peer_states = {}                   # peer_id -> {seq: hex hash they sent}
        self.applied = {}                       # seq -> {peer_id: input applied}
        self.counts = {'steps': 0, 'substituted': 0, 'late': 0, 'dropped': 0,
                       'rejected': 0, 'out_of_order': 0, 'duplicates': 0,
                       'generation_mismatch': 0, 'handoffs': 0, 'migrations': 0}

        self._pending = {}                      # seq -> {peer_id: input}
        self._first_seen = {}                   # seq -> monotonic time first input arrived
        self._last_input = {}                   # peer_id -> last input seen (substitution)
        self._sent = {}                         # seq -> my input, kept for migration resend
        self._started = False
        self._due_at = None                     # when the current frame became due
        self._next_target = 0                   # next computed input target (no reuse)
        self.last_capture = None                # (seq, base frame) of the latest submit_input

    # ---- input capture -------------------------------------------------

    def submit_input(self, data, seq=None):
        """Capture one local input; returns the frame it is tagged for.

        seq=None targets last_seq + 1 in lockstep and last_seq + 1 +
        input_delay in lag mode (the input delay), never reusing a tag.
        """
        with self._lock:
            data = str(data)
            if len(data) > self.max_input_len:
                raise ValueError(f'input over cap {self.max_input_len}')
            base = self.last_seq
            if seq is None:
                seq = max(base + 1 + (self.input_delay if self.mode == 'lag' else 0),
                          self._next_target + 1)
            self._next_target = max(self._next_target, seq)
            self._sent[seq] = data
            self.last_capture = (seq, base)
            self._prune_sent()
            if self.role == 'host':
                self._collect(self.peer_id, seq, data, time.monotonic())
            else:
                self._send(INPUT, {'room': self.room, 'seq': seq, 'data': data}, self.host_addr)
            return seq

    def _prune_sent(self):
        for seq in [s for s in self._sent if s <= self.last_seq]:
            del self._sent[seq]

    # ---- host side: collect and emit ------------------------------------

    def on_input(self, body, src_addr):
        """Host only: one INPUT datagram from a member socket."""
        with self._lock:
            if self.role != 'host':
                return
            try:
                seq = need_int(body, 'seq', 0, self.max_seq)
                data = need_str(body, 'data', self.max_input_len, default='')
            except WireError:
                self.counts['dropped'] += 1
                return
            sender = self._peer_for_addr(src_addr)
            if sender is None:
                self.counts['dropped'] += 1
                return
            self._collect(sender, seq, data, time.monotonic())

    def _collect(self, peer_id, seq, data, now):
        if peer_id not in self.active:
            self.counts['dropped'] += 1
            return
        if seq <= self.last_seq:
            self.counts['late'] += 1
            return
        if seq > self.last_seq + max(self.input_delay, 0) + 16:
            self.counts['dropped'] += 1
            return
        self._pending.setdefault(seq, {})[peer_id] = data
        self._first_seen.setdefault(seq, now)
        if not self._started:
            self._started = True
            self._due_at = now
        self._maybe_emit(now)

    def _maybe_emit(self, now):
        if self.role != 'host':
            return
        frame = self.last_seq + 1
        got = self._pending.get(frame, {})
        if self.active and self.active <= set(got):
            self._emit(frame, now)
            return
        if self.mode == 'lag' and self._started and (self._pending or got):
            if now - self._due_at >= self.step_deadline:
                self._emit(frame, now)

    def _emit(self, frame, now):
        got = self._pending.pop(frame, {})
        self._first_seen.pop(frame, None)
        inputs = []
        substituted = []
        for peer_id in sorted(self.active):
            if peer_id in got:
                value = got[peer_id]
            else:
                value = self._last_input.get(peer_id, self.default_input)
                substituted.append(peer_id)
            inputs.append([peer_id, value])
        bundle = {'room': self.room, 'seq': frame, 'generation': self.generation,
                  'mode': self.mode, 'inputs': inputs,
                  'members': sorted(self.active), 'substituted': substituted}
        for peer_id, addr in self.members.items():
            if peer_id != self.peer_id:
                self._send(STEP, bundle, addr)
        self.on_step(bundle)
        self._due_at = now

    # ---- both sides: apply a bundle ------------------------------------

    def on_step(self, body):
        """Apply one STEP bundle. Only advances on a complete, next-in-line frame."""
        with self._lock:
            try:
                seq = need_int(body, 'seq', 0, self.max_seq)
                generation = need_int(body, 'generation', 0, self.max_seq)
                raw_inputs = body.get('inputs')
                members = body.get('members')
                if not isinstance(raw_inputs, list) or not isinstance(members, list):
                    raise FieldError('inputs/members must be lists')
                if generation != self.generation:
                    self.counts['generation_mismatch'] += 1
                    return
                inputs = []
                for entry in raw_inputs:
                    if not isinstance(entry, list) or len(entry) != 2:
                        raise FieldError('input entry must be [peer, data]')
                    peer_id, data = entry
                    if not isinstance(peer_id, str) or not isinstance(data, str):
                        raise FieldError('input entry must be [str, str]')
                    inputs.append((peer_id, data))
            except FieldError:
                self.counts['rejected'] += 1
                return
            ids = [peer_id for peer_id, _ in inputs]
            if len(set(ids)) != len(ids) or set(ids) != set(members) or self.peer_id not in ids:
                self.counts['rejected'] += 1
                return
            if self.mode == 'lockstep' and not self.active <= set(ids):
                self.counts['rejected'] += 1
                return
            if seq <= self.last_seq:
                self.counts['duplicates'] += 1
                return
            if seq != self.last_seq + 1:
                self.counts['out_of_order'] += 1
                return
            self.state = step_state(self.state, inputs)
            self.state_frames[seq] = self.state.hex()
            self.applied[seq] = dict(inputs)
            for peer_id, data in inputs:
                self._last_input[peer_id] = data
            self.last_seq = seq
            self.counts['steps'] += 1
            self.counts['substituted'] += len(body.get('substituted') or [])
            self._prune_sent()
            self._send_state(seq)

    def _send_state(self, seq):
        body = {'room': self.room, 'seq': seq, 'from': self.peer_id,
                'hash': self.state_frames[seq]}
        if self.role == 'host':
            for peer_id, addr in self.members.items():
                if peer_id != self.peer_id:
                    self._send(STATE, body, addr)
        else:
            self._send(STATE, body, self.host_addr)

    def on_state(self, body):
        """Record (and, on the host, relay) a peer's game state frame."""
        with self._lock:
            try:
                seq = need_int(body, 'seq', 0, self.max_seq)
                sender = need_str(body, 'from', 64)
                digest = need_str(body, 'hash', 64)
            except WireError:
                self.counts['dropped'] += 1
                return
            if sender == self.peer_id or sender not in self.members:
                return
            self.peer_states.setdefault(sender, {})[seq] = digest
            if self.role == 'host':
                for peer_id, addr in self.members.items():
                    if peer_id not in (self.peer_id, sender):
                        self._send(STATE, body, addr)

    # ---- membership and host migration ----------------------------------

    def on_peer_joined(self, peer_id, addr):
        with self._lock:
            self.members[peer_id] = addr
            self.active.add(peer_id)

    def on_peer_left(self, peer_id, reason, handoff=None):
        """Clean handoff: drop the peer from the expected set, resume the frame."""
        with self._lock:
            self.counts['handoffs'] += 1
            self.active.discard(peer_id)
            self.members.pop(peer_id, None)
            self._prune_sent()
            if self.role == 'host':
                self._maybe_emit(time.monotonic())

    def on_host_changed(self, host_id, addr, generation, last_seq_hint=None):
        """Take over or follow a new session host; the session keeps running."""
        with self._lock:
            now = time.monotonic()
            self.host_id = host_id
            self.host_addr = addr
            self.generation = generation
            self.counts['migrations'] += 1
            self.role = 'host' if host_id == self.peer_id else 'member'
            if self.role == 'host':
                self.members[self.peer_id] = self.members.get(self.peer_id, addr)
                self.active.add(self.peer_id)
                if self.last_seq > 0:
                    self._started = True
                self._due_at = now
                for seq, data in sorted(self._sent.items()):
                    if seq > self.last_seq:
                        self._collect(self.peer_id, seq, data, now)
                self._maybe_emit(now)
            else:
                for seq, data in sorted(self._sent.items()):
                    if seq > self.last_seq:
                        self._send(INPUT, {'room': self.room, 'seq': seq, 'data': data}, self.host_addr)

    # ---- helpers ---------------------------------------------------------

    def _peer_for_addr(self, addr):
        for peer_id, peer_addr in self.members.items():
            if peer_addr == addr:
                return peer_id
        return None

    def snapshot(self):
        with self._lock:
            return {'last_seq': self.last_seq, 'role': self.role, 'host': self.host_id,
                    'generation': self.generation, 'mode': self.mode,
                    'counts': dict(self.counts)}
