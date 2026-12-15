"""Wire format for the PSDS local-play room protocol.

One UDP datagram is one message:

    offset  size  field
    0       4     magic  b"PSDR"
    4       1     version (1)
    5       1     message type (constants below)
    6       2     body length in bytes (uint16 big-endian)
    8       n     body: one UTF-8 JSON object

Receivers reject a datagram whole and change no state when the magic,
version, type, length field, or body is wrong, when the body is not a JSON
object, or when any field is missing, the wrong type, or over its cap.
Framing failures are dropped silently (they cannot be answered safely);
well-framed messages with bad fields get an ERROR reply so honest clients
can tell "bad request" from "network noise".
"""
import json
import struct

MAGIC = b'PSDR'
VERSION = 1
HEADER_LEN = 8
MAX_DATAGRAM = 1200
MAX_BODY = MAX_DATAGRAM - HEADER_LEN

# client -> server
HELLO = 0x01
CREATE = 0x03
LIST = 0x05
JOIN = 0x07
LEAVE = 0x09
PING = 0x0B
DISCOVER = 0x0D

# server -> client
WELCOME = 0x02
ROOM_INFO = 0x04
ROOMS = 0x06
JOINED = 0x08
LEFT = 0x0A
PONG = 0x0C
PEERS = 0x0E
ERROR = 0x0F

# server -> client notices
PEER_JOINED = 0x20
PEER_LEFT = 0x21
HOST_CHANGED = 0x22
ROOM_CLOSED = 0x23

# session traffic, peer <-> peer through the session host peer
INPUT = 0x30
STATE = 0x31
STEP = 0x32

TYPE_NAMES = {
    HELLO: 'HELLO', WELCOME: 'WELCOME', CREATE: 'CREATE', ROOM_INFO: 'ROOM_INFO',
    LIST: 'LIST', ROOMS: 'ROOMS', JOIN: 'JOIN', JOINED: 'JOINED', LEAVE: 'LEAVE',
    LEFT: 'LEFT', PING: 'PING', PONG: 'PONG', DISCOVER: 'DISCOVER', PEERS: 'PEERS',
    ERROR: 'ERROR', PEER_JOINED: 'PEER_JOINED', PEER_LEFT: 'PEER_LEFT',
    HOST_CHANGED: 'HOST_CHANGED', ROOM_CLOSED: 'ROOM_CLOSED',
    INPUT: 'INPUT', STATE: 'STATE', STEP: 'STEP',
}


class WireError(Exception):
    """Base class for wire-format rejections."""
    code = 'wire'


class Malformed(WireError):
    """Framing failure: drop the datagram, answer nothing."""
    code = 'malformed'


class Oversize(WireError):
    """Datagram or body above the size cap."""
    code = 'oversize'


class FieldError(WireError):
    """Well-framed message with a missing, mistyped or oversized field."""
    code = 'bad_field'


def type_name(mtype):
    return TYPE_NAMES.get(mtype, f'0x{mtype:02x}')


def encode(mtype, body):
    """Encode one message. Raises WireError on unknown type or oversize body."""
    if mtype not in TYPE_NAMES:
        raise WireError(f'unknown message type 0x{mtype:02x}')
    if not isinstance(body, dict):
        raise FieldError('body must be an object')
    try:
        raw = json.dumps(body, separators=(',', ':'), ensure_ascii=True, allow_nan=False).encode('utf-8')
    except (TypeError, ValueError) as exc:
        raise FieldError(f'body not encodable: {exc}') from exc
    if len(raw) > MAX_BODY:
        raise Oversize(f'body {len(raw)} bytes over cap {MAX_BODY}')
    return MAGIC + struct.pack('!BBH', VERSION, mtype, len(raw)) + raw


def decode(datagram):
    """Decode one datagram to (type, body dict). Raises Malformed/Oversize."""
    if not isinstance(datagram, (bytes, bytearray)):
        raise Malformed('datagram must be bytes')
    if len(datagram) > MAX_DATAGRAM:
        raise Oversize(f'datagram {len(datagram)} bytes over cap {MAX_DATAGRAM}')
    if len(datagram) < HEADER_LEN:
        raise Malformed('datagram shorter than header')
    if bytes(datagram[:4]) != MAGIC:
        raise Malformed('bad magic')
    version, mtype, body_len = struct.unpack('!BBH', bytes(datagram[4:8]))
    if version != VERSION:
        raise Malformed(f'bad version {version}')
    if mtype not in TYPE_NAMES:
        raise Malformed(f'unknown type 0x{mtype:02x}')
    if body_len != len(datagram) - HEADER_LEN:
        raise Malformed(f'length field {body_len} != body {len(datagram) - HEADER_LEN}')
    try:
        body = json.loads(bytes(datagram[HEADER_LEN:]).decode('utf-8'),
                          parse_constant=_reject_constant)
    except (UnicodeDecodeError, ValueError, json.JSONDecodeError) as exc:
        raise Malformed(f'body not valid UTF-8 JSON: {exc}') from exc
    if not isinstance(body, dict):
        raise Malformed('body must be a JSON object')
    return mtype, body


def _reject_constant(name):
    raise ValueError(f'non-finite number {name}')


def need_str(body, key, max_len, default=None):
    """Strict string field: present, str, at most max_len characters."""
    if key not in body:
        if default is not None:
            return default
        raise FieldError(f'missing field {key}')
    value = body[key]
    if not isinstance(value, str):
        raise FieldError(f'field {key} must be a string')
    if len(value) > max_len:
        raise Oversize(f'field {key} over cap {max_len}')
    return value


def need_int(body, key, lo, hi, default=None):
    """Strict integer field: present, int (not bool), within [lo, hi]."""
    if key not in body:
        if default is not None:
            return default
        raise FieldError(f'missing field {key}')
    value = body[key]
    if isinstance(value, bool) or not isinstance(value, int):
        raise FieldError(f'field {key} must be an integer')
    if not lo <= value <= hi:
        raise FieldError(f'field {key} out of range [{lo}, {hi}]')
    return value


def format_addr(addr):
    host, port = addr
    return f'{host}:{port}'


def parse_addr(text):
    """Parse "host:port" to a (host, port) tuple for sendto()."""
    if not isinstance(text, str) or text.count(':') != 1:
        raise FieldError('bad address')
    host, _, port = text.partition(':')
    if not host or not port.isdigit():
        raise FieldError('bad address')
    value = int(port)
    if not 0 < value < 65536:
        raise FieldError('bad port')
    return host, value
