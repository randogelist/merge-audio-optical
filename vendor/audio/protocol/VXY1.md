# VXY1 visual frame

VXY1 defines the bytes a producer sends for **one square, grayscale image**. Producers can generate these bytes without importing Audio-Anchor. The same packet can feed different renderers. The input contract ends at the final pixel.

| Offset in bytes | Size | Field | Required value or interpretation |
| --- | --- | --- | --- |
| 0 | 4 | Magic and version | ASCII `VXY1`, hexadecimal `56 58 59 31` |
| 4 | 4 | Side length `L` | Unsigned 32-bit **little-endian** integer from 1 through 2³² − 1 |
| 8 | L² | Pixels | One unsigned 8-bit grayscale value per pixel, 0 black through 255 white |

Coordinates start at the upper left. X increases to the right and Y increases downward. Pixel `(x, y)` occupies byte `8 + y*L + x`. Rows are packed consecutively. A packet is valid exactly when the header matches, the side is positive, and the packet has `8 + L*L` bytes. Compute the size with checked arithmetic before accessing the pixels. Truncated packets and trailing bytes are invalid. Implementations can report resource limits separately from an invalid packet.

### Reference packet

The rows `[[0, 64], [128, 255]]` produce exactly these 12 bytes.

```text
56 58 59 31  02 00 00 00  00 40 80 FF
```

A C producer can represent the packet directly as bytes.

```c
#include <stdint.h>
static const uint8_t frame[] = {
    'V', 'X', 'Y', '1', 2, 0, 0, 0, 0, 64, 128, 255
};
```

A Python producer can construct the same bytes with the standard library.

```python
import struct
packet = struct.pack("<4sI", b"VXY1", 2) + bytes([0, 64, 128, 255])
```

A future incompatible change to this layout needs a different version identifier. Sequence timing, renderer history, choice of transforms, audio encoding and playback device belong to the consuming application. Different renderers can produce different audio from identical VXY1 bytes.
