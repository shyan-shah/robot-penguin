"""Host-side runner: hears, thinks, talks, learns, and drives the robot.

Split of responsibilities is deliberate. The ESP32 owns the millisecond work -
servo loop, balance, fall detection, getting back up - and keeps doing all of it
if this process dies. This process owns the slow, expensive work: speech
recognition, the LLM, text to speech, and the learned memory. The robot is never
waiting on the network to stay upright.

    python run.py              type at it (no microphone needed)
    python run.py --voice      talk to it: mic in, speech out, dances to music

Learning, end to end:
  1. A reply from the cloud is taught to the associative memory (brain.respond).
  2. A reaction window opens when the reply finishes (feedback.ReactionWatcher):
     a laugh, a pat on the head or carrying on talking reinforces it; asking
     again marks it down.
  3. Once an association is strong enough, the penguin answers it itself,
     instantly and without the network, and keeps learning from the reaction.
  4. Every change is saved to state/memory.json and mirrored to the robot, so
     the ESP32 holds the same memory in flash for when the host is offline.
"""
import argparse
import asyncio
import json
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from actions import EMOTES, TRICKS
from brain import PenguinBrain
from feedback import ReactionWatcher, is_laughter_text
from learning import AssociativeMemory
import beak_sync

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = int(os.environ.get("PENGUIN_PORT", "8765"))
STATE = os.environ.get("PENGUIN_STATE", os.path.join(HERE, "state"))

# Behaviours travel to the robot as an index into the sorted name list, the same
# encoding as learning.export_bin and the firmware's EMOTE_NAMES / TRICK_NAMES.
_EMOTE_IDX = {k: i for i, k in enumerate(sorted(EMOTES))}
_TRICK_IDX = {k: i for i, k in enumerate(sorted(TRICKS))}


class Robot:
    """One connected penguin."""

    def __init__(self, verbose=False):
        self.ws = None
        self.events = asyncio.Queue()
        self.verbose = verbose
        self.on_connect = None

    async def send(self, **payload):
        if self.ws is None:
            if self.verbose and "beak" not in payload and "learn" not in payload:
                print("   [no robot connected: %s]" % json.dumps(payload))
            return
        try:
            await self.ws.send(json.dumps(payload))
        except Exception:
            pass                                   # disconnect is handled by the reader

    async def act(self, action):
        await self.send(**{k: (v or "") for k, v in action.items() if k != "say"})

    async def learn(self, assoc, phrase=None):
        """Mirror one association to the robot's flash memory.

        `strength` is sent so a resync after reconnecting sets the value rather
        than adding to it: the firmware's teach() reinforces on a merge, which
        would otherwise inflate every association each time Wi-Fi blipped.
        """
        await self.send(learn={"phrase": (phrase or assoc.phrase)[:96],
                               "say": assoc.say[:160],
                               "emote": _EMOTE_IDX.get(assoc.emote, 255),
                               "trick": _TRICK_IDX.get(assoc.trick, 255),
                               "strength": round(assoc.strength, 3)})

    async def reward(self, assoc, amount):
        await self.send(reward={"phrase": assoc.phrase[:96], "amount": round(amount, 3)})

    async def sync(self, memory):
        for a in list(memory.items):
            await self.learn(a)
            await asyncio.sleep(0.005)             # do not flood a 512-byte rx buffer

    async def speak(self, text, tts=None):
        """Play audio and drive the beak from it.

        With a TTS that streams PCM, the beak follows the real envelope. Without
        one it falls back to estimating syllables from the text.
        """
        if tts is None or not getattr(tts, "fs", None) and not hasattr(tts, "load"):
            keys = beak_sync.from_text(text)
            t0 = time.time()
            for t, ang in keys:
                await asyncio.sleep(max(0.0, t - (time.time() - t0)))
                await self.send(beak=round(ang, 1))
            await self.send(beak=0)
            return
        if hasattr(tts, "load"):
            await asyncio.to_thread(tts.load)
        drv = beak_sync.BeakDriver(fs=tts.fs, frame=tts.block)
        n = 0
        async for block in tts.stream(text):
            ang = drv.push(block)
            n += 1
            if n % 2 == 0:                          # ~30 Hz is plenty for a servo
                await self.send(beak=round(ang, 1))
        await self.send(beak=round(drv.close(), 1))
        await self.send(beak=0)


