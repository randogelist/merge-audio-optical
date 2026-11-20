"""Public behavior of the Python binding and the default rendering profile."""
import struct
import unittest

from audio_anchor import AudioBlock, Renderer, pack_frame, visual_to_audio


class AudioAnchorTests(unittest.TestCase):
    def test_wire_layout(self):
        payload = bytes((1, 2, 127, 255))
        packet = b"VXY1\x02\x00\x00\x00" + payload
        self.assertEqual(pack_frame(2, payload), packet)
        rows = [[1, 2], [127, 255]]
        self.assertEqual(visual_to_audio(rows).pcm, visual_to_audio(packet).pcm)

    def test_invalid_packets_do_not_advance_renderer(self):
        rows = [[0, 255], [100, 22]]
        packet = pack_frame(2, bytes((0, 255, 100, 22)))
        invalid = [
            b"", packet[:7], b"VXY2" + packet[4:],
            b"VXY1" + bytes(4), b"VXY1" + bytes([255]) * 4,
            packet[:-1], packet + b"\0",
        ]
        with Renderer() as checked, Renderer() as control:
            self.assertEqual(checked.render(rows).pcm, control.render(rows).pcm)
            for malformed in invalid:
                with self.subTest(packet=malformed), self.assertRaises(ValueError):
                    checked.render(malformed)
            self.assertEqual(checked.render(rows).pcm, control.render(rows).pcm)

    def test_invalid_rows_and_dimensions(self):
        for rows in ([], [[]], [[0], [255, 0]], [[256]], [[-1]], [[0.5]]):
            with self.subTest(rows=rows), self.assertRaises((TypeError, ValueError)):
                visual_to_audio(rows)
        for side, pixels in ((0, b""), (2, b"\0"), (1, b"\0\0"), (2**32, b"")):
            with self.subTest(side=side), self.assertRaises((TypeError, ValueError, OverflowError)):
                pack_frame(side, pixels)

    def test_one_shot_and_stream(self):
        image = [[255 if (x + 2*y) % 3 == 1 else 8*x
                  for x in range(11)] for y in range(11)]
        clip = visual_to_audio(image, blocks=12)
        self.assertIsInstance(clip, AudioBlock)
        self.assertEqual((clip.sample_rate, clip.channels), (48000, 2))
        self.assertEqual(clip.sample_format, "s16le")
        self.assertEqual(clip.frames, 12 * 120)
        self.assertEqual(len(clip.pcm), clip.frames * clip.channels * 2)
        self.assertTrue(any(clip.pcm))
        with Renderer() as stream:
            expected = [stream.render(image).pcm for _ in range(12)]
            self.assertEqual(clip.pcm, b"".join(expected))
            stream.reset()
            self.assertEqual(expected[0], stream.render(image).pcm)
        stream.close()
        with self.assertRaises(RuntimeError):
            stream.reset()
        with self.assertRaises(RuntimeError):
            stream.render(image)

    def test_alternating_sizes_and_pixel_orientation(self):
        with Renderer() as direct, Renderer() as packed:
            blocks = []
            for n in (1, 3, 8, 13, 32):
                rows = [[(17*r + 71*c + 29) % 256 for c in range(n)] for r in range(n)]
                packet = b"VXY1" + struct.pack("<I", n) + bytes(p for row in rows for p in row)
                a, b = direct.render(rows), packed.render(packet)
                self.assertEqual(a.pcm, b.pcm)
                blocks.append(a.pcm)
            self.assertTrue(any(b != blocks[0] for b in blocks))
        asymmetric = [[255 if y < 3 and x == 1 else 0 for x in range(8)] for y in range(8)]
        self.assertNotEqual(visual_to_audio(asymmetric, blocks=4).pcm,
                            visual_to_audio(list(zip(*asymmetric)), blocks=4).pcm)


if __name__ == "__main__":
    unittest.main()
