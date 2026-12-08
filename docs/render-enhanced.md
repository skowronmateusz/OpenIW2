# Enhanced rendering mode

An openiw2 addition with no counterpart in the original game. The default renderer keeps the original look (docs/spec);
`r_enhanced 1` switches to a second set of pipelines with dynamic sun shadows of moving objects, cached sun shadow cascades of
the world, ambient occlusion and contact shadows, temporal anti-aliasing, GGX specular with sky and screen-space reflections, shadows of
the effect lights, sun shafts, an optional film grade and motion blur, a 16-bit float scene, a highlight tone curve, bloom of
the light above display white, mild auto exposure and extended dynamic range (EDR) output.
Everything here is our own design from public techniques (references at the end). It is not derived from the shipped game
shaders, and none of it is a specification of the original.

Where this mode depends on what the original data means (the lightmap and its sun mask, the light grid, the sun direction and
colour), it uses the meaning given in docs/spec (material.md "Lightmaps", lightgrid.md).

## Switching it on

| Cvar | Default | Meaning |
|---|---|---|
| `r_enhanced` | 0 | 1 = enhanced mode. Read when the renderer starts (like `r_aaSamples`), so it applies at the next start. |
| `r_enhPreset` | 1 | Quality preset: 0 low, 1 medium, 2 high, 3 ultra (high plus ray-traced global illumination; on GPUs without hardware ray tracing it is the high preset), 4 custom. Picking 0..3 writes that preset's value into every option of the page (see "Presets"). |
| `r_enhSunShadows` | 2 | Sun shadows of moving objects: 0 off, 1 low (1024², 4 taps), 2 medium (2048², 8 taps), 3 high (two 2048² cascades, 12 taps). |
| `r_enhGridPerPixel` | 1 | Light-grid lattice per model instead of one sample per model. |
| `r_enhTonemap` | 1 | Highlight shoulder instead of the clip at white. |
| `r_enhBloom` | 1 | Bloom of the light above display white. |
| `r_enhBloomIntensity` | 0.06 | Bloom strength (0..1). |
| `r_enhAutoExposure` | 1 | Mild auto exposure (off in the low preset). |
| `r_enhExposureBias` | 0 | Exposure offset in EV (-2..2). |
| `r_enhEdr` | 1 | EDR output on displays that offer it (Liquid Retina XDR, HDR monitors). |
| `r_enhWorldShadows` | 1 | Sun shadow cascades of the world and static models: 0 off, 1 two cascades (1100 / 4500 units), 2 three (700 / 2400 / 8000). |
| `r_enhAO` | 1 | Ground-truth ambient occlusion on the baked and probe light. |
| `r_enhAOStrength` | 0.7 | AO strength (0..1). |
| `r_enhContactShadows` | 1 | Short screen-space rays towards the sun (thin and near contact). |
| `r_enhTAA` | 1 | Temporal anti-aliasing. |
| `r_enhGGX` | 1 | GGX sun specular and reflections from the spec / gloss maps (else the original Phong). |
| `r_enhSpecScale` | 1 | Sun specular scale (0..4). |
| `r_enhEnvScale` | 0.35 | Reflection strength (0..2). |
| `r_enhSSR` | 1 | Screen-space reflections on water and the reflective surface classes (needs TAA). |
| `r_enhLightShadows` | 1 | Shadows of the dynamic (effect) lights, up to four lights. |
| `r_enhVolumetric` | 0 | Sun shafts: light scattered in the air through the sun's shadow (0 off .. 2; 0.35 in the high preset, else 0). |
| `r_enhGrade` | 0 | Colour grade: 0 neutral, 1 "period film" (contrast, desaturation, warm shadows, grain). |
| `r_enhMapLightSpec` | 1 | GGX specular from the map's light entities near the camera (their diffuse stays baked). |
| `r_enhMetalFX` | 1 | MetalFX temporal anti-aliasing instead of ours (needs TAA, a MetalFX GPU and the patched SDL; see "Stage 5"). |
| `r_enhRTShadows` | 1 | Ray-traced sun and lamp shadows of the moving objects, soft (GPU family 9 and later; see "Stage 5"). |
| `r_enhRTContactAO` | 1 | Ray-traced contact occlusion of the moving objects (GPU family 9 and later). |
| `r_enhRTLightShadows` | 1 | Ray-traced shadows of the effect lights (muzzle flashes, explosions), with `r_enhLightShadows` (GPU family 9 and later). |
| `r_enhRTGI` | 0 | Ray-traced global illumination of the moving objects (GPU family 9 and later; on in the ultra preset only; see "Ray-traced global illumination"). |
| `r_enhRTBeyondView` | 1 | Objects outside the view but within 1500 units in the ray tracing (reflections, shadows); costs their CPU skinning. |
| `r_enhRTReflections` | 1 | Ray-traced reflections on water and the reflective surface classes (GPU family 9 and later: M3 and later; see "Stage 5"). |
| `r_enhRenderScale` | 0.5 | With MetalFX: the scene's resolution as a fraction of the 3D output (0.5..1; the page offers 1, 0.77, 0.67, 0.5), upscaled by MetalFX; with dynamic resolution its upper bound. |
| `r_enhDynRes` | 0 | Dynamic resolution: with MetalFX, the render scale follows the GPU time of the frame, between 0.5 and `r_enhRenderScale` (on in the high and ultra presets; see "Dynamic resolution"). |
| `r_enhDynResFps` | 60 | The frame rate dynamic resolution aims for (20..240; 0 = the display's refresh rate). No row, not part of a preset. |
| `r_enhOutputScale` | 1 | The 3D output (scene, anti-aliasing, post) as a fraction of the window (0.5..1; the page offers 1, 0.85, 0.75, 0.67, 0.5), stretched to the window; the HUD and menus stay at the window's resolution (see "3D output scale"). |
| `r_enhProbes` | 1 | Reflection probes captured when the map loads: rooms reflect themselves instead of the sky (off in the low preset). |
| `r_enhDOF` | 0 | Depth of field while aiming down the sights (0 off .. 2); needs `r_enhTAA 1`. |
| `r_enhPlayerShadow` | 1 | The player's shadow-only body (sun shadows, ray tracing); never drawn in the view. On in every preset. |
| `r_enhMotionBlur` | 0 | Motion blur amount (0 off, 1 = one frame of motion; needs TAA). |
| `r_enhRebake` | 0 | Our own lighting re-bake instead of the shipped lightmaps (no preset turns it on; no menu row yet; needs the patched SDL and Metal ray tracing, read when a level loads; see docs/render-rebake.md). |
| `r_enhMotionDebug` | 0 | Debug views instead of the frame: 1 the motion vectors, 2 AO (red) and contact shadow (green). |

The defaults are the medium preset's values. All are read from the profile's config or `--cvar name=value` (case-insensitive).
Gameplay, the server and the network are not affected; it is render-only.

## Presets

Our own design. `r_enhPreset` is Low, Medium, High, Ultra or Custom, and every option of the Enhanced graphics page holds a
concrete value of its own (there is no "as the preset" value):
- picking Low, Medium, High or Ultra writes that preset's value into every quality and performance option of the page;
- changing one of them by hand to a value other than the preset's makes the preset Custom; the options keep their values
  (picking Custom changes no option, picking a preset again replaces them);
- the taste options (colour grade, motion blur, depth of field, HDR output) are not part of a preset: a pick leaves them as
  they are, and changing one keeps the preset;
- the cvars without a row (`r_enhTonemap`, `r_enhAOStrength`, `r_enhBloomIntensity`, ...) are not part of a preset;
- on the command line a `--cvar r_enhPreset` is applied first, like picking it on the page, then the other `--cvar` options, so
  `--cvar r_enhPreset=2 --cvar r_enhAO=0` is the high preset with AO off (Custom) in either order.

| Option | Low | Medium | High | Ultra |
|---|---|---|---|---|
| Sun shadows of moving objects (`r_enhSunShadows`) | 1 | 2 | 3 | 3 |
| World shadow cascades (`r_enhWorldShadows`) | 0 | 1 | 2 | 2 |
| AO, contact shadows, TAA, screen-space reflections, light shadows, lamp highlights, probes, auto exposure | off | on | on | on |
| Sun shafts (`r_enhVolumetric`) | 0 | 0 | 0.35 | 0.35 |
| RT global illumination (`r_enhRTGI`) | off | off | off | on |
| Highlights and reflections (GGX), bloom, player shadow, the other ray tracing rows, HDR output | on | on | on | on |
| MetalFX (`r_enhMetalFX`, where the GPU and build have it) | off | on | on | on |
| MetalFX render resolution (`r_enhRenderScale`) | 1 | 0.5 | 0.67 | 0.67 |
| Dynamic resolution (`r_enhDynRes`) | off | off | on | on |
| 3D resolution (`r_enhOutputScale`) | 1 | 1 | 1 | 1 |

MetalFX upscaling is what makes the higher presets fit a Retina display: on an M4 Pro at 3024x1712 (duhoc_assault,
`IW2_BENCH_GPU`) the presets took (before the multisampling and non-finite guard changes below) 16.1 / 17.3 / 17.7 ms of GPU time (medium / high / ultra) at native resolution without
MetalFX, and 11.7 / 14.6 / 14.8 ms with these values. An earlier comparison against a native reference gave an image error of
3.6 at 0.67 and 4.3 at 0.5 (3.1 for our TAA at native). Low has no TAA, so no MetalFX; without
MetalFX (no MetalFX GPU or build) the render resolution has no effect and the scene is drawn at the window size.

Dynamic resolution and the 3D resolution are performance options, so they are part of the presets. Dynamic resolution is on
where the preset's render resolution leaves it room to go down (high and ultra: from 0.67 to 0.5); medium's 0.5 is already its
lower bound, and low has no MetalFX. A preset never lowers the 3D resolution: how soft a stretched image looks depends on the
display's pixel density (75 % of a Retina window is still finer than a 1080p screen, on a 1080p screen it is visibly soft), which
a preset does not know; it is the player's choice, and picking a preset sets it back to native.

The table is `game::enhPresetOptions` (src/game/renderenhanced.h). Rows of features the machine lacks (MetalFX, ray tracing) are
not shown, but a preset still writes their cvars.

A profile saved before this design may hold -1 ("as the preset") or no value for an option. When the profile is loaded each
such option takes the value of the preset saved with it, so its picture does not change (MetalFX, its resolution and dynamic
resolution, which joined the presets later, take their earlier defaults there: off, native and off; the 3D resolution's earlier
behaviour, native, is every preset's value, so it needs no exception); when an option then differs from that
preset (a choice made by hand), the preset becomes Custom. An old `r_enhRebake` -1 becomes 0. The resolved values are written
to the profile with the next change of a saved option. Tests: tests/test_enhpresets.cpp, tests/iw2view_enhpreset.sh.

## Menu

Options > OpenIW2 > Enhanced graphics (an OpenIW2 page added in memory to the game's own menus, src/ui/iw2options.cpp). The mode is
experimental and may cause visual glitches and bugs; a note at the top of the page says so.
- the master row (`r_enhanced`, Off / On, applies at the next start) is always shown; every other row only while it is On;
- Quality (`r_enhPreset`: Low / Medium / High / Ultra / Custom; see "Presets");
- one row per feature cvar, with concrete values only: the on/off features On / Off; MetalFX render resolution Native / 77 % /
  67 % / 50 %; Dynamic MetalFX resolution Off / On; 3D resolution Native / 85 % / 75 % / 67 % / 50 %; Sun shafts Off / On / Strong; Colour
  grade Neutral / Period film; Motion blur, Depth of field and HDR output Off / On;
- all values are saved in the profile (archived like the shipped options) and, while the mode is on, read every frame and
  applied at once (the shadow maps are made again at a new size), except the master row and HDR output, which change the
  swapchain and the scene format and so need the next start.
Labels: the game's own Low / Medium / High / On / Off strings, English OpenIW2 texts for the rest. Test: tests/test_iw2options.cpp.

## How it stays apart from the default look

- The scene renders into RGBA16F instead of the window format. The frame after it (composite, HUD, menus) keeps the window
  format.
- The scene shaders are compiled a second time with `IW2_ENHANCED` defined (apps/iw2view/shaders_enhanced.metal.inc +
  shaders.metal.inc + shaders_enhanced_post.metal.inc). The hooks in shaders.metal.inc sit inside `#ifdef IW2_ENHANCED`, so
  the default library is unchanged. The HUD always uses the default `fs_main`.
- With `r_enhanced 0` nothing of this runs. Each change was checked with screenshots of fixed views (several maps, 4x and 1x
  MSAA, `r_gamma` above 1) taken before and after it: the default frames are pixel-identical.
- With `r_enhanced 1` and every feature off, the frame differs from the default by rounding (16-bit instead of 8-bit
  blending: over 95 % of the differing pixels by 1 or 2 / 255, a few by up to 6) and, more, where light summed above 1
  (additive effects, fire, their glow), which the 8-bit target clipped.

## Sun shadows (moving casters)

The original bakes the sun's visibility into a 1024² mask per lightmap and adds `mask · N·L · sun` at runtime
(docs/spec/material.md "Lightmaps"). Its shaders leave room for a dynamic shadow factor that multiplies the mask. The
enhanced mode fills that factor with a real-time shadow map of the objects the bake cannot know:

- Casters: every drawn xmodel entity (actors, vehicles, script models, dropped weapons) and brush mover (doors, gates), opaque
  and alpha-tested surfaces (alpha-tested texels below half alpha do not cast). Not the first-person view model, not effect
  sprites. The world and static models are already in the baked mask.
- Projection: orthographic along the sun direction, around a sphere ahead of the camera (40 % of the radius forward, so the
  camera stays inside). The sphere centre is snapped to whole shadow texels in the light plane, so the shadow does not crawl
  as the camera moves (`game::fitSunShadow`). The depth range reaches 3000 units beyond the sphere towards the sun.
- Receivers: world surfaces (lightmapped, with and without the specular technique), static models, entity models.
  `sun visibility = baked mask × dynamic shadow`. Multiplying means a moving caster standing in baked shade adds nothing, and
  nothing is darkened twice. Static models carry their one sun visibility per vertex, so the dynamic shadow removes that
  share of their baked sun term.
- Filtering: hardware 2 × 2 percentage-closer filtering per tap, 4 / 8 / 12 taps on a rotated Poisson disk, rotation per pixel
  from interleaved gradient noise. Normal offset of 1.5 texels plus a small depth bias and the rasterizer's slope bias against
  acne. The last cascade fades out over the outer 15 % of its radius.
- High preset: two cascades, 700 and 2800 units, side by side in one depth texture.

Limitations: casters are the entities the view already gathers, so an actor behind the camera that is not gathered casts
nothing into view. A brush mover's baked shadow stays where the bake put it when it moves. The view model (arms and gun)
receives shadows but does not cast. Effect sprites neither cast nor receive.

## World sun shadows (cached cascades)

The world and the static models cast into two or three sun shadow cascades around the camera (`r_enhWorldShadows`). The world
does not move, so each cascade is rendered only when its centre, the camera position snapped to a quarter of the cascade's
radius (`game::cascadeCentre`), changes, or the map changes; otherwise the depth texture of the previous frames is reused. The
casters are the world soups and static models (LOD 0) whose box projects into the cascade, opaque and alpha-tested surfaces.
The depth range reaches the top of the world box (`game::casterReachForBounds`).

Combination with the original data:
- lightmapped world: `sun visibility = min(baked mask, cascade)`. The bake already holds every static shadow, including those of
  the invisible sun blockers (`caulk_shadow` brushes, which are not drawn and so not in the cascades); the minimum keeps them and
  adds what the coarse mask (8-16 units per texel) blurs away: sharp edges near the camera.
- static models: the cascade replaces the one baked sun bit per model (docs/spec/lightgrid.md "Implementation"), so a house or
  a crate is lit and shaded per pixel.
- entities: `min(lattice sun bit, cascade)`.
- moving casters multiply on top (above).
Beyond the last cascade the original mask alone remains (fade over its outer 15 %).

## Ambient occlusion and contact shadows

From `$floatz` (built every frame in this mode, static models included, unlike the default path where `r_depthPrepassModels 0`
keeps them out), at half size:
- ambient occlusion: ground-truth AO (Jimenez et al. 2016), two slices per pixel rotated by interleaved gradient noise, six
  horizon steps per side within 40 units, normals reconstructed from the depth; samples on or under the tangent plane do not
  occlude, so flat surfaces stay open (`game::gtaoSliceVisibility` holds the slice integral).
  Each half-size pixel reads `$floatz` at the centre of the first texel of its 2 × 2 block, never at the half-size pixel
  centre: that point lies on the edge between two texels, where point sampling picks either one by rounding. The
  reconstructed normal then tilted in regular bands, and flat ceilings and walls occluded themselves in stripes that moved
  with the camera. The ray-traced shadow pass (stage 5) samples the same way.
- contact shadows: twelve steps of a ray from the surface towards the sun over 18 units in `$floatz`; an occluder up to 10
  units thick shadows the sun term. Only within about 1200 units of the camera.
A 5 × 5 depth-aware blur follows. AO scales the baked lightmap, the light-grid probe and the static models' baked light, at
`r_enhAOStrength`; the contact shadow scales the sun term only. Blended surfaces, effect sprites and the view model take
neither (they are not in the opaque depth).

## Player shadow

Our own design (`r_enhPlayerShadow`, on in every preset; the "Player shadow" row turns it off). The first-person player has no body, so in the
original the player casts no shadow. With the switch on, iw2view builds a body that only the shadow passes see: the sun
cascades and the ray-traced scene take it, while the view, `$floatz`, the motion vectors, the probes and the lamp shadow
atlas never draw it.
- Models: the multiplayer character that uses the player's view hands. Each `character/mp_*.gsc` sets the view hands, the
  body, the head and the helmet together (for example `mp_british_africa_paul.gsc:4-8`), so the hands select the
  character (`game::playerBodyForHands`). The weapon's world model is held at `tag_weapon_right`.
- Pose: the multiplayer anim tree and `mp/playeranim.script`, driven by `game::PlayerShadowBody` (`src/game/playershadowbody.*`) the
  way a third-person multiplayer player is (`docs/spec/mp-players.md`; it shares `game::playPaCommand` and the event rule with
  the multiplayer driver). The caller gathers the player's state: the stance (view height target), the velocity, the view
  angles, the weapon with its anim type, class, state and clip, the view model's aim fraction and whether the aim is held. Single-player weapon files
  say `none` for the anim type, so it comes from the multiplayer file of the same weapon (`<name>_mp`), else from the weapon
  class (`game::playerBodyAnimType`). The move type (idle, walk, run, back, crouched, prone, strafing) picks the legs animation
  with the rate from the speed; with the aim the script has an aim idle and the aim walk (the aim slows the body). The legs play
  both, the hip and the aim animation of the move type (one weighed in starts at the other's time), and share their weight by the view model's aim fraction
  (`PlayerWeapon::adsFrac`, render time) every frame (`PlayerShadowBody::aimWeight`): the body raises and lowers the weapon
  with the view model's ADS transition in and out, with no threshold and no blend of its own (our own choice: a switch of the
  legs animation at half the aim fraction came late, a short blend from the press came early). Events see the held aim.
  Events come from changes of the state: the weapon drop (the torso
  pose is held while the weapon drops and rises), a reload, a melee swing, a shot (the clip falls), and the crouch / prone
  transitions. The torso takes part of the view pitch on the spine and neck bones (our own rule). No jump, land, lean or ladder
  poses, and no offhand throw.
- Time: the animation steps by the change of the client render clock (`clientRenderTimeMs`) since the last frame (at most 100 ms),
  so it is smooth at any frame rate; it does not read the 20 Hz world time or the frame's wall time.
- Placement: the eye's ground point (the camera minus the view height), turned to the view yaw.
- No body on a turret, in a vehicle, while linked, dead, spectating or in the killcam. Prone has one: the body lies behind the
  eye with the head under it.
- The view weapon and hands are inside the body, so while it is on they take no shadow from the moving casters' sun map
  (the world cascades still shadow them).
- Ray tracing: the body is its own instance (mask 8), a deforming one: its bottom-level structure is refit from the new skin every
  frame (a rigid one is built once, which showed the first pose for good). Sun and lamp shadow rays see it, except from pixels within 40 units of
  the eye (the view weapon and hands). Contact occlusion, the effect lights (a muzzle flash is inside the body) and
  reflections do not.
- Open: the character choice for each campaign, the offhand throw and jump poses, and the leg yaw against the torso.

## Temporal anti-aliasing

- Jitter: every scene pass of a frame uses the same sub-pixel offset of the projection, Halton (2, 3) over 8 frames
  (`game::taaJitter`).
- Motion vectors: the `$floatz` pass writes a second target, the difference of the unjittered current and previous clip
  positions per pixel. A model's previous position uses its previous transform, and for skinned models its previous skinned
  vertices (the previous frame's skin arena is kept in a copy). Items are matched across frames by their model (skinned models
  have one per entity) and order. The view model, which moves with the camera, gets none. The sky takes the camera motion of a
  far point.
- Resolve (Karis 2014), before exposure, bloom and the tone curve: the history at the pixel's previous position, sampled with a
  5-tap Catmull-Rom filter, clipped to the variance box of the current 3 × 3 neighbourhood in YCoCg (values compressed by
  `c / (1 + max(c))`), the velocity taken at the nearest depth of that neighbourhood, blended 90 % history. The history
  restarts after a map change or a resize. A light unsharp mask in the tone pass offsets the softening.
- Limitations: blended effects have no motion vectors of their own (the clip keeps their ghosting short).
- Multisampling: with TAA on (and so with MetalFX) the scene draws one sample whatever `r_aaSamples` says
  (`game::enhancedSceneSamples`): the temporal filter resolves the edges itself, and the multisampled RGBA16F colour and depth
  targets cost GPU time for nothing. On an M4 Pro at 3024 x 1712 (duhoc_assault, `IW2_BENCH_GPU`, `r_aaSamples` 4, mean of two
  runs) one sample took the frame from 13.3 / 13.8 / 13.8 ms to 10.5 / 11.9 / 11.6 ms (medium / high / ultra) with our TAA at
  native size, and from 7.8 / 11.0 / 11.8 ms to 7.3 / 9.9 / 10.2 ms with the presets' MetalFX upscaling. Alpha-tested surfaces (fences, foliage) then use the alpha test
  instead of alpha to coverage; TAA smooths their edges over frames. Like `r_aaSamples` the count is fixed when the renderer
  starts, so switching TAA on the page changes it at the next start (until then TAA switched off leaves the scene with one
  sample, and switched on keeps the samples it started with).

### Blended surfaces and the moving shadows

The AO image (AO, contact shadows and, with ray tracing, the moving objects' sun and lamp shadows) is made from the opaque depth
in `$floatz`, so blended surfaces used to skip it. But many world surfaces are blended layers lying on the ground: tyre tracks,
sand and terrain blends, road decals. They painted the unshadowed ground colour over the shadowed base, so the player's and the
actors' shadows faded or broke off with a straight edge where such a layer starts. Now an alpha or additive blend takes the AO
image's factors where its view depth (Metal's fragment w) matches the AO image's depth to 1 %, 2 units or three times its own change from pixel to pixel (a slope seen at a grazing angle): it lies on the opaque
surface, and an alpha blend of a shadowed layer over a shadowed base is shadowed once. A multiplying blend never takes them (it
darkens a base that has them), nor do sprites, the view model and blended entity models (`game::blendScreenTerms`). The shadow
maps (no ray tracing) were already evaluated per fragment for blended world surfaces.

### Non-finite values

A NaN or infinite pixel that reaches the temporal history (ours or MetalFX's) spreads to its neighbours frame by frame: black
blocks that grow. (The black blocks and the abort inside MetalFX that were first put down to this had another cause, a GPU
lockup in the ray tracing: "GPU errors" below. What follows keeps the history finite whatever the source.) So:

- The normals the AO pass and the ray-traced passes rebuild from `$floatz` fall back to the direction to the eye where the two
  tangents are parallel or zero (a depth edge, geometry right at the camera); normalize of a zero vector is NaN.
- The TAA resolve and MetalFX's inputs take finite values only: colour NaN / infinities become 0 and the HDR range is limited to
  30000 (MetalFX gets a sanitised copy of the scene), motion is limited to the screen, a non-finite depth is the far plane.
- The non-finite guard counts the non-finite pixels of every resolved image on the GPU in two steps: 256 x 256 tile counts (a
  few dozen pixels per fragment, so the count spreads over the whole GPU), then those summed into a 32 x 32 grid. It reads the
  count back three frames later without waiting, and resets the TAA / MetalFX history when there is one. The two steps took 4.4 ms
  a frame off the GPU time of a single 32 x 32 step (thousands of pixels per fragment) at 3024 x 1712 on an M4 Pro.

`IW2_ENH_NANCHECK` and `IW2_ENH_INJECT_NAN` (docs/debug-flags.md) show and test it (tests/iw2view_nan.sh).

### Moving shadows in the temporal filter

A moving object's shadow moves over ground that stands still. The ground's motion vectors then fetch the history from where the
shadow was, and on a textured ground (sand, gravel) the variance box is wide enough to keep that old shadow: the shadow trails
behind the player or an actor for several frames. So the resolve compares the AO image's contact channel, which carries the
moving objects' ray-traced sun shadow and the contact shadows, with the last frame's at the reprojected position (the AO
image of the frame before is kept in a copy). Where it changed by more than `game::kTaaShadowChangeStart` the history weight
falls smoothly from 90 % to `game::kTaaShadowHistoryWeight` at a change of `game::kTaaShadowChangeFull`
(`game::taaShadowHistoryWeight`). MetalFX gets the same signal as its reactive mask (macOS 14.4 and later). Without ray-traced
shadows (shadow maps) the moving shadows are not in that channel and the filter is as before. The cost: one half-size copy and
two taps per pixel. `IW2_BENCH_STEP` (docs/debug-flags.md) moves the camera and the body in a bench, to see it.

## Materials: GGX specular and reflections

- Sun specular: on surfaces whose technique set has a specular map (world lmap_s surfaces and the light-probe model techniques)
  the original's Phong lobe is replaced by GGX (Walter et al. 2007) with a height-correlated Smith visibility (Heitz 2014) and
  Schlick's Fresnel. f0 is the specular map colour. The roughness comes from the specular map alpha through the exponent the
  original's `$specularity` table assigns to it, P = ln 0.1 / ln cos((180 - 175 t) / 4 degrees), and the Blinn-Phong match
  alpha = sqrt(2 / (P + 2)) (`game::phongPowerOfSpecAlpha`, `game::ggxAlphaOfPower`). The result is scaled by 2 pi / (P + 2), the
  ratio of the Phong lobe's peak to its energy, so a highlight keeps about the original's brightness at its centre while its
  shape, tail and grazing Fresnel follow GGX.
- Reflections: the sky cube, with a box-filtered mip chain made at load for rough surfaces, times the roughness-aware Fresnel,
  times an occlusion from the surface's own light (the brightness of lightmap + sun, so dark interiors do not reflect the sky)
  and `r_enhEnvScale`.
- Reflective surface classes: world materials whose surface type (surfaceFlags bits 20-24) is water, glass, ice or metal get
  our own GGX parameters even without a specular map (water and glass f0 0.02, nearly smooth; metal f0 from the colour,
  rougher).
- Screen-space reflections, for those classes and the water technique only (the water technique's enhanced uniforms were not
  bound until stage 5, so before that the water kept its own cube): a 20-step ray in `$floatz` from the surface along
  the reflection; at a hit, the previous frame's resolved image (the TAA history) at the hit point's previous screen position
  replaces the sky, faded at the screen edges and with roughness. Needs TAA. On all specular surfaces this cost about 4.7 ms on
  the bench, hence the restriction.
- Reflection probes: see below; where they are on, the sky cube above is cube 0 of the probe array.

## Reflection probes

The maps carry none, so this is our own design (`game::pointsNearBoxes`, `game::placeProbes`, `game::probeGridInfo`,
`game::assignProbes`), made when the map's first frame is drawn:
- Placement: the light grid's points near the world's geometry, that is within 128 units of a world surface box, ignoring boxes
  over 4096 units such as the sky box (the grid also fills the empty air above a map); very dense grids are thinned to about
  40000 points. Each point gets its portal cell. One probe per cell first (the point nearest the mean of the cell's points, cells
  with more points first), then farthest-point sampling, at most 64 probes.
- Capture: six 64 x 64 faces per probe, 90 degree views along the face axes, drawn with the normal frame path from the probe's
  position into the frame's own command buffer, before the frame. No moving models, effects, view model or dynamic lights; TAA,
  auto exposure, bloom, sun shafts, AO, contact shadows, screen-space reflections, the dynamic sun shadows and the light shadows
  are off (the lightmaps carry the world's sun shadows). The linear scene image, before the tone pass, is copied into a 16-bit
  float array of cube faces: six layers per cube in the order and orientation of the sky cube's faces, cube 0 the sky, cube k
  probe k - 1. The shader picks the face itself, because SDL 3.4.20 hands Metal a cube array's layer count as its cube count.
  The orientation of each face was checked against the sky: from a probe above the map its faces equal the sky's
  (`IW2_PROBE_AT`, `IW2_PROBE_DUMP`). The mip chain (for rough surfaces) is made once before the captures, which reflect the
  sky cube, and again after them. Then the frame targets go back to the window size; TAA, the shadow cascades and the history
  start again.
- Selection: a grid of 128-unit cells over those points' box grown by 256 units (bigger cells if the grid would pass 2^20
  cells; outside it the sky), one byte per cell in a storage buffer: the nearest probe in the portal cell of the cell's centre,
  else the nearest in a cell next to it through a portal, else the nearest. The shader takes the cell of the surface point
  moved 8 units along the reflected ray. The choice is per cell, so a large surface can change probe at a cell edge.
- The reflection's occlusion from the surface's own light (above) and the screen-space rays still apply; the original water
  technique keeps its own cube.

## Map light specular

The map's light entities survive in the entity text (`light`: origin, radius, intensity, _color; spot lights a target and
fov_inner / fov_outer); their diffuse light is baked into the lightmaps and the light grid. The engine never reads these keys,
so the model is our own (`game::MapLight`, `game::mapLightFalloff`): colour times intensity, falloff (1 - d / r)^2, the spot cone
smooth between half the inner and outer angles around the direction to the target. The eight lights nearest the camera (those
reaching within 1500 units) add GGX specular on the specular surfaces and the reflective classes. They cast no shadow, so the
specular is scaled by the surface's own baked light (three times its brightness, clamped to 1): a dark wall behind a lamp does
not shine.

## Baked light shadows (moving objects)

The two strongest local map lights near the camera (power = colour x radius / distance; radius at most 1500 units, origin
within 1500 units of the camera and reach within 600 units of it, `game::bakedShadowLightNearCamera`, so large fill lights far
away cast none) that reach a moving model get a shadow map of the moving casters, in rows 4 and 5 of the light shadow atlas.
Where a world surface, static model or the water is in such a shadow, our estimate of that light's contribution (falloff x N.L x
colour, at most the baked light itself) is taken from the baked light. So soldiers cast shadows under street lamps at night. The
estimate can disagree with the bake; it never makes a surface darker than black or brighter than before.

## Depth of field while aiming

`r_enhDOF` (off by default): while the player aims down the sights, the eye is focused on the front sight, like a shooter's: the
front sight and the target stay sharp, the near weapon (rear sight, receiver, hands) is blurred. After TAA, before the tone curve.

Focus: the pass reads `$floatz` through the world's clip-z line, view model included (the view model's depth-hack class has its own
near term, `r_znear_depthhack`, which shifts what the pass reads by about 4 units, `game::viewModelDofDepth`). A 65 x 65 tap
search finds the view-model pixel nearest the crosshair (the velocity image's view-model mask, as motion blur uses it) and takes its
depth as the focus: the front sight sits on the aim point (`game::aimDofFocus`), whatever the weapon; without a view model there
(a scope covering the screen) there is no focus and no blur. Measured over every MP weapon with iron sights, the front sight is
at 12 to 59 units and the rear sight and receiver at 6 to 11 (tests/test_renderenhanced.cpp lists them).

Blur (`game::aimDofRadius`): a 12-tap disc, zero from 1.5 units in front of the focus on out to any distance (the target stays
readable; the far scene is not softened), growing linearly to 2.5 px times the strength at 4.5 units in front of the focus and
nearer, times the aim fraction. A sample in front of a pixel and sharper than the disc never bleeds into it (the sharp front sight does
not smear into the far scene); the near blurred parts do blur over what lies behind them.

Only with `r_enhTAA 1` (the low preset has none; the options page says "needs TAA"; without TAA the option is ignored): the pass
needs `$floatz` and the mask, which the frame builds only on the TAA path or when an effect asks for the depth. Making the depth of
field ask for it changed the picture when aiming (the same shot with the option on had darker shadows and 1.4 times the edge contrast
away from the weapon), so it does not. Test: tests/iw2view_dof.sh (edge contrast of the front sight, the near weapon and the far scene
with the option on against off for a rifle, an SMG and a pistol, and the rifle with MetalFX; without TAA and in the low preset the
two shots are the same).

## Shadowed effect lights

The dynamic lights (muzzle flashes, explosions; up to the first four of `r_dlightLimit`) get a point light shadow: six 256²
perspective faces per light in one depth atlas, with our own fixed face axes (`game::cubeFace`), casters being the light's lit
world pieces and the models it reaches. The l_point pass picks the face by the major axis of the light-to-point vector and
takes four compare taps, with a normal offset. The baked light and the light's falloff are unchanged.

## Atmosphere, grade and motion blur

- Sun shafts: per half-size pixel, 12 jittered steps along the view ray up to the opaque depth (at most 1500 units), each with
  one shadow tap of the world cascades and the moving-caster map, give the sunlit fraction of the path. It is multiplied by the
  Henyey-Greenstein phase (g 0.6, bright towards the sun) and the sun colour, and added to the scene before TAA, which smooths
  the noise. The strength is larger on maps whose level script turns fog on (their air is meant to be hazy). The original fog
  itself is unchanged.
- Grade "period film" (off by default): in the tone pass, saturation 0.8, an S-curve around mid grey (black, grey and white stay
  put, values above 1 keep their excess), warmer shadows and a fine animated grain (`game::periodFilmGrade` describes the
  curve). No look-up tables: the game ships none, and a neutral default needs none.
- Motion blur (off by default): eight taps along the TAA motion vector after the resolve, so the history stays sharp.
  The view weapon and hands move with the camera, so they are left out. The motion-vector image is RGBA16F, and its blue
  channel is 1 on view-model pixels (written by the $floatz velocity pass). A masked pixel keeps its own colour, and taps
  that land on a masked pixel are skipped, so the weapon is not smeared into the background during fast turns. Depth of
  field already keeps the weapon sharp: it reads $floatz, where the weapon is within 40 units, and never samples it.
- Depth of field and the baked light shadows: below.

## Per-pixel light grid

The original lights an entity from one light-grid sample at its origin (docs/spec/lightgrid.md); a whole tank is in one light.
Enhanced: every model item within 2500 units gets a lattice of the light grid's own nodes around its world box (at most 4 per
axis, `game::probeLattice`). The fragment shader interpolates the node coefficients and the node sun bits trilinearly at the
pixel, which is the grid's own interpolation, so a soldier walking from shade into sun is lit gradually across the body. Node
samples are cached per map, so the cost per frame is a lookup. Missing nodes take the item's own sample.

## Tone curve

The scene keeps the original's display encoding (the shaders light in that encoding, as the original does), so the tone curve
works on display values per channel: the identity up to a knee of 0.8, then an exponential shoulder that reaches white
asymptotically with slope 1 at the knee (`game::toneShoulder`). Everything the original could show without clipping is shown
unchanged. What the original clipped (bright snow on moscow, fire, the sun on water) rolls off instead. SDR white is 1. With
EDR, white is the display's current headroom in the same encoding.

Exposure and bloom work on linear light: the sRGB transfer function decodes the scene value, the result is encoded again
before the shoulder. With exposure 0 and no bloom the values pass through unchanged.

## Screen blur

While the screen is blurred (pain, shell shock), the blur reads the tone-mapped scene, so it has the same exposure and
highlight shoulder as the sharp frame under it.

## Bloom

The original glow chain stays as it is. It reads the scene clamped to 1, so maps keep their glow and sky bleed. On top of
that, light above display white blooms: a soft-knee threshold at linear luminance 1 (knee 0.5) on a half-size prefilter (four
taps, each damped by `1 / (1 + luma / 4)` against single-pixel flicker), a chain of 13-tap downsamples to about 8 pixels, then
tent upsamples added back up the chain. The result is added on linear light at `r_enhBloomIntensity`.

## Auto exposure

A 256² centre-weighted log2 luminance image of the scene (weight 1 in the middle, 0.3 at the edges), averaged by its mip
chain. Target exposure in EV = `clamp((key - mean) · 0.3, -0.4, +0.5)`, adapted exponentially per frame on the client render
clock (time constants 1.2 s brightening, 0.5 s darkening). Calibration: the key -3.0 is the median of that mean over ten
reference views of seven maps in the default look (daylight views -1.7 to -3.5, night and interiors about -6.3), so a
typical daylight view stays within ±0.25 EV of the original and dark interiors gain at most half a stop.

## EDR output

With `r_enhEdr 1`, where the window can use it, the swapchain is extended linear sRGB (RGBA16F). The frame is composed as
usual (HUD included) in display encoding, then a final pass applies the `r_gamma` ramp to the part up to 1 and decodes to
linear with the sRGB transfer function extended past 1. The tone curve's white follows the window's HDR headroom every frame.
Screenshots stay 8-bit SDR images with white 1.

Cost of the EDR path (`IW2_BENCH_EDR=2`, docs/debug-flags.md; duhoc_assault beach, 3024 x 1712, GPU-bound frame time of
`IW2_BENCH_GPU`, M4 Pro, five runs each on a loaded machine, so noisy to about 1 ms): the extra RGBA16F frame image and the
final present pass add 0.2 ms (preset 1), 0.4 ms (preset 2) and 0.1 to 0.2 ms (preset 3) to a 9 to 12 ms frame, the
difference of the minimum and of the median of five runs. The present pass cannot be folded into the tone or composite pass:
the HUD is blended on top of the tone-mapped image in display encoding, and the decode to linear must come after it.

## Motion vectors without TAA

With TAA off, the debug view (`r_enhMotionDebug 1`) shows the camera motion of the static scene reconstructed from `$floatz`
and the two frames' view-projections (`game::cameraMotion`). With TAA on it shows the motion vectors of the TAA pass.

## Stage 5: MetalFX and ray tracing

These need the native Metal objects behind SDL's handles, which SDL 3.4.20 does not give out; `tools/sdl/` has our patch that
adds them (`SDL_GPU_OPENIW2_METAL_HANDLES`). Without it the features are compiled out. `apps/iw2view/metalnative.mm` asks the
device at start what it can do and prints it (`metal: <GPU>, MetalFX yes / no, ray tracing yes / no`): MetalFX temporal
scaling where `MTLFXTemporalScalerDescriptor` supports the device, ray tracing only on Apple GPU family 9 and later (M3 and
later, hardware intersection; `game::metalRayTracingAllowed`). `IW2_NO_METALFX` and `IW2_NO_METAL_RT` force them off, to check
the fallback (the stage 1-4 paths) on any machine.

MetalFX anti-aliasing (`r_enhMetalFX 1`, the page's "MetalFX anti-aliasing" row, shown only where it is available): in place
of our TAA resolve, a small pass writes the motion of every pixel (the TAA's own: the motion vectors of the `$floatz` pass, the
camera's motion for the sky) and a device depth (clip z / w from `$floatz`, 1 for the sky); then MetalFX's temporal scaler is
encoded on SDL's command buffer between SDL passes, at the same input and output size, into the TAA history texture, which
replaces the scene image as before (so screen-space reflections still read the previous frame). It takes the jitter and motion
in input pixels with y down (`game::metalFxJitterPixels`, `game::metalFxMotionScale`); the signs were chosen by measurement:
with a static camera only the jitter's size matters, but after a 15 degree pan only these signs leave the image close to an
un-anti-aliased frame at the end angle (mean difference 3.0 against 3.2 for our TAA, 3.9 to 5.0 for the other signs). Its
history is reset where ours is invalid. Cost at 1920 x 1080 (high preset, duhoc beach): 8.25 ms against 6.63 ms with our TAA,
and from a cut it needs about a second to become as sharp as ours does in 12 frames, so it is off by default; it is the base
for rendering below the output size.

MetalFX while paused (`game::metalFxHold`): during a single-player pause (`cl_paused`, a menu over a frozen world) the
scaler is not run. The frame shows its last output again, and its history is reset on the first frame after the pause. The
frame does not change while paused, so nothing is lost. On macOS 27 the scaler runs a network on the Neural Engine, and an
assertion inside it aborted the process twice, both times in the pause menu. That was not a fault of the scaler: the GPU had
stopped running the program's work seconds earlier (a lockup in the ray tracing, "GPU errors" below), and the scaler's stage
that waits for that work gave up. The public API has no switch for the Neural Engine and none is needed. MetalFX stays off by
default for its cost (above), not for this.

Render scale (`r_enhRenderScale`, the page's "MetalFX render resolution": Native, Quality 77 %, Balanced 67 %, Performance
50 %; only with MetalFX on, `game::effectiveRenderScale`, `game::renderSize`): the frame's scene part (depth, `$floatz` and
motion vectors, AO, the scene and post-sun images, sun shafts) runs at the render size; MetalFX writes the output size into the
TAA history, and from there on (motion blur, depth of field, the tone pass, bloom, glow, the HUD) the frame is at the window
size. The `$floatz` and post-sun images stay at the render size for the rest of the frame (read by UV); the composite gets a
depth buffer of the output size. Three things the scaling needs:
- The projection keeps the window's aspect (`frameAspect`): the render size's own ratio differs by rounding, and a matrix that
  differs from the previous frame's reads as motion (it smeared the image sideways).
- More jitter phases: 8 x (1 / scale)^2 (`game::taaJitterPhases`, 18 at 67 %, 32 at 50 %), about 8 samples per output pixel.
- A texture mip bias of log2(scale) on the material samples of the scene shaders (`IW2_MIP`, empty in the default library;
  SDL's sampler LOD bias does nothing on Metal), so textures keep the window size's detail.
The jitter signs were checked again against a supersampled reference (2560 x 1440 without TAA, downscaled): mean difference 3.6
at 67 % and 4.3 at 50 % with these signs, 6.3 and 7.7 with both flipped (which look sharper, but alias), 3.1 for MetalFX at
native size and for our TAA. Cost at 1920 x 1080, high preset, duhoc beach: native with our TAA 6.64 ms; MetalFX at 77 % 6.10,
67 % 5.35, 50 % 4.26 ms; medium preset 5.73 ms, with MetalFX at 67 % 4.86 ms. The reflection probes capture at native size.

### 3D output scale

Our own design. `r_enhOutputScale` (the page's "3D resolution (HUD stays sharp)": Native, 85 %, 75 %, 67 %, 50 %;
`game::effectiveOutputScale`) draws the whole 3D part of the frame at that fraction of the window: the scene, the temporal
filter (our TAA, or MetalFX's output), motion blur, depth of field, the tone pass, bloom, glow, the blurred screen and the shell
shock blend all run at the 3D output size and write their composite into an image of the window's format at that size. A last
pass stretches it to the window (bilinear) and draws the HUD, the menus and the console there, at the window's own resolution,
so text and icons stay sharp. The log says `3D output WxH of WxH` when the size changes.
- With MetalFX the scaler upscales the render size (`r_enhRenderScale` of the 3D output) to the 3D output size, and the stretch
  does the rest: at 75 % and 0.67, a 3024 x 1712 window renders the scene at 1520 x 860, MetalFX writes 2268 x 1284.
- Without MetalFX (no MetalFX GPU or build, `r_enhMetalFX 0`, or the low preset without TAA) the scene is drawn at the 3D output
  size, our TAA (where on) resolves at that size, and the stretch makes the window size. The render resolution has no effect there,
  as before; the 3D resolution is the one way to draw fewer pixels without MetalFX.
- The projection's aspect is the 3D output's, which differs from the window's only by the rounding of its size (under 0.1 %).
- The default renderer (`r_enhanced 0`) and the reflection probe captures never use it.
Cost, M4 Pro, 3024 x 1712, duhoc_assault, see "Cost".

### Dynamic resolution

Our own design (`r_enhDynRes`, the page's "Dynamic MetalFX resolution", shown with the MetalFX rows). With MetalFX upscaling, the
render scale follows the GPU time of the frame: `r_enhRenderScale` is its upper bound and 0.5 its lower bound. Without MetalFX it
has no effect (our TAA keeps its history at the 3D output size and draws at that size; changing the size under it would need a
resampled history, and the 3D output scale above is the option there).
- The sample is the GPU time (`GPUEndTime - GPUStartTime`) of the frame's own command buffer, taken in its completion handler
  (`metal::watchCommandBuffer(cmd, true)`, `metal::frameGpuTime`); the upload command buffers are not counted. The controller
  (`game::dynResUpdate`) runs once per drawn frame of live play, on the newest completed sample (a frame or two old).
- The budget is 1000 / `r_enhDynResFps` ms (60 fps by default; 0 = the display's refresh rate, 60 when it is unknown).
- A running mean (weight 0.15 per sample; one sample counts at most two budgets, so a hitch such as a load does not move it)
  above 92 % of the budget steps the scale down, to the step predicted to take 85 % of it (the time taken to scale with the pixel
  count) and at least one step; a mean predicted below 80 % of the budget at the next step up steps it up by one. A change waits
  8 samples before the next step down and 45 before a step up. The gap between 92 % and 80 % and the slower way up are the
  hysteresis: a scene at the edge of its budget settles on one step instead of moving between two.
- The scale is on a ladder of 0.05 steps (0.5, 0.55, 0.6, 0.65 and the upper bound itself), so the render-size targets (depth,
  `$floatz`, motion vectors, the scene images, AO) are made again only at a step; the AO image of the last frame (the moving
  shadows' change in the temporal filter) starts again at each step.
- The MetalFX scaler is made once for the range: `inputContentPropertiesEnabled`, with its content scale range (output / input)
  1 / upper bound .. 2, inside the device's own range (`supportedInputContentMin/MaxScaleForDevice`;
  `game::metalFxContentScaleRange`). Its inputs (colour, depth, motion, reactive mask) are made at the largest render size, the
  small passes that write them draw this frame's content into their top left, and every frame passes the content size
  (`inputContentWidth / Height`); the jitter and the motion are in the content's pixels. A change of the scale needs no history
  reset. The scaler is made again only when the upper bound, the 3D output size or a texture format changes. With dynamic
  resolution off the scaler is the fixed one of "Render scale" above.
- The jitter has 8 x (1 / scale)^2 phases at each step (`game::taaJitterPhases`: 18 at 0.67, 19 at 0.65, 23 at 0.6, 27 at 0.55,
  32 at 0.5), and the texture mip bias is log2 of the current scale.
- A `--shot` or an `IW2_BENCH` run never moves it: the scale stays at the upper bound (the scaler is still the dynamic one), so a
  shot or a bench is the same every run. `IW2_DYNRES_FORCE`, `IW2_DYNRES_CYCLE` and `IW2_DYNRES_BENCH` (docs/debug-flags.md) move
  it on purpose. While the game is paused (the MetalFX hold) it does not move; with dynamic resolution off, MetalFX off or
  held after a GPU error ("GPU errors"), it goes back to the upper bound.
- Each change prints `dynamic resolution: <from> -> <to> (GPU <ms>, mean <ms>, budget <ms>)`.
TODO(spec): the thresholds, holds and the step were chosen by reasoning and checked with the unit tests' model scene (a fixed
part plus a part per pixel), not tuned in live play; the GPU time of a frame paced by the display (vsync) may read higher than
the same frame's at full clock, which would keep the scale lower than needed.

### Ray-traced reflections

On GPUs with hardware ray tracing (`r_enhRTReflections`, the page's "RT reflections" row, shown only there):
- The scene: a two-level acceleration structure (`metal::SceneRT`): the static world and static models (the opaque surfaces of
  `Scene::batches`, built once per map) plus the frame's moving objects (models in the world: characters, their weapons,
  vehicles, script models; not the view model or effect sprites; opaque surfaces), one instance each with its model-to-world
  transform. Alpha-tested surfaces (foliage, fences) of the world are a second structure (its own instance, mask 4), opaque to
  the traversal like the rest. The queries that see the static world (reflections, the effect lights' shadows) first trace the
  opaque scene (masks 1 and 2), then the alpha-tested instance alone in front of that hit: the nearest triangle is kept where
  the material's alpha passes its alpha function (`rt_alpha_pass`: the triangle's UVs from the world buffers, a 64 x 64 alpha
  mask per material in an R8 array, the geometry table; bound at fragment buffers 7-9 and texture 20), and where it is cut
  out the ray goes on from just behind it, at most 6 triangles deep. No query hands triangle candidates back to a shader
  ("GPU errors" below). Rigid models keep their bottom level; skinned ones are built once for refitting and refit every frame, all in one
  encoder with one scratch buffer. It is bound at fragment buffer 6 of the scene passes, above SDL's buffers (the patch's render
  pass encoder getter); a placeholder that nothing hits is bound when it is off.
- The ray queries live in a second build of the enhanced library (`IW2_ENH_RT`), used only by the pipelines of the draws that
  reflect: reflective-class world surfaces and water. In every scene shader, even unused, the ray query code cost 11 ms per frame.
- The reflection (`enh_rt_reflection`), for surfaces up to GGX alpha 0.45 (`game::kRtReflectionMaxAlpha`), rays up to 6000 units:
  one mirror ray. A hit that is on screen and is the visible surface there (its clip w matches the opaque depth) takes the
  previous frame's image at its previous screen position (textured, lit, moving objects included); another hit takes the
  reflection probe of its own cell, a miss the environment as without ray tracing (sky or probe). The temporal resolve (TAA or
  MetalFX) is the only filtering; a mirror ray needs no other. Blended reflective surfaces (the sea at duhoc) get it too, since
  the ray needs no depth of the surface itself.
- Objects behind the camera: the item list is culled to the view (the original's entity cull, for the CPU skinning); with
  `r_enhRTBeyondView` the entities outside it but within 1500 units (`game::kRtBeyondViewRange`) are gathered too, into their own
  list (`Renderer::rtExtraItems`) that only the ray tracing reads (duhoc beach: 653 moving objects instead of 129; about 2.7 ms
  more CPU per frame for their skinning, 0.5 ms GPU).
- Limits: muzzle flashes and other effects appear only through the previous frame's image
  (one frame late, and not off screen). `IW2_RT_DEBUG=1` colours the reflections: red an on-screen hit, green another hit,
  blue a miss.
- Cost at 1920 x 1080, high preset: duhoc beach 6.81 ms without, 7.70 ms with (129 moving objects, 74000 triangles); rhine
  3.62 / 4.63 ms.

### Ray-traced shadows and contact occlusion of the moving objects

The baked light already carries the static world's shadows; what it lacks is the moving objects (characters, their weapons,
vehicles, script models). On GPUs with hardware ray tracing (`r_enhRTShadows`, `r_enhRTContactAO`, the page's rows shown only
there) a compute pass (`metal::SceneRT::shadowPass`, our kernel `rt_dynamic_shadow`) runs at the AO's half size over `$floatz`:
the position and a normal from the depth, offset off the surface, then rays against the moving objects only (instance mask):
- the sun: one ray a frame in a cone around the sun direction (`game::kRtSunConeTan`, a soft edge like the baked shadows');
- the two lamps the baked-light shadows choose (above): one ray each to a point jittered over the lamp's size
  (`game::kRtLampSize`); their visibility is weighted by each lamp's light at the pixel (falloff x N.L x the colour's
  luminance), so the shader's lamp loss stays the sum over the lamps when their colours are alike;
- contact occlusion: two cosine-weighted rays a frame of `game::kRtContactRange` units.
The results join the AO image (sun with the contact shadow, occlusion with the AO, the lamps in its alpha), whose depth-aware
blur and then TAA or MetalFX smooth the noise of the varying rays. With them the moving-caster sun shadow map and the lamps' rows
of the light shadow atlas are not drawn. Receivers are every pixel of `$floatz` (the world, static models and the models in it);
blended surfaces and the view model keep no screen-space terms, as before. Without TAA or MetalFX the soft edges show their noise.

The effect lights (muzzle flashes, explosions; the first four, `r_enhRTLightShadows` with `r_enhLightShadows`) get their
shadows from the same pass: one ray per light to a point jittered over `game::kRtEffectLightSize`, against the whole scene
(these lights are not baked; alpha-tested surfaces tested), into a second half-size image, one channel per light, which the
light pass samples at its pixel instead of the light shadow atlas (whose rows for these lights are then not drawn). Elsewhere
(M1, M2, or with the switch off) the atlas shadows stay. The light pass now takes its shadow parameters in its own uniform
block: in fragment slot 1 they had overwritten the frame's enhanced uniforms for the scene draws between the light draws.

The player's shadow body (its own instance mask) must not shadow the view model or what is at the eye. Its rays count with a
weight that rises smoothly with the distance of the pixel from the eye, 0 up to `game::kPlayerBodyShadowFadeNear` and 1 from
`game::kPlayerBodyShadowFadeFar` (`game::playerBodyShadowWeight`): a ray that meets only the body darkens by that weight. An
earlier cut at one view depth left a straight edge across the player's shadow on flat ground. The other moving objects always
count in full.

Ray-traced occlusion of the static world was measured and left out: against the static world as well, the contact occlusion
changes about half the pixels by at most 22 of 255, nearly all by 1 to 3, darkening corners the screen-space AO already darkens;
the lightmaps carry the indirect light.

### Ray-traced global illumination (ultra preset)

Our own design; nothing here is taken from the shipped game. The lightmaps and the light grid already hold the static world's
bounce light, so a ray-traced one-bounce term must not add that again. What the baked light cannot hold is what moves: the
objects block the sky and the bounce around them, and they send their own lit colour onto their surroundings. Two terms, both
only for the moving objects (instance mask `kMaskDynamic`), on GPUs with hardware ray tracing and with TAA on, in the ultra
preset (`r_enhPreset 3` = high plus this) or with `r_enhRTGI 1` (Custom); everywhere else ultra is the high preset, unchanged:
- Bounce (`metal::SceneRT::giPass`, our kernel `rt_gi`): at the AO's half size, from the surface point and a normal from
  `$floatz` (the same texel-centre rule as the shadow pass), one cosine-weighted ray a frame (`game::cosineHemisphereDir`)
  up to `game::kRtGiRange` (300 units) against the moving objects. A hit that is the visible surface on screen
  (the hit's clip depth matches `$floatz` there, as the reflections check it) sends back the previous frame's resolved image at
  its previous screen position (textured, lit, shadowed, with the effect lights; one frame late), capped at
  `kRtGiRadianceCap`, faded over the outer half of the range (`game::giHitFade`). A cosine-weighted ray needs no further
  weight: its radiance is the irradiance over pi. A miss, or a hit off screen, adds nothing.
- Filter and accumulation (`fs_enh_gi_resolve`): a depth-aware 5 x 5 blur of the noisy rays, then the exponential accumulation of
  the previous result reprojected by the camera's motion (`game::kRtGiBlend` = 0.12 of the new frame, about 24 frames,
  `game::giEffectiveFrames`), rejected where its depth no longer matches (`game::giHistoryAccepted`: a moving surface, a
  disocclusion) so no ghost follows an object. TAA or MetalFX smooths what is left. The image is RGBA16F (light in rgb, the view
  depth in a), ping-pong.
- The scene shaders add it to the baked light after the AO (`ENH_GI`; the surface colour multiplies it like any light), so
  the soldier sitting on a sunlit crate takes the crate's colour on his shaded side, a sunlit gun lightens the sand in its
  shadow. Not on the view model and blended surfaces (no screen-space terms there).
- Indirect occlusion: the contact occlusion's two rays a frame (rt shadow pass) reach `game::kRtGiOcclusionRange` = 200 units
  instead of 40, the occlusion fading out between 40 and 200 units, so the ambient light around a vehicle or a crowd darkens
  softly beyond the contact range. It multiplies the baked light through the same AO image.
- The radiance of a hit is the previous frame's image, which includes this term: the bounce of the bounce comes free, and
  it does not run away (the mean of a ground area next to a gun: 90.3 / 90.4 / 90.5 / 90.5 of 255 after 8 / 16 / 60 / 200
  frames, 90.0 without it).
- Cost: see "Cost". Memory: two half-size RGBA16F images and one raw one.

Measured and left out (the cuts are on `toujane_soldier`, `elalamein` flak 88, `duhoc` beach at 1280 x 720, against the high preset,
fraction of pixels that differ and their size in 8-bit levels):
- Rays against the static world too (bounce from sunlit ground and walls onto everything): 74 % of the pixels differ, a quarter
  of them by 8 levels or more, the ground and walls come out about twice as bright. It counts the lightmaps' bounce twice; subtracting a
  baked estimate is not possible, because the baked part of a pixel is not kept apart from the rest. Rays against the static world alone: 71 % of the pixels,
  the same. Left out. The moving models keep the light grid's ambient, which already holds the ground's bounce.
- Bounce of the effect lights (muzzle flash, explosions) onto the surroundings: the lit surfaces that matter are moving ones,
  which the bounce term above already carries (the previous frame's image holds the flash's light on them). A lit static surface
  would need its baked part separated from the flash's, as above, and a shadow ray per hit; a flash lasts about two frames
  of the accumulation. Left out.
- Only the bounce, or only the occlusion: the bounce alone changes 33 % of the pixels on `toujane_soldier`, by up to 51 levels (the soldier, the crate, the
  wall beside him); the occlusion alone 57 %, but by at most 11 levels and nearly all by 1 or 2. Both stay, the bounce is the
  visible part and the occlusion the soft grounding.
- More than one ray a frame: the filter and the accumulation (about 600 samples per pixel after 24 frames) already leave less
  noise than the TAA's own. Left out.

The effect is subtle by construction: the baked light is the largest part of any pixel. Next to a soldier, a vehicle or a gun it
is a few levels to about 50 of 255 on the nearby surfaces and a gentle darkening further out; across the rest of the frame it is
under 2 levels. With TAA off there is no history to take radiance from, so the term is off.

### Level changes

The renderer keeps two item lists from one frame to the next: the objects only the ray tracing sees (outside the view) and the
player's shadow body. Their items point at the models of the level's scene. When a level is left (the main menu after Quit or
disconnect, a level change, Multiplayer chosen during a game), the lists are emptied before the scene is released, and so are the
ray tracing's static acceleration structures, its per-model caches (keyed by the models' addresses, which the next level may
reuse), the global illumination history and the environment cube's key (the sky texture's address). The lists were once kept: the
first main-menu frame then read freed models in the ray tracing scene preparation and could crash. A frame without a level whose
lists are not empty is reported once ("ray tracing: items of a released level kept") and their items are not read. The TAA,
MetalFX and probe histories are keyed by the scene's serial and reset on their own. Test: `tests/iw2view_sp2mp.sh` (ctest
`iw2viewsp2mp_e2e`).

### GPU errors

What happened (macOS 27.2, M4 Pro, twice in elalamein, within seconds of the autosave at the bunker with the ladder hatch):
black rectangles that grew, then a frozen picture with the sound going on, and 25 to 53 s later an abort inside MetalFX
(`ANE inference operation failed`). The system log of the second time has the order of events:
1. one of the program's command buffers ends with `Caused GPU Hang Error`, and the GPU restarts;
2. three more within five seconds, after which the system drops every command buffer of the process unrun
   (`Ignored (for causing prior/excessive GPU errors)`), 7 s before the pause menu was opened;
3. 20 s after that, the assertion inside MetalFX's scaler.

Steps 1 and 2 were reproduced with the build of the incident (below). The rest is read from the log, not reproduced.
The black rectangles are most likely the tiles of the frames the GPU cut off, and the frozen picture the dropped command
buffers (read from the log, matching the reproduced steps 1 and 2). TODO(spec): why the scaler asserts. It runs part of its work on the Neural Engine and GPU work of its own in between;
with that GPU work dropped, the stage that waits for it seems to give up after a time. The scaler was encoded at one place
only, after the pause hold's early return, so the work that failed was queued before the pause. The first time
(no system log left) is placed at the hatch only by its GPU restart report and its autosave, both in the same second.
MetalFX is the last link, not the cause: the hang needs the ray tracing and not MetalFX (the table below).

The cause is in the ray tracing. The reflection ray of the scene's fragment shaders went through the alpha-tested world as a
non-opaque instance: the traversal then hands every triangle it meets back to the shader as a candidate, and the shader kept it
or not by the material's alpha. On this GPU a fragment shader that takes such candidates locks the GPU up now and then, within
milliseconds (the failed command buffer had run for 4 ms). Measured at the hatch (camera -6817.9, -10910.1, 236.1, yaw 239,
pitch 30, 3024 x 1708; at 1512 x 854 three runs had no hang):

| what the reflection ray may meet | frames a run | runs with a GPU hang |
| --- | --- | --- |
| everything (as it was) | 80 | 10 of 12 |
| the alpha-tested world only | 400 | 1 of 1 |
| everything, the loop left after the first candidate | 400 | 1 of 1 |
| everything, every candidate kept without the alpha test | 400 | 1 of 1 |
| the static world only; the static world and the moving objects | 400 | 0 of 2 |
| everything, traversal forced opaque (no candidates) | 80 | 0 of 6 |
| nothing (ray tracing off), MetalFX on | 400 | 0 of 1 |
| everything, MetalFX off | 400 | 1 of 1 |

The build of the incident, at the same view with MetalFX off: hangs in 5 of 5 runs of 300 frames (11 hung command buffers,
then 6813 dropped ones: the frames after them "finish" at once, unrun).

Bad rays and bad geometry were ruled out apart from this, in a small Metal program on the same GPU: NaN / infinite / zero rays,
NaN / infinite / degenerate / out-of-range triangles and NaN instance transforms all trace without an error in a compute
kernel, with the plain intersector and with a candidate loop. The game's compute kernel that took candidates (the effect
lights' shadows) ran 2400 frames at the hatch without an error. So the fault is tied to candidates in a fragment shader.
TODO(spec): whether that is a defect of the GPU's driver or firmware, or a rule of Metal that the query broke, is not known;
no rule that it breaks was found.

The fix: no shader takes candidates any more. The alpha-tested instance is opaque, and the two queries that need the alpha
test step through it one nearest triangle at a time (above, "Ray-traced reflections"; the kernel's `blockedAny`). The
reflections' hit / miss image (`IW2_RT_DEBUG`) at the hatch and at an outdoor view is the same before and after. After the
fix: 0 of 24 runs with a hang (18 of them 400 frames, with and without MetalFX, with an effect light).

Around it:
- GPU errors are seen and logged. SDL reports nothing when a command buffer fails, so every command buffer the renderer and
  the uploads submit gets a completion handler (`metal::watchCommandBuffer`): `GPU error: <the driver's reason> [after N ms on
  the GPU]` for the first one, then a count once a second (`game::gpuErrorKind`: stuck work, work dropped after errors,
  other). A frame whose GPU work took above 250 ms is logged too (`game::kGpuSlowMs`; a report only).
- The GPU guard (`game::GpuGuard`): after a failed command buffer the native Metal work (ray tracing, MetalFX) is held for
  30 s. The frame then needs only SDL's own passes (our TAA resolves, at the window size), and the scaler is not handed work
  the GPU may drop. The buffers that fail behind the first one extend the hold and count as the same error. Only an error
  of our own work is a strike: a second one later keeps both off until the program is started again. This is a net under
  the fix, not the fix: before the fix it kept the program running through real hangs at the hatch, with MetalFX on (one
  hang, or two with the second hold, and no abort).
- Whose error it is (`game::gpuErrorBlame`; logged as `GPU error: <reason> (code N, own / external (victim) / dropped /
  unknown)` and counted in the once-a-second line). Another process can reset the GPU (a GPU restart, another app's hang
  recovery); our buffers in flight are then thrown away with an error that is not ours. The driver's text decides, from
  the NSError's description and failure reason: `Caused GPU Hang / Timeout / Page Fault Error` and `Impacting Interactivity`
  are our own work (a strike); `Discarded (victim of GPU error/recovery)` (`InnocentVictim`) is external; `Ignored (for causing
  prior/excessive GPU errors)` (`SubmissionsIgnored`) is a buffer dropped behind earlier errors. Without the driver's words
  the `MTLCommandBufferError` code decides: Timeout (2), PageFault (3), InvalidResource (9) and StackOverflow (12) are the
  work's own; Internal, NotPermitted, OutOfMemory, Memoryless, DeviceRemoved and anything new are unknown. External, dropped
  and unknown errors start the same 30 s cooldown and never a strike, so repeated resets from outside never disable the
  features for the session. An encoder that the error info reports as faulted
  (`MTLCommandBufferEncoderInfoErrorKey`, filled only when the command buffer was made with
  `MTLCommandBufferErrorOptionEncoderExecutionStatus`, which SDL's buffers are not) would count as ours too; it is read
  where present. TODO(spec): the driver's wording for a timeout caused by another process's heavy load is not known; such a
  buffer is classed by the text it carries. `IW2_GPU_FAKE_VICTIM=1` with `IW2_GPU_FAKE_ERROR` makes the fake error a victim.
- The ray tracing kernels are built once from a shared prelude plus their own source. A helper that one kernel used and only
  the other defined had left the global illumination kernel unbuilt, and the frame retried the build every frame (about 7
  frames a second at 3024 x 1708 on the ultra preset). A kernel that does not build is now reported once
  (`ray tracing kernel <name>: built` / `not built`) and not retried.
- Hygiene, none of it the cause: a pixel whose position cannot be rebuilt from the depth image starts no ray
  (`rtPointOk`), the lamp ray is skipped where its jittered target is at the surface, a moving object whose box or transform
  is not finite or far beyond a model's size is left out of the scene for that frame (`game::rtItemSane`: a bottom level of
  triangles spread over a huge range took 10 s for one frame's rays in the same small program), and a skinned model's
  bottom level is refit only when its geometry layout is the one it was built with.

Not covered: the lighting re-bake's kernels (`r_enhRebake`, off in every preset, on command buffers of their own) still take
candidates, in compute kernels.

`IW2_GPU_TRACE`, `IW2_OFFSCREEN`, `IW2_GPU_FAKE_ERROR` and `IW2_GPU_GUARD_MS` (docs/debug-flags.md) show and test it
(tests/iw2view_gpuguard.sh).

## Water shadows

The water technique is drawn after the AO image is made and has no baked sun term, so the moving objects' sun shadow did not
reach it. It now takes it per pixel, with the same strength as the opaque surfaces (`game::waterSunShadowSource` decides where
from; our own addition, the original water has no shadows):
- ray-traced shadows on (`r_enhRTShadows`, a GPU with ray tracing): the water fragment traces one ray a frame towards a point
  in the sun's cone (`game::kRtSunConeTan`) against the moving objects, the player's shadow body included with the weight above;
  the water uses the ray query pipeline variant for this even when ray-traced reflections are off;
- otherwise: the same sun shadow map cascades the opaque surfaces use (`r_enhSunShadows`), sampled with the water plane's
  up normal; the player's shadow body is one of its casters.
Where the sun is hidden the water's colour is darkened by `game::kWaterShadowDarken` (40 %) and the sun's glint is removed. Static
shadows from the world are not applied to the water. With the sun shadows off (or no sun) the water is as before. Blended
(translucent) world surfaces keep their previous handling: they have no screen-space terms.

The sun shadow map's two cascades now hand over to each other by a blend over the outer tenth of the first one, instead of a
switch.

## Cost

GPU-bound frame time with `IW2_BENCH_GPU` (frames submitted back to back), 1920 × 1080, 4x MSAA, Apple M4 Pro (20-core GPU),
the duhoc_assault beach reference spot (docs/debug-flags.md `IW2_BENCH`), yaw 180 (483 shadow casters):

| Configuration | GPU-bound ms | vs enhanced off |
|---|---|---|
| default | 2.06 | |
| enhanced, every feature off (16F scene) | 2.28 | |
| + moving-caster sun shadows low / medium / high | 2.64 / 2.99 / 3.26 | +0.36 / +0.71 / +0.98 |
| + world cascades, two / three | 2.94 / 3.16 | +0.66 / +0.88 |
| + light grid per pixel | 2.40 | +0.12 |
| + tone curve and bloom | 2.45 | +0.17 |
| + auto exposure | 2.46 | +0.18 |
| + AO / contact shadows / both | 2.79 / 2.44 / 2.70 | +0.51 / +0.16 / +0.42 |
| + TAA | 2.92 | +0.62 |
| + GGX and sky reflections | 2.68 | +0.38 |
| + GGX, TAA and screen-space reflections | 3.31 | +1.01 |
| + sun shafts (with the world cascades) | 3.14 | +0.28 over the cascades |
| + grade and motion blur (with TAA) | 3.05 | +0.17 over TAA |
| + map light specular (with GGX) | 2.81 | +0.12 over GGX |
| preset medium / high | 5.66 / 6.59 | |
| preset high without reflection probes | 6.87 | (the probes cost nothing measurable) |

3D output scale and dynamic resolution, 3024 x 1712, duhoc_assault reference spot, yaw 180, GPU-bound ms (one run each, on a
machine shared with other work; the presets' own numbers are higher than the earlier ones above for that reason):

| Preset | native 3D output | 3D output 75 % | without MetalFX (Homebrew SDL): native / 75 % |
|---|---|---|---|
| low | 8.57 | 5.37 | 6.37 / 4.06 |
| medium | 14.19 | 8.41 | 29.20 / 17.81 |
| high | 17.85 | 10.32 | 32.00 / 19.48 |
| ultra | 17.66 | 10.39 | 32.08 / 19.51 |

Dynamic resolution (high / ultra, MetalFX): held at the upper bound 0.67, 17.85 / 17.66 ms, against 17.51 / 17.77 with it off
(the fixed scaler); a forced scale of 0.55 15.40 / 15.62 ms against a fixed render scale of 0.55 15.26 / 15.52; at 0.5
14.58 / 14.94 ms. The scaler made for a range of content sizes costs about as much as the fixed one.

Ray-traced global illumination (ultra against high, duhoc beach, interleaved runs on a machine shared with other work, so the absolute
values are higher than above; the high preset of this build against the build before it: +0.08 / +0.09 ms): yaw 180 +0.98 ms (min of 7 runs; the
median +1.1), yaw 0 +0.74 ms. Between two consecutive frames of a still view the PSNR is the same as in the high preset (52.3 and 49.8 dB), so the
term adds no flicker.

A shadowed effect light (toujane, one light of radius 350): +0.18 ms. Depth of field while aiming (toujane, high preset): +0.29 ms. The reflection probes take about
0.2 s when a map loads (64 probes) and 17 MB.

The CPU cost is the shadow pass encode (about +0.2 ms for 483 casters), the lattice lookups (under 0.1 ms with the cache) and,
in a frame where a world cascade moves, its caster list and draw (about 1 ms CPU and 0.5 ms GPU, `IW2_ENH_CASCADE_REDRAW`).

## Tests

`tests/test_renderenhanced.cpp`: settings and presets, the tone curve (identity below the knee, C1, monotonic, bounded), the
sRGB transfer, exposure target and frame-rate independent adaptation, bloom levels and threshold, the sun shadow fit (sphere
inside the map, depth order towards the sun, texel-stable snapping, a vertical sun), the cascade fade, the world cascade centre
snapping and caster reach, the GTAO slice integral, the TAA jitter sequence, the specular exponent to roughness conversion, the
point light shadow faces, the phase function and the film grade, the probe lattice, the camera motion reconstruction, the
baked-light shadow light choice and the reflection probes (points near geometry, placement, index grid and assignment). `tests/test_lightgrid.cpp`: the
grid points' positions.

`tests/test_renderenhanced.cpp` also has the 3D output size, the dynamic resolution ladder, the controller's steps down and up,
its holds, its hysteresis on a scene at the edge of its budget, the hitch limit, the jitter phases per step and MetalFX's content
scale range. `tests/iw2view_dynres.sh` (ctest `iw2viewdynres_e2e`): the 3D output at 75 % with our TAA and with MetalFX, a bench
that holds the scale, a forced scale as content inside the scaler's larger input, and live play drawn offscreen that steps
through the ladder without a GPU error (the MetalFX parts only where the build and GPU have it).

`tests/iw2view_nan.sh` (ctest `iw2viewnan_e2e`): the non-finite guard. `tests/iw2view_gpuguard.sh` (ctest
`iw2viewgpuguard_e2e`): the ray tracing kernels build, a command buffer counted as hung is reported and holds the ray tracing
and MetalFX (hold, release, the second error for good), a clean run reports nothing, live play drawn offscreen runs without a
GPU error, no frame shader takes triangle candidates, and the hatch view runs 300 frames at 3024 x 1708 without a GPU error.
`tests/test_renderenhanced.cpp` has the classification of the driver's reasons, the guard's steps, the object check and the
offscreen size.

## References

- L. Williams, "Casting curved shadows on curved surfaces", SIGGRAPH 1978 (shadow maps).
- W. Reeves, D. Salesin, R. Cook, "Rendering antialiased shadows with depth maps", SIGGRAPH 1987 (percentage-closer filtering).
- M. Valient, "Stable rendering of cascaded shadow maps", ShaderX6, 2008 (texel snapping).
- D. Holbert, "Normal offset shadows", GDC 2011.
- J. Jimenez, "Next generation post processing in Call of Duty: Advanced Warfare", SIGGRAPH 2014 Advances course
  (13-tap downsample and tent upsample bloom, interleaved gradient noise).
- J. Jimenez, X. Wu, A. Pesce, A. Jarabo, "Practical real-time strategies for accurate indirect occlusion", SIGGRAPH 2016
  course (GTAO).
- B. Karis, "High quality temporal supersampling", SIGGRAPH 2014 Advances course (TAA); M. Salvi, "An excursion in temporal
  supersampling", GDC 2016 (variance clipping).
- B. Walter, S. Marschner, H. Li, K. Torrance, "Microfacet models for refraction through rough surfaces", EGSR 2007 (GGX).
- E. Heitz, "Understanding the masking-shadowing function in microfacet-based BRDFs", JCGT 2014.
- M. McGuire, M. Mara, "Efficient GPU screen-space ray tracing", JCGT 2014.
- L. G. Henyey, J. L. Greenstein, "Diffuse radiation in the galaxy", Astrophysical Journal 93, 1941 (phase function).
- B. Wronski, "Volumetric fog", SIGGRAPH 2014 Advances course; S. Hillaire, "Physically based and unified volumetric rendering
  in Frostbite", SIGGRAPH 2015 (shadowed in-scattering).
- E. Reinhard et al., "Photographic tone reproduction for digital images", SIGGRAPH 2002 (log-average luminance and key).
- IEC 61966-2-1 (sRGB transfer function).
