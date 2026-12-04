# Legacy: the PC-linked phrase memory

`learning.cpp/.h` are the robot half of the earlier design, where a PC did the
listening and talking and the robot kept a flash copy of the phrases it had
learned (see `brain/learning.py` and `tools/check_parity.py`).

The robot now does all of that itself (`penguin/lib/pingu/`), so these files are
no longer built. They are kept because `tools/check_parity.py` documents and
tests the bit-exact match between them and the Python host memory.
