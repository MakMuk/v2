# Line Art Importer
Turns a PNG, JPG, BMP or GIF into editable line art. Open the editor and press **Art**.

- Straight runs become single stretched squares, round blobs single balls, solid areas a few overlapping rectangles.
- GIFs become a looping spawn-trigger chain that swaps frames with move triggers. Parts that never change are drawn once.
- Flat areas can be filled with their own color, one channel per color.
- GIF frames can be spread out above the art for editing, or stacked in one place.
- One **Undo** removes the whole import.
