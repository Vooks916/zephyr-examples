#!/usr/bin/env python3
"""Encode 8 kHz mono audio clips as 4-bit IMA-ADPCM C headers for Chip It!.

The game keeps every clip in the MCU's internal flash next to the code, so
the raw PCM clips (~125 KiB for the 20-clip set) do not fit beside the game
on the SAMD21 Curiosity Nano (128 KiB flash / 16 KiB SRAM). 4-bit IMA-ADPCM
roughly halves the payload (~55 KiB total) while keeping the decoded sample
count EXACTLY the same as the source, so the game timing does not shift.

Stream format (decoded by src/audio.c, keep both in sync):

  One stream = consecutive blocks. Every block:
      4-byte header: int16 LE  predictor (last decoded sample, signed),
                     uint8     step-index (0..88),
                     uint8     reserved (0),
      followed by the payload: 2 samples per byte, LOW nibble first,
      BLOCK_BYTES payload bytes for every block except the last one,
      which carries ceil(remaining_samples / 2) bytes. Each nibble decodes
      to one sample with the standard IMA step/index tables:

          step  = STEP_TABLE[step_index]
          delta = step >> 3
          if nibble & 4: delta += step
          if nibble & 2: delta += step >> 1
          if nibble & 1: delta += step >> 2
          if nibble & 8: delta = -delta
          predictor = clamp16(predictor + delta)
          step_index = clamp(step_index + INDEX_TABLE[nibble & 7], 0, 88)

  A stream always decodes to exactly <name>_samples samples; a trailing pad
  nibble (odd payload byte count) is never emitted.

Inputs:
  * WAV files (8 kHz mono, 8- or 16-bit PCM; anything else is rejected so
    timing cannot silently drift), and/or
  * the legacy headers the game used before ADPCM ("8-bit unsigned PCM"
    arrays generated from WAV files) - pass --from-legacy-header.

Usage:
  python tools/adpcm_encode.py -o audio myclip.wav another.wav
  python tools/adpcm_encode.py -o audio --from-legacy-header audio/*.h

Each input becomes <stem>.h with <stem>_samples (decoded sample count),
<stem>_len (ADPCM byte count) and <stem>_data (the stream).
"""

import argparse
import math
import os
import re
import struct
import sys
import wave

BLOCK_BYTES = 256  # payload bytes per full block (512 samples)

# Standard IMA ADPCM tables.
STEP_TABLE = (
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
    34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
    157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
    598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707,
    1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
)
INDEX_TABLE = (-1, -1, -1, -1, 2, 4, 6, 8)  # indexed by nibble & 7


def _clamp(v, lo, hi):
    return max(lo, min(hi, v))


def _decode_nibble(nibble, predictor, step_index):
    """One IMA nibble -> (new_predictor, new_step_index). Mirrors audio.c."""
    step = STEP_TABLE[step_index]
    delta = step >> 3
    if nibble & 4:
        delta += step
    if nibble & 2:
        delta += step >> 1
    if nibble & 1:
        delta += step >> 2
    if nibble & 8:
        delta = -delta
    predictor = _clamp(predictor + delta, -32768, 32767)
    step_index = _clamp(step_index + INDEX_TABLE[nibble & 7], 0, 88)
    return predictor, step_index


