"""PSDS local play and rooms.

Room protocol over UDP on loopback: rooms with names and capacities, peer
discovery, join/leave with clean handoff, room lists with counts, session
state with sequence numbers in lockstep and lag-tolerant modes, host
migration, and abuse limits. Wire format is documented in rooms/wire.py.
"""
from .limits import Limits
from .peer import Peer, RoomError
from .server import RoomServer
from .session import Session, step_state

__all__ = ['Limits', 'Peer', 'RoomError', 'RoomServer', 'Session', 'step_state']
