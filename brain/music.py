"""Hear music, find the beat, and tell the robot when to move.

Deliberately simple: a spectral-flux onset function, autocorrelation for tempo,
and a phase lock so the penguin lands on the beat rather than near it. All of it
runs on a 16 kHz mono stream in small frames, which is what the I2S microphone
gives, and the whole thing costs a few hundred microseconds per frame - it can
run on the ESP32 if you want the dancing to survive a network drop.

What matters for a dancing robot is not tempo accuracy, it is *phase*. An MG90S
takes about 120 ms to swing a flipper, so the command has to go out ahead of the
beat. `next_beat_in()` exists for exactly that.
"""
import math

import numpy as np

FS = 16000
FRAME = 512
HOP = 256
MIN_BPM, MAX_BPM = 60.0, 180.0


class BeatTracker:
    def __init__(self, fs=FS, frame=FRAME, hop=HOP, history_s=8.0):
        self.fs, self.frame, self.hop = fs, frame, hop
        self.win = np.hanning(frame).astype(np.float32)
        self.prev_mag = None
        self.flux = []
        self.max_frames = int(history_s * fs / hop)
        self.frame_dt = hop / float(fs)
        self.bpm = None
        self.confidence = 0.0
        self.phase_s = 0.0          # time since the last predicted beat
        self.t = 0.0
        self._last_beat_t = 0.0
        self.n_frames = 0
        self.n_estimates = 0

    # ------------------------------------------------------------- onsets
    def push(self, samples):
        """Feed one hop of mono float PCM. Returns True if a beat just landed."""
        x = np.asarray(samples, dtype=np.float32)
        if len(x) < self.frame:
            x = np.pad(x, (0, self.frame - len(x)))
        mag = np.abs(np.fft.rfft(x[:self.frame] * self.win))
        if self.prev_mag is None:
            self.prev_mag = mag
            return False
        # spectral flux: only increases count, which is what an onset is
        d = mag - self.prev_mag
        self.prev_mag = mag
        self.flux.append(float(np.sum(d[d > 0])))
        if len(self.flux) > self.max_frames:
            self.flux.pop(0)
        self.t += self.frame_dt
        self.n_frames += 1
        # Re-estimate every 16 frames. Counted on frames, not on the history
        # length: the history is capped, so once it is full its length stops
        # changing and the tempo would freeze.
        if len(self.flux) >= 64 and self.n_frames % 16 == 0:
            self._estimate()
            self.n_estimates += 1
        return self._beat_now()

    # -------------------------------------------------------------- tempo
    def _estimate(self):
        f = np.asarray(self.flux, dtype=np.float32)
        f = f - f.mean()
        if f.std() < 1e-6:
            self.confidence = 0.0
            return
        f = f / f.std()
        ac = np.correlate(f, f, mode="full")[len(f) - 1:]
        ac = ac / (ac[0] + 1e-9)
        # Score every candidate tempo by its period AND its multiples. A single
        # autocorrelation peak is easily a fraction of the beat (an off-beat
        # hi-hat, a dotted rhythm); only the true period also lines up at 2x
        # and 3x. A broad prior around 120 bpm breaks the remaining octave ties.
        bpms = np.arange(MIN_BPM, MAX_BPM + 0.5, 0.5)
        idx = np.arange(len(ac))

        def at(lag):
            return np.interp(lag, idx, ac, right=0.0)

        lags = 60.0 / (bpms * self.frame_dt)
        if lags[0] >= len(ac) - 1:
            return
        # the half-period term separates a true tempo from 2/3 of it: with
        # off-beat hi-hats, 1.5 beats also lines up, but half of it does not
        score = (at(lags) + 0.5 * at(2 * lags) + 0.33 * at(3 * lags)
                 + 0.5 * at(0.5 * lags))
        prior = np.exp(-0.5 * (np.log2(bpms / 120.0) / 0.7) ** 2)
        best = int(np.argmax(score * prior))
        bpm = float(bpms[best])
        k = max(1, int(round(lags[best])))
        self.confidence = max(0.0, min(1.0, float(at(lags[best])) * 3.0))
        # snap octave errors into the range people actually dance at
        while bpm < 85.0:
            bpm *= 2.0
        while bpm > 170.0:
            bpm /= 2.0
        # Smooth small wobble, but jump straight to a genuinely new tempo
        # rather than drifting through every value in between.
        if self.bpm is None or abs(bpm - self.bpm) > 0.06 * self.bpm:
            self.bpm = bpm
        else:
            self.bpm = 0.75 * self.bpm + 0.25 * bpm
        # phase: align to the strongest recent onset
        tail = f[-k:] if k <= len(f) else f
        if len(tail):
            off = int(np.argmax(tail))
            self._last_beat_t = self.t - (len(tail) - 1 - off) * self.frame_dt

    def _beat_now(self):
        if not self.bpm or self.confidence < 0.25:
            return False
        period = 60.0 / self.bpm
        since = self.t - self._last_beat_t
        if since >= period:
            self._last_beat_t += period * math.floor(since / period)
            return True
        return False

    # ------------------------------------------------------------ for the robot
    def next_beat_in(self, lead_s=0.12):
        """Seconds until the next beat, minus the servo's travel time.

        Returns None if there is no confident tempo. `lead_s` defaults to the
        ~120 ms an MG90S needs to throw a flipper, so a command issued now lands
        on the beat rather than after it.
        """
        if not self.bpm or self.confidence < 0.25:
            return None
        period = 60.0 / self.bpm
        since = self.t - self._last_beat_t
        return max(0.0, period - (since % period) - lead_s)

    def style(self):
        """Which of the tuned dances suits this tempo."""
        if not self.bpm:
            return None
        if self.bpm < 100:
            return "sway"
        if self.bpm < 124:
            return "bob"
        return "flap"


