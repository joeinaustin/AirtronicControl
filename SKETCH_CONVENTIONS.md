# Sketch / Folder Conventions (AirtronicControl)

## RULE: NO NESTING — every .ino lives in its own folder
- Each Arduino sketch is a folder whose name EXACTLY matches the .ino file name:
  `<Folder>/<Folder>.ino` (Arduino requires this to compile/open the sketch).
- Do NOT put a sketch inside another sketch/project folder. No nesting.
  - Wrong: `Kilo-bridge-2ndtry/AmbientOnly.ino` (ino loose in another sketch's folder)
  - Wrong: `A/A/B/B.ino` (nested folders)
  - Right: `AmbientOnly/AmbientOnly.ino` (its own top-level folder, sibling to other projects)
- New sketch = new top-level folder next to the existing projects, not inside one.

## Current sketches (top-level, each its own folder)
- `Kilo-bridge-2ndtry/Kilo-bridge-2ndtry.ino` — main bridge firmware
- `AmbientOnly/AmbientOnly.ino` — minimal ambient (0x1FFE0) filter diagnostic (standalone, not nested in Kilo-bridge-2ndtry)

## Serial
- See `SERIAL_NOTES.md` for COM18 / 115200 procedure and the rule to close serial before flashing.
- I verify via serial; the user flashes externally. Keep COM18 free while the user flashes.