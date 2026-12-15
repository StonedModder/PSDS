"""Wire format: byte layout, round trips, and whole-packet rejection."""
import struct

import pytest

import rooms.wire as wire


def test_header_layout_is_pinned():
    packet = wire.encode(wire.HELLO, {'name': 'x'})
    assert packet[:4] == b'PSDR'
    assert packet[4] == 1
    assert packet[5] == wire.HELLO
    body_len = struct.unpack('!H', packet[6:8])[0]
    assert body_len == len(packet) - 8
    assert packet[8:] == b'{"name":"x"}'


def test_roundtrip_every_type():
    for mtype in wire.TYPE_NAMES:
        body = {'k': 'v', 'n': 7}
        got_type, got_body = wire.decode(wire.encode(mtype, body))
        assert got_type == mtype
        assert got_body == body


def test_reject_short_datagram():
    with pytest.raises(wire.Malformed):
        wire.decode(b'PSD')
    with pytest.raises(wire.Malformed):
        wire.decode(b'')


def test_reject_bad_magic():
    packet = bytearray(wire.encode(wire.PING, {'t': 1}))
    packet[0] = ord('X')
    with pytest.raises(wire.Malformed):
        wire.decode(bytes(packet))


def test_reject_bad_version():
    packet = bytearray(wire.encode(wire.PING, {'t': 1}))
    packet[4] = 2
    with pytest.raises(wire.Malformed):
        wire.decode(bytes(packet))


def test_reject_length_mismatch():
    packet = wire.encode(wire.PING, {'t': 1})
    with pytest.raises(wire.Malformed):
        wire.decode(packet[:-1])                       # truncated body
    tampered = bytearray(packet)
    tampered[6:8] = struct.pack('!H', 99)
    with pytest.raises(wire.Malformed):
        wire.decode(bytes(tampered))


def test_reject_unknown_type():
    packet = bytearray(wire.encode(wire.PING, {'t': 1}))
    packet[5] = 0xEE
    with pytest.raises(wire.Malformed):
        wire.decode(bytes(packet))


@pytest.mark.parametrize('body', [b'[]', b'"x"', b'null', b'7', b'NaN', b'{"a":Infinity}',
                                  b'{"a":', b'\xff\xfe\x00', b''])
def test_reject_non_object_json(body):
    header = wire.MAGIC + struct.pack('!BBH', wire.VERSION, wire.PING, len(body))
    with pytest.raises(wire.Malformed):
        wire.decode(header + body)


def test_reject_datagram_over_cap():
    with pytest.raises(wire.Oversize):
        wire.decode(b'x' * (wire.MAX_DATAGRAM + 1))


def test_encode_rejects_unknown_type_and_oversize():
    with pytest.raises(wire.WireError):
        wire.encode(0xEE, {})
    with pytest.raises(wire.Oversize):
        wire.encode(wire.HELLO, {'name': 'A' * wire.MAX_BODY})


def test_field_helpers_are_strict():
    assert wire.need_str({'name': 'ok'}, 'name', 8) == 'ok'
    assert wire.need_str({}, 'name', 8, default='peer') == 'peer'
    with pytest.raises(wire.FieldError):
        wire.need_str({}, 'name', 8)                     # missing without default
    with pytest.raises(wire.FieldError):
        wire.need_str({'name': 7}, 'name', 8)            # wrong type
    with pytest.raises(wire.Oversize):
        wire.need_str({'name': 'too-long'}, 'name', 3)   # over cap
    assert wire.need_int({'n': 5}, 'n', 0, 9) == 5
    with pytest.raises(wire.FieldError):
        wire.need_int({'n': True}, 'n', 0, 9)            # bool is not an int here
    with pytest.raises(wire.FieldError):
        wire.need_int({'n': '5'}, 'n', 0, 9)
    with pytest.raises(wire.FieldError):
        wire.need_int({'n': -1}, 'n', 0, 9)              # out of range


def test_address_helpers():
    assert wire.format_addr(('127.0.0.1', 4242)) == '127.0.0.1:4242'
    assert wire.parse_addr('127.0.0.1:4242') == ('127.0.0.1', 4242)
    for bad in ('127.0.0.1', '127.0.0.1:', ':4242', '127.0.0.1:0', '127.0.0.1:99999', 7):
        with pytest.raises(wire.FieldError):
            wire.parse_addr(bad)
