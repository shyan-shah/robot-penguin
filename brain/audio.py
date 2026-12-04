"""Ears and voice: microphone in, speech segments out, text to speech back.

Everything here runs on the host, offline once the models are downloaded:

  MicSource     16 kHz mono from a microphone, in 16 ms hops
  FileSource    the same from a .wav, for tests and for replaying a recording
  Segmenter     energy voice-activity detection: hops in, utterances out
  laugh_score   is this utterance a laugh rather than words? (heuristic)
  WhisperSTT    faster-whisper speech recognition, on the CPU
  PiperTTS      Piper text to speech, played through the speakers block by block
                so the beak can follow the real loudness envelope

The microphone is the host's for now. The robot has an I2S mic slot in the CAD,
but the firmware does not stream it yet, so the host's mic is what hears you.
Anything that yields 16 kHz float hops can replace MicSource later.

Half duplex on purpose: the mic is muted while the penguin talks, plus a short
tail, so it never hears itself and answers its own voice.
"""
import asyncio
import os
import subprocess
import sys
import time

import numpy as np

FS = 16000
HOP = 256                         # 16 ms; shared with music.BeatTracker
HERE = os.path.dirname(os.path.abspath(__file__))


# ------------------------------------------------------------------ sources
class MicSource:
    """Microphone hops on an asyncio queue. `mute_until()` drops input."""

    def __init__(self, device=None, fs=FS, hop=HOP):
        self.device = device if device is not None else os.environ.get("PENGUIN_MIC") or None
        if isinstance(self.device, str) and self.device.isdigit():
            self.device = int(self.device)
        self.fs, self.hop = fs, hop
        self.queue = asyncio.Queue(maxsize=400)       # ~6 s of backlog at most
        self._muted_until = 0.0
        self._stream = None

    def mute_until(self, t):
        self._muted_until = max(self._muted_until, t)

    def muted(self):
        return time.time() < self._muted_until

    async def start(self):
        import sounddevice as sd                     # needs PortAudio; imported late
        loop = asyncio.get_running_loop()

        def cb(indata, frames, t, status):
            if self.muted():
                return
            block = indata[:, 0].copy()
            loop.call_soon_threadsafe(self._put, block)

        self._stream = sd.InputStream(samplerate=self.fs, channels=1, dtype="float32",
                                      blocksize=self.hop, device=self.device, callback=cb)
        self._stream.start()

    def _put(self, block):
        if self.queue.full():                        # fell behind: drop the oldest
            try:
                self.queue.get_nowait()
            except asyncio.QueueEmpty:
                pass
        self.queue.put_nowait(block)

    async def hops(self):
        while True:
            yield await self.queue.get()

    def stop(self):
        if self._stream is not None:
            self._stream.stop()
            self._stream.close()


class FileSource:
    """A .wav (or an array) played as if it were the microphone."""

    def __init__(self, path_or_array, fs=FS, hop=HOP, realtime=False):
        if isinstance(path_or_array, np.ndarray):
            x, sr = path_or_array.astype(np.float32), fs
        else:
            import soundfile as sf
            x, sr = sf.read(path_or_array, dtype="float32", always_2d=True)
            x = x.mean(axis=1)
        if sr != fs:
            t = np.arange(int(len(x) * fs / sr)) * (sr / fs)
            x = np.interp(t, np.arange(len(x)), x).astype(np.float32)
        self.x, self.fs, self.hop, self.realtime = x, fs, hop, realtime
        self._muted_until = 0.0
        self.t = 0.0                                 # stream time, s

    def mute_until(self, t):
        self._muted_until = max(self._muted_until, t)

    def muted(self):
        return time.time() < self._muted_until

    async def start(self):
        pass

    async def hops(self):
        dt = self.hop / self.fs
        for i in range(0, len(self.x) - self.hop + 1, self.hop):
            self.t = i / self.fs
            if self.realtime:
                await asyncio.sleep(dt)
            else:
                await asyncio.sleep(0)
            if self.muted():
                continue
            yield self.x[i:i + self.hop]

    def stop(self):
        pass


# ---------------------------------------------------------------- segmenting
def hop_db(block):
    return 20.0 * np.log10(np.sqrt(np.mean(np.square(block))) + 1e-7)