class MusicWatcher:
    """Decides when music has started and stopped, from the live mic.

    A beat tracker will find *a* tempo in anything, including speech, so it is
    not enough on its own. Music is declared only when the tempo holds steady
    with good confidence for START_S, which a conversation never does: syllables
    come at a similar rate but the period wanders. It is declared over when the
    confidence or the level falls away for STOP_S.
    """

    START_S = 4.0
    STOP_S = 3.0
    START_CONF = 0.4
    STOP_CONF = 0.2
    BPM_SPREAD = 3.0          # max std of the tempo estimate over START_S, bpm
    SILENT_DB = -55.0
    DROP_DB = 15.0            # this far below the music's running level = stopped
    MAX_GAPPY = 0.12          # max fraction of near-silent hops in START_S
    ABOVE_FLOOR_DB = 12.0     # music must be this much louder than the room

    def __init__(self, fs=FS, hop=HOP):
        self.bt = BeatTracker(fs=fs, hop=hop)
        self.hop_s = hop / float(fs)
        self.on = False
        self._est = []        # (t, bpm, confidence) after each tempo estimate
        self._n_seen = 0
        self._bad = []        # was each recent hop unlike music?
        self._dbs = []        # hop levels over START_S, before music is on
        self._floor = getattr(self, "_floor", None)   # survives reset()
        self._level = None    # running loudness of the music, dB

    @property
    def bpm(self):
        return self.bt.bpm

    def style(self):
        return self.bt.style()

    def next_beat_in(self, lead_s=0.12):
        return self.bt.next_beat_in(lead_s)

    def reset(self):
        """Forget everything heard, e.g. after the penguin has been talking."""
        self.__init__(self.bt.fs, self.bt.hop)

    def push(self, block):
        """Feed one hop. Returns "start", "stop" or None."""
        self.bt.push(block)
        t = self.bt.t
        x = np.asarray(block, dtype=np.float32)
        db = 20.0 * math.log10(float(np.sqrt(np.mean(x * x))) + 1e-7)
        if self.bt.n_estimates != self._n_seen:
            self._est.append((t, self.bt.bpm or 0.0, self.bt.confidence))
            self._n_seen = self.bt.n_estimates
        self._est = [e for e in self._est if t - e[0] <= self.START_S]

        # Room noise floor: follows quiet hops quickly, loud ones barely.
        if self._floor is None:
            self._floor = db
        self._floor += (0.05 if db < self._floor + 3.0 else 0.0005) * (db - self._floor)

        if not self.on:
            self._dbs.append(db)
            keep = int(self.START_S / self.hop_s)
            if len(self._dbs) > keep:
                self._dbs.pop(0)
            span = (self._est[-1][0] - self._est[0][0]) if len(self._est) > 1 else 0.0
            if span >= self.START_S - 0.5 and len(self._dbs) == keep:
                bpms = np.array([e[1] for e in self._est])
                confs = np.array([e[2] for e in self._est])
                # Speech has a beat-like syllable rate but stops between words;
                # music keeps sounding. Count hops that drop well below the loud
                # part of the window.
                d = np.array(self._dbs)
                gappy = float(np.mean(d < np.percentile(d, 90) - self.DROP_DB))
                # And it has to be sounding now: the tempo history is 8 s long,
                # so a rhythm that has just stopped still looks steady in it.
                loud = float(np.median(d)) >= self._floor + self.ABOVE_FLOOR_DB
                if (confs.min() >= self.START_CONF and bpms.std() <= self.BPM_SPREAD
                        and gappy <= self.MAX_GAPPY and loud):
                    self.on = True
                    self._bad = []
                    return "start"
            return None

        # The tracker's confidence comes from 8 s of history, so it stays high
        # for seconds after the music ends. The level is the fast signal: music
        # is continuous, so hops well below its running level mean it has gone.
        # Judged as a fraction over STOP_S rather than a continuous run, because
        # talking over the end of a song keeps putting single loud hops back in.
        if self._level is None:
            self._level = db
        bad = (db < self.SILENT_DB or db < self._level - self.DROP_DB or
               self.bt.confidence < self.STOP_CONF)
        if not bad:
            self._level += 0.02 * (db - self._level)
        self._bad.append(bad)
        keep = int(self.STOP_S / self.hop_s)
        if len(self._bad) > keep:
            self._bad.pop(0)
        if len(self._bad) == keep and sum(self._bad) >= 0.5 * keep:
            self.reset()
            return "stop"
        return None


