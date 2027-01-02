# UnrealScript runtime (UScript VM)

OpenUT2k4 can run compiled UT2004 UnrealScript (UE2.5, package version 128 / licensee 29) from `.u` packages and
from script classes embedded in `.ut2` maps. The bytecode is executed by a small interpreter written in portable C++
(`Source/OpenUT2k4/UScript/`), bridged to the native C++ gameplay. Nothing from UT2004 is shipped: the stock
packages (Core, Engine, XGame, UnrealGame, ...) and the user's custom packages are read at runtime from the player's
UT2004 install and UserContent folder.

This document is the design and the status. Status and roadmap are at the end.

## Layers

```
 .u / .ut2 file ──► FConvPackage (Convert/ArenaConvPackage, shared with the content converter)
                        │ names / imports / exports / raw bytes
                        ▼
                  FUSLinker (one per package)      UScriptLoader.cpp
                        │ UClass/UStruct/UFunction/UState/UProperty/UEnum/UConst exports
                        │ bytecode deserialised token by token (disk → in-memory layout)
                        │ defaultproperties (tagged properties) → class default object
                        ▼
                  FUSClass / FUSFunction / FUSState / FUSProperty (metadata)   UScriptObject.h
                  FUSObject instances (property memory blocks)
                        ▼
                  Interpreter (token handlers, frames, states, latent code)    UScriptVM.cpp
                  Natives: Core (Object) and Engine (Actor ...)               UScriptNatives*.cpp
                        ▼
                  Bridge: VM actors ⇄ UE5 actors, game rules hooks          UScriptBridge.cpp
```

## Package format facts (verified)

All verified with a prototype disassembler on every stock `.u` package and the bundled maps: every function/state/
class deserialises to exactly `ScriptSize` in-memory bytes, every jump target lands on a token boundary, and every
class export's defaultproperties parse to the end of the export (one exception, `XInterface.HudBCaptureTheFlag`).

* `UObject`: optional state frame when `RF_HasStack` (0x02000000), then tagged properties (for non-class exports).
* `UField`: `SuperField` (index), `Next` (index).
* `UStruct`: `ScriptText` (index), `Children` (index), `FriendlyName` (name), `int32` (always 0 in stock packages,
  UE2.5 struct flags), `Line` (int32), `TextPos` (int32), `ScriptSize` (int32, *in-memory* size), then the bytecode.
* `UFunction`: `iNative` (uint16), `OperPrecedence` (uint8), `FunctionFlags` (uint32), `RepOffset` (uint16, if `FUNC_Net`).
* `UState`: `ProbeMask` (uint64), `IgnoreMask` (uint64), `LabelTableOffset` (uint16), `StateFlags` (uint32).
* `UClass`: `ClassFlags` (uint32), GUID (16), dependencies (`[class idx, int32 deep, uint32 crc]`), package imports
  (names), `ClassWithin` (index), `ClassConfigName` (name), `HideCategories` (names), defaultproperties (tagged).
* `UProperty`: `ArrayDim | ElementSize << 16` (int32), `PropertyFlags` (uint32), `Category` (name),
  `RepOffset` (uint16 if `CPF_Net`), then per type: Byte → enum, Object → class, Class → class + metaclass,
  Struct → struct, Array → inner property, Delegate → function. (Map/FixedArray properties never occur.)
* Bytecode on disk stores object references and names as compact indices; in memory they are 4 bytes each
  (32-bit UE2). Jump offsets (`EX_Jump`, `EX_JumpIfNot`, `EX_Case`, `EX_Iterator`, label table) are in-memory
  offsets, so the VM keeps the UE2 in-memory layout: object references are 4-byte indices into a global
  reference table (resolved lazily), names are 4-byte indices into a global name table.

### Tokens (UT2004)