class Segmenter:
    """Energy VAD with an adaptive noise floor. push() returns an utterance or None.

    Thresholds are relative to the floor, so it works in a quiet bedroom and a
    noisy flat without retuning. The preroll keeps the first consonant, which is
    usually quieter than the floor-crossing frame.
    """

    def __init__(self, fs=FS, hop=HOP, start_db=10.0, stop_db=6.0,
                 start_hops=3, hang_s=0.65, preroll_s=0.3, min_s=0.25, max_s=15.0):
        self.fs, self.hop = fs, hop
        self.start_db, self.stop_db = start_db, stop_db
        self.start_hops = start_hops
        self.hang = int(hang_s * fs / hop)
        self.pre = int(preroll_s * fs / hop)
        self.min_hops = int(min_s * fs / hop)
        self.max_hops = int(max_s * fs / hop)
        self.floor = None
        self.reset()

    def reset(self):
        self._ring = []
        self._seg = None
        self._loud = 0
        self._quiet = 0

    @property
    def active(self):
        return self._seg is not None

    def push(self, block):
        db = hop_db(block)
        if self.floor is None:
            self.floor = db
        # The floor follows quiet frames quickly and loud ones barely at all, so
        # someone talking for ten seconds does not drag it up to their voice.
        a = 0.05 if db < self.floor + 3.0 else 0.0005
        self.floor += a * (db - self.floor)
        self.floor = max(self.floor, -75.0)

        if self._seg is None:
            self._ring.append(block)
            if len(self._ring) > self.pre:
                self._ring.pop(0)
            self._loud = self._loud + 1 if db > self.floor + self.start_db else 0
            if self._loud >= self.start_hops:
                self._seg = list(self._ring)
                self._quiet = 0
            return None

        self._seg.append(block)
        self._quiet = self._quiet + 1 if db < self.floor + self.stop_db else 0
        if self._quiet >= self.hang or len(self._seg) >= self.max_hops:
            seg = self._seg[:len(self._seg) - min(self._quiet, self.hang) + 4]
            self.reset()
            if len(seg) < self.min_hops:
                return None
            return np.concatenate(seg)
        return None


# ----------------------------------------------------------------- laughter
def laugh_score(x, fs=FS, hop=HOP):
    """0..1: how much an utterance looks like laughing rather than talking.

    Laughter is a train of short, evenly spaced voiced bursts ("ha-ha-ha") at
    roughly 4 to 7 per second, with near silence between them. Speech has a
    similar syllable rate but it is irregular and the gaps are shallow. So: take
    the loudness envelope, measure how strongly it repeats at a 4-7 Hz period,
    and how deep the dips are.

    A heuristic, not a trained model. It is tuned on synthetic bursts and needs
    checking against real laughs in the room it lives in; the transcript check
    in feedback.is_laughter_text catches most of what this misses.
    """
    n = len(x) // hop
    dur = len(x) / fs
    if n < 16 or dur > 6.0:
        return 0.0
    env = np.array([hop_db(x[i * hop:(i + 1) * hop]) for i in range(n)])
    hi, lo = np.percentile(env, 90), np.percentile(env, 15)
    depth = hi - lo
    if depth < 12.0:
        return 0.0
    e = np.clip(env, lo, hi) - lo
    e = e - e.mean()
    if e.std() < 1e-6:
        return 0.0
    ac = np.correlate(e, e, mode="full")[n - 1:]
    ac = ac / (ac[0] + 1e-9)
    rate = fs / hop                                   # envelope samples per s
    lag_lo, lag_hi = int(rate / 7.5), int(rate / 3.5) + 1
    if lag_hi >= n:
        return 0.0
    k = lag_lo + int(np.argmax(ac[lag_lo:lag_hi]))
    periodicity = float(ac[k])
    # a laugh repeats: the second period should echo the first
    second = float(ac[2 * k]) if 2 * k < n else 0.0
    bursts = int(np.sum((e[1:] > 0) & (e[:-1] <= 0)))
    if bursts < 3:
        return 0.0
    s = 0.6 * periodicity + 0.4 * max(0.0, second)
    s *= min(1.0, depth / 20.0)
    return float(max(0.0, min(1.0, (s - 0.15) / 0.45)))


LAUGH_THRESHOLD = 0.5