async def handle_robot(ws, robot):
    robot.ws = ws
    print("[robot connected]")
    if robot.on_connect:
        asyncio.create_task(robot.on_connect())
    try:
        async for raw in ws:
            try:
                d = json.loads(raw)
            except Exception:
                continue
            if "event" in d:
                await robot.events.put(d["event"])
    finally:
        robot.ws = None
        print("[robot disconnected]")


# Robot events the penguin should say something about, and the persona tag to use.
EVENT_TAG = {"falling": None, "down_back": None, "down_front": None,
             "down_side": None, "recovered": "fell", "stuck": "stuck",
             "righted": "picked_up", "pat": None, "tickled": "tickled"}

# What a speech recogniser makes of "Pingu". Only matched as a whole word.
NAME_RE = re.compile(r"\b(?:hey\s+|hi\s+|ok\s+|okay\s+|oi\s+)?"
                     r"(pingu|pingo|pingoo|pinku|bingu|pengu|penguin|ping\s?goo)\b[,.!?]?\s*",
                     re.I)
FOLLOW_UP_S = 20.0      # after it speaks, it keeps listening without its name


def addressed(text):
    """(was it spoken to, the text with its name taken out)."""
    m = NAME_RE.search(text)
    if not m:
        return False, text
    cleaned = (text[:m.start()] + " " + text[m.end():]).strip(" ,.!?")
    return True, cleaned or text


class Conversation:
    """Everything that turns something heard into something said and learned."""

    def __init__(self, robot, brain, memory, tts=None, mic=None, save_path=None):
        self.robot, self.brain, self.memory = robot, brain, memory
        self.tts, self.mic = tts, mic
        self.save_path = save_path
        self.lock = asyncio.Lock()
        self.last_spoke_at = 0.0
        self.speaking = False
        self.watcher = ReactionWatcher(brain, on_reward=self._on_reward)

    # ------------------------------------------------------------ learning
    def _on_reward(self, assoc, amount):
        print("       [learned: %+.2f for \"%s\" -> strength %.2f]"
              % (amount, assoc.phrase, assoc.strength))
        asyncio.get_running_loop().create_task(self.robot.reward(assoc, amount))
        self.save()

    def save(self):
        if self.memory is None or not self.save_path:
            return
        os.makedirs(os.path.dirname(self.save_path), exist_ok=True)
        tmp = self.save_path + ".tmp"
        self.memory.save(tmp)
        os.replace(tmp, self.save_path)            # never a half-written memory

    def export(self):
        if self.memory is not None and self.save_path:
            n = self.memory.export_bin(os.path.join(os.path.dirname(self.save_path), "learned.bin"))
            print("[memory] %d associations saved, %d bytes for the robot's flash"
                  % (len(self.memory.items), n))

    # ------------------------------------------------------------- talking
    async def say(self, action):
        self.speaking = True
        if self.mic:
            self.mic.mute_until(time.time() + 3600)
        try:
            await self.robot.act(action)
            await self.robot.speak(action["say"], self.tts)
        finally:
            if self.mic:
                self.mic._muted_until = time.time() + 0.35   # room echo tail
            self.speaking = False
            self.last_spoke_at = time.time()

    def _print_action(self, action):
        lat = self.brain.last_latency or {}
        src = self.brain.last_source or "?"
        print("pingu> %s" % action["say"])
        print("       [%s%s%s%s] %s%s"
              % (action["emote"],
                 " +" + action["trick"] if action["trick"] else "",
                 " +" + action["move"] if action["move"] else "",
                 " +" + action["dance"] if action["dance"] else "",
                 {"memory": "learned reply, no cloud call", "cloud": "cloud",
                  "offline": "NO NETWORK, from memory"}.get(src, src),
                 "  first word %.2fs" % lat["first_word_s"]
                 if src == "cloud" and lat.get("first_word_s") else ""))

    async def turn(self, heard):
        """Someone said something to the penguin."""
        async with self.lock:
            self.watcher.close(next_heard=heard)       # score the last reply first
            action = await asyncio.to_thread(self.brain.respond, heard)
            self._print_action(action)
            if self.brain.last_source == "cloud" and self.brain._last_assoc is not None:
                await self.robot.learn(self.brain._last_assoc, heard)
                self.save()
            elif self.brain.last_source in ("memory", "offline"):
                self.save()                            # hits and recency changed
            await self.say(action)
            self.watcher.open(heard)

    async def react(self, tag, **fmt):
        """Something happened to the penguin and nobody said anything."""
        async with self.lock:
            action = await asyncio.to_thread(self.brain.react, tag, **fmt)
            self._print_action(action)
            await self.say(action)

    def laughter(self):
        if self.watcher.is_open:
            print("       [heard laughter]")
        self.watcher.laughter()

    def touched(self):
        if self.watcher.is_open:
            print("       [felt a pat]")
        self.watcher.touched()

    def listening_without_name(self):
        return time.time() - self.last_spoke_at < FOLLOW_UP_S


