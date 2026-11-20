"""Map a VXY1 visual packet or square grayscale array to audio."""
import array
import ctypes
from dataclasses import dataclass
from functools import lru_cache
import os
from pathlib import Path
import sys
from threading import Lock
import weakref

from ._frame import _integer, as_packet, pack_frame

__all__ = ["AudioBlock", "Renderer", "pack_frame", "visual_to_audio"]


@dataclass(frozen=True)
class AudioBlock:
    """Interleaved audio and the metadata needed to play or store it."""

    pcm: bytes
    sample_rate: int
    channels: int
    sample_format: str
    frames: int


@lru_cache(maxsize=1)
def _library():
    filename = "_native.dll" if os.name == "nt" else "_native.so"
    lib = ctypes.CDLL(str(Path(__file__).resolve().with_name(filename)))
    state = ctypes.c_void_p
    lib.aa_renderer_create.argtypes = []
    lib.aa_renderer_create.restype = state
    lib.aa_renderer_destroy.argtypes = [state]
    lib.aa_renderer_destroy.restype = None
    lib.aa_renderer_reset.argtypes = [state]
    lib.aa_renderer_reset.restype = None
    lib.aa_renderer_render.argtypes = [
        state, ctypes.c_char_p, ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_int16), ctypes.c_size_t,
    ]
    lib.aa_renderer_render.restype = ctypes.c_int
    for query in (lib.aa_sample_rate, lib.aa_channels, lib.aa_frames_per_block):
        query.argtypes = []
        query.restype = ctypes.c_int
    return lib


class Renderer:
    """A stream with independent synthesis history. Call render once per frame."""

    def __init__(self):
        self._lock = Lock()
        self._lib = _library()
        self._rate = self._lib.aa_sample_rate()
        self._channels = self._lib.aa_channels()
        self._frames = self._lib.aa_frames_per_block()
        self._samples = (ctypes.c_int16 * (self._channels * self._frames))()
        self._state = self._lib.aa_renderer_create()
        if not self._state:
            raise MemoryError("cannot allocate the audio renderer")
        self._finalize = weakref.finalize(self, self._lib.aa_renderer_destroy, self._state)

    def _check_open(self):
        if not self._state:
            raise RuntimeError("renderer is closed")

    def __enter__(self):
        with self._lock:
            self._check_open()
        return self

    def __exit__(self, exc_type, exc, traceback):
        self.close()

    def close(self):
        with self._lock:
            self._finalize()
            self._state = None

    def reset(self):
        """Restore the starting black-frame baseline and clear audio history."""
        with self._lock:
            self._check_open()
            self._lib.aa_renderer_reset(self._state)

    def render(self, frame):
        """Render one VXY1 packet or square matrix of uint8 grayscale levels."""
        packet = as_packet(frame)
        with self._lock:
            self._check_open()
            result = self._lib.aa_renderer_render(
                self._state, packet, len(packet), self._samples, len(self._samples)
            )
            if result == 1:
                raise ValueError("expected VXY1, a positive uint32 side and exactly side² pixels")
            if result != 0:
                raise RuntimeError(f"native renderer returned status {result}")
            pcm = bytes(self._samples)
        if sys.byteorder == "big":
            words = array.array("h")
            words.frombytes(pcm)
            words.byteswap()
            pcm = words.tobytes()
        return AudioBlock(pcm, self._rate, self._channels, "s16le", self._frames)


def visual_to_audio(frame, *, blocks=1):
    """Render a still from a fresh black baseline, holding it for the requested blocks."""
    blocks = _integer(blocks, "blocks")
    if blocks < 1:
        raise ValueError("blocks must be positive")
    packet = as_packet(frame)
    with Renderer() as renderer:
        first = renderer.render(packet)
        if blocks == 1:
            return first
        pcm = bytearray(first.pcm)
        for _ in range(1, blocks):
            pcm.extend(renderer.render(packet).pcm)
    return AudioBlock(bytes(pcm), first.sample_rate, first.channels, first.sample_format,
                      first.frames * blocks)
