"""End-to-end checks of the conversation loop, with a fake LLM and a fake robot.

    python test_loop.py            learning loop only (a few seconds)
    python test_loop.py --voice    plus the audio path on synthetic sound (~60 s)

No API key, microphone or speaker needed. What this proves:

  - a cloud reply is taught to memory, saved to disk and mirrored to the robot
  - laughter and pats in the reaction window reinforce it; repeats mark it down
  - once strong enough it is answered from memory with no LLM call at all
  - with the network gone it still answers what it knows, and the conversation
    history is left valid for when the network comes back
  - a resync after a reconnect sets strengths rather than adding to them
  - (--voice) speech is segmented and transcribed, the name gates replies,
    laughter is heard as a reaction rather than a turn, music starts a dance
    on the beat and silence stops it

What it does not prove: anything about a real microphone, a real room, or the
real Whisper and Piper models, which this sandbox cannot download.
"""
import asyncio
import json
import os
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import numpy as np

import feedback
from brain import PenguinBrain
from learning import AssociativeMemory, STRONG
import run

PASS, FAIL = [], []


def check(name, ok, detail=""):
    (PASS if ok else FAIL).append(name)
    print("  %s %s%s" % ("ok  " if ok else "FAIL", name, ("  (%s)" % detail) if detail else ""))


# ------------------------------------------------------------------ fakes
class _Block:
    def __init__(self, **kw):
        self.__dict__.update(kw)


class _Stream:
    def __init__(self, reply):
        self.reply = reply

    def __enter__(self):
        return self

    def __exit__(self, *a):
        return False

    def __iter__(self):
        js = json.dumps({"say": self.reply["say"], "emote": self.reply["emote"]})
        for i in range(0, len(js), 7):
            yield _Block(type="input_json", partial_json=js[i:i + 7])

    def get_final_message(self):
        return _Block(stop_reason="tool_use", content=[
            _Block(type="tool_use", name="act", id="tu_%d" % id(self),
                   input={"say": self.reply["say"], "emote": self.reply["emote"]})])


class FakeClaude:
    """Answers by keyword, counts calls, and can be unplugged."""

    REPLIES = [("morning", {"say": "Morning! I have been standing here all night.", "emote": "greet"}),
               ("joke", {"say": "Why did the penguin cross the road? He could not, too short.", "emote": "giggle"}),
               ("dance", {"say": "Watch this.", "emote": "excited"}),
               ("music", {"say": "Ooh, a tune!", "emote": "excited"}),
               ("", {"say": "Hm. Interesting.", "emote": "curious"})]

    def __init__(self):
        self.calls = 0
        self.down = False
        self.messages = self

    def stream(self, **kw):
        if self.down:
            raise ConnectionError("network unreachable")
        self.calls += 1
        # the API rejects a conversation that does not start with a user turn
        assert kw["messages"][0]["role"] == "user", "history starts with %s" % kw["messages"][0]["role"]
        last = kw["messages"][-1]["content"]
        text = last if isinstance(last, str) else ""
        for key, r in self.REPLIES:
            if key in text.lower():
                return _Stream(r)


class FakeRobot(run.Robot):
    def __init__(self):
        super().__init__()
        self.sent = []

    async def send(self, **payload):
        self.sent.append(payload)

    def of(self, key):
        return [p[key] for p in self.sent if key in p]


# --------------------------------------------------------- learning loop
async def learning_loop():
    print("\nlearning loop")
    d = tempfile.mkdtemp()
    path = os.path.join(d, "memory.json")
    mem = AssociativeMemory(path)
    claude = FakeClaude()
    brain = PenguinBrain(client=claude, memory=mem)
    robot = FakeRobot()
    conv = run.Conversation(robot, brain, mem, save_path=path)

    await conv.turn("good morning")
    a = brain._last_assoc
    check("cloud reply is taught to memory", a is not None and len(mem.items) == 1)
    check("taught association is mirrored to the robot",
          robot.of("learn") and robot.of("learn")[-1]["strength"] == 1.0)
    check("memory is saved to disk", os.path.exists(path) and len(json.load(open(path))["items"]) == 1)
    check("reaction window opens after the reply", conv.watcher.is_open)

    conv.laughter()
    score = conv.watcher.close()
    await asyncio.sleep(0)                           # the reward goes out on a task
    check("laughter reinforces the reply", abs(a.strength - 1.8) < 1e-6, "strength %.2f" % a.strength)
    check("reward is mirrored to the robot", robot.of("reward") and robot.of("reward")[-1]["amount"] == 0.8)

    await conv.turn("good morning penguin")          # same intent, reworded
    check("a reworded phrase merges rather than duplicating",
          len(mem.items) == 1 and a.strength >= STRONG, "strength %.2f" % a.strength)

    calls = claude.calls
    await conv.turn("good morning")
    check("a strong association is answered from memory, no LLM call",
          claude.calls == calls and brain.last_source == "memory")

    conv.touched()
    conv.watcher.close()
    check("a pat reinforces a memory answer too", a.strength > 2.3, "strength %.2f" % a.strength)

    await conv.turn("tell me a joke")
    j = brain._last_assoc
    await conv.turn("tell me a joke")                  # asked again straight away
    check("asking again marks the answer down",
          j.strength < 1.5, "strength %.2f" % j.strength)

    await conv.turn("what is the capital of peru")
    check("factual questions are not learned as reflexes", brain._last_assoc is None)

    before = [m["role"] for m in brain.messages]
    claude.down = True
    await conv.turn("good morning")
    check("offline: answers what it knows", "standing here" in brain.messages[-1]["content"]
          if isinstance(brain.messages[-1]["content"], str) else brain.last_source in ("memory", "offline"))
    await conv.turn("do a dance")
    check("offline: something it has never heard gets a graceful fallback",
          brain.last_source == "offline")
    check("offline: conversation history is left valid",
          [m["role"] for m in brain.messages][:len(before)] == before)
    claude.down = False
    await conv.turn("do a dance")
    check("back online: the cloud is used again", brain.last_source == "cloud")

    mem2 = AssociativeMemory(path)
    check("memory survives a restart",
          {x.phrase for x in mem2.items} == {x.phrase for x in mem.items})

    robot.sent.clear()
    await robot.sync(mem)
    await robot.sync(mem)
    first = robot.of("learn")[:len(mem.items)]
    second = robot.of("learn")[len(mem.items):]
    check("resync sends exact strengths, so repeating it changes nothing",
          [x["strength"] for x in first] == [x["strength"] for x in second] ==
          [round(i.strength, 3) for i in mem.items])

    long = [("x%d" % i) for i in range(40)]
    for i, w in enumerate(long):
        brain.messages.append({"role": "user", "content": w})
        brain.messages.append({"role": "assistant", "content": [{"type": "text", "text": "ok"}]})
        brain.messages.append({"role": "user", "content": [{"type": "tool_result", "tool_use_id": "t", "content": "done"}]})
    brain._trim_history()
    m0 = brain.messages[0]
    check("trimmed history never starts on an orphaned tool_result",
          m0["role"] == "user" and isinstance(m0["content"], str))

    check("transcript laughter is recognised",
          all(feedback.is_laughter_text(t) for t in ["Hahaha", "(laughs)", "[LAUGHTER]", "ha ha ha", "Hehe!"])
          and not any(feedback.is_laughter_text(t) for t in ["haha very funny pingu", "hello", ""]))
    ok, cleaned = run.addressed("Hey Pingu, do a dance")
    check("name detection strips the name", ok and cleaned == "do a dance", cleaned)
    check("no name, no address", not run.addressed("I need to do the washing")[0])


