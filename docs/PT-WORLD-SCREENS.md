# PT world screens

First-person weapon GUIs use the native live redraw and atlas compositor. A
certified planar MD5 marker follows the accepted view-weapon pose and receives
a priority lease scoped to its owner, variant and surface. Its HDR picture
uses weapon depth ordering and leaves reconstruction geometry guides alone.
The completed display also lights the visible first-person housing of the
same weapon through its diffuse and specular material response. The renderer
measures linear RGB and bright-pixel position in four patches per display,
then tests up to four short visibility segments per receiver against the
posed first-person mesh.
`r_PTscreenbrightness` controls this light and the display. The stock authored
GUI lamp is independent. Empty, rejected or replaced tiles supply no light.

For gameplay acceptance, use `PlayEnpro.py --launch --fps` at 1440p. Equip the
plasma gun, machine gun, chaingun or BFG, fire, and read the ammo count on
the weapon during recoil. Switch away next to a wall terminal and check that the
terminal retains its own display. Repeat the motion check with RR Quality and
check that the foreground hand or weapon housing still occludes the display.
Use `--warm-timing` for matched held and moving CPU/GPU measurements.

The rigid GUI path clips the native marker footprint against accepted opaque
housing triangles and publishes the matching primitive ranges. The winning ray
hit projects back onto the marker plane for GUI UVs. Small changes in backing
depth and oblique views use the actual hit. Screens can share a housing surface.
Direct, continuation and glass-reflection hits use the same lookup. Receiver
motion, depth and normal remain the geometry's own.

The atlas holds up to 16 surfaces and redraws at most eight per frame. Nearby
screens can retain their tiles while off axis. The nearest four have redraw
priority after pending admissions, and the remaining redraws rotate through
older content. An owner change requires a backend-confirmed tile lease before
the new receiver may sample that tile. Ordinary tiles use one RGBA16F sample
for emitted RGB and scalar transmission. A tile with a native destination
colour plus additive blend replays its frozen list over black and white.
It keeps per-channel backing transmission, including amplification above one,
in the lower half of the same atlas. Only emitted RGB scales with screen
brightness or contributes to sampled screen lighting. The 16-tile atlas uses
75 MiB, including 37.5 MiB for the transmission half.

Certified freestanding GUI markers now keep their native footprint and
current owner transform. Their live atlas contribution and transmission
compose over the accepted background after Ray Reconstruction. The
optical pass puts distant markers into the transmission source before
distortion and layers closer markers over the resolved pane. Terminal
glass rays use the same marker coverage, bounded by the opaque hit.
The underlying receiver continues to supply reconstruction guides.
No freestanding dispatch is recorded when no marker projects into view.
Freestanding screens also contribute to the fresh first-bounce diffuse
lighting sampler. Backed screens retain a uniform backing proposal for
oblique views and mix it with a tighter marker-space proposal where useful.
Standalone video uses its native panel primitives. The screen samples do
not enter the stock light reservoirs. Freestanding picture layers still
have no indirect continuation path.

## Checking a build

Use Mars City's bioscanner to check both displays. At the communications
monitors, verify that one plays video while the other keeps its status
display. Cross the door and return to check screen residency.

At a lit sign, hold the camera and exposure fixed and switch
`r_PTscreenbrightness` from 0 to 1 and back to 0. Compare a nearby matte
surface, then turn away while the sign stays resident. A black screen
should contribute no light.
