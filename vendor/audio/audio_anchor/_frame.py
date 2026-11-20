"""Version 1 visual input encoding."""
import operator
import struct


def _integer(value, name):
    if isinstance(value, bool):
        raise TypeError(f"{name} must be an integer")
    try:
        return operator.index(value)
    except TypeError:
        raise TypeError(f"{name} must be an integer") from None


def _pixels(values):
    if isinstance(values, (bytes, bytearray)):
        return bytes(values)
    if isinstance(values, memoryview) and values.ndim == 1 and values.format == "B":
        return values.tobytes()
    if isinstance(values, str):
        raise TypeError("pixels must be integers in the range 0..255")
    return bytes(_integer(v, "pixel") for v in values)


def pack_frame(side, pixels):
    """Encode exactly side² grayscale bytes in top-to-bottom, left-to-right order."""
    side = _integer(side, "side")
    if not 1 <= side <= 0xFFFFFFFF:
        raise ValueError("side must fit a positive uint32")
    payload = _pixels(pixels)
    if len(payload) != side * side:
        raise ValueError("pixel count must equal side squared")
    return struct.pack("<4sI", b"VXY1", side) + payload


def as_packet(frame):
    if isinstance(frame, (bytes, bytearray)):
        return bytes(frame)
    if isinstance(frame, memoryview):
        if frame.ndim == 1 and frame.format in ("B", "b", "c"):
            return frame.tobytes()
        if frame.ndim != 2:
            raise TypeError("expected a visual packet or square rows")
        frame = frame.tolist()
    if isinstance(frame, str):
        raise TypeError("expected a visual packet or square rows")

    rows = iter(frame)
    try:
        first = _pixels(next(rows))
    except StopIteration:
        raise ValueError("a frame needs at least one pixel") from None
    side = len(first)
    if not 1 <= side <= 0xFFFFFFFF:
        raise ValueError("side must fit a positive uint32")
    packet = bytearray(struct.pack("<4sI", b"VXY1", side))
    packet.extend(first)
    count = 1
    for row in rows:
        if count == side:
            raise ValueError("a frame must be square")
        data = _pixels(row)
        if len(data) != side:
            raise ValueError("rows must have equal length")
        packet.extend(data)
        count += 1
    if count != side:
        raise ValueError("a frame must be square")
    return bytes(packet)
