# The look of UT2004 levels

Status as of December 2026. How OpenUT2k4 draws a converted UT2004 level so that it looks like in UT2004: with the
light UnrealEd stored in the map, its projectors, coronas, fog, materials and particles, and in the order in which
UT2004 draws them; and how weapons, hits, explosions, vehicles and bodies look and sound in it. It works at runtime for
every map, those of the user's install and those downloaded from servers.

All rules were measured from the outside, in UT2004's own client (OldUnreal 3374, Linux, OpenGL): pictures of levels
and of test scenes, recordings of its sound, values that UnrealScript can read, and the data and scripts in the packages.
No engine source code of UT2004 was used. The details stand as comments where they are implemented; this page is the overview.

## Parts

| Part | Code |
|------|------|
| Baked light, light on what moves, lights that move | `ArenaBakedLight.*`, `ArenaUE2Looks.*` (how each actor is lit) |
| Export of the stored light | `Convert/ArenaConvLevel.cpp`, `Tools/ut2k4/lighting.py` |
| Materials (Shader, Combiner, FinalBlend ...) | `ArenaMaterialProgram.*`, `ArenaRuntimeMaterials.cpp`, `ArenaMaterialAnim.*` |
| Master materials and their shader code | `Tools/GenerateContent.py` (`M_Imported*`, `M_ArenaParticle*`, `M_ArenaProject*`, `MPC_UE2`) |
| Drawing order | `ArenaDrawOrder.*` |
| Projectors, shadows of players and vehicles | `ArenaProjectors.*`, `ArenaSilhouette.*` |
| Coronas, headlights | `ArenaCoronas.*` |
| Terrain layers | `ArenaTerrain.*` |
| Grass, bushes and stones on terrain | `ArenaDecorations.*` |
| Fog, sky box, zones | `ArenaZoneFog.*`, `ArenaSkybox.*`, `ArenaWorldZones.*` |
| Rain and snow | `ArenaWeather.*` |
| Particles | `ArenaEmitters.*`, `ArenaUE2Effects.*` (effect classes from the packages) |
| Muzzle flashes and the other effects of weapons | `ArenaWeaponEffects.*`, `ArenaBeams.*`, `ArenaProjectileLook.*`, for mods `Net/UE2NetScriptVisuals.*` |
| Hits, blood, explosions, wrecks, vehicles' guns: UT2004's own classes at work | `ArenaScriptEffects.*` |
| Scorch marks, bullet holes, blood on walls | `ArenaMarks.*` |
| What shots meet of a vehicle | `ArenaHitBoxes.*`, `ArenaHits.*` |
| What glows on a body for a while | `ArenaOverlay.*` |
| How players' bodies move | `ArenaPawnAnim.*` (which animation), `ArenaCharacterAnim.*` (the pose) |
| Names, team marks and health bars in the picture | `ArenaPawnMarks.*` |
| HUD, scoreboard and messages: UT2004's own classes at work | `ArenaScriptHUD.*` (own games), `Net/UE2NetScriptHUD.*` (servers), `ArenaScriptPlayer.*`, `ArenaScriptCanvas.*`, `ArenaMessages.*` |
| Views after a death and at the end, from behind, of a map's cameras | `ArenaPlaceView.*`, `ArenaPlayerController.*` |
| The weapon in the player's hands, its classic model, Settings, Weapons | `ArenaWeaponHand.*`, `ArenaWeaponPrefs.*`, `ArenaWeaponSettingsTab.*` |
| The link gun's beam on players, vehicles and nodes | `ArenaLinkFire.*` |
| Dead bodies | `ArenaRagdoll.*`, `ArenaCorpse.*` |
| What driving stirs up | `ArenaVehicleDrive.*` |
| Zoom and scopes | `ArenaZoom.h`, `ArenaCanvasBlend.*` |
| Loading what a match will show | `ArenaEffectPreload.*` |
| How loud sounds are, and from where | `ArenaSounds.*`, `ArenaAudioPanner.*` |
| The opening | `ArenaCinematic.*` |
| Water, waving meshes | `ArenaFluid.*`, `ArenaSoftMesh.*`, `ArenaMovingMesh.*` |
| Parts of map objects, team banners | `ArenaMapPart.*`, `ArenaMapBanner.*` |
| Animated figures of maps (sharks, straps, bodies in tanks) | `ArenaMapFigure.*`; those of a map's own classes: `UScript/ArenaScriptActor.*` |
| Comparing with the original | `ArenaReferenceView.cpp` (`arena.UE2*` commands) |

`arena.BakedLighting 0` (applies when a level loads) switches all of it off: the level gets UE5 lights, shadows and
Lumen instead (`ArenaImportedLighting.*`). Maps that were never lit look like that too.

## The picture

UT2004 calculates with the 8 bit values of its textures: they are neither linear nor exposed or tone mapped, and
`pixel = texture x light`, cut off at 255. On a level with baked light everything is therefore drawn with exactly
these gamma values. `MPC_UE2` "Baked" switches the materials, the direct lighting of UE5 is off, and
`M_ArenaUE2Picture` converts the finished picture once, before the upscaler. Exposure, tone curve and bloom are off.
With HDR output UE5's "automatic HDR" then expands that same picture up to the peak brightness of the display; only
SDR shows UT2004's brightness as it was.

UT2004's picture holds nothing above 1, and not only at the end: every layer is cut off there before the next one comes,
so ten sparks on one spot are white, not ten times as bright, when the smoke covers them. On these levels the scene is
therefore drawn into numbers with a fixed point (`r.SceneColorFormat 1`) with the exposure fixed at 1, and the picture
pass is a view extension of its own whose target can hold more again. What a see-through material adds to such a picture
is cut off at 1 as well, before it is blended. So it has to be the finished colour, multiplied by its alpha already
(`BLEND_ALPHA_COMPOSITE`), never one that the blending is still to scale down. What multiplies by more than 1 (a light
above 1, `FB_Modulate`) adds the rest: (factor - 1) x the solid scene.

`light` is 1 when the texture shows its own colours. It may go up to 2, or higher where several sources add up:

| Surface | Light |
|---------|-------|
| BSP | 2 x lightmap (which contains the ambient light of the zone) |
| Static mesh | 2 x stored colour of the vertex + ambient light of the zone + AmbientGlow |
| Terrain | 2 x stored colour of the vertex, no ambient light |
| `bUnlit` | 1 |
| What moves | ambient light of the brightest zone it touches + AmbientGlow + up to 4 lights (players 8, weapons 6) |

## Baked light

UnrealEd stores the light in the .ut2: DXT compressed lightmaps of 512 x 512 for the BSP, a colour per vertex for each
lit static mesh and for the terrain. The converter copies them to `lighting.bin` (`ALT1`, then blobs that map.json
refers to by offset); the runtime makes the lightmap atlas and the vertex colours from it. Vertex colours have an
alpha too, often 0, which some materials use (see `ArenaMaterialProgram.cpp`).

Colours of lights: hue and saturation as bytes (saturation 255 = white), brightness / 255, times
`LevelInfo.Brightness`.

Stored light of static meshes, as UnrealEd calculates it (each light cut to a byte, their sum cut off at 255): `1.6427
x colour x share`, with x = distance / (25 x (LightRadius + 1)) and

| LightEffect | Share |
|-------------|-------|
| none | (2x^3 - 3x^2 + 1) x max(0, N.L) |
| Sunlight | max(0, N.L) |
| Spotlight, StaticSpot | that of "none" x s^2, s = (cos - S) / (1 - S), S = 1 - LightCone / 256 |
| NonIncidence | sqrt(1.02 - x), from all sides |
| QuadraticNonIncidence | 1 - x^2, from all sides |
| Negative | subtracts |