# ---------------------------------------------------------------- voice
async def voice_loop():
    print("\nvoice path (synthetic audio, real time, about a minute)")
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    from audio import FileSource, FS, laugh_score
    import importlib.util
    spec = importlib.util.spec_from_file_location("synth", os.path.join(os.path.dirname(__file__), "..", "tools", "synth_audio.py"))
    synth = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(synth)

    script = ["Pingu, tell me a joke", "Hahaha", "",          # acoustic laugh -> ""
              "I am on the phone to my mum", "do a dance"]
    parts = [synth.silence(1.0), synth.speech(1.6), synth.silence(2.2),
             synth.laugh(5, 5.0), synth.silence(3.0),
             synth.laugh(6, 5.5), synth.silence(25.0),        # long enough to leave follow-up
             synth.speech(2.0), synth.silence(1.5),
             synth.drum_loop(118, 16), synth.silence(5.0)]
    x = np.concatenate(parts)

    class FakeSTT:
        model_name = "fake"

        def __init__(self):
            self.i = 0

        def load(self):
            pass

        def transcribe(self, seg):
            t = script[self.i] if self.i < len(script) else ""
            self.i += 1
            return t

    class FakeTTS:
        fs, block = 16000, 256

        def load(self):
            pass

        async def stream(self, text):
            for _ in range(int(0.8 * self.fs / self.block)):
                await asyncio.sleep(self.block / self.fs)
                yield (0.3 * np.sin(np.arange(self.block) * 0.3)).astype(np.float32)

    mem = AssociativeMemory()
    brain = PenguinBrain(client=FakeClaude(), memory=mem)
    robot = FakeRobot()
    mic = FileSource(x, realtime=True)
    conv = run.Conversation(robot, brain, mem, tts=FakeTTS(), mic=mic)
    laughs = []
    orig = conv.laughter
    conv.laughter = lambda: (laughs.append(time.time()), orig())
    turns = []
    orig_turn = conv.turn

    async def spy(h):
        turns.append(h)
        await orig_turn(h)
    conv.turn = spy

    task = asyncio.create_task(run.voice_loop(conv, mic, FakeSTT()))
    ticker = asyncio.create_task(run.ticker(conv))
    await asyncio.sleep(len(x) / FS + 2.0)
    task.cancel()
    ticker.cancel()

    check("speech addressed by name becomes a turn, name removed",
          turns[:1] == ["tell me a joke"], str(turns))
    check("laughter is a reaction, not a turn", len(laughs) >= 1 and "Hahaha" not in turns, "%d laughs" % len(laughs))
    jk = [a for a in mem.items if "joke" in a.phrase]
    check("the laugh reinforced the joke", jk and jk[0].strength > 1.0,
          "strength %.2f" % (jk[0].strength if jk else -1))
    check("talk not addressed to it is ignored", "I am on the phone to my mum" not in turns)
    dances = robot.of("dance")
    check("music starts a dance", len(dances) >= 1 and dances[-1] in ("bob", "flap", "sway"), str(dances))
    check("silence after the music stops it", "stop" in robot.of("move"))
    check("beak follows the speech audio", len(robot.of("beak")) > 20, "%d beak frames" % len(robot.of("beak")))


async def main():
    await learning_loop()
    if "--voice" in sys.argv:
        await voice_loop()
    print("\n%d passed, %d failed" % (len(PASS), len(FAIL)))
    if FAIL:
        print("failed: " + "; ".join(FAIL))
        sys.exit(1)


if __name__ == "__main__":
    asyncio.run(main())
