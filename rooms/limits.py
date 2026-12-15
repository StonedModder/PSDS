"""Abuse limits for the room protocol.

Every limit here is enforced on the receiving side (server or peer) before
any state is touched: a packet that breaks a limit is rejected and nothing
else about the room, its peers, or the running session changes.
"""
from dataclasses import dataclass


@dataclass(frozen=True)
class Limits:
    max_rooms: int = 8                # live rooms per server
    max_peers_per_room: int = 8       # capacity clamp and hard membership cap
    max_peers_total: int = 32         # registered peers per server
    max_datagram: int = 1200          # UDP datagram cap (wire.MAX_DATAGRAM)
    max_name_len: int = 32            # peer and room name characters
    max_input_len: int = 512          # session input / state payload characters
    max_seq: int = 1_000_000          # sequence number ceiling
