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
| Fog, sky box, zones | `ArenaZoneFog.*`, `ArenaSkybox.*`, `ArenaWorldZones.*` |
| Particles | `ArenaEmitters.*`, `ArenaUE2Effects.*` (effect classes from the packages) |
| Muzzle flashes and the other effects of weapons | `ArenaWeaponEffects.*`, `ArenaBeams.*`, `ArenaProjectileLook.*`, for mods `Net/UE2NetScriptVisuals.*` |
| Hits, blood, explosions, wrecks, vehicles' guns: UT2004's own classes at work | `ArenaScriptEffects.*` |
| Scorch marks, bullet holes, blood on walls | `ArenaMarks.*` |
| What shots meet of a vehicle | `ArenaHitBoxes.*`, `ArenaHits.*` |
| What glows on a body for a while | `ArenaOverlay.*` |
| Dead bodies | `ArenaRagdoll.*` |
| Zoom and scopes | `ArenaZoom.h`, `ArenaCanvasBlend.*` |
| Loading what a match will show | `ArenaEffectPreload.*` |
| How loud sounds are, and from where | `ArenaSounds.*`, `ArenaAudioPanner.*` |
| The opening | `ArenaCinematic.*` |
| Water, waving meshes | `ArenaFluid.*`, `ArenaSoftMesh.*`, `ArenaMovingMesh.*` |
| Parts of map objects, team banners | `ArenaMapPart.*`, `ArenaMapBanner.*` |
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
- **bDramaticLighting** (players, vehicles): brightness and reach of an actor's lights are scaled so that the brightest
  one always gives it a certain light, the level's own lights before those of shots.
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
   the actor that carries it, in step 2.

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
| 1 .. 63 | the sky |
| 64 .. 239 | the level: first step 1, then step 2, a new number after everything that writes depth |
| 240 .. 255 | solid mesh particles |
| 256 + n | all other particles, n = how many of the solid ones come before |

It is part of custom primitive data 7 (kind of surface + 16 x number + 0.25 for a skeletal mesh whose solid sections
come later; if only some do, their materials know it, `AfterThrough`). What writes depth is drawn into UE5's custom depth with the number as its stencil value
(`r.CustomDepth=3`), and solid meshes leave theirs in the metallic channel. `ue2_covered` in the generator compares
them. Two pitfalls: UE5 passes the stencil value only to materials of components that are in the custom depth, hence
the custom primitive data; and it dithers the specular channel by up to half a step, hence the kinds of surface stored
there are two steps apart.

`arena.UE2Order` logs the order of the next picture.

## Projectors

`ArenaProjectors.*`. What a projector covers of the level is picked when the level loads and drawn once more with
`M_ArenaProjected*`; what moves through it gets it from a box around it (`M_ArenaProjector*`).

- Whole polygons and triangles are covered as soon as one reaches into the frustum, unless `bClipBSP` /
  `bClipStaticMesh` cut them at its sides. Outside of the square the texture goes on, repeated or clamped as it is
  set.
- Texture and picture are combined as FrameBufferBlendingOp says (modulate, blend, add), MaterialBlendingOp brings in
  the surface's own texture. The strength follows the angle: the cosine at each corner, never below 0, linear in
  between. On BSP and terrain it is that of the surface. Meshes that move have a curve of their own that depends on
  the view (`UE2_FACING`), and so have all meshes under a projector with `bDynamicAttach` or a `DynamicProjector`.
- With FOV 0 the picture is as large as the texture x DrawScale and centred on the projector. Static meshes then take
  part only with `bDynamicAttach`, are covered as a whole, and their texture starts at the origin of the world.
- `bLevelStatic` projectors are drawn twice.
- On a see-through mesh the projection is drawn right after it, and multiplies all that is seen there.
- **Shadows** of players and vehicles are projectors whose texture is the actor as the light sees it: 128 x 128
  texels, drawn on the CPU (`ArenaSilhouette.*`) and blurred with the weights 1 1 2 1 1.

## Coronas

`ArenaCoronas.*`: `bCorona` actors show Skins[0], tinted by their light, with the same size on screen from everywhere
(between MinCoronaSize and MaxCoronaSize). They fade in and out as something, a vehicle too, comes between them and the
camera, lie on
top of the picture and are gone when the light itself is off the screen. A corona whose DrawScale3D is not the same in
X and Y lies flat. Vehicles have headlights and brake lights of their own.

## Fog, sky, distance

- **Fog** is linear between DistanceFogStart and DistanceFogEnd in the depth of the pixel, calculated in the
  materials, with the values of the camera's zone. What adds or darkens is fogged to black and what modulates to
  middle grey, so both vanish.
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

As in UT2004, the emitters of a map stand still while they are out of view, and then go on from there
(`SecondsBeforeInactive`, `bSuspendWhenNotVisible`). Out of view means outside the sides of the picture. UT2004 also
asks whether their zone can be seen through the zone portals; ours does not, so behind walls they run more often here.

## The weapon in the player's hands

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

