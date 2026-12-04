"""Everything Pingu understands and every way it can answer. One source of truth.

    python firmware/intents.py          regenerate firmware/penguin/include/intents.h

Each command (intent) has a few phrases the on-robot recogniser listens for, and
several candidate responses. The robot does not know in advance which response
this household will like: the learner on the robot tries them and keeps what
gets laughs and pats. So give every command options that are genuinely
different (a line, a squawk, a trick, a deadpan), not five rewordings.

Every phrase is listened for as "Pingu <phrase>": the name is what tells the
robot you are talking to it, with no separate wake word model. ESP-SR allows
up to 200 phrases in total.

A response is a dict with any of:
  emote  an emote from brain/actions.py    trick  a trick
  move   walk / back / turn_left / turn_right / stop
  dance  bob / flap / sway
  line   text, synthesised once at build time (tools/build_voice.py)
  squawk a mood for a generated penguin call: happy excited curious confused
         sad sleepy scared angry proud giggle greet   (variant 0-2 optional)

Intents marked special=True are handled by the firmware itself rather than the
learner (teaching a word, stopping, going quiet).
"""
import hashlib
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(HERE), "brain"))
from actions import EMOTES, TRICKS, MOVES, DANCES  # noqa: E402

NAME = "pingu"

MOODS = ["happy", "excited", "curious", "confused", "sad", "sleepy", "scared",
         "angry", "proud", "giggle", "greet"]


def L(text, emote, trick=None, **kw):
    return dict(line=text, emote=emote, trick=trick, **kw)


def S(mood, emote=None, trick=None, variant=0, **kw):
    if emote is None and mood in EMOTES:
        emote = mood
    return dict(squawk=mood, emote=emote, trick=trick, variant=variant, **kw)