if __name__ == "__main__":
    # synthetic 120 bpm click track with noise, to show it locks on
    bpm = 120.0
    dur = 10.0
    n = int(FS * dur)
    sig = (np.random.randn(n) * 0.01).astype(np.float32)
    period = int(FS * 60.0 / bpm)
    for i in range(0, n - 800, period):
        k = np.arange(800)
        sig[i:i + 800] += (np.exp(-k / 90.0) * np.sin(2 * np.pi * 180 * k / FS) * 0.7).astype(np.float32)
    bt = BeatTracker()
    beats = []
    for i in range(0, n - FRAME, HOP):
        if bt.push(sig[i:i + FRAME]):
            beats.append(bt.t)
    print("true tempo      120.0 bpm")
    print("estimated       %.1f bpm   confidence %.2f   style '%s'"
          % (bt.bpm or 0, bt.confidence, bt.style()))
    if len(beats) > 3:
        iv = np.diff(beats)
        print("beats detected  %d, mean interval %.3f s (= %.1f bpm), jitter %.0f ms"
              % (len(beats), iv.mean(), 60.0 / iv.mean(), iv.std() * 1000))
    nb = bt.next_beat_in()
    print("next beat in    %s (servo lead already applied)"
          % ("%.3f s" % nb if nb is not None else "no confident tempo"))
