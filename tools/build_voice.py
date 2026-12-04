"""Build Pingu's voice bank: every line in firmware/intents.py, spoken once by
Piper on your PC, packed for the robot's flash.

    pip install piper-tts numpy
    python tools/build_voice.py                  # writes firmware/penguin/data/voice/
    cd firmware/penguin && pio run -t uploadfs   # copies it onto the robot

This is a build step, like compiling the firmware. At runtime the robot plays
these files itself; nothing is sent from the PC.

Each line becomes /voice/<n>.adp:
    "PGV1" | uint32 sample count | IMA ADPCM, 4 bits per sample, low nibble first
at 16 kHz, 8 KB per second of speech. The decoder is pingu::AdpcmDecoder.

Options:
    --voice NAME_OR_ONNX   Piper voice (default en_GB-alan-medium, downloaded once)
    --pitch 1.12           playback-rate pitch shift; >1 is higher and a touch quicker
"""
import argparse
import os
import struct
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(ROOT, "firmware"))

FS = 16000

STEP = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55,
        60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
        337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411,
        1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
        5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500,
        20350, 22385, 24623, 27086, 29794, 32767]
INDEX_ADJ = [-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8]


class Adpcm:
    """IMA ADPCM, bit-identical to firmware/penguin/lib/pingu/voice.cpp."""

    def __init__(self):
        self.pred, self.index = 0, 0

    def _step(self, nib):
        step = STEP[self.index]
        diff = step >> 3
        if nib & 4:
            diff += step
        if nib & 2:
            diff += step >> 1
        if nib & 1:
            diff += step >> 2
        self.pred += -diff if nib & 8 else diff
        self.pred = max(-32768, min(32767, self.pred))
        self.index = max(0, min(88, self.index + INDEX_ADJ[nib & 15]))
        return self.pred

    def encode(self, pcm):
        out = bytearray((len(pcm) + 1) // 2)
        for i, s in enumerate(pcm):
            step = STEP[self.index]
            diff = int(s) - self.pred
            nib = 0
            if diff < 0:
                nib, diff = 8, -diff
            if diff >= step:
                nib |= 4; diff -= step
            if diff >= step >> 1:
                nib |= 2; diff -= step >> 1
            if diff >= step >> 2:
                nib |= 1
            self._step(nib)
            if i & 1:
                out[i >> 1] |= nib << 4
            else:
                out[i >> 1] = nib
        return bytes(out)

    def decode(self, data, n):
        out = np.zeros(n, np.int16)
        for i in range(n):
            b = data[i >> 1]
            out[i] = self._step((b >> 4) if i & 1 else (b & 15))
        return out


def pack(pcm16):
    return b"PGV1" + struct.pack("<I", len(pcm16)) + Adpcm().encode(pcm16)


def prepare(audio, sr, pitch):
    """Float audio at `sr` -> int16 at 16 kHz, pitched up by playing it faster."""
    eff = sr * pitch                                   # same samples, faster clock
    n = int(len(audio) * FS / eff)
    t = np.arange(n) * (eff / FS)
    x = np.interp(t, np.arange(len(audio)), audio)
    # trim silence, normalise to -3 dBFS, short fades so nothing clicks
    keep = np.where(np.abs(x) > 0.01)[0]
    if len(keep):
        x = x[max(0, keep[0] - 160):keep[-1] + 800]
    peak = np.max(np.abs(x)) or 1.0
    x = x / peak * 0.7
    f = min(160, len(x) // 4)
    if f:
        x[:f] *= np.linspace(0, 1, f)
        x[-f:] *= np.linspace(1, 0, f)
    return np.clip(np.round(x * 32767), -32768, 32767).astype(np.int16)


def load_voice(spec, cache):
    try:
        from piper_tts import PiperVoice
    except ImportError:
        from piper import PiperVoice
    if spec.endswith(".onnx"):
        return PiperVoice.load(spec)
    path = os.path.join(cache, spec + ".onnx")
    if not os.path.exists(path):
        os.makedirs(cache, exist_ok=True)
        import importlib.util
        mod = ("piper_tts.download_voices" if importlib.util.find_spec("piper_tts")
               else "piper.download_voices")
        subprocess.run([sys.executable, "-m", mod, "--download-dir", cache, spec], check=True)
    return PiperVoice.load(path)


def main():
    import intents
    ap = argparse.ArgumentParser()
    ap.add_argument("--voice", default="en_GB-alan-medium")
    ap.add_argument("--pitch", type=float, default=1.12)
    ap.add_argument("--out", default=os.path.join(ROOT, "firmware", "penguin", "data", "voice"))
    a = ap.parse_args()

    intents.generate(os.path.join(ROOT, "firmware", "penguin", "include", "intents.h"))
    lines = intents.all_lines()
    voice = load_voice(a.voice, os.path.join(ROOT, "brain", "voices"))
    sr = voice.config.sample_rate
    os.makedirs(a.out, exist_ok=True)
    total = 0
    for i, text in enumerate(lines):
        audio = np.concatenate([c.audio_float_array for c in voice.synthesize(text)])
        pcm = prepare(audio, sr, a.pitch)
        blob = pack(pcm)
        open(os.path.join(a.out, "%d.adp" % i), "wb").write(blob)
        total += len(blob)
        print("  %3d  %4.1f s  %s" % (i, len(pcm) / FS, text))
    print("%d lines, %.0f KB on flash (the storage partition holds %d KB)"
          % (len(lines), total / 1024, 0x120000 // 1024))


if __name__ == "__main__":
    main()