INTENTS = [
    ("greet", ["hello", "hi", "hey there", "good morning"], [
        L("Morning! I have been standing here all night.", "greet", "wave"),
        L("Oh, it's you. Hello!", "happy"),
        S("greet", "greet", "wave"),
        S("excited", "excited", "flap", variant=1),
        L("Hello. I was not asleep.", "sleepy", "stretch"),
    ]),
    ("goodnight", ["good night", "night night", "time for bed"], [
        L("Night. I'll be right here. I can't go anywhere.", "sleepy"),
        S("sleepy", "sleepy", "bigyawn"),
        L("Sleep well. I'll guard the desk.", "proud", "salute"),
        S("sleepy", "sleepy", variant=2),
    ]),
    ("how_are_you", ["how are you", "how are you doing", "are you okay"], [
        L("Upright. That's the main thing.", "happy"),
        L("Honestly? A bit chilly.", "curious", "shiver"),
        S("happy", "happy", variant=2),
        L("Never better. Never worse either.", "proud"),
    ]),
    ("dance", ["dance", "do a dance", "show me your moves", "shall we dance"], [
        dict(emote="excited", dance="bob", squawk="excited"),
        dict(emote="excited", dance="flap", line="Watch this."),
        dict(emote="happy", dance="sway"),
        dict(emote="proud", trick="headbang", line="Stand back."),
    ]),
    ("joke", ["tell me a joke", "say something funny", "make me laugh"], [
        L("Why can't penguins fly? Too busy being fabulous.", "giggle"),
        L("What do penguins wear on their heads? Ice caps.", "giggle", "nod"),
        L("I'd tell you a joke about ice, but it might break.", "proud"),
        dict(emote="giggle", trick="sneeze", squawk="giggle"),
        L("Knock knock. Actually, I can't knock. No knuckles.", "confused"),
    ]),
    ("wave", ["wave", "wave at me", "say hi"], [
        dict(emote="greet", trick="wave"),
        dict(emote="happy", trick="wave", squawk="greet"),
        L("Hello, hello!", "excited", "wave"),
    ]),
    ("bow", ["bow", "take a bow", "curtsy"], [
        dict(emote="proud", trick="bow"),
        L("I can't actually bend. This is my best.", "confused", "bow"),
        dict(emote="proud", trick="bow", squawk="proud"),
    ]),
    ("flap", ["flap your wings", "fly", "can you fly"], [
        dict(emote="excited", trick="flap", squawk="excited", variant=2),
        L("Penguins don't fly. We flap with dignity.", "proud", "flap"),
        L("One day.", "sad", "flap"),
    ]),
    ("spin", ["spin", "turn around", "do a spin"], [
        dict(emote="excited", trick="spin"),
        dict(emote="happy", trick="spin", squawk="happy", variant=1),
        L("Wheee. Slowly. Very slowly.", "giggle", "spin"),
    ]),
    ("come_here", ["come here", "walk", "come to me"], [
        dict(emote="happy", move="walk", squawk="happy"),
        L("On my way. Give me a minute.", "proud", move="walk"),
        dict(emote="excited", move="walk"),
    ]),
    ("stop", ["stop", "stay", "freeze"], [dict(emote="curious", move="stop")]),
    ("praise", ["good boy", "good penguin", "well done", "you are the best"], [
        L("I know.", "proud"),
        S("happy", "happy", "flap"),
        L("Thank you. I practise.", "proud", "bow"),
        dict(emote="giggle", trick="peekaboo", squawk="giggle"),
    ]),
    ("scold", ["bad penguin", "no", "naughty"], [
        S("sad", "sad"),
        L("That's fair.", "sad"),
        dict(emote="angry", squawk="angry"),
        L("I'll reflect on my choices.", "sad", "bigyawn"),
    ]),
    ("peekaboo", ["peekaboo", "where are you"], [
        dict(emote="excited", trick="peekaboo"),
        dict(emote="giggle", trick="peekaboo", squawk="giggle", variant=1),
        L("Here I am!", "excited", "peekaboo"),
    ]),
    ("salute", ["salute", "attention"], [
        dict(emote="proud", trick="salute"),
        L("Reporting for duty.", "proud", "salute"),
        S("proud", "proud", "salute", variant=1),
    ]),
    ("sing", ["sing", "sing me a song", "sing something"], [
        dict(emote="happy", dance="sway", squawk="happy", variant=1),
        L("La la la. I only know the one note.", "proud", dance="sway"),
        dict(emote="excited", squawk="excited", trick="headbang"),
    ]),
    ("home", ["i am home", "i am back", "guess who is back"], [
        L("You're back! Nothing happened. Nothing at all.", "excited", "flap"),
        S("excited", "excited", "flap"),
        L("Finally. I've been so bored.", "happy", "wave"),
        dict(emote="happy", move="walk", squawk="greet", variant=2),
    ]),
    ("leaving", ["i am going out", "see you later", "goodbye", "bye"], [
        L("Fine. I'll guard the desk.", "sad", "salute"),
        S("sad", "sad"),
        L("Take me with you. No? Fine.", "sad"),
        dict(emote="greet", trick="wave", squawk="greet"),
    ]),
    ("love", ["i love you", "you are cute", "you are adorable"], [
        L("I know. Look at me.", "proud"),
        S("giggle", "giggle", "peekaboo"),
        L("Stop it. Actually, don't stop.", "giggle"),
    ]),
    ("name", ["what is your name", "who are you"], [
        L("I'm Pingu. Small penguin, big opinions.", "proud", "salute"),
        L("Pingu. You named me.", "curious"),
        S("greet", "greet", "wave"),
    ]),
    ("cold", ["are you cold", "it is cold", "brr"], [
        dict(emote="happy", trick="shiver", squawk="scared", variant=2),
        L("I'm a penguin. This is spa weather.", "proud"),
        L("A little. Hold me?", "sad", "shiver"),
    ]),
    ("sleepy", ["are you tired", "go to sleep", "yawn"], [
        dict(emote="sleepy", trick="bigyawn", squawk="sleepy"),
        L("I could nap. I could always nap.", "sleepy", "bigyawn"),
        L("Me? Never.", "proud", "stretch"),
    ]),
    ("happy_q", ["are you happy", "do you like me"], [
        L("Very.", "happy", "nod"),
        S("happy", "happy", "flap", variant=1),
        L("Ask me after my snack.", "curious"),
    ]),
    ("sneeze", ["bless you", "sneeze", "achoo"], [
        dict(emote="giggle", trick="sneeze"),
        L("Thank you. Excuse me.", "proud", "sneeze"),
    ]),
    ("trick", ["do a trick", "show me a trick", "surprise me"], [
        dict(emote="excited", trick="peekaboo"),
        dict(emote="proud", trick="salute", squawk="proud"),
        dict(emote="excited", trick="spin"),
        dict(emote="giggle", trick="hiccup", squawk="giggle", variant=2),
        dict(emote="happy", trick="flap"),
    ]),
    ("learn_word", ["learn a new word", "learn a word", "new word"],
     [L("Okay. Say it three times.", "curious")], True),
    ("forget_words", ["forget your words", "forget everything you learned"],
     [L("Forgotten. Who are you again?", "confused")], True),
    ("quiet", ["be quiet", "shh", "quiet please"],
     [dict(emote="sad", trick=None)], True),
]

