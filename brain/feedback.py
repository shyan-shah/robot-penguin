"""How the penguin finds out whether what it just said landed.

After every reply a short window opens. Whatever happens inside it - a laugh, a
pat on the head, the person carrying on talking - is scored with
learning.reaction_score and applied to the association that produced the reply.
That is the whole training signal: nobody labels anything, the penguin just
watches how people react to it.

Signals and where they come from
--------------------------------
  laughter       the mic (audio.laugh_score) or a transcript that is only laughing
  touched        the IMU: the firmware sends a "pat" or "tickled" event
  kept_talking   the next thing said to it arrives within KEEP_TALKING_S
  re_asked       brain.respond catches an exact repeat itself and marks it down

There is deliberately no "walked away" signal. Silence after a reply is far more
often contentment than rejection, and a signal that is wrong most of the time
would teach the penguin to stop saying the things people like best.
"""
import re
import time

WINDOW_S = 8.0          # how long after a reply a reaction still counts
KEEP_TALKING_S = 6.0    # matches the threshold in learning.reaction_score

_LAUGH_WORDS = re.compile(
    r"^(?:\W|ha|haha+|ah+ha+|he+he+|hehe+|lol|lmao|laugh(?:s|ing|ter)?|chuckles?|giggles?)*$",
    re.I)


def is_laughter_text(text):
    """True if a transcript is nothing but laughing.

    Whisper writes laughter as "Hahaha", "(laughs)", "[LAUGHTER]" or "ha ha ha".
    Anything with a real word in it is a turn, not a reaction.
    """
    t = re.sub(r"[\[\]\(\)\*]", " ", text or "").strip()
    if not t:
        return False
    t = re.sub(r"\s+", "", t)
    return bool(_LAUGH_WORDS.match(t))


class ReactionWatcher:
    """One open window at a time: the reaction to the most recent reply."""

    def __init__(self, brain, on_reward=None, clock=time.time):
        self.brain = brain
        self.on_reward = on_reward      # called with (association, amount)
        self.clock = clock
        self._open_at = None
        self._assoc = None
        self._heard = None
        self._laughter = False
        self._touched = False
        self.log = []                   # (time, phrase, score, signals) for inspection

    @property
    def is_open(self):
        return self._open_at is not None

    def open(self, heard):
        """Call when the penguin has finished saying a reply."""
        self.close()
        assoc = getattr(self.brain, "_last_assoc", None)
        if assoc is None:               # nothing learnable was said; nothing to score
            return
        self._open_at = self.clock()
        self._assoc, self._heard = assoc, heard
        self._laughter = self._touched = False

    def laughter(self):
        if self.is_open:
            self._laughter = True

    def touched(self):
        if self.is_open:
            self._touched = True

    def tick(self):
        """Close the window once it has expired. Call it every so often."""
        if self.is_open and self.clock() - self._open_at > WINDOW_S:
            self.close()

    def close(self, next_heard=None):
        """Score the window. Pass next_heard when a new turn is what closed it."""
        if not self.is_open:
            return None
        gap = self.clock() - self._open_at
        kept = (next_heard is not None and gap < KEEP_TALKING_S and
                next_heard.strip().lower() != (self._heard or "").strip().lower())
        signals = {"laughter": self._laughter, "touched": self._touched,
                   "kept_talking": kept}
        score = 0.0
        if any(signals.values()) and self.brain.memory is not None:
            # Reinforce the association this window was opened for, not whatever
            # the brain said last: a tickle reaction can land in between.
            from learning import reaction_score
            score = reaction_score(laughter=self._laughter, touched=self._touched,
                                   spoke_again_s=gap if kept else None)
            if self._assoc in self.brain.memory.items:
                self.brain.memory.reinforce(self._assoc, score)
                if score and self.on_reward:
                    self.on_reward(self._assoc, score)
        self.log.append((self.clock(), self._assoc.phrase, score, signals))
        self._open_at = self._assoc = self._heard = None
        return score
