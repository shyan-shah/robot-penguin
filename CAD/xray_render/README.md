# X-ray render

Clear printed shells with the electronics inside, rendered in Blender Cycles.
Output: `CAD/renders/xray_back.png` (1080 x 1350).

```bash
pip install bpy cadquery-ocp numpy pillow
cd CAD/xray_render
python step2mesh.py ../exports/penguin.stp mesh   # servos, switch, USB from the STEP
python scene.py out.png 1080 1350 128 back        # views: back, front, side
```

Printed parts and the servo, switch and battery holder dummies come from the
CAD exports in their real positions. The ESP32 board, perfboard, speaker, mic and
all wiring are modelled in `scene.py` at the positions in docs/COMPONENTS.md; the
wire routes are illustrative, not a wiring plan. Flippers are rotated to hang
down (the rest pose). About 9 minutes on 2 CPU cores at 128 samples.