# A taught word starts out meaning nothing. Its options are the whole
# repertoire, and your reactions teach it which one you meant.
REPERTOIRE = ([dict(trick=t, emote="happy") for t in sorted(TRICKS) if t != "helpme"] +
              [dict(dance=d, emote="excited") for d in sorted(DANCES)] +
              [dict(move=m, emote="curious") for m in ("walk", "turn_left", "turn_right")])

# Lines the firmware says on its own, outside any command.
SYSTEM_LINES = {
    "teach_again": "Again.",
    "teach_done": "Got it. Now show me what it means.",
    "teach_fail": "Those didn't sound the same. Let's try again later.",
    "teach_full": "My head is full of words. Ask me to forget some.",
    "music": "Ooh, a tune!",
    "picked_up": "Whoa. Hello up here.",
    "help_me": "I've fallen over. A little help?",
    "low_battery": "My battery's getting low.",
    "boot": "Pingu, online.",
}

MOVE_NAMES = ["", "walk", "back", "turn_left", "turn_right", "stop"]
DANCE_NAMES = [""] + sorted(DANCES)


def all_lines():
    """Every distinct line, in a stable order. Index = file number on flash."""
    seen, out = set(), []
    for _, _, opts, *_ in INTENTS:
        for o in opts:
            if o.get("line") and o["line"] not in seen:
                seen.add(o["line"]); out.append(o["line"])
    for k in sorted(SYSTEM_LINES):
        t = SYSTEM_LINES[k]
        if t not in seen:
            seen.add(t); out.append(t)
    return out


def validate():
    n_phr = sum(len(p) for _, p, *_ in INTENTS)
    assert n_phr <= 200, "ESP-SR allows 200 phrases, have %d" % n_phr
    names = [n for n, *_ in INTENTS]
    assert len(names) == len(set(names))
    phrases = [p for _, ps, *_ in INTENTS for p in ps]
    for p in phrases:      # the recogniser's letter-to-sound works on plain words
        assert all(c.isalpha() or c == " " for c in p), "plain words only: %r" % p
    assert len(phrases) == len(set(phrases)), "a phrase is listed twice"
    for name, _, opts, *_ in INTENTS:
        assert 1 <= len(opts) <= 48, name
        for o in opts:
            assert o.get("emote") in EMOTES or o.get("emote") is None, (name, o)
            assert o.get("trick") in TRICKS or o.get("trick") is None, (name, o)
            assert o.get("move", "") in MOVE_NAMES, (name, o)
            assert o.get("dance", "") in DANCE_NAMES, (name, o)
            assert o.get("squawk") in MOODS or o.get("squawk") is None, (name, o)
            assert len(o.get("line") or "") <= 120, (name, o)
    return n_phr


def _opt_row(o, lines):
    e = sorted(EMOTES).index(o["emote"]) if o.get("emote") else 255
    t = sorted(TRICKS).index(o["trick"]) if o.get("trick") else 255
    m = MOVE_NAMES.index(o.get("move", "") or "")
    d = DANCE_NAMES.index(o.get("dance", "") or "")
    li = lines.index(o["line"]) if o.get("line") else 0xFFFF
    sq = MOODS.index(o["squawk"]) if o.get("squawk") else 255
    v = o.get("variant", 0)
    return (e, t, m, d, li, sq, v)