# --------------------------------------------------------------------- STT
class WhisperSTT:
    """faster-whisper on the CPU. base.en is the default: about half a second
    for a short sentence on a laptop, and good enough for a desk robot. Set
    PENGUIN_STT_MODEL=small.en for better accuracy at roughly 3x the time.
    The model downloads once, on first use, then everything runs offline."""

    def __init__(self, model=None):
        self.model_name = model or os.environ.get("PENGUIN_STT_MODEL", "base.en")
        self._model = None

    def load(self):
        if self._model is None:
            from faster_whisper import WhisperModel
            self._model = WhisperModel(self.model_name, device="cpu", compute_type="int8")
        return self._model

    def transcribe(self, x):
        m = self.load()
        segs, _ = m.transcribe(x.astype(np.float32), language="en", beam_size=1,
                               vad_filter=False, condition_on_previous_text=False,
                               initial_prompt="Pingu is a small robot penguin.")
        return " ".join(s.text.strip() for s in segs).strip()


# --------------------------------------------------------------------- TTS
DEFAULT_VOICE = "en_GB-alan-medium"


class PiperTTS:
    """Piper voices, played locally, yielding each block as it is played.

    PENGUIN_VOICE      path to a .onnx voice, or a voice name to download
                       (default en_GB-alan-medium, about 60 MB, once)
    PENGUIN_PITCH      playback rate multiplier; above 1 is higher and quicker,
                       which suits a 23 cm bird (default 1.12)
    PENGUIN_SPEAKER    output device index or name, if not the default
    """

    def __init__(self, voice=None, pitch=None, device=None, voice_dir=None):
        self.voice_spec = voice or os.environ.get("PENGUIN_VOICE", DEFAULT_VOICE)
        self.pitch = float(pitch or os.environ.get("PENGUIN_PITCH", "1.12"))
        dev = device if device is not None else os.environ.get("PENGUIN_SPEAKER") or None
        self.device = int(dev) if isinstance(dev, str) and dev.isdigit() else dev
        self.voice_dir = voice_dir or os.path.join(HERE, "voices")
        self._voice = None
        self.fs = None
        self.block = None

    def _voice_path(self):
        if self.voice_spec.endswith(".onnx"):
            return self.voice_spec
        path = os.path.join(self.voice_dir, self.voice_spec + ".onnx")
        if not os.path.exists(path):
            os.makedirs(self.voice_dir, exist_ok=True)
            print("[tts] downloading voice %s (once)..." % self.voice_spec)
            import importlib.util
            mod = ("piper_tts.download_voices" if importlib.util.find_spec("piper_tts")
                   else "piper.download_voices")
            subprocess.run([sys.executable, "-m", mod,
                            "--download-dir", self.voice_dir, self.voice_spec], check=True)
        return path

    def load(self):
        if self._voice is None:
            try:
                from piper_tts import PiperVoice
            except ImportError:
                from piper import PiperVoice
            self._voice = PiperVoice.load(self._voice_path())
            sr = self._voice.config.sample_rate
            self.fs = int(round(sr * self.pitch))
            self.block = max(64, int(self.fs * 0.016))    # 16 ms, as the beak expects
        return self._voice

    def synthesize(self, text):
        """Whole utterance as float32 at the voice's native rate."""
        v = self.load()
        parts = [c.audio_float_array for c in v.synthesize(text)]
        return np.concatenate(parts).astype(np.float32) if parts else np.zeros(0, np.float32)

    async def stream(self, text):
        """Play `text`, yielding each block as it goes out to the speaker."""
        audio = await asyncio.to_thread(self.synthesize, text)
        if not len(audio):
            return
        import sounddevice as sd
        # Played at fs = native rate x pitch: same samples, faster clock, so the
        # pitch goes up without any resampling.
        out = sd.OutputStream(samplerate=self.fs, channels=1, dtype="float32",
                              blocksize=self.block, device=self.device, latency="low")
        out.start()
        try:
            for i in range(0, len(audio), self.block):
                blk = audio[i:i + self.block]
                await asyncio.to_thread(out.write, blk.reshape(-1, 1))
                yield blk
        finally:
            await asyncio.to_thread(out.stop)
            out.close()


class SilentTTS:
    """No speaker: prints the line and times the beak from the words."""
    fs = None
    block = None

    async def stream(self, text):
        return
        yield