**The zoom** belongs to the player, not to the weapon (`ArenaZoom.h`): the button zooms as long as it is held, at most to
what the weapon allows, and the next press goes back. Lightning gun, both sniper rifles, the Ion Painter, the zooming
instagib rifle, the tank and the gunners of tank, PRV and stationary turret can do it; the AVRiL's follows what it is locked
on to. On a server its own class of player controller does all this, so a mod that zooms faster, farther or with the mouse
wheel does so here too. Changing the weapon and dying end it.

**Scopes** are pictures that multiply the screen by up to 2, so their glass brightens. UE5's canvas cannot do that, and it
mixes neighbouring texels as light instead of as bytes, which makes fine dark lines a third too bright. `ArenaCanvasBlend`
draws such a tile with its own blending from the raw bytes of the texture (in the editor only nearly).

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

**Flight**: everything with `bBounce` falls at half the gravity (grenades, the translocator's disc). A projectile with an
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
- **Glows** (`Actor.OverlayMaterial`: hits, armour, spawn protection, double damage, the team glow of a vehicle): one at a
  time, in place of the mesh's own materials, and gone in the last half second (`ArenaOverlay.h`).
- **Bodies**: `xPawn.PlayDyingAnimation` says how the dead are thrown: 200 units per second along the shot and 150 upwards, or
  what the kind of damage says, spinning about where they were hit. Blood jets hang on them. What is torn off is up to
  `xPawn.DoDamageFX`: hard hits, headshots and explosions take the head, limbs or the upper half (`ArenaRagdoll::TearOff`), and
  the rest goes on falling; a telefrag leaves nothing but gibs.
- **Assault's turrets and sentinels** open, turn, fire, charge and are destroyed by their own classes too
  (`UArenaScriptEffects::RunTurret`).
- **Loading**: before a match starts, everything that the classes of its weapons, players, vehicles and turrets name is loaded
  (`ArenaEffectPreload`, `arena.PreloadEffects`), so that the first explosion takes no longer than the next.

`arena.UE2Hit`, `UE2Wound` and `UE2Kill` make single hits and deaths for comparisons.

## Sounds

`ArenaSounds.h` and `ArenaAudioPanner.h` hold the laws: how loud a sound is by its volume, radius and distance, that walls of
the level cut its radius to 0.35, how it is spread over two speakers, and that an actor has slots: the next sound through the
same slot ends the one before (or is not heard itself after one with `bNoOverride`), only now and then both go on. A
`SoundGroup` plays any of its sounds, a `ProceduralSound` changes the pitch from play to play; both are converted as such.
The overall level is twice that of UT2004's own settings.

One's own weapon is heard right in the middle, everybody else's from where they are. The sounds between the shots come from
the weapons' classes too: the rocket launcher's loader, the click half a second after a rifle grenade, the bio rifle charging,
the empty assault rifle, link guns that find each other, the AVRiL's reloading.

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
arena.UE2Mark, arena.UE2Sound, arena.UE2Event     a mark, a sound, an event of the map
arena.UE2Flash, arena.UE2Beam, arena.UE2Shield     effects on the guns of test players
arena.UE2Slow <factor>                       slow motion, for things that last a tenth of a second
arena.UE2ViewEffects                         the effects on the weapon in the player's hands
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
1.7. What remains is mostly what moves (pickups, particles, scrolling textures), grass and the filtering of textures.

## Known differences

- Not there yet: the decoration layers of terrain (grass, ferns), weather, animated decorations other than flags and
  banners; what vehicles stir up and blow out while they drive (dust under the Manta, dirt from wheels, exhausts, the
  streamers on the wings of the Raptor) and scrolling tank treads; footsteps and UT2004's own jump and pain sounds.
- Dead bodies vanish; in UT2004 they dissolve in green sparks first (`xPawn.StartDeRes`).
- What hums as long as it fires in UT2004 (minigun, link beam, shield, the bio rifle's charge) is a series of short sounds.
- There is one crosshair for all weapons, the one of the settings; UT2004 has one for each.
- The HUD leaves out the assault rifle's row of grenades and the list of objectives in Assault.
- Very small sparks and drops of blood are softer than in UT2004, because UE5's upscaler (TSR) works over several pictures.
- A see-through part of a gun that hides what lies behind it hides less here: three pipes behind the arc of the
  translocator, the posts behind the windscreen of the minigun turret.
- Mesh particles that fade out do not write their depth while they do, sprites with `ZWrite` never do.
- What brightens by multiplying shows see-through things behind it without that brightening.
- UT2004 leaves out what other zones hide (portals, anti-portals). OpenUT2k4 draws it; a camera inside the big truck
  of AS-Convoy sees walls that UT2004 leaves out.
- Static mesh batching in UT2004 (`UseStaticMeshBatching`) now and then shows the back faces of a mesh. That depends
  on the view and is not imitated.
- UT2004's OpenGL renderer draws the first texture of a mesh with a light map texture (`UV2Texture`) with the wrong
  coordinates; OpenUT2k4 uses the right ones (BR-DE-ElecFields, DM-Gestalt, DM-Flux2, DM-TokaraForest).
- UT2004 cuts off what is closer to the camera than 5 to 6 units, OpenUT2k4 what is closer than 2.
- One material of the stock content needs more layers than a program has; no map uses it.
- Turrets and vehicles of our own game modes keep numbers of ours where they are part of the balance (health, damage), and
  assault turrets are seen from behind there.
