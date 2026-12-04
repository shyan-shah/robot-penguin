"""C++ on-robot listeners vs the Python reference, on the same synthetic audio.

    python firmware/test_host/parity.py

Compiles firmware/penguin/lib/pingu with the system g++, runs both versions over
a timeline of speech, laughter, silence and music at several tempos, and checks
every decision matches: music start/stop times and tempo, utterance boundaries,
laughter scores, beak motion.
"""
import json
import os
import subprocess
import sys
import tempfile

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
LIB = os.path.join(ROOT, "firmware", "penguin", "lib", "pingu")
sys.path[:0] = [os.path.join(ROOT, "brain"), os.path.join(ROOT, "tools")]

import synth_audio as synth                                    # noqa: E402
from audio import Segmenter, laugh_score, HOP, FS              # noqa: E402
from music import MusicWatcher                                 # noqa: E402
from beak_sync import BeakDriver                               # noqa: E402


def build(out):
    srcs = [os.path.join(HERE, "listen_main.cpp")] + [
        os.path.join(LIB, f) for f in ("dsp.cpp", "beat.cpp", "listen.cpp")]
    subprocess.run(["g++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-I", LIB, "-o", out] + srcs,
                   check=True)


def python_ref(x):
    out = []
    mw = MusicWatcher()
    seg = Segmenter(max_s=4.0)
    beak = BeakDriver()
    bsum, nb = 0.0, 0
    for i in range(0, len(x) - HOP + 1, HOP):
        h = x[i:i + HOP]
        r = mw.push(h)
        if r == "start":
            out.append({"music": "start", "t": i / FS, "bpm": mw.bpm})
        elif r == "stop":
            out.append({"music": "stop", "t": i / FS})
        s = seg.push(h)
        if s is not None:
            out.append({"seg": len(s) / FS, "t": i / FS, "laugh": laugh_score(s)})
        bsum += beak.push(h)
        nb += 1
    out.append({"beak_mean": bsum / nb})
    return out


def timeline(seed):
    synth.rng = np.random.default_rng(seed)
    parts = [synth.silence(1.5), synth.speech(1.6), synth.silence(1.5), synth.laugh(5, 5.0),
             synth.silence(2.0), synth.speech(2.5), synth.silence(2.0)]
    for bpm in (96, 118, 132):
        parts += [synth.drum_loop(bpm, 14), synth.silence(5.0), synth.laugh(6, 5.5), synth.silence(2.0)]
    return np.concatenate(parts).astype(np.float32)


def adpcm_parity(tmp):
    """tools/build_voice.py encodes, the robot's decoder decodes: same samples."""
    import build_voice
    exe = os.path.join(tmp, "adpcm")
    subprocess.run(["g++", "-std=c++17", "-O2", "-I", LIB, "-o", exe,
                    os.path.join(HERE, "adpcm_main.cpp"), os.path.join(LIB, "voice.cpp"),
                    os.path.join(LIB, "dsp.cpp")], check=True)
    synth.rng = np.random.default_rng(5)
    x = np.concatenate([synth.speech(1.5), synth.laugh(4, 5.0)])
    pcm = build_voice.prepare(x, FS, 1.12)
    path = os.path.join(tmp, "v.adp")
    open(path, "wb").write(build_voice.pack(pcm))
    subprocess.run([exe, path, path + ".raw"], check=True)
    cpp = np.fromfile(path + ".raw", np.int16)
    py = build_voice.Adpcm().decode(open(path, "rb").read()[8:], len(pcm))
    snr = 10 * np.log10(np.sum(pcm.astype(float) ** 2) / (np.sum((pcm - py.astype(float)) ** 2) + 1))
    same = len(cpp) == len(py) and np.array_equal(cpp, py)
    print("voice files: %s  (%d samples, robot decode bit-identical to the PC encoder's, SNR %.1f dB)"
          % ("MATCH" if same else "DIFFER", len(pcm), snr))
    return same


def main():
    tmp = tempfile.mkdtemp()
    exe = os.path.join(tmp, "listen")
    build(exe)
    fails = 0
    for seed in (1, 2, 3):
        x = timeline(seed)
        path = os.path.join(tmp, "a.f32")
        x.tofile(path)
        cpp = [json.loads(l) for l in subprocess.run([exe, path], capture_output=True, text=True,
                                                     check=True).stdout.splitlines()]
        py = python_ref(x)
        ok = len(cpp) == len(py)
        for a, b in zip(cpp, py):
            if set(a) != set(b):
                ok = False
                break
            for k in a:
                if isinstance(a[k], str):
                    ok &= a[k] == b[k]
                elif k == "t" or k == "seg":
                    ok &= abs(a[k] - b[k]) < 0.02
                elif k == "bpm":
                    ok &= abs(a[k] - b[k]) < 0.6
                else:
                    ok &= abs(a[k] - b[k]) < 0.02
        musics = [e for e in cpp if "music" in e]
        segs = [e for e in cpp if "seg" in e]
        print("seed %d: %s  (%d music events, %d utterances, %d laughs)"
              % (seed, "MATCH" if ok else "DIFFER", len(musics), len(segs),
                 sum(1 for s in segs if s["laugh"] >= 0.5)))
        if not ok:
            fails += 1
            for a, b in zip(cpp, py):
                print("   C++ %s\n   py  %s" % (json.dumps(a), json.dumps(b)))
    if not adpcm_parity(tmp):
        fails += 1
    sys.exit(1 if fails else 0)


if __name__ == "__main__":
    main()