# ------------------------------------------------------------------ loops
async def event_loop(robot, conv):
    while True:
        ev = await robot.events.get()
        print("[event] %s" % ev)
        if ev in ("pat", "tickled"):
            conv.touched()
        tag = EVENT_TAG.get(ev)
        if tag is not None:
            await conv.react(tag)


async def ticker(conv):
    while True:
        await asyncio.sleep(0.5)
        conv.watcher.tick()


def print_memory(memory, n=12):
    if memory is None:
        print("[memory] off")
        return
    items = sorted(memory.items, key=lambda a: a.decayed(), reverse=True)
    from learning import STRONG
    strong = sum(1 for a in items if a.decayed() >= STRONG)
    print("[memory] %d associations, %d strong enough to answer offline; stats %s"
          % (len(items), strong, memory.stats))
    for a in items[:n]:
        print("   %4.2f %s  \"%s\" -> \"%s\""
              % (a.decayed(), "*" if a.decayed() >= STRONG else " ", a.phrase, a.say[:60]))


async def console_loop(conv, keep_running=False):
    loop = asyncio.get_running_loop()
    while True:
        line = await loop.run_in_executor(None, sys.stdin.readline)
        if not line:
            if keep_running:                       # no terminal (a service, a
                await asyncio.Event().wait()       # background job): keep listening
            break
        line = line.strip()
        if not line:
            continue
        if line in ("/quit", "/q"):
            break
        if line == "/memory":
            print_memory(conv.memory)
        elif line == "/laugh":
            conv.laughter()
        elif line == "/pat":
            conv.touched()
        elif line.startswith("/"):                 # /startled, /tickled, /music ...
            tag = line[1:].split()[0]
            if tag == "tickled":
                conv.touched()
            await conv.react(tag)
        else:
            await conv.turn(line)


async def idle_loop(conv, quiet_s=240.0):
    """Say something unprompted when the room has been quiet for a while.

    A desk robot that only ever responds reads as switched off between
    conversations. The interval is deliberately long and jittered - a penguin
    that pipes up every thirty seconds stops being charming very quickly.
    """
    import random
    while True:
        await asyncio.sleep(quiet_s * random.uniform(0.7, 1.8))
        if time.time() - max(conv.brain._last_t, conv.last_spoke_at) < quiet_s:
            continue
        if conv.lock.locked():
            continue
        await conv.react("idle")