def generate(out_path):
    n_phr = validate()
    lines = all_lines()
    rows, starts, counts = [], [], []
    for _, _, opts, *_ in INTENTS:
        starts.append(len(rows)); counts.append(len(opts))
        rows += [_opt_row(o, lines) for o in opts]
    rep_rows = [_opt_row(o, lines) for o in REPERTOIRE]
    vocab = hashlib.sha1(repr((rows, rep_rows, [n for n, *_ in INTENTS])).encode()).hexdigest()[:8]

    h = ["// GENERATED by firmware/intents.py - do not edit. Change intents.py and rerun.",
         "#pragma once", "#include <stdint.h>", "",
         "#define PINGU_NAME \"%s\"" % NAME,
         "#define N_INTENTS %d" % len(INTENTS),
         "#define N_PHRASES %d" % n_phr,
         "#define N_LINES %d" % len(lines),
         "#define N_REPERTOIRE %d" % len(rep_rows),
         "#define VOCAB_HASH 0x%sUL" % vocab, "",
         "struct Opt { uint8_t emote, trick, move, dance; uint16_t line; uint8_t squawk, variant; };",
         "struct Phrase { uint8_t intent; const char* text; };", ""]
    h.append("enum Intent {")
    for i, (name, *_rest) in enumerate(INTENTS):
        h.append("  IN_%s = %d," % (name.upper(), i))
    h.append("};")
    h.append("static const char* const INTENT_NAMES[N_INTENTS] = {%s};"
             % ", ".join('"%s"' % n for n, *_ in INTENTS))
    h.append("static const bool INTENT_SPECIAL[N_INTENTS] = {%s};"
             % ", ".join("true" if len(x) > 3 and x[3] else "false" for x in INTENTS))
    h.append("// Every phrase is said after the name: \"%s <phrase>\"." % NAME)
    h.append("static const Phrase PHRASES[N_PHRASES] = {")
    for i, (_, ps, *_r) in enumerate(INTENTS):
        for p in ps:
            h.append('  {%d, "%s %s"},' % (i, NAME, p))
    h.append("};")
    h.append("static const uint16_t OPT_START[N_INTENTS] = {%s};" % ", ".join(map(str, starts)))
    h.append("static const uint8_t OPT_COUNT[N_INTENTS] = {%s};" % ", ".join(map(str, counts)))
    h.append("static const Opt OPTS[%d] = {" % len(rows))
    for r in rows:
        h.append("  {%d, %d, %d, %d, %d, %d, %d}," % r)
    h.append("};")
    h.append("static const Opt REPERTOIRE[N_REPERTOIRE] = {")
    for r in rep_rows:
        h.append("  {%d, %d, %d, %d, %d, %d, %d}," % r)
    h.append("};")
    h.append("static const char* const MOVE_NAMES[] = {%s};" % ", ".join('"%s"' % m for m in MOVE_NAMES))
    h.append("static const char* const DANCE_NAMES[] = {%s};" % ", ".join('"%s"' % d for d in DANCE_NAMES))
    for k in sorted(SYSTEM_LINES):
        h.append("#define LINE_%s %d" % (k.upper(), lines.index(SYSTEM_LINES[k])))
    h.append("// Lines, for reference; the audio is /voice/<n>.adp on the robot's flash.")
    for i, t in enumerate(lines):
        h.append("//  %3d  %s" % (i, t))
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    open(out_path, "w").write("\n".join(h) + "\n")
    return len(INTENTS), n_phr, len(lines), len(rows)


if __name__ == "__main__":
    out = os.path.join(HERE, "penguin", "include", "intents.h")
    n_i, n_p, n_l, n_o = generate(out)
    print("%d commands, %d phrases (max 200), %d responses, %d lines -> %s"
          % (n_i, n_p, n_o, n_l, os.path.relpath(out)))