`0x00` LocalVariable, `0x01` InstanceVariable, `0x02` DefaultVariable, `0x04` Return, `0x05` Switch, `0x06` Jump,
`0x07` JumpIfNot, `0x08` Stop, `0x09` Assert, `0x0A` Case, `0x0B` Nothing, `0x0C` LabelTable, `0x0D` GotoLabel,
`0x0E` EatString, `0x0F` Let, `0x10` DynArrayElement, `0x11` New, `0x12` ClassContext, `0x13` MetaCast, `0x14` LetBool,
`0x16` EndFunctionParms, `0x17` Self, `0x18` Skip, `0x19` Context, `0x1A` ArrayElement, `0x1B` VirtualFunction,
`0x1C` FinalFunction, `0x1D` IntConst, `0x1E` FloatConst, `0x1F` StringConst, `0x20` ObjectConst, `0x21` NameConst,
`0x22` RotationConst, `0x23` VectorConst, `0x24` ByteConst, `0x25` IntZero, `0x26` IntOne, `0x27` True, `0x28` False,
`0x29` NativeParm, `0x2A` NoObject, `0x2C` IntConstByte, `0x2D` BoolVariable, `0x2E` DynamicCast, `0x2F` Iterator,
`0x30` IteratorPop, `0x31` IteratorNext, `0x32` StructCmpEq, `0x33` StructCmpNe, `0x34` UnicodeStringConst,
`0x36` StructMember, `0x37` DynArrayLength, `0x38` GlobalFunction, `0x39` PrimitiveCast (+ cast byte 0x39..0x59),
`0x40` DynArrayInsert, `0x41` DynArrayRemove, `0x43` DelegateFunction (delegate property, name, parms),
`0x44` DelegateProperty (name), `0x45` LetDelegate, `0x47` EndOfScript, `0x60..0x6F` extended native
(index = (token-0x60)<<8 | next byte), `0x70..0xFF` native by index.

## Object model

UE2 objects are not UObjects: the VM has its own light object graph (no UE garbage collector, no reflection).

* `FUSObject`: class, name, outer, flags, property memory (`Data`), optional state frame, optional bridge link.
* Metadata objects (`FUSClass`, `FUSStruct`, `FUSFunction`, `FUSState`, `FUSProperty`, `FUSEnum`, `FUSConst`) are
  `FUSObject`s too, so `class'X'`, enum and function references behave like UE2 objects.
* Property memory layout is our own (64-bit): byte 1, int/float/bool 4 (one bool per uint32, mask 1), object/class
  pointers 8, name `FName` (UE2 names are case-insensitive like FName), string `FString`, dynamic array
  `FUSScriptArray {Data, Num, Max}`, delegate `{object, name}`, structs inline with natural alignment. Zeroed memory
  is a valid value for every type (empty string/array, None).
* Every class has a default object (`Class->Defaults`), built from the superclass defaults plus the class's
  defaultproperties; `default.X` and static calls run on it. Config values are read from the player's UT2004.ini
  (read only); localized strings from the `.int` files.
* Native C++ classes of UE2 are replaced by native *functions*: every `native` function (by index or by name) is
  bound at load time to a C++ implementation by `Class.FunctionName`; missing natives are reported per package
  (`-UScriptTest` lists them) and, when called, log once and return zero / None / empty (the script keeps running).
* Lifetime: instances live in a per-map `FUSWorld` and die with it. Destroyed actors are flagged and every reference
  to them is cleared at the end of the tick (UE2 `CleanupDestroyed` semantics); accessing them is "Accessed None".

## Execution model

The interpreter mirrors UE2's: `Step()` reads one token and dispatches through a 4096-entry handler table (tokens
and natives share it). Variable tokens produce an address (`GPropAddr`/`GProperty`) and copy the value to the
result buffer if one is given; `Let` evaluates the left side for its address and the right side straight into it.

* Function calls: script functions get a frame whose locals come from a bump-allocated VM stack; parameters are
  evaluated in the caller's context, out parameters are copied back. Natives read their own parameters from the
  bytecode stream (UE2 `P_GET_*` style), which also works for natives called from C++ (their script is a
  `NativeParm` list). An array read on a returned struct can see an instance field after aliased
  `out` arguments have been copied back. Assigning the struct first preserves its original value.
  A temporary struct owns its data through the array read. This can retain a local string or array
  where the original Linux runtime returns an empty value after the function exits.
* Virtual calls look up the function by name in the current state (state inheritance chain), then the class chain
  (per-class/state hash maps). `Global.` calls skip states; `Super.` calls are final calls. Singular functions and
  `Enable`/`Disable` follow UE2; `ignores` of non-probe functions works (the compiler made them empty overrides),
  the probe-name bit masks of `ignores` are not decoded yet.
* `Context` on None logs "Accessed None" (rate limited) and zeroes the result. UE2 stores the result *size* in the
  token; our layout differs, so the VM infers the expression type from the bytecode (the same walker sizes `Switch`).
* States: `GotoState`, labels, `BeginState`/`EndState`, state code runs every tick until a latent function blocks it.
  Latent functions are coroutines: `Sleep` sets the frame's latent action and is polled every tick; `FinishAnim`,
  `FinishInterpolation`, `MoveTo`/`MoveToward` complete on the next tick for now.
* Iterators (`ForEach AllActors / DynamicActors / RadiusActors / VisibleActors / ...`) are natives looping over the
  body like UE2's `PRE_ITERATOR/POST_ITERATOR`.
  `AllObjects` and `GetReferencers` visit shared metadata and the current world's objects in registration order.
  Objects created by a loop can be visited later in that loop. On exhaustion `AllObjects` clears the output on
  retail, 3374 preview 23 and RC3. Previews 9 and 17 preserve the variable. Breaking out of the loop keeps the current value.