async def voice_loop(conv, mic, stt, always_listen=False):
    """Mic -> (music watcher, voice activity) -> transcript -> turn or reaction."""
    from audio import Segmenter, laugh_score, LAUGH_THRESHOLD
    from music import MusicWatcher

    seg = Segmenter()
    music = MusicWatcher()
    dancing = {"on": False}
    print("[voice] loading speech recogniser (%s)..." % stt.model_name)
    await asyncio.to_thread(stt.load)
    await mic.start()
    print("[voice] listening. Say \"Pingu\" to get its attention.")

    async def utterance(x):
        lscore = laugh_score(x)
        text = (await asyncio.to_thread(stt.transcribe, x)).strip()
        words = re.findall(r"[a-z']+", text.lower())
        if is_laughter_text(text) or (lscore >= LAUGH_THRESHOLD and len(words) <= 1):
            conv.laughter()
            return
        if not words:
            return
        spoken_to, cleaned = addressed(text)
        if dancing["on"] and not spoken_to:
            return                                 # lyrics, not a person
        if not (spoken_to or always_listen or conv.listening_without_name()):
            print("   (heard, not for me: %s)" % text)
            return
        print("you  > %s" % text)
        await conv.turn(cleaned)

    async def music_started(bpm, style):
        dancing["on"] = True
        print("[music] %.0f bpm -> %s" % (bpm, style))
        await conv.react("music", bpm=bpm)
        # Speaking muted the mic, so the beat phase is stale. Give the tracker
        # a fresh second and a half of music, then start the dance on a beat.
        music.bt_wait = music.bt.n_frames + int(1.5 / music.hop_s)
        while dancing["on"] and music.bt.n_frames < music.bt_wait:
            await asyncio.sleep(0.05)
        if not dancing["on"]:
            return
        wait = music.next_beat_in()
        if wait is not None:
            await asyncio.sleep(wait)
        await conv.robot.send(dance=music.style() or style)

    async for hop in mic.hops():
        ev = music.push(hop)
        if ev == "start":
            asyncio.create_task(music_started(music.bpm, music.style()))
        elif ev == "stop":
            dancing["on"] = False
            print("[music] stopped")
            await conv.robot.send(move="stop")
        x = seg.push(hop)
        if x is not None:
            asyncio.create_task(utterance(x))


# ------------------------------------------------------------------- main
async def main(args):
    os.makedirs(STATE, exist_ok=True)
    mem_path = os.path.join(STATE, "memory.json")
    memory = None if args.no_learning else AssociativeMemory(mem_path)
    brain = PenguinBrain(memory=memory)
    robot = Robot(verbose=not args.voice)

    tts = mic = stt = None
    if args.voice:
        from audio import MicSource, PiperTTS, WhisperSTT
        mic, stt = MicSource(), WhisperSTT()
        if not args.no_tts:
            tts = PiperTTS()
            print("[voice] loading voice...")
            await asyncio.to_thread(tts.load)

    conv = Conversation(robot, brain, memory, tts=tts, mic=mic, save_path=mem_path)
    robot.on_connect = (lambda: robot.sync(memory)) if memory else None
    if memory is not None:
        print_memory(memory, n=5)

    try:
        import websockets
    except ImportError:
        print("websockets not installed - running console only "
              "(pip install websockets to drive a real robot)")
        websockets = None

    tasks = [asyncio.create_task(console_loop(conv, keep_running=args.voice)),
             asyncio.create_task(event_loop(robot, conv)),
             asyncio.create_task(idle_loop(conv)),
             asyncio.create_task(ticker(conv))]
    if args.voice:
        tasks.append(asyncio.create_task(voice_loop(conv, mic, stt, args.always_listen)))
    server = None
    if websockets:
        server = await websockets.serve(lambda ws, *a: handle_robot(ws, robot), "0.0.0.0", PORT)
        print("listening for the penguin on ws://0.0.0.0:%d" % PORT)
    print("type to talk to it;  /laugh /pat  to react to its last line;  "
          "/startled /tickled /music for events;  /memory;  /q to quit")
    try:
        done, pending = await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
        for t in done:
            if t.exception():
                raise t.exception()
    finally:
        for t in tasks:
            t.cancel()
        conv.watcher.close()
        conv.save()
        conv.export()
        if mic:
            mic.stop()
        if server:
            server.close()


def parse(argv=None):
    p = argparse.ArgumentParser(description="Run Pingu's brain.")
    p.add_argument("--voice", action="store_true", help="microphone in, speech out")
    p.add_argument("--no-tts", action="store_true", help="with --voice: listen but do not speak aloud")
    p.add_argument("--always-listen", action="store_true",
                   help="answer everything it hears, not just when called by name")
    p.add_argument("--no-learning", action="store_true", help="run without the learned memory")
    return p.parse_args(argv)


if __name__ == "__main__":
    try:
        asyncio.run(main(parse()))
    except KeyboardInterrupt:
        pass
