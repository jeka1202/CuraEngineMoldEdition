# Mold Studio experiment — CuraEngine 5.14.1

This branch is pinned to the official **5.14.1** CuraEngine tag. The default
`mold_enabled` behavior is unchanged unless `mold_studio_enabled=true` is
provided **as a mesh setting**.

## Prototype geometry (implemented in `src/Mold.cpp`)

- Divide the slice geometry into two or four printable islands by subtracting
  0.5 mm (default) straight XY separation slots. The original model remains a
  *single Cura scene object*; the split only exists in the sliced G-code.
- Add short outward ears on the exterior at several Z intervals, then cut the
  same separation slots through those ears. They are intended for stationery
  binder clips, **not** self-clipping printed connectors.
- Optionally expand the cavity around the master by a configurable offset,
  limited by the original stock mold width.
- Cut a circular top-region pouring port and two side vent passages in a few
  highest existing sliced layers.

**This is a prototype, NOT yet a validated silicone mold generator.**
The 'top inlet' does not create a new roof above the model; it only removes
material in existing top slices. The two vent paths are approximate straight
passages; they do not detect actual air traps, and may leak silicone if left
open. Slices alone cannot be exported as individual watertight STL parts.
No Cura graphical interface settings or automatic print-bed rearrangement
have been added.

## Optional per-mesh engine settings

Stock Cura does not know these keys. A reversible configuration patch is now
provided at `tools/install_mold_settings.py`; it modifies only the selected
`fdmprinter.def.json`, saving a byte-exact `.mold-studio-original.bak` backup.
It does **not** install the modified CuraEngine executable. Run the patch only
after the engine build has been validated.

The engine handles the parameters when
they are explicitly supplied with the slicing request/CLI settings, as well as
`mold_enabled=true`. Dimensions are in Cura's *usual millimeter setting units*
(the engine converts them to micrometers via `coord_t`).

| Setting | Default | Meaning |
|---|---:|---|
| `mold_studio_enabled` | false | Opt in to prototype |
| `mold_studio_parts` | 2 | 1 (no split), 2, 3 (half + two quarters), 4 |
| `mold_studio_split_gap` | 0.5 | Slot separating parts, mm |
| `mold_studio_silicone_gap` | 0 | Additional clearance around master, mm |
| `mold_studio_tab_extension` | 8 | Ear projection from outer shell, mm |
| `mold_studio_tab_width` | 12 | Ear width along seam, mm |
| `mold_studio_tab_levels` | 2 | Number of Z bands of binder ears (0–4) |
| `mold_studio_inlet_diameter` | 12 | Circular top-region aperture, mm |
| `mold_studio_vent_diameter` | 2 | Width of two lateral vent passages, mm |
| `mold_studio_vents` | true | Enable lateral vent cuts |

## Build verification

Use the branch's **Mold Studio Windows x64 baseline** GitHub Actions workflow.
It compiles with Conan/MSVC entirely on a GitHub-hosted Windows runner and
publishes an artifact. This does not modify or require software on the user's
computer.

Never replace the installed CuraEngine executable with an experimental build
before checking packaging, runtime libraries, the engine protocol, and a
small sacrificial print. Preserve the original installed engine.

## Next production-quality steps

1. Add genuinely independent per-part meshes (not merely G-code islands) and
   relocate parts onto the printer plate automatically.
2. Generate a real top roof and continuous vertical pour inlet into the cavity.
3. Compute vent placement from local surface maxima + upward flow paths rather
   than from the 2D bounding rectangle.
4. Add outward-facing pressure lands and part registration, validate clip sizes.
5. Add Cura GUI resources for these settings and comprehensive geometry tests.