def decode_stream(data, nsamples):
    """Decode an ADPCM stream to a list of signed 16-bit samples."""
    out = []
    pos = 0
    emitted = 0
    while emitted < nsamples:
        if pos + 4 > len(data):
            raise ValueError("stream truncated: missing block header")
        predictor = struct.unpack_from("<h", data, pos)[0]
        step_index = data[pos + 2]
        pos += 4
        remaining = nsamples - emitted
        payload = min(BLOCK_BYTES, (remaining + 1) // 2)
        if pos + payload > len(data):
            raise ValueError("stream truncated: missing block payload")
        for k in range(payload):
            if emitted >= nsamples:
                break  # pad nibble of an odd final block
            byte = data[pos + k]
            for nibble in (byte & 0x0F, byte >> 4):  # low nibble first
                if emitted >= nsamples:
                    break
                predictor, step_index = _decode_nibble(nibble, predictor, step_index)
                out.append(predictor)
                emitted += 1
        pos += payload
    return out


def encode_stream(samples_u8, block_bytes=BLOCK_BYTES):
    """Encode unsigned 8-bit samples -> ADPCM stream bytes."""
    per_block = block_bytes * 2
    stream = bytearray()
    predictor = 0  # signed 16-bit domain
    step_index = 0
    for start in range(0, len(samples_u8), per_block):
        chunk = samples_u8[start:start + per_block]
        stream += struct.pack("<hBB", predictor, step_index, 0)
        nibbles = []
        for s in chunk:
            s16 = (s - 128) << 8  # unsigned 8-bit -> signed 16-bit domain
            diff = s16 - predictor
            step = STEP_TABLE[step_index]
            nib = 0
            if diff < 0:
                nib = 8
                diff = -diff
            if diff >= step:
                nib |= 4
                diff -= step
            if diff >= (step >> 1):
                nib |= 2
                diff -= step >> 1
            if diff >= (step >> 2):
                nib |= 1
            nibbles.append(nib)
            # Encoder tracks the decoder state (standard IMA).
            predictor, step_index = _decode_nibble(nib, predictor, step_index)
        for k in range(0, len(nibbles), 2):
            lo = nibbles[k]
            hi = nibbles[k + 1] if k + 1 < len(nibbles) else lo  # pad nibble
            stream.append(lo | (hi << 4))
    return bytes(stream)


def read_wav(path):
    """Read a WAV file -> unsigned 8-bit samples. Only 8 kHz mono is accepted."""
    with wave.open(path, "rb") as w:
        rate = w.getframerate()
        channels = w.getnchannels()
        width = w.getsampwidth()
        if rate != 8000 or channels != 1:
            raise ValueError(
                f"{path}: expected 8 kHz mono, got {rate} Hz / {channels} ch. "
                "Resample first (e.g. ffmpeg -i in.wav -ar 8000 -ac 1 out.wav)")
        raw = w.readframes(w.getnframes())
    if width == 1:
        return list(raw)
    if width == 2:
        s16 = struct.unpack("<%dh" % (len(raw) // 2), raw)
        return [((s + 32768) >> 8) & 0xFF for s in s16]
    raise ValueError(f"{path}: unsupported sample width {width * 8} bit")


_LEGACY_LEN = re.compile(r"const\s+uint32_t\s+(\w+)_len\s*=\s*(\d+)")
_LEGACY_DATA = re.compile(r"const\s+uint8_t\s+(\w+)_data\s*\[[^\]]*\]\s*=\s*\{(.*?)\}",
                          re.S)


def read_legacy_header(path):
    """Parse a legacy "8-bit unsigned PCM" header -> unsigned 8-bit samples."""
    with open(path, "r") as f:
        text = f.read()
    m_len = _LEGACY_LEN.search(text)
    m_data = _LEGACY_DATA.search(text)
    if not m_len or not m_data:
        raise ValueError(f"{path}: not a legacy PCM header (<name>_len/_data)")
    name, n = m_len.group(1), int(m_len.group(2))
    values = [int(tok, 16) for tok in re.findall(r"0[xX][0-9a-fA-F]+", m_data.group(2))]
    if len(values) != n or m_data.group(1) != name:
        raise ValueError(f"{path}: len/data mismatch ({name}, {n} vs {len(values)})")
    return name, values


def write_header(path, name, stream, nsamples, source):
    ms = nsamples / 8.0  # samples -> milliseconds at 8 kHz
    lines = []
    lines.append("/* Auto-generated by tools/adpcm_encode.py from %s - do not edit by hand." % source)
    lines.append(" *")
    lines.append(" * 4-bit IMA-ADPCM, 8000 Hz mono. Blocks: 4-byte header (int16 LE")
    lines.append(" * predictor, uint8 step index, uint8 reserved) + %d payload bytes" % BLOCK_BYTES)
    lines.append(" * (last block: ceil(remaining/2)), 2 samples per byte, low nibble first.")
    lines.append(" * Decodes to exactly %d samples = %.0f ms at 8 kHz - the same sample" % (nsamples, ms))
    lines.append(" * count as the original PCM, so the game timing is unchanged.")
    lines.append(" * Format: see tools/adpcm_encode.py and README \"Audio format\". */")
    lines.append("#pragma once")
    lines.append("#include <stdint.h>")
    lines.append("")
    lines.append("const uint32_t %s_samples = %dU; /* decoded samples (8 kHz) */" % (name, nsamples))
    lines.append("const uint32_t %s_len = %dU;     /* ADPCM stream bytes */" % (name, len(stream)))
    lines.append("const uint8_t %s_data[%d] = {" % (name, len(stream)))
    for k in range(0, len(stream), 16):
        row = stream[k:k + 16]
        lines.append("    " + ", ".join("0x%02X" % b for b in row) + ",")
    lines.append("};")
    with open(path, "w") as f:
        f.write("\n".join(lines) + "\n")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("inputs", nargs="+", help="WAV files (8 kHz mono)")
    ap.add_argument("-o", "--out-dir", default="audio", help="output directory (default: audio)")
    ap.add_argument("--from-legacy-header", action="store_true",
                    help="inputs are legacy 8-bit PCM headers instead of WAV files")
    args = ap.parse_args(argv)

    os.makedirs(args.out_dir, exist_ok=True)
    total_pcm = total_adpcm = 0
    print(f"{'clip':<20}{'samples':>8}{'ms':>7}{'PCM KiB':>9}{'ADPCM B':>9}{'ratio':>7}")
    for path in args.inputs:
        if args.from_legacy_header:
            name, samples = read_legacy_header(path)
            source = os.path.basename(path)
        else:
            name = os.path.splitext(os.path.basename(path))[0].lower()
            samples = read_wav(path)
            source = os.path.basename(path)
        stream = encode_stream(samples)
        decoded = decode_stream(stream, len(samples))  # sanity: exact length
        assert len(decoded) == len(samples)
        out = os.path.join(args.out_dir, name + ".h")
        write_header(out, name, stream, len(samples), source)
        err = max(abs(((s - 128) << 8) - d) for s, d in zip(samples, decoded)) >> 8
        print(f"{name:<20}{len(samples):>8}{len(samples) / 8.0:>7.0f}"
              f"{len(samples) / 1024.0:>9.1f}{len(stream):>9}{len(stream) / len(samples):>7.2f}"
              f"  max_err={err} LSB")
        total_pcm += len(samples)
        total_adpcm += len(stream)
    print(f"{'TOTAL':<20}{total_pcm:>8}{total_pcm / 8.0:>7.0f}"
          f"{total_pcm / 1024.0:>9.1f}{total_adpcm:>9}{total_adpcm / total_pcm:>7.2f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