## Light on what moves

Players, pickups, weapons, vehicles, movers and meshes without stored light are lit by the level's lights (`Track`,
`Scan`, `Update`, `Shine`, `Rank`):

- The **light point** is the middle of a static mesh's box. A skeletal mesh has it at the centre of its stored sphere,
  added to the place of its root bone in the current pose. For the weapon in the player's own hands the root bone does
  not count.
- **Obstacles**: only the BSP keeps a light away, seen or invisible. Static meshes, movers and terrain do not. An
  actor whose light point is in solid space gets none of the level's lights. Suns shine through sky surfaces, and only
  on what touches the zone they stand in; one in the sky zone shines everywhere. Actors without `bLightingVisibility`
  get no line checks: for them the lists of lights in the leaves of the BSP tree count.
- **Which lights**: suns first, then by brightness x (1 - (distance / (radius + size))^2), up to MaxLights.
- **Strength**: UE2 fits 1 / (a + b x distance) to the smooth curve above, at the near and the far end of the actor.
  So a large actor is lit differently from a small one at the same place. Strength 4.094 x colour (suns 3.6875), per
  vertex.
- **bDramaticLighting** (players, and what drives and flies by Karma, together with the guns on it; not turrets, stationary
  guns and Assault's own vehicles): brightness and reach of an actor's lights are scaled so that the brightest one always
  gives it a certain light, the level's own lights before those of shots.
- A light that comes into reach grows within 0.36 s of real time.
- **AmbientGlow**: 128 = the full light, 255 pulses. Weapons have 20, pickups their class's. `ScaleGlow` does nothing to
  a mesh.
- What consists of several parts is lit by each part's own place, and by what is seen of it: a power node's sphere is
  not lit where its base stands.
- Normals of skeletal meshes: at every point the sum of those of its triangles, by their size.

Lights that appear or move (`bDynamicLight`: rockets, flags, explosions, muzzle flashes, some lights of maps) also
shine on the level: per vertex on static meshes and terrain, on the BSP through a volume each (`M_ArenaDynamicLight`),
through walls.

The light reaches the materials as 36 floats of custom primitive data; the layout stands in `ArenaBakedLight.h`.

## Materials

A UE2 material is turned into a small program (`ArenaMaterialProgram.*`): up to 5 texture layers, 2 constants and 8
operations, which one master per kind of blending carries out. The rules of Shader, Combiner, FinalBlend,
ColorModifier, TexEnvMap, detail textures, second textures (`UV2Texture`) and their combinations are at the top of
`ArenaMaterialProgram.cpp`. Some that surprise:

- A Shader's Specular is a picture that is added without any light. Its Opacity splits the Shader into passes.
- What blends usually writes its depth as well, even where it is fully transparent (see the drawing order).
- Blending per colour channel (Darken, Brighten, Modulate with light above 1) needs dual source blending, which UE5
  calls "thin translucent": `ue2_dual_output` in the generator.
- Every face of a Cubemap is flipped vertically, and one that lacks a face shows a corner of the diffuse texture
  instead.
- A BSP surface takes its texture coordinates from the size of the texture that is installed now, not from the one the
  mapper had. The converter calculates them anew where they differ.
- Each TexModifier is a 3 x 3 matrix on (u, v, 1), the outermost one first; a TexPanner counts modulo 8, and reflections
  (TexEnvMap) go through the same matrices.
- On what can move, all textures of a material use the second UV set as soon as one of them asks for it. The meshes of a
  MeshEmitter always use it if they have one.
- Which sides are seen is read from the outside inwards: a FinalBlend's `TwoSided` replaces what was said around it, a
  ColorModifier's `RenderTwoSided` comes on top.

Materials that change over time are driven by `ArenaMaterialAnim.*`.

## Drawing order

Wherever something is seen through something else, the order decides. UT2004 does not simply sort by distance:

1. **What is solid, and what has `bDisableSorting`**: BSP and terrain, then the actors that are not `bStatic` in the
   order of the level's list of actors, then the static ones that are solid, then the static see-through ones with
   `bDisableSorting`. What comes later covers a see-through surface even if it lies behind it.
2. **What is see-through**: the polygons of the BSP, and every mesh with a see-through section, as a whole. The BSP
   tree is walked from back to front. A mesh has been passed at the last of its leaves (`Actor.Leaves`) in view. At
   every see-through polygon in view the meshes passed by then that lie behind its plane are drawn, far ones first,
   then the polygon. The rest follows at a later polygon or at the end.
3. **Particles**: first the old emitters (`xEmitter`) whose particles are meshes, then all others, those with the farthest
   middle of the box around their particles first, and the parts of an `Emitter` in the order of its list, sprites and
   meshes alike. Of two at the very same place the one made later comes later. A solid mesh particle covers the sprites
   drawn before it, even those in front of it. What hangs on a bone, such as the flash on a gun, is drawn together with
   the actor that carries it, in step 2. If that actor isn't seen, neither is what hangs on it: a mod's rocket launcher puts a
   second flash on the gun that others see, and its owner doesn't see that gun.

Most see-through surfaces write their depth: textures with alpha and FinalBlends, but not Shaders that blend. They
hide what is drawn later and lies behind them. Of a static mesh the solid sections come first; a skeletal mesh shows
its sections one after the other: a solid one that comes after a see-through one covers it, one that came before is seen
through it (the bonnet of the PRV through its windscreen). Where a level has the same solid surface twice, the last one
is seen.

`UArenaDrawOrder` finds this order for every picture, in a view extension right before it is drawn. The converter
exports the nodes of the see-through polygons (`"nodes"` in `bsp.gltf`), and the runtime makes a component of each
group that belongs together. The order becomes the translucency priority, and a number that the materials can read:

| Number | |
|--------|---|
| 0 | none: solid surfaces, what is in the player's hands |
| 1 .. 62 | the sky |
| 63 | what grows on terrain in the sky |
| 64 .. 238 | the level: first step 1, then step 2, a new number after everything that writes depth |
| 239 | what grows on the terrain of the level |
| 240 .. 255 | solid mesh particles |
| 256 + n | all other particles, n = how many of the solid ones come before |

It is part of custom primitive data 7 (kind of surface + 16 x number + 0.25 for a skeletal mesh whose solid sections
come later; if only some do, their materials know it, `AfterThrough`). What writes depth is drawn into UE5's custom depth with the number as its stencil value
(`r.CustomDepth=3`), and solid meshes leave theirs in the metallic channel. `ue2_covered` in the generator compares
them. Two pitfalls: UE5 passes the stencil value only to materials of components that are in the custom depth, hence
the custom primitive data; and it dithers the specular channel by up to half a step, hence the kinds of surface stored
there are two steps apart.

`arena.UE2Order` logs the order of the next picture.

UT2004 draws nothing that is nearer to the camera than 5 units (of depth, at any field of view). The materials of what is
see-through or has holes cut that off themselves, except on the weapon in the hand: UE5's own limit has to stay closer.

## Projectors

`ArenaProjectors.*`. What a projector covers of the level is picked when the level loads and drawn once more with
`M_ArenaProjected*`; what moves through it gets it from a box around it (`M_ArenaProjector*`).

- Whole polygons and triangles are covered as soon as one reaches into the frustum, unless `bClipBSP` /
  `bClipStaticMesh` cut them at its sides. Outside of the square the texture goes on, repeated or clamped as it is
  set.
- Texture and picture are combined as FrameBufferBlendingOp says (modulate, blend, add), MaterialBlendingOp brings in
  the surface's own texture. The strength follows the angle: on BSP, on terrain and on the level's static meshes it is the
  cosine, never below 0, for meshes and terrain taken at the corners and linear in between.
- Meshes that move, all meshes under a projector that can move, and with `bDynamicAttach` (headlights, shadows of players and
  vehicles) terrain as well get their strength in another way: UT2004 looks it up for a direction, X / sqrt(X^2 + s^2 + t^2),
  where X is that cosine and s and t are how far the normal, put on the direction of the view, leans to the projector's right
  and up (`UE2_FACING`). It depends on the view, therefore, and is brighter than the cosine.
- **Fading** (`bGradient`): with the cosine in a straight line over MaxTraceDistance, otherwise by the alpha of the
  projector's GradientTexture (`Engine.GRADIENT_Fade` sinks in 15 steps, `GRADIENT_Clip` does not).
- With FOV 0 the picture is as large as the texture x DrawScale and centred on the projector. Static meshes then take
  part only with `bDynamicAttach`, are covered as a whole, and their texture starts at the origin of the world.
- `bLevelStatic` projectors are drawn twice.
- On a see-through mesh the projection is drawn right after it, and multiplies all that is seen there.
- **Shadows** of players and vehicles are projectors whose texture is the actor as the light sees it: 128 x 128
  texels, drawn on the CPU (`ArenaSilhouette.*`) and blurred with the weights 1 1 2 1 1. They pale with the square of the
  camera's distance, in 14 steps, and are gone at their CullDistance.

## Coronas

`ArenaCoronas.*`: `bCorona` actors show Skins[0], tinted by their light, with the same size on screen from everywhere
(between MinCoronaSize and MaxCoronaSize). They fade in and out as something, a vehicle too, comes between them and the
camera, but not for what one looks out of (one's own body, a vehicle seen from inside). They lie on top of the picture and
are gone when the light itself is off the screen. A corona whose DrawScale3D is not the same in X and Y lies flat. Vehicles
have headlights and brake lights of their own.

## Fog, sky, distance

- **Fog** is linear between DistanceFogStart and DistanceFogEnd in the depth of the pixel, calculated in the
  materials, with the values of the camera's zone. What adds or darkens is fogged to black and what modulates to
  middle grey, so both vanish.
- **From zone to zone** colour, start and end of the fog change in a straight line, within the `DistanceFogBlendTime` of the
  zone that the view enters, starting from the last fog that was reached in full: who goes back before that has the old one at
  once. Clear air counts as fog from 65,536 units on, in the colour of the other side. A volume's own fog (water, lava) is there
  and gone at once (`UArenaZoneFogSubsystem`).
- The **sky zone** is part of the normal picture: turned back around the camera, very large and without parallax. It
  has the fog of its own zone.
- **CullDistance**: a mesh, item or emitter is gone when the nearest point of its box is farther away than
  CullDistance / tan(half the field of view, at most 85 degrees). Pickups have class defaults (weapons 6500 units,
  ammo 4000 ...).

## Particles, water, waving meshes

The laws are at the top of `ArenaEmitters.cpp`, `ArenaFluid.cpp` and `ArenaSoftMesh.cpp`: birth, flight, collisions,
size, colour and blending of `Emitter` and `xEmitter`, their bolts (`PT_Branch`), streams, beams and ribbons
(`TrailEmitter`); the wave equation, the oscillators, the normals and the light of `FluidSurfaceInfo`; and the springs of
`xProcMesh` banners and cloths. The points of water and cloths stay within 0.003 units of UT2004's. Some of the laws that
are easily missed:

- A fade does not scale the colour of a particle, it takes something away from it, so what is dimmed anyway is gone long
  before its life ends. An Opacity above 1 counts as 1.
- `RelativeWarmupTime` passes in whole steps of 1 / `WarmupTicksPerSecond`; more than half of the stock emitters that ask
  for one get none. A step can be longer than the life of the particles: the trail of a plasma bolt depends on that.
- Several emitters of a map can share the same particles (the lamps of AS-BP2-Jumpship): n owners move them n times as fast.
- A mesh particle with coordinates of its own hardly ever gets the light of a lamp, because UT2004 takes these for places in
  the world.

**Small particles and the upscaler.** UE5's TSR puts a picture together from several, and smears what is small and moves by
itself: sparks came out half as bright as they are. So particles that move and are narrower than a 60th of the picture's height
tell it that they come from far outside of the picture, and so do the places they have just left. For these pixels it has no
earlier picture then, and shows the present one. The marks are made in `ArenaEmitters.cpp` (`SmallShare`, `Step`), the material
turns them into a velocity (`ue2_small_particles` in the generator). Only TSR gets them; with FSR and without an upscaler
nothing changes.

As in UT2004, the emitters of a map stand still while they are out of view, and then go on from there
(`SecondsBeforeInactive`, `bSuspendWhenNotVisible`). Out of view means outside the sides of the picture. UT2004 also
asks whether their zone can be seen through the zone portals; ours does not, so behind walls they run more often here.

## Rain and snow

`ArenaWeather.*` runs the maps' `xWeatherEffect`. UT2004's scripts can read its particles (`pcl`), so its rules were measured there:

- There are always `numParticles`, all started when the level starts. One begins anew when its life is over, when it is farther from the eye
  than `maxPclEyeDist`: so all of them are in sight, however large the box is.
- The box they start in lies 300 units from the eye in the direction the eye has moved since the weather was last drawn. The eye of
  the sky zone counts for that, so while sky is in view it is the direction from the `SkyZoneInfo` to the eye, whichever way
  one walks. Indoors it is the player's own way, and the eye itself if they stand still.
- Rain keeps its velocity. For snow, each picture changes X and Y with the chance `deviation` by up to 20 units per second, and
  takes a quarter off what is above 40. That is per picture, not per second: at 236 pictures per second the snow storm of ONS-FrostBite loses
  its speed much sooner than at 60, in UT2004 and here.
- Walls do not stop it. The volumes with the same Tag do (`NoRain`, `NoSnow`).
- A flake's colour is 2 x texture x min(1, `ScaleGlow` x min(1, L)). L is (1 - (distance / `maxPclEyeDist`)^2) x max(1, Size / 2) x a share that
  rises from 0 at the start to 1 at 5 % of life left, and falls to 0 from there.

With flakes put in the same places, UT2004's picture is that formula to 0.2 of 255 levels. Ours has the same places and brightness, but
the filter of the upscaler makes small flakes a little softer. In running games the number in view, their mean distance and
brightness agree on BR-IceFields, DM-Sulphur, CTF-Grendelkeep and, at the same frame rate, ONS-FrostBite.

One thing is done in another way: UT2004 finds out through the zone portals whether sky is in view. The converted maps do not have these, so
`IsSkyInView` draws lines through the open space of the BSP to places on the sky. It takes a few pictures to find a small opening.

**Textures of a single size.** A texture stored without smaller versions is drawn from its full size at every distance: snow (`smoke_a`),
muzzle flashes, link beams. The loader (`ArenaRuntimeTextures.cpp`) used to add smaller ones, which cost distant flakes half their
brightness.

## Grass and stones

The decoration layers of a terrain (`TerrainInfo.DecoLayers`) name a mesh and say how densely it grows where
(`DensityMap`), how large it gets, whether it leans with the ground and how far it is seen. UT2004 strews the pieces by
chance, but with the same random numbers every time, so OpenUT2k4 puts each blade of grass where the mapper saw it. The rules are
in `FArenaDecorations::Strew`; on all 33 maps that have such layers every one of the 97,743 pieces is in its place. The
converter reads the maps of the layers (`"decorations"` of a terrain in map.json, their bytes in lighting.bin).

- **Light**: a piece has the terrain's light at the corner of its quad, all of it the same. With `LitDirectional` the sun
  shines on it as well (at most 2.575 times the texture), if it reaches that sector of the terrain. Lamps, explosions
  and shadows never do.
- **Fading**: all of it is blended, stones too, with an alpha that sinks from 1 to 0 between the two ends of `FadeoutRadius`. The
  alpha test of a material looks at the product, so grass gets thinner and thinner with the distance.
- **Order**: after everything else in the level that is see-through and before all particles; one terrain after the other; their
  sectors by the distance of the middle of the box around the ground, the farthest first (the nearest, if the first layer's
  `DrawOrder` is 2); in a sector the layers in their order; and in a layer the pieces as they were strewn, or the farthest or the
  nearest first, by its `DrawOrder`.

Most of these materials write their depth, even where a leaf is nearly transparent. What is drawn later and lies behind that is
missing there, and what was drawn before shows through: this gives grass in UT2004 its look, with the ground in the rims of the
blades in front. UE5 blends without writing depth. So the plants are also drawn into the custom depth, with a material that
hides a second value below the first 8 bits of the depth: which sector, which piece and which blade it is
(`build_decoration_cover` in the generator). A pixel compares itself with the nearest one there, and is left out if that
came earlier. Which sectors came before its own is told by a table in its custom primitive data: the camera can stand in one that
comes before its neighbour, when a cliff belongs to it.

"Foliage" in the settings (Graphics) switches them off, and "Effects Detail" is the detail of the world that a layer's
`DetailMode` asks for. They cost up to half a millisecond at 3072 x 1728.

## The weapon in the player's hands

- Its place, its angle and its size are those of its class for the right and the left hand and the middle (`PlayerViewOffset`,
  `SmallViewOffset`, `PlayerViewPivot`, `CenteredOffsetY`, `DrawScale`, `DisplayFOV`; `ArenaWeaponHand.*`). The pivot takes the
  place of a rotation that the mesh has of its own (`SkeletalMesh.RotOrigin`, `ArenaRuntimeSkeletal::GetOwnRotation`). UT2004
  comes with "Small Weapons" switched on, OpenUT2k4 without.
- It is lit like an actor at its light point (see above), with AmbientGlow 20 and ScaleGlow 1.5.
- It is drawn after the world and its coronas and never cut by a wall: each weapon is drawn so much smaller and nearer
  (`FirstPersonScale`) that it fits into the player's own collision, which does not change the picture.
- Its sections are drawn one after the other: opaque parts show on top of a pane before them
  (`ArenaRuntimeContent::DrawInOrder`).
- What sits on the gun (lamps, the glow of the translocator) is drawn with the gun's field of view and only while the gun
  is. Its animations start with a tween of 0.1 s.
- While a weapon with a scope is zoomed, nothing of it is drawn, neither gun nor flash nor smoke, only the scope; its light
  still shines on the level. The HUD draws its crosshair over the scope. The assault rifle, the shock rifle, the link gun,
  the rocket launcher and the minigun have no such rule.

**Settings, Weapons** is UT2004's own page: a crosshair for each weapon, its priority, swapped fire buttons, and the classic
model of the assault rifle, the link gun and the shock rifle. The values lie where UT2004 keeps them, as `config` values of the
weapon's class, of `Engine.HUD` and of `XInterface.HudBase`, so scripts see the same ones (`ArenaWeaponPrefs`). Whoever had chosen
one of the crosshairs that OpenUT2k4 used to have keeps it as the common one.

**A classic model** (`bUseOldWeaponMesh`) is `OldMesh` with the `Old...` values of the class (`ArenaWeaponHand::FindClassic`). It is
exchanged at once, in the middle of an animation. The classic link gun does not take on the colour of a link, and the drum of the
classic assault rifle turns on by an eighth half a second after a grenade.

**Two assault rifles**: the second one is the first in a mirror and swings up within half a second. It always stands where the
newer model does, beside a classic one too. The others see it in the player's left hand, with that arm stretched out the way
the body faces during the shots; afterwards it sinks aside by up to 25 degrees (`AArenaCharacter::HoldSecond`,
`GetArmRotation`).

**The zoom** belongs to the player, not to the weapon (`ArenaZoom.h`): the button zooms as long as it is held, at most to
what the weapon allows, and the next press goes back. Lightning gun, both sniper rifles, the Ion Painter, the zooming
instagib rifle, the tank and the gunners of tank, PRV and stationary turret can do it; the AVRiL's follows what it is locked
on to. On a server its own class of player controller does all this, so a mod that zooms faster, farther or with the mouse
wheel does so here too. Changing the weapon and dying end it.

**Pictures and letters on the screen** (HUDs, scopes, menus of scripts) are mixed into the picture by the rules of UT2004's
canvas, measured tile by tile on the original. With s = texture x `DrawColor`, a = the texture's alpha x `DrawColor`'s alpha and
B = what is there already, all of it in bytes and not in light:

| `Canvas.Style` of a plain texture | what comes out |
| --- | --- |
| 0 `STY_None` | nothing |
| 1 `STY_Normal` | as the texture says: s a + B (1 - a) with `bAlphaTexture`; s where a is above 127 of 255 with `bMasked`; with neither s, whatever the alpha |
| 2 `STY_Masked` | s where a is above 127 of 255 |
| 3 `STY_Translucent` | s + B (1 - s); the alpha doesn't count |
| 4 `STY_Modulated` | 2 s B |
| 5 `STY_Alpha`, 8, 9 | s a + B (1 - a) |
| 6 `STY_Additive` | s a + B |
| 7 `STY_Subtractive` | B (1 - s) |

A material with a blending of its own keeps it, whatever the style:

| Material | what comes out |
| --- | --- |
| `FinalBlend` (`FrameBufferBlending`) | 0 covers; 1: 2 s B; 2: s a + B (1 - a); 4: s + B (1 - s); 5: B (1 - s); 6: s a + B; 7 nothing. With `AlphaTest` only where a is above `AlphaRef` |
| `Shader` (`OutputBlending`) | 0 covers, with an `Opacity` s a + B (1 - a); 1 masked; 2: 2 s B; 3: s + B; 4 nothing; 5: s + B (1 - s); 6: B (1 - s) |
| `ColorModifier` | s a + B (1 - a) with `AlphaBlend`, else it covers |

Letters follow the same rules, with the page of their font as the texture. UE5's canvas knows only some of these, and it
multiplies and mixes as light: dark colours come out too dark and fine dark lines a third too bright. So `ArenaCanvasBlend`
draws every tile and letter with blendings of its own from the raw bytes of the texture (in the editor only nearly).

**The guns and cockpits of turrets and vehicles** that are seen from inside are up to 400 units long. UT2004 draws them after
the world with an empty depth buffer; here they are drawn at a scale of 0.02, with a near plane that is as much closer.

**Sounds**: each weapon has the shot, select, charge and reload sounds of its class (`FireSound`, `SelectSound` ...). Berserk
lowers the pitch of a shot to 0.75.

## Weapon effects

Our code only holds the rules from UnrealScript that say what happens when. The classes, bones, sizes, colours and lights
come from the packages of the player, so a mod's weapon shows its own.

**In first person** (`UArenaViewEffects`) a fire mode has one emitter for its flash and one for its smoke for as long as
the gun is in the hands. A shot starts some more of their particles (`mNumPerFlash`), as many as there is room for
(`mMaxParticles`), and turns the bone that carries them at random (`SetBoneRotation`). The order matters: for each mode
first the smoke, then a flash that no bone carries, then the gun with everything on its bones. So a flash on a bone covers
the smoke, and the gun covers a flash without a bone. The animations of the gun bring more of them (`AnimNotify_Effect`):
what flashes on the IK Storm in first person is one of these. The offset of what hangs on a bone is multiplied by the
DrawScale of the gun and the scale of its mesh.

**The others** see the effects of the attachment on the gun in the player's hand (`UArenaHeldEffects`,
`WeaponAttachment.ThirdPersonEffects`): other classes, other bones. The light of a shot (`WeaponLight`, 0.15 s) shines on
the level and on players; it is the gun's own in first person and the attachment's otherwise. A particle that is a mesh and
hangs on a bone also gets half of what the lamps shine on its carrier.

**Projectiles** (`UArenaProjectileLook`) show the mesh or sprite of their class and what their script spawns to follow them:
smoke, corona, trail, the ball of the shock rifle. Some motors start later: that of the Cicada's rockets after 0.15 to
0.3 s, that of the space fighters' after 0.33 s. Some get faster in flight (link bolts, plasma, missiles). The points of the
Scorpion's web are joined by strands, each to the next one. What a class sounds like in flight (`AmbientSound`) is played with
its own radius, loudness and pitch. A trailer (`PHYS_Trailer`) that has no base is always where its owner is (one with a base
goes along with that, like anything else):

| | Rotation |
|---|---|
| a sprite (`DT_Sprite`) | its own; with `bTrailerSameRotation` it is `Mass` units behind where the owner looks, with `bTrailerPrePivot` by its PrePivot beside it |
| `bTrailerAllowRotation` | its own |
| `bTrailerSameRotation` | the owner's |
| anything else | looks back along the flight, up when the owner rests |

**Beams** (`ArenaBeams`): the shock beams with their coil and the flash at the start, and the link gun's beam, which bends
from where the gun points to where it hits, swings after every turn of the gun, and has thinner ones around it: one more
than players are linked, at most four. The link turret has the same beam. The lasers of the Ion Painter and of the mine
layer, the ion cannon's strike and the beams of vehicles and turrets are UT2004's own classes at work (next section).

**The shield of the shield gun**: `ShieldEffect` before the eyes, drawn before the gun. The others see `ShieldEffect3rd`
(RED, BLUE), an `AimedAttachment`: at Location + BaseOffset + direction x AimedOffset, each axis by itself, where the
direction has the pitch of the view and the yaw of the body. Looking down it sinks by up to DownwardBias. A hit shows its
second skin for 0.2 s and throws 16 sparks (`ShieldSparks`).

**Flight** (falling: "How things fall" in `UE2Net.md`): everything with `bBounce` falls at half the gravity (grenades, the translocator's disc). A projectile with an
Acceleration gets no faster than its MaxSpeed, any other actor no faster than the size of its acceleration. `SetPhysics` with
`PHYS_None` stops an actor at once. What still falls when a server says that it lies falls on to the floor: only there does its
class hear that it came to rest.

**The translocator's disc** draws its trail until it lies still; then its own code (`TransBeacon`) lets it glow, and spark once
it is broken.

**Changing weapons** (`Weapon.BringUp`, `PutDown`, `Timer`): each class has its own times and its own rates of the two
animations, and the next weapon comes up when the one before is down. A change of mind on the way down costs no more time:
only the weapon that comes up is another one. A zoomed gun is seen going down. The bar shows a weapon in the slot of its
`InventoryGroup` (0 is the ninth), with the edge of a second frame behind it where several share one, and the weapon's name
appears for a second and a half (`HudBase.DrawWeaponName`).

**The AVRiL** draws its green ring (`avrilRETICLE`) around the vehicle it is locked on to, and the display on the gun turns red.
Only a vehicle with a driver can be locked on to.

A mod's own client code runs as script and shows what it spawns (`Docs/UE2Net.md`, "Mod client-side code"). Without the
packages, or with `arena.UE2Effects 0`, the weapons have simple effects of ours.

## Hits, explosions, marks

What a shot shows and plays where it ends is in the code of its class: `Projectile.HitWall` and `Explode`, `HitEffect`,
`xScorch`, `xPawn.ProcessHitFX`, `ONSWeapon` and many more. That code runs here, from the player's own packages, in a small
script world of its own (`UArenaScriptEffects`), whichever way the game is played: alone, hosted or on a server. So nothing
is copied by hand, and vehicles, turrets, monsters and mods come out right as well. Only effects run there; damage and
everything else that counts stays with our own code, and in the game of a server only simulated functions run, as on any
client. An effect whose class has no code that has to go on lives on without its script. Without the packages the old
effects of `ArenaArtFX` come instead (`arena.ScriptEffects 0`).

- **Marks** are projectors that come while playing. They lie on the polygons of the level (`UArenaMarksComponent`), fade in
  within their `FadeInTime` and go in the last second of their life. How long that is depends on UT2004's setting "Decal Stay"
  (`Level.DecalStayScale`); its steps Low, Normal and High (no marks, as their class says, twice as long) go with the three
  steps of Settings > Graphics > Effects Detail.
- **Players who appear, teleport or translocate** (`xPawn.PlayTeleportEffect`, `DoTranslocateOut`): red or blue stars around
  them and `P1WeaponSpawn1`, and streaks from the old place towards the new one. At a start the stars stay where the player
  appeared, otherwise they go along. Oneself sees half as many, further out.
- **What a shot meets**: of a vehicle not its triangles but the boxes on its bones (`ArenaHitBoxes`), of a turret or sentinel
  its boxes or its cylinder, of a wreck the triangles. UT2004 reports a hit 0.5 units before the surface, with something that
  has a size 4 units before it, on its way. What moves by Karma is a wall to a projectile, so a grenade explodes there and goop
  sticks to it; players and turrets are touched. Projectiles are flown by their own rules up to the hit (`GetThrust`,
  `bBounce`), and those that steer themselves on a server by their script (`Docs/UE2Net.md`).
- **What nobody sees coming is left out** on a server, as in UT2004 (`Actor.EffectIsRelevant`): a projectile counts as seen if
  its place was in the picture within the last 3 seconds, whether it has a mesh or not.
- **Vehicles** (`GetWreckRules`): smoke below half of the health, fire below a quarter, which then burns down by itself; an
  explosion, a wreck that flies and burns for some seconds, and nothing but the explosion after a very hard hit. Karma's time
  runs at 0.9 of the game's. A new vehicle appears 2 s after its build effect began.
- **How vehicles drive** (`ArenaKarmaDrive`, `ArenaKarmaHull`): the forces of UT2004's classes, in steps of their own length whatever the frame
  rate. `MaxPhysicsDeltaTime` is 0.15 s, so that they are not slower below 33 frames a second. When a hard landing has pressed a wheel's hub
  into the ground, a second line from above the body finds the ground again; without it the vehicle stayed stuck.
- **What driving stirs up** (`ArenaVehicleDrive`): dust and water under hovercraft, dirt from wheels, exhausts, streamers on wings
  and headlights come from the vehicles' own `DrivingStatusChanged` and `Tick`. They need what UT2004's physics would tell
  them (engine and wheel speeds, slip, the ground's surface), which is worked out from how the vehicle moves here.
- **Glows** (`Actor.OverlayMaterial`: hits, armour, spawn protection, double damage, the team glow of a vehicle): one at a
  time, in place of the mesh's own materials, and gone in the last half second (`ArenaOverlay.h`).
- **Bodies**: `xPawn.PlayDyingAnimation` says how the dead are thrown: 200 units per second along the shot and 150 upwards, or
  what the kind of damage says, spinning about where they were hit. Blood jets hang on them. What is torn off is up to
  `xPawn.DoDamageFX`: hard hits, headshots and explosions take the head, limbs or the upper half (`ArenaRagdoll::TearOff`), and
  the rest goes on falling; a telefrag leaves nothing but gibs.
- **Dead bodies can be shot** (own games; `ArenaRagdoll::Strike`, `AArenaProjectile::MeetBodies`). Measured on a limp body: lines meet
  its limbs, shells with a size meet the upright cylinder of the pawn (25 x 44) about its place. Damage with `bThrowRagdoll` throws
  the body, `bRagdollBullet` tugs at it 65 times of 100 and keeps it 0.2 s longer, everything else pushes the limb it hits. The
  `DamageOverlayMaterial` shows as on the living. A dissolving body stops nothing. `arena.UE2Limp` prints what lines meet.
- **Sparks on bones** (`UseSkeletalLocationAs`, the glow of the Mutant): a particle starts at the bone's place in the raw mesh (without
  `MeshScale`, `MeshOrigin`, `RotOrigin`) times `SkeletalScale`. The place, turn and `DrawScale` of the actor do not count, only
  `UseRotationFrom` turns it. `PTSU_Location` adds the movement of the bone each frame, `PTSU_SpawnOffset` does not. The last bone is
  never chosen. On a limp body they lie at the true places of the bones.
- **Invisible players** wear `InvisMaterial` on all skins, the Mutant `MutantGlowFinal` and `BonusPack.MutantGlow`; their weapon wears the same.
- **Dead bodies dissolve** (`ArenaCorpse`, `xPawn.StartDeRes`): a body lives for `RagdollLifeSpan` (13 s), or 9.5 s once it has
  come to rest. After 2 s and then every second it is taken away if nobody looks at it; one's own stays as long as one watches
  it. In its last 6 s it turns into green light, sheds sparks, is lifted by its spine and fades. No more than four bodies are
  limp at a time (`LevelInfo.MaxRagdolls`): the oldest stiffens then and later dissolves where it lies. Monsters turn green after
  7 s and neither rise nor spark.
- **Assault's turrets and sentinels** open, turn, fire, charge and are destroyed by their own classes too
  (`UArenaScriptEffects::RunTurret`).
- **Loading**: before a match starts, everything that the classes of its weapons, players, vehicles and turrets name is loaded
  (`ArenaEffectPreload`, `arena.PreloadEffects`), so that the first explosion takes no longer than the next.

`arena.UE2Hit`, `UE2Wound` and `UE2Kill` make single hits and deaths for comparisons.

## How players move

UT2004's engine chooses the animation of a body, and `xPawn`'s script the one that is laid over its upper half.
`FArenaPawnAnim` is both channels: the rules below were measured for the first, for the second the player's class runs
(`StartFiring`, `StopFiring`, `AnimEnd`, `SetAnimAction`, `PlayDirectionalHit`, `PlayDoubleJump`), so taunts, flinches and
the way a weapon is held come from UT2004's own code, and from a mod's.

- One animation at a time, never a mixture of directions. Forwards or backwards within 34.9 degrees of the way the body faces, else
  left or right. Slower than 50 units per second it stands.
- Every change starts the new animation from its beginning, which is blended in: 0.1 s, 0.25 s when a player comes to stand.
- It runs as fast as the player does: its own rate times speed / (1.1 * `GroundSpeed` of the class, 0.4 of that for walking and
  crouching).
- Standing players do something else (`IdleRestAnim`) when nothing has happened for 5 s; that is decided at the end of each pass.
- In the air: `TakeoffAnims` on the way up, `AirAnims` on the way down, the still ones when slower than about 141 units per second
  sideways, `DodgeAnims` for whoever left the ground faster than 1.25 times `GroundSpeed`. On landing 0.1 s of `LandAnims`.
- Players who have not been drawn for a second go on with their last movement, steps included.
- Others whom one first sees while they swim on a server show the poses of a jump, as in UT2004.
- **Looking around** (`FArenaPawnAnim::Turn`): the body follows the view, by 15 of the difference per second sideways and 5 up and
  down. The feet of players who stand stay where they are, while hips, spine and head turn by a third each and bend by a quarter.
  From 60 degrees on they step round (`TurnL`, `TurnR`, crouching `Crouch_TurnL`, `Crouch_TurnR`) until 11 are left. Swimmers and
  flyers lie along their view as a whole, monsters (`bDoTorsoTwist` False) turn as a whole.
- **How high they stand**: UT2004's cylinder of 25 x 44 units rests on the floor like a box, so its middle is 49.9 units above a flat
  floor and higher above a ramp, but 46.5 above terrain. Our capsule lies elsewhere; `AArenaCharacter::UpdateRise` puts everything that
  counts from UT2004's place there: the eye (38 above the middle), the figure, its shadow, what shots meet and what scripts see.

**Other players on a server** are moved here between two words of the server: `Docs/UE2Net.md`, "Other players".

## Names and health bars

UT2004's engine draws them, beneath the HUD but in front of everything in the level; its scripts only say how far they are seen
(`PlayerController.TeamBeaconMaxDist` 6000, `TeamBeaconPlayerInfoMaxDist` 1800) and with which textures. `ArenaPawnMarks` does it
from the script objects, on servers and in own games alike:

- All sizes are pixels, whatever the size of the screen. They shrink with the distance d = (depth - 10) x tan(half the field of
  view, at most 85 degrees).
- **On foot** team mates have the triangle (`TeamBeaconTexture`) in their team's colour, and nearer than 1800 name, call sign and
  health. Over those who hold a link gun it is a green flash of lightning (`LinkBeaconTexture`), whatever one holds oneself.
- **A vehicle of one's own team** has a bar, from green to red, with or without a driver. People who can be seen sitting in it have
  their own triangles; for a driver who cannot (tank, Raptor) the vehicle has a big one with the name, for the tank's gunner the seat.
- **A locked vehicle of the other team** has a "no entry" sign up to 3600 units away.
- There are no marks over what one sits in, except those of the people who sit there, too. Spectators see both teams' (unless
  `bHideSpectatorBeacons`), players without a team none. Monsters have none, nor have the dead.
- **What hides them** is only the level: a player is seen if a line from the eye to the middle or the head is free, or, nearer than 2000
  units, to one of the two outer corners (`ArenaDamage::SeesPawn`). `Controller.LineOfSightTo` is the same for scripts.
- A pawn with `bScriptPostRender` draws its own mark instead (`Pawn.PostRender2D`, at its middle + CollisionHeight): the snowflake
  over the frozen of Freeze Tag, the arrow over the last in Mutant. So do AVRiL rockets for the gunner of a Cicada.

Not copied: these marks write depth in UT2004, so smoke and sky behind them have holes; and in its own games a driver
who is killed inside a closed vehicle keeps a triangle with "(0)". Ours lie over the weapon in one's own hands, UT2004's beneath it.

## The HUD, and what the game says

UT2004's own HUD and scoreboard classes draw here, with its fonts and textures, and its message classes say what is written, spoken and
played: on servers from a mirror of the server's actors (`Docs/UE2Net.md`, "HUDs and scoreboards"), in own games from script objects
that follow our game (`UArenaScriptHUD`: player, pawn, weapons, vehicle, flags, nodes, objectives, scores; `ArenaMessages`: who hears of
what). `FArenaScriptCanvas` is their `Canvas`: a widget's size goes by min(width / 640, height / 480), and its texture is filtered half
a level sharper than its size asks for. Without the packages, and on arenas without a map of UT2004, the HUD is our own.

## Deaths, ends and vehicles

What follows is the same in own games and on servers, except where it says otherwise; servers say more of it themselves
(`Docs/UE2Net.md`, "Dying, and the end of a match").

- **One's own death**: the view goes down to a pitch of 56000, behind the body by 9 times its radius, stands still for a second and can then be
  turned. In own games it turns towards the middle of the map first (`PawnDied`), on servers only for gunners. The scoreboard comes after
  4 s in own games, never by itself on servers. Fire or Jump bring one back; it happens by itself only where the game wants it
  (`bForceRespawn`, lives, Invasion; `?ForceRespawn=1|0`). Those who are out watch the others, the next one with Fire.
- **In a vehicle** the camera stays with the wreck until that is gone, and then where it is. Drivers who can be seen fall out of their seat,
  the others (tank, Raptor) lie where they would have got out. The gunner of a link or ball turret gets away alive. Assault's vehicles throw
  their crew out before they blow up (`bEjectDriver`), without a kill for anybody.
- **At the end** everybody stands still, and the winner, the flag's base, the lost core or the objective is seen; Assault's maps have closing
  scenes of their own (`UArenaViews`).
- **Getting out** (`ArenaONS::FindExitLocation`): at the first of the class's `ExitPositions` where there is room, from a moving vehicle to the
  side of its way. Where there is none, one stays in. The view stays as it is, getting in as well as out.
- **Vehicles are solid** as their boxes are (`ArenaHitBoxes`), the ones that shots meet too; one can stand on most of them and ride along.
- **Vehicles' cameras** have the distances and heights of their classes; the mouse wheel moves them.
- **Driving** in own and hosted games (`ArenaKarmaDrive`, `ArenaVehicleDrive`): wheels, hover jets, treads and rotors are worked out as Karma
  does it, from the classes' own numbers (mass, inertia, springs, tyres, gears, `UprightStiffness`), at 0.9 of the game's time. In the air a
  car's rolling, pitching and turning die down by `AirRollDamping`, `AirPitchDamping` and `TurnDamping`, with a driver or without. A hit
  pushes by `KAddImpulse` (`VehicleMomentumScaling`, `MomentumMult`), never above `KMaxAngularSpeed`.
- **Impacts** cost health by how fast one is slowed down in one step (`ImpactDamageThreshold`, `ImpactDamageMult`). That depends on the
  length of the step in UT2004 as well: a server with 27 steps in a second takes about half of what one with 54 does.
- **Guns and seats** (`ArenaVehicleGuns` reads the classes, `ArenaVehicleFire` runs them): every seat has its own pawn and camera, guns turn with
  their `RotationsPerSecond` inside their limits, fire from their bones and sides (`DualFireOffset`), and hold or charge as their class says.
  The Scorpion's web is `AArenaWebProjectile`, its blades follow the arms' animation (`SetBlades`, `RunBlades`), kill who stands
  in them and break off at everything else. On servers the arms come as `SimAnim` (127 + 127 x how far it is; rate 124 + 31 x speed, 124: stands).
- **Monsters and animals on servers** wear the mesh, skins, size and glow of their class (`AUE2NetPawn::SetKind`), play their `SimAnim` and
  die as their class does.

Our own games also take UT2004's values for what counts: speed 1.1 (the match clock runs in real seconds), damage by the kind of weapon and what
is hit (`VehicleDamageScaling`, who sits in a vehicle, bots at the easy levels), armour that stops what `bArmorStops` says, heads as large as the
model's, nodes that take 30 s to build, the link gun that mends vehicles, turrets and nodes, Assault's vehicles and turrets as each map sets them
up (health, locks, points), monsters that move and fight by their classes and come in UT2004's waves. `Docs/GameModes.md` has the modes.

Volumes that stop classes (`BlockingVolume.bClassBlocker`, `BlockedClasses`) stop these and their subclasses, and nobody else; a trace
without a class passes. Chaos takes no notice of the filter mask of a contact, so each list of classes of a map gets an object channel of its
own (ECC_GameTraceChannel11 to 16, six lists; `AArenaBlockingVolume::GetPassing`). A volume whose faces look inwards encloses nothing and
stops nobody (`FArenaBrushShape::GetSolidFaces`).

What breaks (`AArenaBreakable`): barricades and road signs (`DECO_Smashable`) and barrels (`DECO_ExplodingBarrel`), with the values of their
classes. A vehicle breaks them before it is there, at any speed, and loses none of it (measured at 148 to 785 units a second). A player
has to run into them at more than 500, and not into signs. A sign breaks from one hit above 40, a barricade from 50 in all; they stand
again after 30 seconds, barrels only in a new round. A barrel sets off those on top of it at once and those beside it 0.2 seconds later.

After its shot an SPMA leans by 12.9 to 13.5 degrees and rolls back 35 units; the original by 11.0 to 13.3 and 36 to 38. An impulse acts in
the next step: its springs answer at once, its tyres by the speed before it. A wheel holds the ground at its contact only while it is
braked, else it is pushed at its middle. Who coasts backwards faster than `StopThreshold` is in reverse. A wreck doesn't stay upright.

## Sounds

`ArenaSounds.h` and `ArenaAudioPanner.h` hold the laws: how loud a sound is by its volume, radius and distance, that walls of
the level cut its radius to 0.35, how it is spread over two speakers, and that an actor has slots: the next sound through the
same slot ends the one before (or is not heard itself after one with `bNoOverride`), only now and then both go on. A
`SoundGroup` plays any of its sounds, a `ProceduralSound` changes the pitch from play to play; both are converted as such.
The overall level is twice that of UT2004's own settings.

**In the middle**, at full volume, one hears what the player whom one looks through, or the gun this player sits at, plays with `Attenuate`
False: shots, reloading and selecting a weapon, jumps and landings; from inside and from behind. All else comes from its place, one's own
steps and cries as well.

**What hums** (`AmbientSound`: the minigun, the link beam, the shield, the bio rifle's charge, engines, a warhead in flight) goes on without a
break, one hum for each actor, and begins with the beginning of its sound; out of earshot it runs on unheard (`AArenaAmbientSound`). That of the
player whom one looks through, and of the gun there, is in the middle. Against a single sound of volume 1 its loudness is SoundVolume / 255 times 0.5, for
a pawn 0.635 and for a vehicle's gun 1, both times `AmbientSoundScaling`. The minigun only starts when its barrels have come to rest.

The sounds between the shots come from the weapons' classes too: the rocket launcher's loader, the click half a second after a rifle grenade, the
empty assault rifle, link guns that find each other, the AVRiL's reloading.

**Steps** come from the animations: their events (`AnimNotify_Script`) call `xPawn.PlayFootStep`, which looks at what the player
walks on (`SurfaceType` of the texture or material, water) and plays one of the eleven kinds. In first person they come from
the bobbing of the view instead (`UnrealPawn.CheckBob`), and nobody who walks or crouches is heard. On **terrain** a step sounds
like the layer that covers most of the square, by UT2004's own reckoning, in bytes (`UArenaTerrainFloor`): at each corner the
first layer has 1, and each further one, of the alpha `a`, takes `w = byte(w * (1 - a))` of those before it, with `a` from 0
to 255 and not from 0 to 1, so that it wraps around. The largest sum over the four corners wins, the first of equal ones.

**Voices** (jump, dodge, landing, pain, death, coming up for air) are those of the player's species and sex (`xPawnSoundGroup`), chosen
by its script. One cries out 0.2 s after one's death, or at once when torn to pieces, and at most every 0.35 s when hurt. On a server
others' voices come from there; the steps of all and one's own jumps and landings are made here. A dead body that strikes something
faster than 500 units per second makes a sound of its own (`xPawn.KImpact`), at most every half second.

What one picks up sounds as its class says (`Pickup.PickupSound`), in our own games as on servers.

## The opening

UT2004 starts with a filmed scene, no video: a map (`[URL] LocalMap`, `NvidiaLogo.ut2`) whose script moves actors, camera and
fades. `ArenaCinematic` plays it from the player's own files, once per start, before the main menu. Fire, alternative fire and
Escape end it, `-NoOpening` leaves it out, and so does a `LocalMap` without a scene (`NoIntro.ut2`), as in UT2004.

## Things that belong to a team

Power nodes and cores, domination points, the Bombing Run ball and goals, flags and their bases, and the banners of
maps (`xTeamBanner`, `uTeamBanner`) consist of the original's own parts, each lit for itself, and change with their
owner. Power nodes and cores go through UT2004's stages (`EArenaONS_Stage`), each with its sounds, beams, shield and energy,
and a core explodes as there. Vehicles change only Skins[0]. Assault turrets are three actors in UE2 (gun, base, swivel), each with its own
light. Team symbols are picked at random, as in UT2004.

A class that the map itself brings along runs in the UnrealScript interpreter (`Docs/UnrealScript.md`), which then
replaces the native actor.

## Caches and versions

The numbers are in `Convert/ArenaConverter.h`. When a map's `schema_version` in map.json is older than
`MapSchemaVersion`, the map is converted again; `MeshToolVersion`, `StaticMeshToolVersion` and `TextureToolVersion` do
the same for shared files, and `SharedAssetsVersion` for what comes from UT2004's own packages rather than from a map
(textures, meshes, sounds); `shared.json` tells what a cache has. This runs in the background after the start: maps
downloaded from servers first, then the others. A map that is still old when somebody starts it is converted right
then, which takes less than half a second (`ArenaUserContent::UpdateMapNow`), and joining a server stops the scan
until the map is there. The Python tools have `SCHEMA_VERSION` in `Tools/ut2k4/level.py` and are kept in step.

A change of the materials needs `Scripts/generate-content.sh` with `OPENUT2K4_GENERATE_ONLY="material,masters"` and a
cook.

## Comparing with the original

UT2004 and OpenUT2k4 are put at the same place, with the same direction and the same size of picture (1280 x 720),
without HUD and weapon, and the pictures are subtracted. For UT2004 a small mutator moves the camera and takes the
pictures. In OpenUT2k4 (not in Shipping builds):

```
arena.UE2View <x> <y> <z> <pitch> <yaw> [roll] [fov]     the camera at a place of the map (UE2 units, 65536 per turn)
arena.UE2Make mesh|pawn|actor|vehicle|turret|shot|projectile|sprite|light|effect ... | clear     puts a test object there
arena.UE2Put, arena.UE2Body, arena.UE2Fire, arena.UE2Key     the player's place, weapon, trigger and keys
arena.UE2Hit at|boom|touch|explode|land ...  what the class of a projectile or hit effect shows there
arena.UE2Wound, arena.UE2Kill                a hit on the last test body, a deadly one
arena.UE2Gun, arena.UE2Turret, arena.UE2Node, arena.UE2Glow     a vehicle's gun, a turret, a power node, a glow
arena.UE2Ball give | throw red|blue, arena.TestBall <file>     Bombing Run's ball: to a player, at a goal; repeats logged throws
arena.UE2Gun seat <n> <fire> <alt>     who sits there holds these buttons (0 or 1)
arena.DriveList <file>     drives vehicles by a list and logs them; the original does the same with the mutator CamDrive (UE2LookRig/phy)
arena.UE2Mark, arena.UE2Sound, arena.UE2Event     a mark, a sound, an event of the map
arena.UE2Flash, arena.UE2Beam, arena.UE2Shield     effects on the guns of test players
arena.UE2Slow <factor>                       slow motion, for things that last a tenth of a second
arena.UE2ViewEffects                         the effects on the weapon in the player's hands
arena.UE2Pref <class> classic|swap|priority <n>     what Settings, Weapons has for a weapon, without saving it
arena.UE2Game place|look|take|enter|leave|hit|veh|mon|win ...     the player's place, view, weapon, vehicle and fate in own games
arena.UE2Lights                              which lights shine on the actors nearby
arena.UE2Order                               the order of the next picture
arena.UE2Projectors 0|1                      without / with the map's projectors
arena.UE2Emitters, arena.UE2Fluids, arena.UE2Softs, arena.UE2Sight     what they do at this moment
arena.UE2Near, arena.UE2Bones, arena.UE2Hitches     what is near a place, where bodies lie, frames that took long
-ArenaExecAt=<sec>:<command>;...  or  -ArenaExecAt=@<file>               runs commands at a time
```

Effects are compared as rows of pictures of the same shot in slow motion: single pictures mislead, because much of an effect
is random (which of four pictures, which angle) and because it changes within hundredths of a second.

UT2004's `DefaultFOV` 90 is meant for a 4:3 screen: at 16:9 it is 106.3 degrees in both. Recordings of the desktop can
be brighter than the picture on the screen, for both clients alike; compare screenshots taken by the clients
themselves.

Over 132 maps (mostly 4 views each) the mean difference is 2.4 of 255 per colour channel; half of the views are below
1.7. What remains is mostly what moves (pickups, particles, scrolling textures) and the filtering of textures.

## Known differences

- Players and animals that a map places (the kangaroos of AS-BP2-Outback) are there when UT2004's own code runs the match (UnrealScript.md, "Script game server"), which the menus choose for such maps by themselves.
- `bHighDetail` and `bSuperHighDetail` do nothing: things with these flags are always there, as with UT2004's highest world detail.
- On servers shots pass through dead bodies on our side; in own games they do what `xPawn.Dying.TakeDamage` says.
- The names of bots, their looks and skills come from the `.upl` lists (GameModes.md, `AddBot`); changes made with UT2004's bot configuration page (`CustomBotConfig`) are not read.
- The map window that UT2004 opens after a death in Onslaught (`ShowMapOnDeath`) has no "Link Designer" button.
- A body that is shot out of a minigun turret is not pushed back.
- A see-through part of a gun that hides what lies behind it hides less here: three pipes behind the arc of the
  translocator, the posts behind the windscreen of the minigun turret.
- Mesh particles that fade out do not write their depth while they do, sprites with `ZWrite` never do.
- What brightens by multiplying shows see-through things behind it without that brightening.
- UT2004 leaves out what other zones hide (portals, anti-portals). OpenUT2k4 draws it; a camera inside the big truck
  of AS-Convoy sees walls that UT2004 leaves out.
- Static mesh batching in UT2004 (`UseStaticMeshBatching`) now and then shows the back faces of a mesh. That depends
  on the view and is not imitated.
- UT2004's OpenGL renderer draws the first texture of a mesh with a light map texture (`UV2Texture`) with the wrong
  coordinates; OpenUT2k4 uses the right ones (BR-DE-ElecFields, DM-Gestalt, DM-Flux2, DM-TokaraForest, the sky of ONS-Torlan).
- Solid surfaces are cut off closer to the camera than in UT2004: at 2 units instead of 5.
- UT2004 never shows a completely flat mesh that lies exactly in the plane of a BSP surface (a spider's web in
  DM-1on1-Albatross). OpenUT2k4 does.
- One material of the stock content needs more layers than a program has; no map uses it.
- The manned guns that stand on 14 Onslaught maps (`ONSManualGunPawn`) are only there on servers.