* [3374 preview 23](https://github.com/OldUnreal/UT2004Patches/releases/tag/3374-preview-23) added
  `AllPackageFiles(out FileName, optional FileExt, optional Prefix)`. It enumerates mounted game files in search
  order and returns names without paths or extensions. Filters are literal and case-insensitive. Use `ut2` for maps.
  Matching files appear once for each configured search path, including repeated paths, case variants and
  different extensions. Name lookup follows the first matching path. The runtime resolves the installation's
  search paths before using cached copies of System scripts. An unmounted backup folder contributes no packages.
  The VM limits the list to supported game content and keeps saved games and configuration files private.
* Loading an asset also resolves its exported package group. Material properties come from the source export
  when available, so texture dimensions and formats remain available to scripts with rendering disabled.
  The network client registers live font, mesh, animation, sound and material assets from verified packages.
* Timers (`SetTimer`), `Tick` (only for classes that define it), dynamic arrays, strings, structs, delegates,
  `new`, `Spawn`, casts, defaults, enums and consts are supported. Replication blocks are ignored (single player
  and listen server only for now: script runs on the server).
* Errors never crash the game: runaway loops (10M tokens per call), recursion (250 frames), bad bytecode or a
  missing native abort the current script call with a log line; the game keeps running.

### What the natives of the closed engine do

Measured with test classes on UT2004's own server and client (OldUnreal 3374), because scripts depend on it:

* `QuatFromRotator(R)` is the turn *back*: `QuatRotateVector(QuatFromRotator(R), V)` equals `V << R`. `QuatToRotator` is its
  inverse, W is never negative. `QuatProduct`, `QuatInvert`, `QuatSlerp` and `QuatFromAxisAndAngle` are as in UE5.
  `QuatFindBetween` goes by the arc sine of the cross product, so opposite directions give no turn at all.
* `SaveConfig` and `StaticSaveConfig` write the config values and also make them the defaults of the class; other instances keep
  theirs. A `globalconfig` value goes to the class that declares it and to everything derived from it. `ResetConfig` does
  nothing here yet.
* `SetPhysics(PHYS_None)` stops an actor at once. What is based on an actor goes along with it, by `SetLocation` too. A
  `PHYS_Trailer` actor follows its owner only while it has no base.
* `Trace` with an extent sweeps a box and reports a place 4 units before the surface, or a tenth of the trace's length if that is
  less; without one it is 0.5 units.
* `%` gives a float, and `Spawn` sets the `Tag` to the name of the class.
* `PlaySound` through a slot ends what the same actor plays in that slot (`ArenaSounds.h` has the exact rules).

## Bridge to the game

A VM actor ("script actor") can be paired with a UE5 actor:

* `FUSWorld` creates the UE2 world skeleton: `LevelInfo` (Level), a `GameInfo` object of the matching stock class
  (`xDeathMatch`, `xTeamGame`, ...; its properties mirror `AArenaGameMode`), `GameReplicationInfo`, the default
  `PhysicsVolume`, and proxies for controllers (`xPlayer` / `xBot`), pawns (`xPawn`) and player replication infos
  (pickups and weapons get short-lived proxies while mutators decide on them), linked like UE2 (`Level.ControllerList`, `Controller.Pawn`, `PlayerReplicationInfo`, ...).
* Sync: before script runs for a proxy, its UE2 properties are refreshed from the UE5 actor (location, rotation,
  velocity, health, score ...); after script ran, changed values are pushed back (health, speeds, jump, gravity,
  head scale ...). Natives with side effects (`Spawn`, `Destroy`, `SetLocation`, `PlaySound`, `GiveTo` ...) call
  the game directly.
* Mutators: `?Mutator=Pkg.Class,Pkg.Class` (UT2004 syntax) spawns script mutators linked to `Level.Game.BaseMutator`.
  The game mode calls the chain at the UT2004 points: `CheckRelevance/CheckReplacement/AlwaysKeep/IsRelevant`
  for spawned pickups/weapons/pawns, `ModifyPlayer` after spawn, `GetInventoryClassOverride` and
  `GetDefaultWeapon` for starting inventory, `ScoreKill` (mutators and game rules), `NetDamage` (game rules); the
  physics volume passes `CheckRelevance` after the level is built. Not called yet: `PreventDeath`, `Mutate`,
  `ModifyLogin`, `PlayerChangedClass`. Script class names are mapped to our C++ classes (weapons, pickups) by tables.
* Map scripts: actors of script classes defined by the map or a custom package are instantiated in the VM with their
  saved properties and get an `AArenaScriptActor` body; events (`Trigger`, `UnTrigger`, `Touch`, `UnTouch`,
  `TakeDamage`, `TriggerEvent`, `Timer`, state code) flow both ways through the world module's UE2 event system
  (`UArenaEventSubsystem`), so script triggers drive native movers and native triggers reach script actors.
  Kinds that are not supported yet keep the native stand-in for their stock base class.

## Effects world

`UArenaScriptEffects` (`ArenaScriptEffects.*`) keeps a script world of its own on every client and in own games, in which the
stock classes' effect code runs: the end of a projectile (`HitWall`, `Explode`, ...), hit effects, marks, wounds, wrecks, the
guns of vehicles and turrets. What a class spawns there is shown by our emitters, sprites and meshes and heard through
`ArenaSounds`. Nothing in it counts for the game: no damage, no scores. The projectile or vehicle that it is about has a
script actor only from the first event on, with the place, speed and values handed over; for the actors of a server only
simulated functions run. The rules are in the header, what comes of it in `Docs/UE2Look.md`.

The mirror of a UT2004 server (`Net/UE2NetScriptHUD.*`, `Docs/UE2Net.md`) is a third kind of world: there the actors are the
server's, with their channels, and the code of mods and of what lasts (guns, turrets, pickups) runs as on any client.

## Canvas bridge

`UScriptCanvas.h` / `UScriptNativesCanvas.cpp` implement UE2's Canvas natives with UE2's layout rules (the cursor,
`DrawText` word wrapping at `ClipX`, `DrawTextClipped` / `DrawTileClipped` clipping with UV adjustment, the
`DrawTileStretched` corners at 1:1 texels, `ColorModulate` and `bForceAlpha`), the HUD widget natives
(`DrawSpriteWidget` / `DrawNumericWidget` with `HudCanvasScale`, `HudScale`, pivots, scale modes, `Tints[TeamIndex]`;
`ResScaleX = ResScaleY = Min(SizeX / 640, SizeY / 480)` as in OldUnreal's 3374), HUD lines and material sizes on top of
a backend (`IUSCanvasBackend`: tiles, text, text size, material size, projection, lines) set while script draws. The
canvas state lives in the script `Engine.Canvas` object. Without a backend the natives draw nothing and return zero
sizes. The only backend is the UE2 client's (`Net/UE2NetScriptHUD`: our UCanvas, the content cache's textures and
UE2 bitmap fonts).

Runtime support added for it: placeholders of script classes with properties (`Engine.Texture` ...) get property memory
the first time script reads one of their variables (`FUSRuntime::MaterializePlaceholder`, values from the game's
`PlaceholderInit`: `USize` / `VSize`); `DynamicLoadObject` / `FindObject` return the placeholder of a content object
the game has (`ContentObjectExists`), also when a group of the same name exists (a font's page textures); imports of
C++-only classes (`Engine.Font`, `Engine.Viewport`) resolve to intrinsic classes; `FUSWorld::AsGameWorld` /
`GetLocalPlayerController` let natives work in worlds that are not game worlds (the UE2 client mirror);
`USVM::GStatAborts` counts aborted script calls.

## Public API (`UScript/ArenaUScript.h`)

* `ArenaUScript::CanRun(PackageOrClass)` / `GetUnsupportedReason(PackageOrClass)`: whether a script class
  (`Pkg.Class`) or every class of a package can run: the class loads (all superclasses resolvable), its kind is
  supported (`USGetClassSupport`), and no unimplemented native is reachable from its gameplay code. Used by the user
  content browser and the mutator menu (`ArenaGUI2K4::GetMutators`).
  * Reachability (`FUSReach` in `ArenaUScript.cpp`): static analysis of the bytecode (`USVM::ForEachCall`, the
    `InferExpr` walker reporting every call and object constant). Roots are the functions the game actually calls
    (`GEntryPoints`: spawn/destroy events, `Timer`, `Tick`, `BeginState`/`EndState`, `Trigger`/`Touch`/`TakeDamage`,
    the mutator chain `AddMutator`/`CheckRelevance`/`AlwaysKeep`/`IsRelevant`/`CheckReplacement`/`ModifyPlayer`/
    `GetInventoryClassOverride`/`GetDefaultWeapon`/`ScoreKill`, game rules `NetDamage`/`ScoreKill`) plus all state
    code. Calls are followed transitively: final/super calls directly, virtual calls by name on the static class of
    the call's context (and on the analysed class when it is a subclass of it, every state included). Classes named
    by `class'X'` constants or class-typed defaults that are mutators, game rules or of the same package become roots
    too (e.g. `MutVampire` -> `VampireGameRules`).
  * Config and menu code (`FillPlayInfo`, `MutatorFillPlayInfo`, `GetDescriptionText`, `GetServerDetails`, cache and
    `.int` queries such as `GetAllInt`/`GetNextIntDesc` ...) is never called by the game, so its natives do not count.
  * The reason names the missing natives and where they are reached from, e.g. `unimplemented natives reached from
    gameplay code: Controller.FindPathToward (from <Pkg.Class.Function>), ...`.
  * A missing native that is reached anyway at run time (code the analysis cannot see, e.g. through a delegate bound
    at run time) is still safe: it logs once (`native function X.Y is not implemented`) and returns zero.
* `ArenaUScript::FindReachableMissingNatives(Class, EntryPoints)`: the same analysis from other entry points (e.g. a
  HUD's `PostRender`); `-UScriptReachReport=Pkg.Class,... [-UScriptReachEntries=...] [-UScriptPackageFiles=a.u;b.u]`
  logs it ("UScriptReach: ...").
* `-UScriptCanRunReport` logs `CanRun()` for every non-abstract mutator class of the cache's script packages
  (`UScriptCanRun: Pkg.Class: ok | reason`, then `UScriptCanRun: N of M mutator classes can run`).
* `ArenaUScript::Runtime()` — the process-wide runtime (package/class cache).
* Test hooks: `-UScriptTest` runs the VM self tests at startup and logs `UScriptTest: N passed, M failed`
  (`-UScriptTestQuit` exits afterwards); `-UScriptDisasm=Pkg.Class.Function` logs a disassembly.

## Files

| File | Contents |
| --- | --- |
| `UScriptCore.h` | object model (`FUSObject`, `FUSClass`, `FUSFunction`, `FUSState`, `FUSProperty`), frames, tokens, native macros (`USP_GET_*`) |
| `UScriptRuntime.h`, `UScriptLoader.cpp` | `FUSRuntime` (package/class cache, name and reference tables, ini/int reading), `FUSLinker` (exports, imports, bytecode deserialisation, defaultproperties, config, localization, native binding, C++ overrides of script functions) |
| `UScriptProperty.cpp` | value copy/destroy/compare/text import-export, `FUSParms` (calling script from C++) |
| `UScriptVM.cpp` | token handlers, function calls, states, labels, latent actions, iterators, expression type inference, disassembler |
| `UScriptNativesCore.cpp` | the 190 natives of `Core.Object` |
| `UScriptNativesEngine.cpp` | Engine natives (spawn/destroy, timers, latent, traces, iterators, controller list, sounds, colours ...) |
| `UScriptWorld.*` | instances, pending kill and UE2 `CleanupDestroyed` |
| `UScriptBridge.*` | `FUSGameWorld` (LevelInfo, shadow GameInfo, proxies, sync), game hooks, map script actors, script functions replaced by the game (`TriggerEvent`, `ClientMessage`, `Broadcast` ...) |
| `UScriptCanvas.h`, `UScriptNativesCanvas.cpp` | Canvas bridge: UE2's Canvas natives, `HudBase.DrawSpriteWidget` / `DrawNumericWidget`, `HUD.DrawCanvasLine`, `Material.MaterialUSize` / `VSize`, `CacheManager.GetCrosshairList`, `GUIFont.GetFont`; the drawing backend interface (`IUSCanvasBackend`) |
| `ArenaScriptActor.*` | game-side body of a map script actor (event system, touch cylinder, shootable capsule, static mesh) |
| `ArenaUScript.*` | public API (`CanRun`, `GetUnsupportedReason`, `ArenaUScriptHooks`), class support policy, `-UScriptTest` |
| `UScriptTests.cpp` | self tests |

Game hooks (one line each, no-ops without script): `AArenaGameMode::InitGame` (`InitGame`, `LevelBuilt`),
`GetDefaultInventory`, `RestartPlayer` (`PawnSpawned`), `ModifyDamage`, `Killed`; `AArenaLevelBuilder::AddPickup`
(`FilterPickup`). Compile switch: `OPENUT2K4_USCRIPT_ENABLED` in `UScriptCore.h`.

## Script game server

Mods in one's own games (`ScriptServer/`): a program without a window runs UT2004's own game code (the game type, its bots, weapons, pickups,
monsters, vehicles, mutators) in the VM and is a server like any other. Our client or an original one joins it. What a server of
UT2004 has from the closed engine is ours, and its rules were measured on the original with the mutators of `UE2LookRig`.

**When it runs.** Instant Action and Host Game start it (`ArenaScriptHost`) when our own game can't do what was chosen: a game type or a
mutator of a mod, Vehicle CTF, Instagib CTF, a map with creatures of its own (AS-BP2-Outback), whose players start in a space fighter
(AS-MotherShip, AS-BP2-Acatana, AS-BP2-Jumpship), or whose scripts spawn more than shots and effects. "UT2004 Game Code" among the rules always does.
The ladder of the single player game starts it for those maps too.
A match for oneself answers on 127.0.0.1 alone, sends nothing to server lists and ends with its player. The dedicated server: `ScriptGame=`
(`Server/Docs/DedicatedServer.md`). By hand:

```
/Game/Maps/Arena?Mode=DM?Layout=<Map>?UE2Net?UE2Script=<Package.GameClass>?UE2Host=1?UE2Port=7777?UE2Dedicated=1?Mutator=..?MinPlayers=..
```

`?UE2MapList=a,b` is the map rotation, `?UE2FinalWave=` the last wave of Invasion, `?UE2Private=1` answers no queries. Passwords come by the
environment (`OPENUT2K4_GAME_PASSWORD`, `OPENUT2K4_ADMIN_PASSWORD`); the script gets them through `AccessControl`, not in its options, which it logs.

| Files | What |
|---|---|
| `ArenaScriptServer.*` | the level, the order of events at its start, each frame, touching, triggers, the next map |
| `ArenaScriptReplication.*`, `ArenaScriptVoice.*` | who has joined, what each of them is sent, remote functions, sounds, voice chat |
| `ArenaScriptMinds.*`, `ArenaScriptPaths.*` | latent moves, sight, hearing, the map's roads |
| `ArenaScriptPhysics*`, `ArenaScriptCollision.*`, `ArenaScriptHull.*` | walking, falling, flying, swimming, projectiles; lines and boxes |
| `ArenaScriptBody*` | bones, animations and hit boxes without a picture |
| `ArenaScriptVehicles.*`, `ArenaScriptWeapons.*` | Karma vehicles and wrecks; what weapons need of the engine |
| `ArenaScriptHost.*`, `ArenaScriptLadder.*` | starting it from our menus and joining it; a match of the single player ladder |
| `ArenaScriptCommands.cpp`, `ArenaScriptServerNatives.cpp` | console commands; the other natives |

Measured rules that are easy to get wrong:

- **Radius iterators.** `RadiusActors` and `VisibleActors` add the cylinder's radius to the distance, `CollidingActors` and
  `VisibleCollidingActors` don't. The latter also find static meshes and volumes, by the middle of their bounding box. `VisibleActors` without a
  radius finds all that is in sight.
- **Animations.** `AnimEnd` reaches the actor and, for a pawn, its controller. Blending in takes its time as a share of the sequence.
- **`SimAnim`** (`bReplicateAnimations`) is overwritten by what channel 0 plays: `AnimRate` 124 + 31 x rate (124: it stands), `AnimFrame`
  127 + 127 x share, `TweenRate` 4 / (frames x seconds). Sent when the name, the loop, the rate or the tweening changes, not for the frame alone.
- **`GotoState` from `EndState`.** As long as an object's `EndState` runs, no `GotoState` of its own calls `EndState` again. The state that was asked
  for first is then given up, unless the one from within led to the same state or to none (`ASGameInfo` ends the match from there).
- **`ignores` and `Disable`** switch events off by name until the state changes; `Enable` brings them back.
- **Karma bodies sleep** below 7 units/s, 0.03 rad/s and 12 units/s². Friction is half of `KFriction`. Inertia is a ball's without
  `bKNonSphericalInertia`. Water harms vehicles only with `bDamagesVehicles`.
- **`ConsoleCommand`** looks for an exec function in the game, then, for a player, in `AdminManager` and the player. Nothing else is asked. The last
  text parameter takes the rest of the line. `set` changes the class default and every living object of the class and its subclasses,
  not the defaults of those. Ours doesn't write it to the `.ini`.

Compared with the original's server: bots' speed, scores and weapons in the stock game types, seven mods, monsters, vehicles driven by
the same inputs. Not there:

- savegames, data objects (but for the ladder's profile), `PlayInfo` settings changed in the running game, scripted textures on the server, warp zones, splines;
- `set` into the `.ini`; the debug outputs of `sockets`, `mem` and the like;
- vehicles: a script sees what an impulse did one frame later than in the original, a bike or tank on its back can come to rest another way.

The player of a private match may pause, cheat and design links as one who plays alone. Some rules of UT2004 ask for that themselves
(`Level.NetMode == NM_Standalone`: the bots of Assault are 1.5 more skilled, those of one's own team too unless `bTeamBotsAsEpicIntended`, damage to a space fighter is less, pickups come back
sooner). They must see it, while the rest of the scripts must see a server. So the functions concerned are marked when the game is made
(`FUSServerGame::PlayAlone`, `FUSFunction::bAlone`) and `NetMode` is 0 only while their own code runs.

**The ladder's matches** (`ArenaScriptLadder`). UT2004 gives the game `?SaveGame=`, and `GameInfo.InitGame` loads the profile by
`LoadDataObject` and takes the rosters, the positions and the difficulty from it. Ours does the same: the server reads our profile and makes a
`XGame.UT2K4GameProfile` of it. At the end of the match it writes what came of it to `<Saved>/TournamentMatch_<process>.json`;
`SavePackage` (`ContinueSinglePlayerGame`) tells our game to go back to the menu, where our own profile registers the result. The script's copy of the
profile is never saved. A match left early, during its opening film too, costs the forfeit fee; one that could not start costs nothing.

**The opening film** of an Assault map is seen only by one who plays alone. Our own game shows it, in a level without a match
(`?FilmFirst=1`, `ArenaScriptHost::ShowFilm`), while the server starts, and joins when it is over or skipped.

**Bots in space fighters** (`FArenaScriptMinds::Turn`, `Bank`, `FlyPawn`; measured on AS-MotherShip with the original's bots, 38,000 frames):
they accelerate straight at where they go, never fly slower than `MinFlySpeed`, and slow down near it only while they evade. The nose
points at the `Focus` while that lies within `MaxRotation` of the way they fly, else along the way. It turns by the pawn's `RotationRate`, towards
an enemy by the controller's. Roll is 14 times the sideways acceleration, reached at 5 a second. A `FlyingPathNode` is reached anywhere in its
own cylinder, and who is in one starts from there, though a `PlayerStart` lies nearer. Not copied: up to 7 degrees of drift correction towards
a free point, and `AcquisitionYawRate`, whose condition is not known. Matches: objectives after 117, 190, 277, 344, 460 and 513 s, in
the original 139, 332, 442 s and 166, 297, 390 s for the first ones; 5 crashes a minute, in the original 5.5.

**What a script puts there and calls world geometry** (`bWorldGeometry`, a static mesh) is solid from that moment, and with `bBlockKarma` for
vehicles too (`AArenaScriptSolid`, `IsMadeGeometry`). Vehicles driven there by the same mutator as in the original (`phy/host.sh`, `hostcmp.py`): speeds
differ by 0.2 to 3.4 UU/s in the middle while they drive.

## Status (what runs, what is verified)

**M0/M1 — package reader and VM core: done.**
* All 2061 classes of the stock script packages (Core, Engine, UnrealGame, XGame, XWeapons, XPickups, XEffects,
  Onslaught, UT2k4Assault, XInterface, GUI2K4, Gameplay, Vehicles) load in ~100 ms with no failure; bytecode,
  defaults, config (read only from the player's UT2004.ini/User.ini) and `.int` localization.
* Every token of the UT2004 set is implemented; all Core.Object natives (190) are implemented; some Engine natives
  that matter for gameplay script are still missing (Karma physics, AI path finding `FindPathTo*`, music streams, `TraceActors`,
  `GetMapName/GetNextSkin`, savegames) — they log once and return zero.
* The staged Linux build passed all 945 `-UScriptTest` checks across five installations. Retail 3369 and
  3374 previews 9 and 17 each ran 187 checks, preview 23 ran 189 and RC3 ran 195. The suite covers
  package search paths, asset groups, fixed and dynamic array returns, struct layouts, natives called from C++,
  stock script functions with known
  results (`Object.GetItemName/ReplaceText/RandRange`, `GameInfo.ParseOption/HasOption/GrabOption/GetKeyValue/
  ParseKillMessage`, `StreamBase.RevInStr/ParseDirectories`, `LocalMessage.GetLifeTime`, switch on strings with
  localized text (`MutInstaGib.GetDescriptionText`), class context + dynamic arrays (`UT2K4LadderInfo.LengthOfLadder`,
  `TeamRedConfigured.AddCharacter/FindCharIndex/RemoveCharacter`), `UT2K4GameProfile.MoneyToString`), localized and
  default properties, an actor chain (two `Gameplay.Counter`s linked by Tag/Event through `TriggerEvent`), bulk load,
  and speed (~0.5 µs per `GetItemName` call, 80+ M tokens/s).

**M2 — engine bridge: mutators and map scripts run.**
* Mutators run unmodified through the stock `GameInfo.AddMutator` on a shadow `xDeathMatch` (or the mode's game
  class) with `UnrealGame.DMMutator` as base mutator, exactly like UT2004. Verified in matches (logs):
  `MutLowGrav` (world gravity -300 UE2 → our gravity scaled), `MutInstaGib` (all pickups removed, default
  inventory becomes the instagib rifle, kills with it), `MutQuadJump` (JumpMaxCount 4), `MutRegen` (Timer heals pawns
  through `Level.ControllerList`), `MutVampire` (installs `VampireGameRules` and destroys itself, NetDamage heals the
  instigator: 84 → 88 for 8 damage), `MutBigHead` (game rules + head scale values; the model is not scaled yet),
  `MutNoAdrenaline` (27 adrenaline pills removed on DM-Rankin), `MutUseSniper`, `MutFastWeapSwitch`,
  `MutSlomoDeath`, `MutUDamageReward`, `MutBerserk`, `MutGameSpeed` and the custom `AngelItemPhysics.MutItemPhysics`
  load and run without script errors.
* Map script actors (classes defined by the map or a custom package): instantiated with their saved properties,
  begin-play events, timers, state code and latent `Sleep`, Trigger/UnTrigger/Touch/UnTouch/TakeDamage from the game
  and `TriggerEvent` into the native UE2 event system. Verified on DM-CBP2-Reconstruct (7 `ShockHitTrigger`s fire the
  native movers' events when hit by the shock beam, the native chain triggers the map's `RepeatCounter` back) and
  DM-UCMP4-Mania (custom `NormalHP`/`NiceMiniHP`/`ShieldShard` pickups: +25 / +5 health, +10 shield, hide, sleep and
  respawn after 30 s, all in the map's script).
* Performance (MangoHud, DM-Rankin, 5 bots, 1280x720): 107.0 fps / 1% low 76.4 without script, 105.4 / 77.5 with six
  mutators — inside run-to-run noise; script time 0.0175 ms per frame.

**CanRun of the stock mutators** (`-UScriptCanRunReport`, full DevCache): all 40 non-abstract mutator classes pass —
`MutInstaGib`, `InstagibMutator`, `MutZoomInstagib`, `MutLowGrav`, `MutQuadJump`, `MutRegen`, `MutVampire`, `MutBigHead`,
`MutNoAdrenaline`, `MutSlomoDeath`, `MutSpeciesStats`, `MutUDamageReward`, `MutFastWeapSwitch`, `MutBerserk`,
`MutGameSpeed`, `MutMovementModifier`, `DMMutator`, `MutNoSuperWeapon`, `MutArena`, `MutUTClassic`, `MutUseSniper`,
`MutUseLightning`, `MutLastManStanding`, `MutCrateCombo`, `MutOnslaughtWeapons`, `MutLightweightVehicles`,
`MutBigWheels`, `MutWheeledVehicleStunts`, `MutVehiclePickups`, `MutBonusVehicles`, `MutVehicleArena`,
`InvasionMutator`, `ASMutator`, `utvMutator`, `ONSDefaultMut` and the bundled custom ones (`ONSDefaultMut` passes since
`Actor.StopFeedbackEffect` / `PlayFeedbackEffect` became no-op natives and `PlayerController.ResetInput` releases the
player controller's pressed keys). Before reachability, the check
counted every native declared anywhere in the class chain and rejected all of them. Passing `CanRun()` means the
code the game calls has every native it needs; what the mutator does still depends on the bridge (e.g. vehicle
mutators have nothing to act on yet). Re-verified in DM-Rankin bot matches: `?Mutator=XGame.MutInstaGib` (default inventory
`[Weap_InstaRifle]`, `pickups=0` instead of 61) and `?Mutator=UnrealGame.MutLowGrav` (`world gravity -309 (UE2 -300)`).

**M3 — custom packages:** custom mutators (from `.u` files in the install or UserContent) and map-embedded classes run
when their kind is supported (see the policy in `USGetClassSupport`); the user content browser asks `CanRun()` for
every custom class, so maps whose script classes all run are no longer marked unsupported.
A placed actor of such a class (`AArenaScriptActor`) looks like its script says, frame by frame: static or animated mesh, skins, size,
turn, `PrePivot`, lighting, and what it plays (`LoopAnim`, `PlayAnim`), with `AnimEnd` and the notifies of the animation going back to
the script. The crowd in the bar of AS-BP2-Outback is such a case.

## Not supported yet

Weapons, monsters, vehicles and game types of mods run on the script game server above. In our own matches, without it:

1. HUDs, scoreboards and menus of mods: only on servers (and so on the script game server), see "Canvas bridge".
2. `GameRules.PreventDeath` (needs a hook in `AArenaCharacter::Die`), the `Mutate` console command, `bAdrenalineEnabled`, head scaling on the
   character model, static meshes that only exist inside a map package and are named by nothing but class defaults, savegames and data objects.
3. Per-mutator config pages (`FillPlayInfo`); the mutator menu itself exists.
