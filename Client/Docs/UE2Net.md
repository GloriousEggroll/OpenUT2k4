# UE2 networking

OpenUT2k4 joins stock and modded UT2004 servers (engine build 3369, also OldUnreal 3374 servers) with its own client
for the UE2 network protocol. It does not use UE5's net driver: `Source/OpenUT2k4/Net/UE2Net*` opens a plain UDP
socket and speaks the UE2 packet format itself. This page describes the protocol as implemented, how each part was
worked out, and what the later steps build on.

Status (step 4 of 4):

| Step | What | State |
|---|---|---|
| 1 | Server browser (`Net/ArenaServerBrowser*`) | separate work |
| 2 | Protocol, handshake, package map, actor channel decoding, joining | **done**: joins, decodes every replicated actor of a DM-Rankin match with 0 errors, follows map changes, disconnects cleanly |
| 3 | Replicated actors drive our native actors (xPawn, projectiles, pickups, GRI/PRI, flags...) | **done** for spectators: `Net/UE2NetWorld*`, see "Step 3: the server's game state in our world" |
| 4 | Playing: our own pawn, `ServerMove` / `ClientAdjustPosition` with saved-move replay, firing, weapons, respawn, HUD, the spectator's view | **done**: `Net/UE2NetPlay*`, see "Step 4: playing on the server" |
| Host | Serving the protocol: Host Game hosts matches that real UT2004 clients (3369, OldUnreal 3374) and OpenUT2k4 clients join | **done** for DM / TDM / CTF (also DOM points, the bombing run ball): `Net/UE2Server*`, see "Hosting: the UE2 server" |

Package downloads (custom maps and mod packages: HTTP redirect, file channel, net cache, conversion) work: see
"Downloads".

## Files

| File | Contents |
|---|---|
| `Net/UE2NetJoin.h/.cpp` | Public API `ArenaNet::JoinServer / LeaveServer / IsConnectedToServer / GetConnectionStatus / GetSpectatorBarText`; join flow, map loading, map changes, test hooks |
| `Net/UE2NetMapVote.h/.cpp` | Map voting (xVoting's `VotingReplicationInfo`): map list, vote counts, count down, `SendMapVote`; drawn by the mid-game menu's Map Voting tab |
| `Net/UE2NetPlayerAgreement.h/.cpp` | A server's player agreement (DruidsPlayerAgreement's `PlayerAgreementManager`): its text, `showPage`, `yes` / `no`; drawn by the mid-game menu as the mod's page |
| `Net/UE2NetConnection.h/.cpp` | `FUE2NetConnection`: socket, packets, acks, bunches, channels, control handshake, actor channel decoding, client to server function calls |
| `Net/UE2NetDownload.h/.cpp` | `FUE2NetDownloader`: package downloads between WELCOME and JOIN (HTTP redirect, file channel), `.uz2` unpacking, the per-user net cache, conversion of downloaded maps |
| `Net/UE2NetPackageMap.h/.cpp` | `FUE2PackageMap`: USES list, local package matching (GUID, generations), object / name numbering, per-class replicated field tables (`FUE2ClassNetCache`) |
| `Net/UE2NetWorld.h/.cpp` | Step 3, `FUE2NetWorld`: the client world layer. Turns replicated actors and our PlayerController's calls into native actors, game state, HUD messages and sounds; the spectator controls (`ArenaNet::HandleSpectatorFire`) |
| `Net/UE2NetActors.h/.cpp` | Step 3 stand-ins: `AUE2NetPawn` (xPawn: our character body, interpolation, animation, weapon, ragdoll), `AUE2NetProjectile`, `AUE2NetPlaceholder` (vehicles, bombing run ball) |
| `Net/UE2NetNewNet.h/.cpp` | NewNet (UTComp's lag compensated weapons, all forks): the server's time stamp (`NewNet_TimeStamp` / `TimeStamp_Pawn`), `NewNet_ServerStartFire` / `NewNet_OldServerStartFire` with the parameters each weapon class declares, `NewNet_PRI` ping |
| `Net/UE2NetModClient.h/.cpp` | Client-side parts of common mods: UTPlus and UTComp hit sounds, UTComp ready-up and warmup |
| `Net/UE2NetModContent.h/.cpp` | On-demand conversion of single resources (sounds, textures, materials, fonts) from mod packages into the content cache |
| `Net/UE2NetScriptHUD.h/.cpp` | The server's HUD and scoreboard classes, UT2004's own or a mod's, run by the script VM: the client-side script mirror of the replicated actors, `ClientSetHUD` (see "HUDs and scoreboards"; `ArenaScriptCanvas.h/.cpp` puts on the screen what they draw) |
| `Net/UE2NetModMenus.h/.cpp` | Mods' in-game menus on our side: drawing over the HUD, the input pre-processor (mouse, keys, typed characters as UE2 `EInputKey` / `KeyType`), mod key binds (`set input F5 MyMenu`, `ModBind`), test hooks (see "Mod menus") |
| `Net/UE2NetPlay.h/.cpp` | Step 4, `FUE2NetPlay`: playing. Our pawn (`AUE2NetLocalPawn`, an `AUE2BoxPawn`), saved moves, `ServerMove` / `DualServerMove` / `ShortServerMove`, corrections and replay, firing, weapons, respawn, owner-only HUD values, chat / team / ready / combo commands, the spectator's `ServerMove`; the `-UE2NetPlayScript` test hook |
| `Net/UE2BoxPawn.h/.cpp` | `AUE2BoxPawn`: an `AArenaCharacter` that goes through the level step by step as UT2004's pawns do (their box, their landing, their height while walking), so that a move ends at the same place on both sides of a connection. Our own pawn on a server, and on our server the pawns of the players who have joined (`AUE2ServerPawn`) |
| `Net/UE2NetBits.h/.cpp` | Bit reader / writer in the UE2 layout |
| `Net/UE2NetCDKey.h/.cpp` | login identity: AUTH hash, GM, stats password, CD key challenge response |
| `Net/UE2NetValidator.h/.cpp` | honest identification (`?OpenUT2k4=<version>` in every login URL), the player key, answering the OpenUT2k4 Validator's challenge (see "OpenUT2k4 identification and the validator") |
| `Net/UE2NetValidatorCrypto.h/.cpp` | SHA-256, SHA-512, RSA-2048 (e = 3) sign / verify / key generation, Ed25519 verify: own code, shared by client and server |
| `Net/UE2NetLog.h` | `LogUE2Net` |
| `Net/UE2Server.h/.cpp` | Hosting, `FUE2Server`: the UDP game port, the connections, the package list (USES) from the player's install, replication of the server actors to each connection |
| `Net/UE2ServerConnection.h/.cpp` | `FUE2ServerConnection`: one client of our server (packets, acks, resends, channels, the server side of the handshake, actor channels with per-property shadows, function calls both ways) |
| `Net/UE2ServerWorld.h/.cpp` | `FUE2ServerWorld`: our native game as stock UT2004 actors, the remote players (`AUE2RemoteController`), their moves, fire and commands; `UE2ServerHooks` (kills, CTF events, chat from the game) |
| `Net/UE2ServerPlayer.h/.cpp` | `AUE2RemoteController`: a remote player's controller in our game |
| `Net/UE2ServerCodec.h/.cpp` | Value encoding shared by server and client: properties, structs (`CompressedPosition`, `Quat`, generic), function parameters (`UE2Codec`) |
| `Net/UE2ServerUplink.h/.cpp` | "Show in Server Browsers": the master server uplink (off by default) |
| `Net/UE2ServerValidator.h/.cpp` | the OpenUT2k4 Validator built into our server (off by default; `Server/Docs/Validator.md`) |

Small hooks outside `Net/`: `ArenaHUDUT.cpp` shows `ArenaNet::GetSpectatorBarText()` in the spectator bar, and
`AArenaGameMode::RestartPlayer` never gives a spectator-only player (`?SpectatorOnly=1`) a pawn. For downloads,
`Convert/ArenaConvUserContent` has the options `StateDirName`, `Files`, `ReferencePackages` and `bMaintenance` (see
"Downloads"). Step 3 hooks (see its section): `AArenaGameMode` (spectator controller class, no local match logic in
`?UE2Net=1` worlds), `AArenaPlayerController` (fire / alt fire, `AddConsoleLine`, `SetScoreboardHeld`),
`ArenaHUDMessages.cpp` (console line colours), `AArenaPickup::SetNetAvailable`, `AArenaFlag::SetNetState`,
`AArenaMover::SetNetMove / SetNetRest`. Step 4 hooks:
- `AArenaPlayerController`: fire release, next / previous weapon, slots, use and suicide go to
  `ArenaNet::HandleNetPlayInput`.
- `AArenaCharacter`: `FUE2StepInput` / `LastStepInput` / `StepInputOverride`, `bNetProxy`, `DoJumpUE2(bUpdating)`,
  a virtual `ActivateCombo`.
- `UArenaCharacterMovement`: `SimulateNetStep`, `bUE2ServerBraking`.
- `AArenaWeapon::PlayNetFireEffects`.
- `ArenaServerBrowser::DecodeBytes` (shared string decoding).
- `FUE2NetConnection`'s `-UE2NetLag` queues.

## Using it

`ArenaNet::JoinServer(Address)` accepts `host`, `host:port` (default port 7777) and the `ut2004://` / `unreal://`
link form, with an optional map part and URL options, e.g. `ut2004://185.107.97.16:7777?spectatorOnly=1`:

- `?Name=` sets the player name (default: the settings' player name, `UArenaUserSettings::PlayerName`).
- Without options the client joins **as a player**. `?SpectatorOnly=1` (or `?SpectatorOnly`) joins as a spectator.
- The settings' player options go into the login URL the way UT2004's `PlayerController.UpdateURL` puts them:
  `?Character=` (`PlayerCharacter`), `?Sex=`, `?Team=` (0, 1 or 255) and `?Voice=` when set. An option given in the
  address wins.
- Every other option (`?Password=`, `?Team=`, `?Character=`...) is passed to the server in the login URL unchanged.
  Passwords are masked in our logs.

Command line (development and test hooks):

| Option | Effect |
|---|---|
| `-UE2Connect=<address>` | joins once the game is up (same forms as `JoinServer`) |
| `-UE2NetPackageReport` | at disconnect, log the script runtime's top-level package names and whether each has an open file and a verified server package table (non-shipping) |
| `-UE2NetTrace` | logs every control message, every opened / closed actor, every replicated property value and every function call (`LogUE2Net: UE2NetTrace: ...`) |
| `-UE2NetTraceBits` | also logs the raw bits of each actor bunch and every class's replicated field table (`UE2NetFields:`), for protocol work |
| `-UE2NetCache=<dir>` | net cache folder for downloaded packages (default `<user data>/NetCache`) |
| `-UE2NetDownloadTimeLimit=<s>` | time limit of a join's whole download pass (default 1800 s) |
| `-UE2NetNoRedirect` | ignores the server's HTTP redirect, so every download uses the file channel (test hook) |
| `-UE2NetDownloadSelfTest` | at startup, checks the file name rules and `.uz2` unpacking and logs `UE2NetDownloadSelfTest: n passed, m failed` (non-shipping) |
| `-UE2NetTestMapVote=<map>` | once the server counts a map vote down (and the map list is complete), votes for that map in the current game type (test hook for map voting, non-shipping) |
| `-UE2NetViewPlayer` | once joined, asks the server every 20 s to let our spectator follow the next player (`ServerViewNextPlayer`); keeps a pawn relevant and tests client to server calls. Local test servers only |
| `-UE2NetPlayScript="<s>:<cmd>;..."` | step 4 test hook (see "Step 4"): scripted movement, jumps, dodges, fire, weapon switching, respawn, use, suicide, team, ready, chat (only to servers on this machine), combos, routes over the nav graph (`route=pickups`, `route=flag`, `route=weapons`: every weapon base of the map), `goto=water|lift|vehicle:<class>|x,y,z` (walk there on the nav graph; `vehicle:` also gets in), `face` (turn toward the last goto target), `aim` (look straight at it; `aim=vehicle` / `aim=player`: at the nearest vehicle / player shown), `yaw=` / `pitch=`, `say` / `teamsay` (local servers only) and `hunt=1` (aim at the nearest visible player and fire; `hunt=tap`: one press per shot, released once the start fire went out) |
| `-UE2NetPlayProbe` | step 4 test hook, local servers only: `ClientLoc` is sent 500 UU off, so the server answers every move with its own pawn state. Logged (`UE2NetPlayProbe: ...`), never applied. This measured the 3369 server's physics |
| `-UE2NetLag=<ms>` | adds that much round trip time (half in each direction) to every packet (test hook, non-shipping) |
| `-UE2NetNoNewNet` | NewNet weapons get the stock `ServerStartFire` (no lag compensation; A/B test hook, non-shipping) |
| `-UE2NetNoSpectatorMoves` | spectators send no `ServerMove` (the step 3 behaviour, for comparison) |
| `-UE2NetNoSlopeOffsets` | no learned height offsets on floors (per surface and steepness) (A/B test hook, see "Step 4") |
| `-UE2NetCapsuleCollision` | our pawn collides as the engine's capsule instead of UE2's box (A/B test hook) |
| `-UE2NetNoBackoff` | no UE2 `MoveActor` 2 UU back-off from what our pawn hits (A/B test hook) |
| `-UE2NetNoVehicleBlocks` | the server's vehicles don't stop our pawn on our side, only by corrections (A/B test hook) |
| `-UE2NetSpectateScript="<s>:<cmd>;..."` | step 3 test hook: at <s> seconds after the world layer started, `next` (fire: ServerViewNextPlayer), `alt` / `self` (alt fire: free camera and back), `scores` / `noscores` (shows / hides the scoreboard and logs every PRI's score, deaths and team as `UE2NetWorld: score ...`) |

Example (local test server from `Scripts/ut2004-test-server.sh -p 7787 -b 3 <dir>`):

```
UnrealEditor OpenUT2k4.uproject "/Game/Maps/MainMenu?game=Menu" -game -RuntimeContent -ContentCache=<cache> \
    -UE2Connect=127.0.0.1:7787 -UE2NetTrace -AutoScreenshot=20,60 -AutoQuit=78
```

## Bit streams

Everything below the packet is a bit stream (`FUE2BitReader` / `FUE2BitWriter`):

- Bits are numbered from the least significant bit of byte 0 upwards.
- A byte is 8 bits in that order; an `INT` / `FLOAT` is its 4 little-endian bytes. Nothing is ever aligned.
- **Ranged integers** (`ReadInt(Max)`) carry a value in `[0, Max)` in as few bits as the range allows, low bit first:
  bit k is present only while `value_so_far + 2^k < Max`. With `Max = 1023` a channel index takes 10 bits, but
  with a range that is not a power of two the top bit is skipped for larger low parts. Example: with `Max = 91`,
  the value 57 takes 6 bits and 32 takes 7.
- **Compact indices** (strings' lengths) are UE2 `FCompactIndex`: the first byte has the sign (0x80), a "more"
  flag (0x40) and 6 value bits, and each further byte has a "more" flag (0x80) and 7 value bits.
- **Strings**: a compact length that counts the terminating zero, then the characters. A positive length means
  8-bit characters, a negative one means UTF-16 characters.

## Packets

A UDP datagram is one packet, of at most 512 bytes:

```
packet  = PacketId:ReadInt(16384)  { item }  1  (zero padding to the byte)
item    = 1 AckId:ReadInt(16384)                    an acknowledgement
        | 0 bunch
```

- The sender appends a single 1 bit after the last data bit. The receiver finds the end by searching the last byte
  for its highest set bit. A last byte of 0 is invalid.
- Packet ids count up from 0 on each side and wrap at 16384. The receiver rebuilds the full number as the value
  nearest to the last one seen (`MakeRelative`).
- **Every received packet is acknowledged** with an ack item in the next outgoing packet. Acks arrive in packet order,
  so an ack for id N means that ids between the previous ack and N were lost (a "nak"). The reliable bunches of a
  lost packet are sent again, unchanged except for the packet id. We also resend any reliable bunch not acked within
  1 s (the server's `AckTimeout`).
- The client sends a packet at least every 0.2 s (acks or an empty keep-alive packet) and gives up after 20 s
  without any packet from the server (the server's `ConnectionTimeout` is also 20 s).
- If the queued bunches do not fit in 512 bytes they go out in several packets. A single control bunch with many
  `HAVE` lines would otherwise be too big; the server drops oversized packets without a word.

## Bunches and channels

```
bunch   = bControl [bOpen bClose]  bReliable  ChIndex:ReadInt(1023)
          [ChSequence:ReadInt(1024)]          if bReliable
          [ChType:ReadInt(8)]                 if bReliable or bOpen
          DataBits:ReadInt(4096)  data
```

- Channel types: 1 control, 2 actor, 3 file. The control channel is index 0. The client opens it with its first
  bunch (HELLO, `bOpen`, reliable); the server opens actor channels, one per replicated actor. The client opens file
  channels for downloads (see "Downloads").
- **Reliable bunches** carry a per-channel-index sequence number (wrapping at 1024, rebuilt with `MakeRelative`). The
  receiver processes them strictly in order, keeps early ones in a queue and drops duplicates. Sequence counters
  belong to the channel index and keep counting when the index is reused for a new actor.
- **Unreliable bunches** (most property updates) have no sequence number. They are processed as they arrive, and
  ignored if their channel is not open.
- `bClose` ends a channel: the server closes actor channels when an actor stops being relevant or is destroyed, and
  closes the control channel to kick the client. Our clean disconnect is a reliable close bunch on the control
  channel; the server then logs `Close TcpipConnection` (see "Joining, map changes and leaving").
- **No partial bunches.** Unlike UE3 and later, UE2 has no bit for bunches split across packets. Every bunch fits
  in one packet, which also caps an actor's initial bunch. The header above was checked against real traffic: a
  wrong field width would break the parsing of the next bunch in the packet, and no such error occurred over
  thousands of packets.

## Control channel: the handshake

Control bunches carry one or more strings. This example uses the retail 3369 package set.
The client selects 3374 when the active `Build.ini` identifies that release and the mounted Core,
Engine and IpDrv packages all have the added generations. Otherwise it selects 3369. The conversion cache
tracks the script set so switching installs can refresh conformed packages with unchanged GUIDs.

```
client: HELLO REVISION=0 MINVER=3180 VER=3369
server: CHALLENGE VER=3369 CHALLENGE=<int> STATS=<0|1> SEC=<int> GZ=<int>
        (or UPGRADE MINVER=<n> VER=<n> when our version is not accepted)
client: AUTH HASH=<identity hash> GM=<gm> USERNAME=[<stats user>] PASSWORD=[<encrypted stats password>]   (see "CD key and AUTH")
client: NETSPEED 20000
client: LOGIN RESPONSE=<int> URL=Entry?Name=<name>?SpectatorOnly=1[?other options]
server: USES GUID=<32 hex> PKG=<name> FLAGS=<int> SIZE=<bytes> GEN=<generations> FNAME=<file name>   (one per package)
server: DLMGR CLASS=Engine.ChannelDownload PARAMS=Enabled COMPRESSION=0                               (download methods)
server: WELCOME LEVEL=<map> GAME=<game class> LONE=0
        (or FAILURE <text> / FAILCODE <code> <error>, e.g. a wrong password, a full server, a ban; see "Login rejection")
        (file channels: package downloads, see "Downloads")
client: [SKIP GUID=<guid>] [HAVE GUID=<guid> GEN=<n>]   (see "Package map")
client: JOIN          (after our map is loaded)
```

- `RESPONSE` is the engine's fixed answer to the challenge number, a scramble of the number:
  `(C * 237) ^ 0x93FE92CE ^ (C >> 16) ^ (C << 16)` in 32-bit signed arithmetic (arithmetic right shift). The server
  checks it (`Client %s failed CHALLENGE`). Our login passes.
- The map part of the login URL is ignored by the server; the options are the player's (`Name`, `Class`,
  `Character`, `Team`, `SpectatorOnly`, `Password`...), the same ones the server log shows on `Login request`.
- `NETSPEED` sets the bytes per second the server may send us (the server caps it with `MaxClientRate`). The server
  also replicates `ClientCapBandwidth`.
- `SEC=` / `GZ=` in CHALLENGE are UT2004 additions for its security and compression features. The client does not
  need to answer them.

**Compared with the OldUnreal 3374 client** (its Linux client, no CD key, run on its own Xvfb display and captured
through a UDP logging proxy against the same local 3369 servers as ours: stock DM, a TAM server with
WS3SPN / WSUTComp, the Vehicle CTF profile with NewNet weapons; see "Real client reference"):

| Step | 3374 client | Ours |
|---|---|---|
| Hello | `HELLO REVISION=0 MINVER=3180 VER=3374` | `MINVER=3180` with `VER=3369` or `VER=3374` according to the mounted package set |
| Login | `AUTH`, `NETSPEED 20000`, `LOGIN RESPONSE=.. URL=:<port>/Index.ut2?Name=..?Class=Engine.Pawn?Character=..?team=255` in one packet | the same three; the URL carries our options without `Class=` |
| After `WELCOME`, map loaded | every `HAVE` in USES order (one per package whose generation count differs from the server's, older or newer: 145 of 204 on DM-Rankin with the 3374 packages), then `PETE PKT=.. PKG=..`, two `REPEAT <scrambled text>`, `JOIN`, `OPENVOICE 1` | `SKIP` / `HAVE` in USES order, then `JOIN` |

So the order of HAVE / SKIP relative to JOIN is the same: all of them before `JOIN`, in USES order. `PETE` and
`REPEAT` are the stock engine's package check report (the server binary reads them, `REPEAT` carries scrambled
package data); we do not send them, and the 3369 servers do not need them. `OPENVOICE` opens voice chat (see there); we
send it, too, unless the player has switched that off.

## Voice chat

Measured between the original's clients and its server (a logging proxy, a file for a microphone), then run both ways: ours on
the original's server, and the original's clients on ours. `Net/UE2Voice.*` is what goes over the network and our client's end,
`Net/UE2ServerVoice.*` our server's, `ArenaVoice.*` microphone, playback and HUD, `ArenaMicrophone.*` the microphone itself,
`ArenaVoiceCodec.*` the packing of speech (Speex 1.1.2, `ThirdParty/Speex`).

- **Opening**: after `JOIN` the client says `OPENVOICE <codec>` (1 `CODEC_48NB`, 2 `CODEC_96WB`). The server opens a reliable
  channel of type 4. With `UseVoIP=False` a client says nothing, and gets no channel.
- **Messages**, 18 bytes in reliable bunches: command, int32 codec, int32 PlayerID, bytes of a frame, seven zeros, number of the
  speaker (`PlayerReplicationInfo.VoiceID`, 0, 1, 2 ...). `0x80` to a client: that is you. `0x81` to a client: this one is about to
  speak. `0x83` back, with the same values: ready. Speech goes to a listener only after that answer; what comes before is lost.
- **Speech**, in unreliable bunches of up to 480 bytes: frames, each led by the speaker's number. `CODEC_48NB` is 8000 Hz, 30 ms
  in 18 bytes (the mode "EPIC_48K" of Speex 1.1); `CODEC_96WB` 16000 Hz, 20 ms in 24 bytes (narrow band mode 3, wide band mode
  1 without its four header bits).
- **Rules** (scripts: `UnrealVoiceReplicationInfo`, `TeamVoiceReplicationInfo`, `UnrealChatRoom`): channel 0 Public, 1 Local
  (heard within `LocalBroadcastRange`), 2 and 3 the teams', then one of each player's own, by PlayerID, which can have a password.
  Members are bits of a mask, by VoiceID. A player speaks on one channel at a time and is heard by its other members, unless they
  have silenced him. Spectators have no channel. A new team moves its player to its channel.
- A client enters its channels (`PlayerController.RegisterVoiceChat`) once it has its `ChatManager`, the voice info and its own
  player's info. The voice info has to come before the players', or their channels appear only when their info next changes.
- **Loudness**: the original plays a voice at 0.59 of what was said, in both ears, near or far, whatever `VoiceVolume` and
  `SoundVolume` say. Ours does so at the default volume of 4, and follows the slider.

What differs from the original: the microphone is open only while a key to talk is held (the original's records all the time and
begins with the last five seconds); the key of the channel that is already spoken on doesn't switch it off; a player whose team
changes is shown to speak on the new team's channel at once. Text to speech isn't there.

Keys: F talks on the current channel, I to the team, O locally, P to everybody. Console: `Speak <channel>`, `Join <channel>
<password>`, `Leave <channel>`, `SetChatPassword <password>`. Linux records with SDL, Windows and macOS with the engine's audio
capture; the latter two have only been compiled. On macOS the app's `Info.plist` needs `NSMicrophoneUsageDescription`.

## Demos

`demorec [name]`, `stopdemo`, `demoplay <name>`, the Community page; `Net/UE2Demo.*` (file), `Net/UE2DemoRecorder.*` (recording).
UT2004's `.demo4` files, playable in both directions between UT2004 and OpenUT2k4.

- **Header**: map, game class, goal score, time limit, 1 for a client's or 0 for a server's recording, recorder, date, packages with GUID and
  generation. Then frames: seconds since the last one, then packets of at most 512 bytes, each with its size. The first frame (USES
  lines and WELCOME, delta 0) has no entry of size 0; every later one begins with one.
- WELCOME of a client's recording: `WELCOME LEVEL=<map> GAME= LONE=0 NETCLIENTDEMO TICKRATE=30`; of a server's: `... GAME=XGame.xDeathMatch
  LONE=0 CLIENTDEMO TICKRATE=30`. The viewer is a `DemoRecSpectator`, which gets `ClientSetHUD` and `ClientSetMusic`.
- **Values are not compressed**: Vector 3 floats, Rotator 3 int32, `CompressedPosition` 3 floats + 3 int32 + 3 floats, Quat 4 floats. Only the
  place and direction in an actor's opening bunch are packed as on the network.
- **Not recorded** (as in UT2004): `ClientPlaySound`, `PlayAnnouncement`, `PlayRewardAnnouncement`, `PlayStatusAnnouncement`, `ClientTravel`,
  `ClientStopForceFeedback`, `ClientSetClassicView`.
- A recording ends with its map, for a client and for a server, as UT2004's do; "Record every match" begins the next. An administrator records
  on a server with `admin demorec [name]` and `admin stopdemo`.
- A name is cleaned to a file name in our folder. "Record every match" (`bAutoDemoRec`) names them itself. No AVI export.

## Administrators, muting, buddies

- `adminlogin`, `admin` and `adminlogout` go out as UT2004's `ServerAdminLogin` / `Admin` / `AdminLogout`; our server answers them
  (`ArenaAdmin.*`, `Server/Docs/DedicatedServer.md`). An address that the policies deny gets `FAILCODE LOCALBAN`.
- **Muting** (`ArenaChatBans.*`, `UnrealPlayerChatManager`): text, speech and voice for each player by player id, and a ban from one's own voice
  channel. The server keeps the messages back: a client sends `ServerChatRestriction`; `ClientReceiveBan` brings the stored ones.
- **Buddies** are names in the user settings; the server browser's Buddies tab lists the servers they play on.

## CD key and AUTH

### What the OldUnreal 3374 client sends

Read from the Linux client of OldUnreal's latest UT2004 patch (3374 preview 23: `Engine.so`
`UNetPendingLevel::NotifyReceivedText`, `GetCDKeyHash`, `EncryptWithCDKeyHash`, `GetCDKeyResponse`, `GetRealCDKey`)
and confirmed by running that client, with no CD key installed, against the patch's own dedicated server (both
headless and local, through a logging proxy). On `CHALLENGE` the client sends, in this order:

```
AUTH HASH=<32 hex> GM=<132 hex> USERNAME= PASSWORD=
NETSPEED 20000
LOGIN RESPONSE=<int> URL=<options>
```

- **No CD key**: OldUnreal installs have none. On the first run the 3374 client makes a unique key of its own and keeps
  it in `System/cdkey` (the release notes' "replace [the shared GoG key] with a unique key" does the same). From then
  on it logs in exactly like a keyed client. Every server sees a unique, stable id per install.
- **HASH**: the plain MD5 of the key text, 32 lower-case hex digits (checked: the HASH equals the MD5 of the generated
  `System/cdkey`). The server salts it itself (`UNetConnection::SecureCDKeyHash`, salt `1230asadkgjk...4958`) to make
  the player id that `AccessControl.bBanByID` bans by. The client never sends the salted value.
- **GM**: 66 bytes as 132 hex digits. Bytes 0-63 are random. The client's 16-byte `GMD5` is hidden in them: each byte
  is XORed with `X + i`, and the bytes are interleaved at a random offset `O` (0-31): byte `O+1+2i` =
  `(previous & 0x0F) | (this & 0xF0)`, byte `O+2+2i` = this. Byte 64 is `X` and byte 65 is `O`. In 3374 nothing ever
  sets `GMD5`, so the hidden MD5 is all zeros (decoded from every captured GM). The server decodes it.
- **USERNAME / PASSWORD**: filled only when all of these are true: the server's `CHALLENGE` has `STATS=1`, Track Stats
  is on (`bEnableStatsTracking`), and the stats username and password are both set. Otherwise both are blank, even
  with Track Stats on. The password is not sent in clear text: `EncryptWithCDKeyHash(Password, "STATS")` takes
  `H` = the MD5 hex of key + `"STATS"` and writes each character XORed with `H[i & 15]` as two hex digits.
- **Track Stats off on a `STATS=1` server**: the 3374 client gets `FAILCODE NEEDSTATS`, the same as ours. On a
  `STATS=1` server with an account set, it is welcomed. The local server does not check the account; a live server
  can.
- **ClientValidate**: `GetCDKeyResponse(C)` is the MD5 of the key followed by the challenge.
- `NETSPEED` is the 3374 default `ConfiguredInternetSpeed=20000`. Its `LOGIN` URL is
  `:<port>/Index.ut2?Name=..?Class=Engine.Pawn?Character=Jakob?team=255?SpectatorOnly=1`; ours sends the same options
  without the defaults it does not use (the server reads only the options).

### Our client

`FUE2NetConnection::SendAuth` and `Net/UE2NetCDKey` send the same thing in the same order:

- **With a CD key** (`System/cdkey`, a `Registry_Fix.reg` next to the install or one folder up, or the Windows
  registry): HASH = MD5 of the key (dashed, upper case). The key is read only when joining, hashed and wiped. Before
  this change our client sent the server-side salted hash as HASH and the key's MD5 as GM.
- **Without a CD key** (an install from the OldUnreal image has none): like the 3374 client, which makes a unique key
  when none is installed, OpenUT2k4 generates a random key in the UT2004 layout (four groups of five upper-case letters
  and digits). It is written into the install as `System/cdkey` and as `Registry_Fix.reg` (CDKey, Folder, Version, for
  importing into a Wine prefix with regedit; written for both registry views, since the 32-bit UT2004.exe reads
  WOW6432Node in a 64-bit prefix): right after the OldUnreal install, or on the first join for an install
  that has none. HASH = its MD5 from then on, so a server sees one stable id. Only when the install cannot be written is
  the generated key kept in the settings (`UArenaUserSettings::GeneratedCDKey`). Before this change, keyless clients
  sent the MD5 of a random 32-hex `NetIdentity` instead, which no key and no GUID tool could reproduce.
- GM: built as above with an all-zero hidden MD5 (`UE2NetCDKey::MakeGM`).
- Stats: `bTrackStats`, `StatsUsername`, `StatsPassword` on `UArenaUserSettings` (off and blank by default, as in
  UT2004). Sent only to `STATS=1` servers, with the password encrypted as above, using the key, and
  only when the account follows the UT2004 rules (username at least 4 characters, password at least 6). They are set
  in Settings > Game > Stats (UT2K4Tab_GameSettings: Track Stats, UserName, masked Password). On `NEEDSTATS` the
  server browser shows UT2K4StatsPrompt; YES opens that tab, and closing it joins again when the account is valid.
- ClientValidate is answered from the key.

The key, the hashes and the stats password are never logged: the trace masks the whole AUTH line.
Test switches (not in Shipping): `-UE2NoCDKey` ignores an installed key (and the registry) and writes nothing into the
install, to test the no-key login: its generated key is kept in the settings (`GeneratedCDKey`). `-UE2TestStats`
makes up a throw-away stats account for one run (never saved, password never logged).

### Tests

Local server: the OldUnreal 3374 Linux dedicated server, `bBanByID=True`, LAN only, with `STATS=0` and with `STATS=1`
(`[Engine.GameInfo] bEnableStatLogging=True`). The OldUnreal client and ours were run against it through a UDP
logging proxy that decoded the AUTH line in memory (hash values masked in all saved logs):

| Client | Server | Sent | Result |
|---|---|---|---|
| OldUnreal 3374, no key | STATS=0 | AUTH (HASH = MD5 of its generated key), blank account | welcomed |
| OldUnreal 3374, no key, Track Stats off | STATS=1 | blank account | `NEEDSTATS` |
| OldUnreal 3374, no key, Track Stats on | STATS=1 | account, encrypted password | welcomed |
| OldUnreal 3374, no key, Track Stats on | STATS=0 | blank account | welcomed |
| ours, key | STATS=0 | HASH = MD5 of the key | welcomed |
| ours, key, Track Stats off | STATS=1 | blank account | `NEEDSTATS` |
| ours, key, Track Stats on | STATS=1 | account, password encrypted with the key | welcomed |
| ours, `-UE2NoCDKey`, Track Stats on (before generated keys) | STATS=1 | HASH = MD5 of NetIdentity, password encrypted with it | welcomed |
| ours, `-UE2NoCDKey`, Track Stats on | STATS=0 | blank account | welcomed |
| ours, `-UE2NoCDKey` (before generated keys) | STATS=0 | HASH = MD5 of NetIdentity | welcomed |

In every case our AUTH had the same layout and order as the 3374 client's, and GM decoded to the same all-zero MD5.

Live, one spectator join each (`-UE2NoCDKey`):

- **ProTheory TAM** (`185.107.96.9:7777`, `STATS=1`), with `-UE2TestStats`: **accepted**. Before this change it answered
  `NEEDSTATS`. The server sent 210 `USES` (map `DM-Rankin-NE2`, game `WS3SPN_V6.TeamArenaMaster`), the redirect
  `DLMGR CLASS=IpDrv.HTTPDownload PARAMS=http://protheory1.site.nfoservers.com/redirect/ COMPRESSION=1`, and
  `WELCOME`. 11 packages were missing (61.8 MB). The redirect copy of the map failed our size check ("unpacked file
  is larger than 24.7 MB"), the file channel ran at about 129 KB/s, and the join was cancelled by the 10-minute
  download estimate.
- **TUS TAM** (`185.107.97.16:7777`, `STATS=1`), Track Stats off: still `FAILCODE LOCALBAN`, with a new, never-banned id
  in the 3374 format. So the ban does not come from the AUTH format. It is the server's own access control (an IP or
  name rule, or a list of known ids); an OldUnreal client from the same address may get the same answer.

## Login rejection

A server that refuses the login sends `FAILCODE <code> [error text]`, usually with a `FAILURE <text>`. The client
maps the code to a plain-language message, records the code (`GetCloseFailCode()` / `ArenaNet::GetLastFailCode()`) and
closes:

| FAILCODE | Meaning | Client action |
|---|---|---|
| `SERVERFULL` | the server is full | message |
| `NEEDPW` | a password is required | message (the browser prompts and retries with `?Password=`) |
| `WRONGPW` | wrong password | message |
| `NEEDSTATS` | stats account required (`CHALLENGE STATS=1`) | the UT2004 stats prompt (`ArenaNet::GetStatsPrompt`, texts from `GUI2K4.int UT2K4StatsPrompt`); YES opens the stats settings and retries |
| `LOCALBAN` | banned by the server's AccessControl | message |
| `SESSIONBAN` | banned for this session | message |
| `CHALLENGE` | the CD key challenge failed | message |
| `UPGRADE` | our engine version is too old | message |

Two things made a rejected join safe:

- **Stop sending after a close.** Before, a rejected connection kept flushing keep-alive packets (~70/s) at the
  server until the 20 s receive timeout. `Flush` now drops everything once the state is `Closed`, so a rejection stops
  the traffic at once (the live ProTheory and TUS joins each sent three packets total).
- **A login timeout.** If `WELCOME` or a rejection does not arrive within 12 s of `LOGIN`, the client gives up
  instead of waiting out the full receive timeout.

The browser shows the message in a box, and the test hooks (`-AutoScreenshot` / `-AutoQuit`) fire even when no map
ever loads, so a rejected join still screenshots and quits (`AutomationFallback` in `UE2NetJoin.cpp`).

## OpenUT2k4 identification and the validator

Every `LOGIN` URL includes `?OpenUT2k4=<version>` with the project version. Stock servers ignore
unknown options and record the option in `Login request`.

### AntiTCC compatibility

**Player admission remains blocked in local Linux tests.** Both servers reported
`Illegal DLL package` for ordinary game packages, including maps and textures. The original client ran
separately as a control on each loopback server. The r7 tests covered the bundled rules and the
[publisher's configuration update](https://github.com/OldUnreal/AntiTCC-Releases/releases/tag/2026r7).
For the latter, the isolated server fetched an unchanged copy of the published configuration over loopback.

| AntiTCC | Installed game data | OpenUT2k4 | Original Linux client |
| --- | --- | --- | --- |
| 2026r4 | 3374 preview 9 | Integrity failure, no pawn | Server confirmed validation |
| 2026r7 | 3374 preview 23 | Integrity failure, no pawn | Server confirmed validation |
| 2026r7 | 3374 RC3 | Integrity failure, no pawn | Server confirmed validation |

The RC3 comparison used clean System directories following the
[OldUnreal Linux installation instructions](https://github.com/OldUnreal/UT2004Patches#linux-installation).
The server and both clients used the same 840 installed packages and validation files across System,
Maps, Textures, Sounds, StaticMeshes and Animations. Of these, 804 were shared files and 36 were
separate copies with identical contents. OpenUT2k4 loaded DM-Rankin and ran the mod without script errors.
The server still rejected the player. The same build spawned a playable pawn and received all four
replies on a separate local deathmatch server running a test mod for replication and controller callbacks.

#### Package classification on Linux

On 2026r4, the original client validated on each of the four maps below. OpenUT2k4 matched every
package and generation the server requested. The server then logged `Illegal DLL package` for the
following numbers of distinct names during the OpenUT2k4 joins.

| Map | Server packages matched | Top-level packages in the script runtime | Names flagged | Flagged files identical to server copies |
| --- | ---: | ---: | ---: | ---: |
| DM-Corrugation | 214 / 214 | 230 | 222 | 221 |
| DM-Rankin | 207 / 207 | 223 | 215 | 214 |
| DM-Deck17 | 237 / 237 | 253 | 245 | 244 |
| DM-DE-Grendelkeep | 206 / 206 | 222 | 214 | 213 |

On each map the remaining flagged name was `Package`, the runtime's temporary container with no file.
The eight names outside the rejection list matched native Linux libraries in the original installation.
Changing maps changed the rejection list by exactly the names that changed in the runtime.
Loading scripts directly from the install or from the converted cache produced the same 222 names
on DM-Corrugation. All 41 cached script and map files matched the originals byte for byte.
On DM-DE-Grendelkeep the server flagged the same 214 names with package reporting enabled and disabled.

The staged Linux build also joined the local 2026r4 server with offscreen rendering enabled.
Between the join and the final summary, the UnrealScript log had zero errors, warnings and ignored
commands. The server still reported an integrity failure. The live log contained at least 211 distinct
names at disconnect. That lower bound reflects complete lines available before the server flushed its log.

The RC3 test with 2026r7 on DM-Rankin also produced 215 distinct names. Of those, 214 matched
the server's files byte for byte. They included 114 textures, 28 static mesh packages, 25 sound packages,
21 animation packages, 24 System files and two maps. The remaining name was the transient `Package` object.
The original Linux RC3 client received a successful validation message on that server.
The staged OpenUT2k4 build opened all 207 package tables, resolved 158 live map assets and ran the
security actor with no script warnings, errors or ignored console commands. The complete server logs
before and after the package loading and VM changes contained exactly the same 215 flagged names.
In a separate stock RC3 deathmatch on the same map, the staged build received a pawn, acknowledged
possession and sent two fire commands.

This points to a compatibility problem in how loaded packages are classified. The logs cannot establish
which operation causes it or whether the discrepancy originates in the runtime or the mod.
For a local comparison, use `-UE2NetPackageReport` on a manual join and compare the recorded names
with the server's log for that session after disconnect. The report reads existing metadata at teardown.
It never opens packages or changes network traffic.

#### Local admission test

To check a staged Linux Development build against a local AntiTCC deathmatch server, run this from the repository root.

```sh
python3 Client/Scripts/test-antitcc-join.py --port 7787
```

The test connects to loopback, requests a player slot and presses Fire at intervals. It runs for 90 seconds
by default. Use `--offscreen` to include the graphics device. It removes its temporary client log on exit.
To include the local UCC server's rejection category in the same report, supply its console log.

```sh
python3 Client/Scripts/test-antitcc-join.py --port 7787 --offscreen \
  --server-log Client/Saved/AntiTCCServer/System/server.log
```

This option generates a unique player name for the test and needs an existing, regular log file.
It reads new, complete lines for that player and reports only an aggregate count. UCC may buffer its
last writes, so the count is a lower bound. If the file disappears, rotates, shrinks or grows by
over 8 MiB during the test, the reporter keeps the client result. A recorded rejection overrides
an apparent successful spawn. Only an explicit validation message from the server confirms acceptance.

For a complete player session the report also counts UnrealScript errors, warnings and ignored
console commands between the join and the final summary. These are log records across all mods.
One warning record may represent thousands of repetitions. The counts are diagnostic only and
do not change the outcome.

| Exit code | Observation |
| --- | --- |
| 0 | The AntiTCC script started cleanly and the client observed a local player spawn. No local integrity failure was reported. |
| 1 | The client recorded a script problem, a server integrity failure or no player spawn during the test. |
| 2 | Inconclusive. The test needs a single AntiTCC session as a player and a normal client exit. |

During a manual join the client logs a `UE2NetPlay AntiTCC` summary every 30 seconds and at disconnect.
The test requires a single disconnect summary (`final=1`) after any periodic records (`final=0`).
Missing, malformed or contradictory records make the result inconclusive.
It preserves the local player's integrity failure even if the HUD message fades. A working HUD or a player
entry message can precede the server's decision.

The client runs the downloaded AntiTCC `Security` script and implements UE2
`NativePerform` operations 0–6 for package hashes, function hashes, file hashes, package enumeration, and GUID queries.
`LocalPerform` reads the installed validation records from `System/Packages.md5`. The viewport exposes
`Engine.Input` with key names from `Engine.Interactions.EInputKey`. The binding query, input properties
and player controller's `KEYBINDING` command report active Enhanced Input actions and mod commands.
The legacy alias slots are empty because Enhanced Input has no command aliases.
Full-file queries read indexed game packages and the installed validation database. They start in the virtual
`System` directory and respect Linux filename case. Disk queries read both the GUID and the digest from the same
open file. `Actor.GetCacheEntry` enumerates mounted cache files whose package headers match their cache names.
After downloads, the client stops the join if a required AntiTCC package is unavailable or
if the script runtime already holds a conflicting version. The mirror opens the verified package tables before
starting replicated actors. It finishes loading the fields referenced by those packages before the
actors' script callbacks run. Script queries use the loaded files, the game's virtual paths and the active input bindings.

Before the first spawn the spectator bar keeps the server's localized integrity failure visible for the
local player. It can also report a local script failure if the runtime stops the security actor.
The server browser asks before joining a server whose details name it
(rules `Mutator MutAntiTCCFinal`, `Anti TCC version`). JOIN requests a player slot, SPECTATE adds `?SpectatorOnly=1`,
and CANCEL returns to the browser. Test hook: `-AutoMenuScript` `BrowserJoinSelected` (the JOIN button's path).

### Validator

Servers that run the **OpenUT2k4 Validator** (`Server/Docs/Validator.md`: a mutator for stock servers, built into our
own server) challenge clients that sent the option; the answer proves the player's identity (a key the client made on
first start, `<Saved>/Identity/PlayerKey.txt`), not anything about the build.

- **Stock server with the mutator**: the package `OpenUT2k4Validator.u` is in USES (it calls `AddToPackageMap`) and is
  downloaded like any mod package. After JOIN the server spawns `OpenUT2k4Validator.OUTValidatorLink`, owned by our
  PlayerController and relevant to us only (`bOnlyRelevantToOwner`), with the replicated string `ChallengeText` =
  `OUTV1;<32 hex nonce>;<server ip:port>;<map>;<player id>`. `FUE2NetConnection` passes every opened / updated actor to
  `UE2NetValidator::ActorChanged`, which signs `OUT2K4RESP2;<ChallengeText>;<dialed>` with the player key (`dialed`
  = the server IP and port we really send to, `FUE2NetConnection::GetRemoteIP`, plus `/<host>` when joined by name)
  and calls the reliable server function `ServerResponse(int Part, int Total, string Data)` on that actor's channel,
  240 characters per part (5 calls): the parts joined are `OUTR2;<dialed>;<public key hex>;<signature hex>`
  (RSA-2048, e = 3, PKCS#1 v1.5 SHA-256), or `OUTR2;NOKEY;<reason>`. A challenge whose port is not the port we
  dialed is refused that way (a relayed challenge); the server checks that the signed dialed address is its own. The world layer ignores the actor (an unknown class). `OUTValidationInfo`
  actors (one per player, replicated only when the admin marks results) are ignored too.
- **Our own server**: no package; after JOIN the control channel carries `OUTVALIDATE CHALLENGE=<same form, the port
  as *:port>` and the client answers with `OUTVALIDATE PART=<i> TOTAL=<n> DATA=<part>` lines (`SendControlText`).
  Stock servers never send `OUTVALIDATE`, and our client sends it only in answer.
- The client signs only challenges that start with `OUTV1;`, are printable and at most 240 characters, once each per
  connection. A challenge that arrives before the key is ready (first start) is answered from `FUE2NetConnection::Tick`.
- Test switches (non-shipping): `-UE2PlayerKey=<file>`, `-UE2ValidatorSelfTest`, `-UE2ValidatorTest=badsig | wrongkey
  | nokey | silent | record=<file> | replay=<file> | dialport=<n> | relaydialed=<ip:port>`. Results:
  `Server/Docs/Validator.md` "Tests".

## Package map

`USES` lists the server's packages in order: the map first, then everything its actors can reference (script
packages, textures, sounds, meshes...). `FUE2PackageMap` matches each one with a local file and numbers every
object.

- **USES line forms**: the 3369 server sends `FNAME=<name>` unquoted (`FNAME=Engine.u`). OldUnreal 3374 quotes it
  (`FNAME="ONS-Torlan.ut2"`) and sends an empty `FNAME=""` for code packages that are not downloadable (those also
  have `FLAGS=32`, i.e. without the AllowDownload bit). `AddUses` strips the quotes and keeps an explicitly empty
  file name empty (an absent `FNAME` falls back to the package name).
- **Matching** uses the player's install (`UT2004.ini` paths), the cache's `scripts/` copies and custom content.
  Once the VM is running, its active script files take precedence. A file must have the server's **GUID**.
  Without a match the client looks for a downloaded file by GUID in `UE2NetDownload::FindCachedPackage`.
  Conformed patch releases can share a GUID. The loader also checks the mounted generation against the file
  used to number exports and names. If two script filenames in the same directory differ only by case and
  share a GUID, the loader and converter both select the later generation.
- **Generations**: each package header has a generation table, one `(ExportCount, NameCount)` per save. Both sides
  use the newer generation both have: `min(server GEN, our generation count)`. The client tells the server its count
  with `HAVE GUID=... GEN=...` before `JOIN`, so the server numbers that package the same way. Without `HAVE` the name
  numbering differs, because later generations of texture packages add names.
- **Missing or different packages** get `SKIP GUID=...`: the server removes them from this connection's package map,
  so the numbering of everything after them still matches. Objects of a skipped package then arrive as references to
  an actor channel that is not open (seen as channel 511). Actors whose class is in a skipped package are not
  replicated at all. A map actor of a skipped map package arrives with such a reference instead of its class and is
  ignored.
- **Object numbering**: the packages' export tables are concatenated in USES order, each cut to its export count at
  the chosen generation (`ObjectBase` / `ObjectCount`). Name numbering works the same way with the name tables
  (`NameBase` / `NameCount`).
- **Object references** on the wire: one bit. A 1 is followed by `ReadInt(1023)`: an actor channel, where 0 means
  None. A 0 is followed by `ReadInt(MaxObjectIndex)`: a static object, such as a class, a map actor, a texture or a
  sound.
- **Names** on the wire: `ReadInt(MaxNameIndex + 1)`. The value `MaxNameIndex` and anything that does not resolve
  mean None.

### Version compatibility (3369.3 server vs the player's install)

Against the local 3369.3 dedicated server (with the Bonus Pack), all 204 packages of DM-Rankin, and all packages of
DM-Corrugation and DM-DE-Grendelkeep, match the GUIDs of the user's install, which is build 3369 (2005-11-23). The
generation counts differ for 123 packages: the server's texture packages have one more generation than the
retail ones, and `XPickups_rc`, `XGame_rc` and `XWeapons_rc` have 42 server generations against 40 locally. `HAVE`
takes care of that.

Clients treat a GUID mismatch as a missing package. If the server disallows downloading it, the client needs
a matching local copy. Local tests against a 3374 preview 9 server exercised both 3369 and 3374 script sets.
The client reads the original package files for export and name tables. Passing the package negotiation
alone does not guarantee [AntiTCC admission](#antitcc-compatibility).

On a patch change, the converter refreshes every managed script even when an older file has the same length
and a newer timestamp. The index stays incomplete until the copy finishes. A retry repeats the whole refresh.
Displaced, unindexed scripts and retired files are preserved as `.previous` files outside `scripts/System`.

## Actor channels

### Initial bunch

The first bunch of an actor channel (`bOpen`) starts with an object reference (static):

- **a class**: a spawned actor. It is followed by the spawn location as a compressed vector (below), then, only if the
  class's default `bNetInitialRotation` is true, the rotation as a compressed rotator;
- **a map actor**: an actor placed in the map (`LevelInfo0`, movers, ...). Its class is the class of that export of
  the map package.

The replicated properties follow in the same bunch.

### Replicated fields and their numbering

Each class has a table of replicated fields: properties with `CPF_Net` (they appear in the class's `replication`
block) and functions with `FUNC_Net`. Overrides of a replicated function in a subclass are left out; only the first
declaration counts. A class's index range starts where its super class's ends (`FieldsBase`), and Actor's starts
at 0.

**The order inside a class is the order of the fields' objects in the package's export table.** It is not the
order of the class's field list (the order of declaration), and not alphabetical. This was the hard part. Both
other orders gave garbage, and the export order was found from captured GameReplicationInfo bunches. In those, the
strings `GameClass`, `ServerName` and `ShortName` arrive with indices 57, 61 and 74. Their positions in Engine.u's
export table among the class's replicated fields are 0, 4 and 17, and Actor has 57 replicated fields. With this
order, every class seen decodes without a single error (thousands of properties and function calls per minute).
`-UE2NetTraceBits` prints the tables (`UE2NetFields: <Class> <index> <name> ...`).

`FUE2PackageMap::GetClassNetCache` builds the tables from the classes our UnrealScript loader reads
(`UScript/UScriptLoader`: field flags, types, enums, structs, function parameters). The class package must be the
same build as the server's: the GUID is checked again for the script runtime's copy.

### Bunch contents

```
field   = RepIndex:ReadInt(class MaxIndex)
          property: [Element:8 bits if ArrayDim != 1] value
          function: for each parameter in declaration order (until the first non-parameter or the return value):
                    bool -> 1 bit;  other -> 1 "present" bit, then the value if present
```

### Property values (`ReadProperty`)

| Type | Wire format |
|---|---|
| byte | enum: `ceil(log2(number of enum values))` raw bits; plain byte: 8 bits |
| int / float | 32 bits |
| bool | 1 bit |
| object / class | object reference (above) |
| name | `ReadInt(MaxNameIndex + 1)` |
| string | string (above) |
| `Vector` | compressed vector: `Bits:ReadInt(20)`, then X, Y, Z each `ReadInt(2^(Bits+2)) - 2^(Bits+1)`: whole units only |
| `Rotator` | compressed rotator: for pitch, yaw, roll: a bit, then (if 1) one byte = the high byte of the 16-bit angle |
| `Plane` | four 16-bit integers |
| `Quat` (the ONS vehicles' `HoverCraftState`, `SCarState`, `CopterState`, `TreadCraftState`: `ChassisQuaternion`) | X, Y, Z as three 32-bit floats; **W is not sent** (implied: a unit quaternion with W >= 0). Worked out from 200 captured `ONSHoverBike.HoverState` bunches (local ONS-Torlan, `-UE2NetTraceBits`): with W left out, 198 of 200 end exactly at the bunch end (the other 2 carry further properties); the generic rule overran every one |
| `CompressedPosition` (`Pawn.PawnPosition`) | location as a compressed vector, then pitch and yaw as one byte each (no roll, no "present" bits), then velocity as a compressed vector. Worked out from captured xPawn bunches: the generic struct rule misreads it |
| other structs | members in field order: the struct's own fields, then its super struct's; static arrays element by element |
| dynamic arrays, delegates | never replicated in UE2 |

Notes for step 3 (implemented in `Net/UE2NetWorld*`):

- `Role` / `RemoteRole` arrive as the **client's** values: UE2's server swaps them before replicating an actor
  (`UActorChannel::ReplicateActor`), so `Role` is our local role (SimulatedProxy, or AutonomousProxy for our own
  PlayerController and pawn: `xPlayer.Role = 3` in captured traffic) and `RemoteRole` the server's (Authority). They
  are used as they come (an older revision swapped them again, which made every mirrored actor `ROLE_Authority`).
- Only properties that changed are sent; the first bunch has everything that differs from the class defaults. Step 3
  starts each actor from its class's defaults (which our loader already reads) and applies the updates.
- Values are kept per actor in `FUE2NetActor::Properties` (`"Name"` or `"Name[i]"`), and reported through
  `OnActorOpened`, `OnActorUpdated` (with the changed keys), `OnActorClosed` and `OnFunctionCall`.

Observed in a DM-Rankin match with 3 bots (spectating, 60+ s): the PlayerController (xPlayer) with `ClientSetHUD`,
`ClientSetViewTarget`, `ReceiveLocalizedMessage`, `ClientHearSound` (sound, location, parameters); the
GameReplicationInfo (`GameName "DeathMatch"`, `GameClass "XGame.xDeathMatch"`, `ServerName`, `GoalScore 25`,
`TimeLimit 20`, `RemainingTime`, `TeamSymbols[0..1]`); xPlayerReplicationInfo for every bot and us (`PlayerName`,
`CharacterName`, `Score`, `Deaths`, `PlayerID`, `bBot`, `PlayerZone`, `PlayerVolume`); the xPawns of the bots
(`PawnPosition` moving at the run speed, `Health`, `AnimAction`, `Physics`); weapon attachments; projectiles
(rockets, flak, shock); every pickup; the map's movers (`RealPosition`, `StaticMesh`) and `LevelInfo0`.

### Client to server function calls

`FUE2NetConnection::SendFunction(Channel, Name, Params)` sends a replicated function on our own PlayerController's
channel (`FindPlayerControllerChannel`). The bunch is a field index followed by the parameters, in the same format
as received calls. It is sent reliably when the function has `FUNC_NetReliable` (0x80). Tested with
`ServerViewNextPlayer`: the server answers with `ClientSetViewTarget(<the bot's xPawn>)`. Step 4 sends its moves,
fire and commands this way (see "Step 4"). Parameters equal to zero may be sent as "present" with a zero value: the
server reads them either way.

## Joining, map changes and leaving

1. `JoinServer` starts the handshake.
2. On `WELCOME`, missing packages are downloaded and downloaded maps converted first (see "Downloads"). Then our
   converted copy of the map is loaded through the normal travel path:
   `/Game/Maps/Arena?Mode=<mode of the game class>?Layout=<map>?Bots=0?Time=0?Goal=0?SpectatorOnly=1?UE2Net=1`.
   The local login spectates (UE5's `SpectatorOnly` option). As a player, the local player possesses our pawn when the
   server gives us one (see "Step 4"). If the map cannot be shown (not in the content cache: it could not be
   downloaded, or the converter could not make a playable copy), the join fails with the reason (the converter's
   problems, e.g. "Missing package: ...", or the packages that could not be downloaded) instead of a connection that
   never shows anything. During a server map change the loading screen shows that reason instead. `-UE2NetDecodeOnly`
   (not in Shipping) joins anyway without a map (decode only), for protocol tests.
   Packages a map only takes sounds, textures or meshes from may be missing (servers that do not allow downloading
   them, or a UT99 sound package a map imports): the map is converted without those parts and listed as playing with
   limits. Only a missing package the map takes classes from makes it unplayable.
3. When the map has loaded (`PostLoadMapWithWorld`), the client sends the SKIP and HAVE lines, then `JOIN`. The server
   logs `New Player <name>`, and the actor channels open.
4. **Map changes**: the server calls `ClientTravel(<map>)` on every client and then closes the connections. The client
   reconnects to the same address (with the same options) after 2 s; the new `WELCOME` loads the next map. Tested
   through two changes (DM-Rankin, DM-Corrugation, DM-DE-Grendelkeep). From `ClientTravel` until the next map's world
   is up, the HUD covers the old map like UT2004's loading screen (`ArenaNet::GetMapChangeStatus`): "Loading <map>"
   with what happens meanwhile (the server changing maps, reconnecting, downloading and converting a custom map with a
   progress bar), or why the next map cannot be shown (the rejoin failed, the map is not in the content cache) with
   how to leave. Before, the old map stayed on screen with its scoreboard emptied (its actors close with the
   connection) and nothing said what was happening, which looked like a hang while a custom map downloaded.
5. **Map voting** (xVoting, `Net/UE2NetMapVote`): every player has a `VotingReplicationInfo`, and all of them reach
   every client (`ReplicationInfo.bAlwaysRelevant`). Ours is the one whose `PlayerOwner` is our controller (other
   players' controllers are not replicated to us, so theirs arrive as None), or any one the server calls (it calls
   only the owner's). The server sends each player's `VotingReplicationInfo` the game
   types (`ReceiveGameConfig`), the map list (`ReceiveMapInfo`) and the vote counts (`ReceiveMapVoteCount`), one call
   per tick, each waiting for the client's `ReplicationReply`. The client answers them (decoded from the class
   metadata; none of xVoting's code runs), and the mid-game menu gets a Map Voting tab (and the Map Voting button in
   place of Restart Match): the maps of the chosen game type by name, with their votes and play counts. `OpenWindow`
   at the end of the match opens it, `PlayCountDown` shows the seconds left, a double click or Vote sends
   `SendMapVote(MapIndex, GameConfigIndex)`, `CloseWindow` closes it. Without our replies the list stopped after the
   first item and the end of a match was a silent `VoteTimeLimit` wait (70 s by default). Tested on a local 3369
   server with `[xVoting.xVotingHandler] bMapVote=True`: 46 maps received, a vote made the server switch to that map.
   Restart Match is not offered on a server (it restarted our local copy of the match).
6. **Player agreement** (DruidsPlayerAgreement, `Net/UE2NetPlayerAgreement`): the server actor
   `PlayerAgreementServerActor` gives every new player a `PlayerAgreementManager` (owned by the player's controller)
   unless the player accepted this agreement's `Timestamp` before. `setup` makes the player a spectator
   (`bOnlySpectator`, state `Spectating`), so `ServerReStartPlayer` does nothing (on such a server "Fire to
   join" did nothing) until an answer. The manager calls the client's `PlayerAgreement` (the stock client opens the
   mod's `PlayerAgreementPage`, ours the same page in the mid-game menu: "Player Agreement" text, "I agree!" usable
   after the `doneAdding` count down, "I do not agree."; it cannot be closed without an answer) and the client calls
   `showPage` back; `addToAgreement` sends each line. "I agree!" sends `yes()`: the server lets the player in
   (`PlayerWaiting`, Fire joins); `no()` gets the player kicked with `ClientNetworkMessage("AC_Kicked", "You must
   accept the agreement to play on this server")`, which the leave screen shows; no answer within the manager's
   `Timeout` (90 s by default) kicks too. Until then the spectator bar says the agreement holds the player.
   Script steps `agree` / `disagree` answer it. Tested on a local 3369 server running `Classic_FreezeTag_i4i` with
   `DruidsPlayerAgreement110.PlayerAgreementServerActor`: the page with the server's text, `yes` and Fire spawned us,
   `no` closed the connection with the kick message. FreezeTag itself spawns players who join mid-match at once.
7. **Leaving**: the server logs a player out (`Close TcpipConnection`, "<name> left the game", its
   PlayerReplicationInfo closes) the moment the control channel close arrives. UE2 has no goodbye message: a stock
   client's `UNetConnection::Close` is that one reliable, empty `bClose` bunch on channel 0, flushed before the socket
   goes. Ours goes out on every way out:
   - another map (the menu's Leave, the `disconnect` command, a local match): `PreLoadMap`, before the load starts
     (like UE2's `Browse`), not after it;
   - joining another server (`JoinServer` leaves first), `LeaveServer()` (the download dialog's CANCEL);
   - quitting, SIGTERM/SIGINT and the window's close button: the engine's exit (`OnPreExit`). SDL's own quit on the
     last window's close (`SDL_EVENT_QUIT`: a forced exit without `OnPreExit`, so no close at all) is turned off
     (`SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE=0`): the engine closes the window and exits normally;
   - a crash: the error handler (`OnHandleSystemError`) sends the close packet alone (`SendEmergencyClose`).
   `Close` sends the close twice, with any control bunch the server has not acknowledged in front of it (the server
   handles the control channel in order, so a close behind a lost bunch would wait for it).
   A client that vanishes without a close (killed, network gone) is dropped after the server's `ConnectionTimeout`
   (20 s) only once it called `PlayerController.ServerShortTimeout`, which the stock client does in `PlayerTick`
   once it has precached (1.2 s after its controller arrived); until then the server waits `InitialConnectTimeout`
   (200 s; 3369's `UNetConnection::Tick` picks the timeout by `bShortConnectTimeOut`). We call it 1.2 s after our
   controller arrives; before, a killed client stayed in the game for 200 s. Map changes need nothing: the server
   closes every connection itself after `ClientTravel`.
   Tested on a local 3369 server through a UDP relay (it keeps its socket to the server open, so the server gets no
   ICMP "port unreachable" from a dead client, as on the internet): quit, SIGTERM, SIGINT, the window's close button,
   `disconnect`, `open` of the menu map and SIGSEGV each sent the close and the server logged the player out in the
   same second; SIGKILL was dropped after 20 s (200 s before `ServerShortTimeout`). The window's close button sent no
   close before. UTComp 1.6 keeps each departed player's `UTComp_PRI` (it has no logout cleanup), so its warmup's
   "0 of N ready" count grows with every player who left, whatever client they used; the player's own
   PlayerReplicationInfo is gone at once.

## Mod servers

Online servers are mostly modded (3SPN / TAM, UTComp, NewNet weapons...). Their USES lists contain mod packages
the player does not have.

- Missing mod packages and custom maps are **downloaded** before `JOIN` (below). Packages that cannot be downloaded
  are `SKIP`ped, so the connection still works and everything from stock packages decodes. But the server does not
  replicate actors whose class is in a skipped package, and mods often replace central classes (PRI, pawn, weapons).
  Classes that cannot be loaded are marked broken: their bunches are skipped without breaking the connection.
- **Decode-only mod classes**: decoding needs only the class metadata (fields, flags, types), which our loader reads
  from any `.u`. A downloaded mod package therefore decodes without running any of its code. What the mods' client
  code does for a player is done by `Net/UE2NetNewNet` (the NewNet fire protocol) and `Net/UE2NetModClient` (hit
  sounds, ready-up, warmup), from the mods' own class metadata and defaults (below). Their HUDs, scoreboards and HUD
  interactions run in the script VM on a client-side copy of the replicated actors (`Net/UE2NetScriptHUD`, "Mod HUDs
  and scoreboards" below); nothing else of a mod's code runs.
- **Mod classes of stock kinds** are shown as their stock ancestor: a weapon, its attachment and its projectiles by
  the first stock class up the mod class's super chain (`NewNet_ShockRifle` -> `ShockRifle`, view model, effects and
  HUD icon of our pulse rifle; `UE2NetActors::WeaponClassFor`). Before, every mod weapon was "ours none": no view model
  and no local fire effects. A mod weapon that extends `Weapon` itself takes the stock weapon its `PickupClass`,
  `AmmoClass` or `AttachmentClass` comes from (`ProSniperRifle_20_BETA3.ProSniperRifle`: `ProSniperPickup` extends
  `ClassicSniperRiflePickup`, so our marksman rifle with its zoom), and a mod attachment that extends
  `xWeaponAttachment` itself the weapon of its package that hands it out. Mods' copies of a stock hit effect under
  their own name (`ProSniperWallHitEffect`, IK_Stealth's `Stealth_WallHitEffect`, both extending `Effects`) show as the
  stock one (class name ending in `WallHitEffect`).
- **Mod weapons' own assets** (`Net/UE2NetModWeapons`): the stand-in shows what the mod's class defaults name where
  they differ from the stock relative's (the class the stand-in reproduces: `UTClassic.ClassicSniperRifle` for
  ProSniperRifle): the first-person `Mesh` (its animation set from the converted mesh, `SelectAnim` / `PutDownAnim` /
  `IdleAnim` and the fire modes' `FireAnim`), `Skins`, the view placement (`PlayerViewOffset`, `SmallViewOffset`,
  `PlayerViewPivot`, `DrawScale` x `DrawScale3D`, `DisplayFOV`, `Centered*`), each fire mode's `FireSound` and
  `FireRate`, the weapon bar's `IconCoords` (on the stock HUD atlas, or on the mod's own `IconMaterial` texture), the
  third-person attachment's `Mesh`, `Skins`, `RelativeLocation` / `RelativeRotation` / scale (other players' weapons),
  and a mod pickup's `StaticMesh`. Every item falls back to the stand-in's own when it is missing, did not convert or
  does not load; the log line `ModWeapons:` lists what is the mod's and what fell back. The assets come from the
  downloaded package: the net cache conversion exports a script package's own textures, materials, meshes,
  animations and sounds, and those it imports from other custom packages (a mod vehicle's skins in its .utx, its mesh
  in a .ukx), once per package version (`ArenaConvUserContent::ScriptAssetsVersion`, state.json packages' `assets`; a
  server whose script packages were not exported yet runs the converter on join), into the content cache like a map's
  content. A map that defines classes of its own (vehicles embedded in the map) exports its classes' assets the same
  way with the map (its signature carries the version). What is still missing (a mod installed in the UT2004 folder
  instead of downloaded) is converted on demand (`UE2NetModContent::EnsureConverted`). Our weapon carries the server class it stands in for (`FArenaNetStandIn`), one weapon per
  server class, so a mod weapon and its stock relative are two. Not taken from the mod: timing its code sets at run
  time (ProSniperFire.ModeDoFire's 0.14 s / 1.0 s: the default `FireRate`, 0.5 s, is used) and projectile classes (the
  stock relative's; a mod's replicated projectiles run their own client code: "Mods' client code"). Taken: the fire
  modes' `FlashEmitterClass` (the mod's muzzle flash on our barrel) and `SelectSound`. Reflections
  (`TexEnvMap`, a `Cubemap`), which our masters cannot compute, are drawn as a smooth shiny surface of the reflected
  image's average colour, and a `ConstantColor` / `FadeColor` as its colour (`ArenaRuntimeMaterials.cpp`
  `StandInColour`), not as a cube face stretched over the mesh. Tested on a local 3369 server: ProSniperRifle_20_BETA3
  (its fire sound and view placement; mesh and skins are the stock ones it names) and AK47Bin2L (an AK47 that extends
  `ShockRifle`: its own first- and third-person meshes, skins, view placement, fire sounds and rates).

- **Mod vehicles** (`UE2NetModWeapons::FindLook`, `AUE2NetVehicle`): a vehicle, stationary turret or vehicle weapon is
  drawn with its class's `Skins` and `RedSkin` / `BlueSkin` (the team's on the first slot, as ONSVehicle / ONSWeapon
  do) and `DrawScale` x `DrawScale3D`; a weapon on a chassis bone keeps its own scale (UE2 attachments do not inherit
  the chassis's). Our art rig stands in for a stock mesh only when the class looks like its nearest stock ancestor; a
  mod's Manta or Raptor with its own skins or scale is drawn with the UE2 mesh. `bHidden` hides the body (a stationary
  turret's base is hidden behind its gun until it is destroyed, then its dead base shows) and a weapon. The wreck has
  the chassis's scale. Players and shots still meet the boxes of the whole vehicle, which turn with the wreck
  (`HideBody(true)`), not the mesh that is seen: that is what the server does (a shot passes under a tank's wreck where it
  has no box). `PrePivot` offsets the body, a gun and a decoration along the world axes (UE2 draws an actor at
  `Location + PrePivot`). What a weapon's client-side code spawns and attaches to its bones is found without running
  the code (`UE2NetModWeapons::FindClientAttachments`): an instance variable whose type is a client-only (`RemoteRole`
  `ROLE_None`) actor class with a mesh, passed to `AttachToBone` with a bone name (a `name` variable or constant) in the
  class's script; it is drawn on that bone of the gun with its class's scale, placement and skins (`RedSkins` /
  `BlueSkins` per team), so it turns with the gun (OdinV2Omni's ion cannon `IonTurretAttachment` on the invisible
  `IonTurretDummy` gun's `PitchBone`). This is the fallback for when the mod's client code does not run ("Mods' client
  code": there the code attaches the cannon itself, plays its animations and spawns its charge beams).
- **Decorations and loose pickups**: an actor of a class we do not know that draws a static mesh (`DT_StaticMesh`: a
  mutator's mask on a player's head, AngelMapperHalloweenMasks) and a pickup that is not one of the map's (a dropped
  weapon, a mutator's or a map script's pickup) are drawn as their `StaticMesh` with their `Skins` and scale, on their
  `Base` (a player's bone or attach alias: `AttachmentBone`, `RelativeLocation` / `RelativeRotation`) or where they
  are. Actors placed in the map are left to the converted map.
- **Overlays and Freeze Tag**: a pawn's replicated `OverlayMaterial` / `OverlayTimer` (the server's
  `SetOverlayMaterial`: spawn protection's `PlayerShieldSh`, a mod's glow) is drawn over the body for that time (0:
  until replaced), over our own team rim. A pawn class with a replicated `bFrozen` (WS3SPN `Freon_Pawn`, L7's freeze
  tag and its relatives) does what its client Tick does once it is set: the animation stops in the pose it froze in
  and the class's `FrostMaterial` is added to the body (UE2 `Combiner` `CO_Add` of the skins and the frost texture;
  here an additive overlay tinted towards ice blue). The frozen body is not a death (no ragdoll, no gibs); thawing,
  the server replaces it with a new pawn. With a mod HUD, pawns with `bScriptPostRender` get `PostRender2D` each frame
  before `HUD.PostRender`, as UE2's renderer does (Pawn's calls the HUD's `DrawCustomBeacon`: Freon's snowflake
  beacon, "Name (thaw %)" and the thaw bar); a frozen pawn's `bScriptPostRender` is set from its `bFrozen` (the line of
  its client Tick the mirror does not run).
- Test hook: `-UE2NetSpectateScript="30:vehicle;34:vehicle"`, the free camera on the next vehicle class not viewed yet
  (parked ones first); `vehicle=<Class>` that class; `frozen` the free camera beside the next frozen pawn.

### NewNet (lag compensated weapons)

UTComp's "NewNet" weapons (also in its forks, such as `WSUTComp_V6`) compensate the shooter's ping on the
server: the client tells the server when it saw the world, and the server traces against the players' positions of
that time (`NewNet_PawnCollisionCopy`, a history of every pawn). A client that sends the stock `ServerStartFire`
still fires, but without compensation: the server traces against where the targets are now. Worked out from the
packages' script source (the `.u` files carry it) and their class metadata; implemented in `Net/UE2NetNewNet.h/.cpp`.

- **The clock**, two variants:
  - `NewNet_TimeStamp` (UTComp 1.7 and forks of it): a ReplicationInfo whose `ClientTimeStamp` (float) the server sets
    every tick (`NewNetMut.Tick`). Its `Tick` is not simulated, so the client's value is simply the last one received.
  - `TimeStamp_Pawn` (UTComp 1.8+, WSUTComp): a pawn whose replicated `Rotation` is a tick counter (yaw =
    (counter % 256) * 256, pitch = counter / 256 * 256; it has no mesh, so `Rotation` replicates as a plain rotator,
    not in `PawnPosition`). The client's `TimeStamp_Pawn.Tick` (simulated) turns it into `NewTimeStamp = (Yaw + Pitch *
    256) / 256` and counts `DT`, the time since it last changed. The server keeps the time of each counter value
    (`MutUTComp.StampArray`). The client follows the first such pawn (the script takes the first one `DynamicActors`
    finds); the world layer never shows it.
- **Fire**: a NewNet weapon's `ClientStartFire` sends `NewNet_ServerStartFire` on the weapon's channel instead of
  `ServerStartFire`. Its parameters differ per weapon and per fork; ours are filled by name from the weapon class's
  own declaration (`FUE2NetNewNet::SendStartFire`):

  | Parameter | Value |
  |---|---|
  | `Mode` | fire mode |
  | `ClientTimeStamp` | float: the last `NewNet_TimeStamp.ClientTimeStamp`; byte: the `TimeStamp_Pawn` counter |
  | `DT` | time since the counter last changed (game seconds) |
  | `avgPing` | `NewNet_PRI.PredictedPing` (below) |
  | `R` (`ReplicatedRotator {Yaw, Pitch}`) | the view (controller rotation) |
  | `V` (`ReplicatedVector {X, Y, Z}`) | `Pawn.Location + EyePosition()`: our camera in the frame of `ClientLoc` (with the learned floor offsets); the server uses R / V when they are within 27 UU of its own eye (`IsReasonable`) |
  | `bBelievesHit`, `A` | what the client's own trace along the view hits first: a pawn (its UE2 cylinder where we show it) or vehicle (its bounds), before the world. UTComp's server then searches nearby times for that actor when its own trace misses, and for a miss when the client saw one |

  The server turns the stamp into `PingDT` (float stamps: `ClientTimeStamp(now) - stamp + 1.75 * AverDT`, or with
  `bNewNetExp` `+ AverDT * NewNetExp_HSMult` clamped to `NewNetExp_ThresholdHS`; UTComp: `ClientTimeStamp(now) -
  StampArray[stamp] - DT + 0.5 * AverDT`) and rewinds the pawns by it. Projectile modes use it to move the projectile
  ahead (capped; the float-stamp fork tested here has `NewNetExp_ThresholdProj = -1.5` by default, which turns that off).
- **When**: UE2 sends a start fire only once the weapon is ready (`Weapon.ReadyToFire`; the engine retries
  `ClientStartFire` every frame while the button is held). For NewNet weapons we do the same: a press while the fire
  mode is not ready waits (`FUE2NetPlay::TickNewNetFire`), so R, V and the stamp are those of the moment the shot
  leaves. Started while the other, exclusive mode is still busy: `NewNet_OldServerStartFire(Mode, stamp[, DT])`
  where the weapon has it. `ServerStopFire` stays stock. Stock weapons are unchanged (`ServerStartFire` on press).
- **Ping**: `NewNet_PRI` (linked from our PRI's `CustomReplicationInfo` chain) gets `Ping()` and answers `Pong()`
  every `PingTweenTime` (UTComp: the class default or `UTComp_ServerReplicationInfo.PingTweenTime`; float-stamp forks: 0.5 s). The
  round trip feeds `PredictedPing` with the script's own average (float-stamp forks: 10 samples, UTComp: `(2P + rtt) /
  PingTweenTime`).
- **Compared with the 3374 client** (it runs the mods' own client script; its calls decoded from captures against the
  same local servers): WSUTComp's rocket launcher sends `NewNet_ServerStartFire(Mode, Stamp, DT, R, V)` with
  `R` = the controller's yaw / pitch and `V` = `Pawn.Location + EyePosition()`, the shock rifle and lightning gun add
  `bBelievesHit, A`; the float-stamp fork's assault rifle sends `(Mode, ClientTimeStamp)` with the last received
  `NewNet_TimeStamp` value (it advances 1.1 per real second with the game speed). Ours sends the same parameters with
  the same meaning. Differences that do not matter to the server: the script passes `A` = whatever its trace hit
  (also walls), ours only a pawn or vehicle (the server reads `A` only when `bBelievesHit`); zero parameters were sent
  in full by ours (now a 0 bit, see "Moves"). The 3374 client also sends `NewNet_PRI.Ping` on each `NewNet_PRI`
  channel once after joining and then on its own every `PingTweenTime` (ours: its own only), and mod UI traffic that
  we do not run: UTComp's vote map list replies (`UTComp_PRI.ReplyToMapSend`, 20 per second while the list loads)
  and a scoreboard's periodic requests.
- **Measuring it**: a test-only mutator in the scratch folder (never in the repository) logged every shot and every
  damage event of the human player on the server, with the fire mode's `PingDT`. The test client hunted bots with
  `-UE2NetPlayScript="3:route=pickups;4:hunt=tap"` (one press per shot, aimed at the target as shown). Shock rifle
  primary, DM-Rankin, 3 bots moving and dodging, 240 s runs:

  | Server | Client | Lag (RTT) | Shots | Hits | Server `PingDT` |
  |---|---|---|---|---|---|
  | NewNet fork with float stamps, DM | NewNet fire | 0 | 34 | 32 (94 %) | 0.021 |
  | same | NewNet fire | 200 ms (`-UE2NetLag=200`) | 21 | 18 (86 %) | 0.255 |
  | same | stock `ServerStartFire` (`-UE2NetNoNewNet`) | 200 ms | 28 | 10 (36 %) | (none) |
  | WS3SPN TAM + WSUTComp_V6 (counter stamp) | NewNet fire | 0 | 46 | 42 (91 %) | 0.020 |
  | WS3SPN TAM + WSUTComp_V6 | NewNet fire | 200 ms | 58 | 51 (88 %) | 0.252 |

  With the NewNet protocol a 200 ms round trip costs a few percent of hits instead of more than half. `PingDT` follows
  the lag (round trip plus the age of the last stamp). Before the `bBelievesHit` trace (always "no hit") the UTComp
  server turned some of our hits into misses ("reverse fix"): 77 % at lag 0.

### Mod client-side code

`Net/UE2NetModClient.h/.cpp` does what common mods' client code does for the local player, reading the mods'
settings from their own classes (class defaults and the player's config, through the script runtime) and converting
the resources it needs on demand (`Net/UE2NetModContent`, below):

| Mod | What the client does | Ours |
|---|---|---|
| UTPlus hit sounds (`UTPlusHitSoundTag`, an inventory of our PRI) | `PostNetReceive`: a changed `HitSoundRepInfo {HitType, HitData}` plays `UTPlusSettings`' sound for the hit type (enemy, team, vehicle, empty vehicle, objective), volume `HitSoundVolume`, pitch `(HitData & 31) * 0.0613 + 0.1` (damage) | the same; unqualified sound names are in the tag package's `HitSounds` group |
| UTComp hit sounds (`BS_xPlayer.ReceiveHitSound(Damage, iTeam)` / `ReceiveHit(DamageType, Damage, Injured, instigatedBy)`) | `PlayEnemyHitSound` / `PlayTeammateHitSound`: `UTComp_Settings.EnemySound` / `FriendlySound` at `HitSoundVolume`, CPMA style pitch `CPMAPitchModifier * 30 / Damage`, at most every 0.05 s | the same; a sound path without its package ("Sounds.HitSound", the WSUTComp default) is in the settings class's package |
| UTComp warmup (`UTComp_Warmup.bInWarmup`, `BS_xPlayer.NotifyEndWarmup`) | the warmup overlay, `Ready` / `NotReady` console commands: `UTComp_PRI.Ready()` / `NotReady()` and `BS_xPlayer.BroadcastReady` | `Ready` / `NotReady` send those; the HUD shows "Warmup: n of m ready (type Ready / NotReady)" from every `UTComp_PRI.bIsReady` |

Sounds the server plays from a mod package (`ClientPlaySound` / `ClientHearSound` with a mod `Sound`) are converted
the same way and play.

**On-demand conversion** (`UE2NetModContent::EnsureConverted / LoadSound`): the content converter converts maps and
what they use, so resources only mod classes use (hit sounds in a `.u`, HUD textures) are missing from the content
cache. The first time one is needed, its package file (the script runtime's: a downloaded or installed `.u`; a name
the install has always keeps the install's file) is opened by the converter's package manager and only that object is
exported into the content cache (`sounds/<Package>/<Group.Name>.wav + .json`), then the runtime content index of that
kind folder is refreshed (`ArenaRuntimeContent::OnCacheFilesAdded`). A hit sound took 2 - 5 ms. Failures are
remembered and not retried.

Results (local servers, 240 s): UTComp (WSUTComp_V6 on WS3SPN TAM) 62 of 62 and 75 of 75 hit sound events played
(`WSUTComp_V6.Sounds.HitSound` converted on the first hit); warmup seen, `Ready` sent, the warmup ended by the server
("UTComp warmup ended"). A replica of a popular Vehicle CTF server's mod set (stock 3369 server, NewNet with float stamps, UTPlus hit sounds,
RezQ scoreboard, bright skins, 15 bots, `-UE2NetLag=100`, 190 s): 802 NewNet start fires (793 with a believed hit),
262 of 262 UTPlus hit sounds played (`HitSounds.HitSound`, converted on the first hit, 17 ms), 0 bunch errors,
185 corrections in 25219 moves (0.7 %), the NewNet weapons with our view models.

### HUDs and scoreboards

The HUD and scoreboard on a server are UnrealScript: UT2004's own classes or a mod's (`PlayerController.ClientSetHUD(HUD
class, scoreboard class)`, e.g. `Onslaught.ONSHUDOnslaught`, `WS3SPN_V6.TAM_HUD` / `TAM_Scoreboard`,
`WSUTComp_V6.UTComp_HudCTeamDeathmatch` / `UTComp_ScoreBoard`). `Net/UE2NetScriptHUD` runs them in the script VM and draws
them on our canvas, like the real client draws them:

- **Client mirror**: every replicated actor whose class the script runtime has (stock or downloaded) gets an object of
  that class in a client-side script world (`FUE2NetMirrorWorld`): class defaults plus the received properties (the
  roles as they come: ours), references resolved to the mirrored actors, to classes, to placeholders of textures / fonts /
  sounds, or, for map actors without a channel (`PRI.PlayerZone`, `PlayerLocation`), to a data copy with the map
  package's saved properties (location names). What UE2's client sets up itself is set up the same way: the Level
  (`NM_Client`, `TimeSeconds`, the clock, `Title` from the converted map, `GRI`, `GetLocalPlayerController`),
  `GRI.PRIArray`, the controller's `GameReplicationInfo`, `Player` (viewport with an `InteractionMaster`) and
  `ViewTarget` (the pawn we watch), `Pawn.Weapon` (our current weapon), the weapons' fire mode objects and ammo classes
  (`Weapon.InitWeaponFires`), and the GameReplicationInfo's client `Timer` (elapsed / remaining time). Mirrored actors
  include saved static and `bNoDelete` map actors. Their channels update the same objects that other scripts
  may already reference. Closing such a channel preserves the map object.
- **The HUD**: `ClientSetHUD` from the server runs on the mirrored controller, which spawns the HUD and scoreboard in
  the script world (their spawn events, `Tick`, state code and timers run there). Each frame `HUD.PostRender` draws on
  a script `Canvas` (the scoreboard when the player has it shown: `bShowScoreBoard`), then the viewport's
  interactions (`InteractionMaster.Process_PostRender`). What it asks of the player is ours: health, ammo and charge of the
  weapon in the hands (`TellCharge`), the state of the controller (Dead, Spectating, GameEnded: set without its code), the view
  target, who is at the crosshair, the links of Onslaught's nodes and the order of Assault's objectives.
  A scoreboard never comes up by itself on a server, neither after death nor at the end of a match (measured). Interactions a mod's client code adds for the local player and
  keeps in a controller property (UTComp's team overlay, `BS_xPlayer.Overlay`) are added through the stock
  `InteractionMaster.AddInteraction`.
- **Canvas bridge** (`ArenaScriptCanvas.h`, `UScript/UScriptCanvas.h`, `UScriptNativesCanvas.cpp`): UE2's Canvas natives (`DrawText` with
  UE2's word wrapping and cursor, `DrawTextClipped`, `StrLen`, `TextSize`, `DrawTextJustified`, `WrapStringToArray`,
  `WrapText`, `DrawTile`, `DrawTileClipped`, `DrawTileStretched`, `DrawTileScaled`, `DrawTileJustified`,
  `DrawTilePartialStretched`, `WorldToScreen`, `GetCameraLocation`), `HudBase.DrawSpriteWidget` / `DrawNumericWidget`,
  `HUD.DrawCanvasLine` / `StaticDrawCanvasLine` / `Draw3DLine`, `Material.MaterialUSize` / `VSize`,
  `CacheManager.GetCrosshairList` (the install's `.ucl` records), `GUIFont.GetFont`, `Interaction.Initialize`; the
  script-side helpers (`SetPos`, `SetDrawColor`, `DrawIcon`, `DrawRect`, `Reset` ...) are the stock script. The
  canvas state (Font, Style, DrawColor, ColorModulate, Org, Clip, Cur, SpaceX/Y, bCenter, FontScale) lives in the
  script Canvas object. How pictures and letters are mixed into the screen (styles, `FinalBlend`, `Shader`): "Pictures and
  letters on the screen" in `UE2Look.md`. A picture is filtered between its smaller versions at log2(texels per pixel) - 0.5.
  `DrawActor` draws its actor with a pass of its
  own (`ArenaActorView`: Assault's arrow, the turning models of menus); `DrawPortal`, `DrawScreenActor`, `Clear` and the screen
  lights do nothing (our renderer draws the world and the first person weapon). Numbers that are not finite draw nothing.
- **Narrower and smaller HUDs**: "HUD Width" and "HUD Scale" of our settings work on the script HUD as well: the canvas is then
  the middle part of the screen (`FArenaScriptCanvas::Begin`, `bNarrow`), but for what covers the screen in any case
  (`CoverScreen`: `CanvasDrawActors`, `ZoomFadeOut`, `DrawCinematicHUD`, a vehicle's `DrawHUD`).
- **Widgets**: the widget natives keep their aspect ratio like OldUnreal's 3374 HUD (`ResScaleX = ResScaleY =
  Min(SizeX / 640, SizeY / 480)`); the retail 3369 scripts in the player's install would stretch them over a wide
  screen. Sizes and positions otherwise follow UE2 (`HudCanvasScale`, `HudScale`, pivot, scale modes, `Tints[TeamIndex]`).
- **Resources**: a texture or material placeholder is resolved through the content cache's json (a material to its base
  texture with its FinalBlend blending, its modifiers as they move (`ArenaMaterialAnim`) and a Combiner's FadeColor pulse; UE2
  sizes from the json, also as `Texture.USize` / `VSize` the first time script reads them). Fonts are the cache's UE2 bitmap
  fonts drawn 1:1 (`ArenaRuntimeContent::LoadFontByObjectPath`), line height from the font's cell height, colour
  codes (ESC R G B) as colour runs. What only a mod package has (WS3SPN's scoreboard and flag textures, UTComp's logo,
  mod fonts and materials) is converted on demand from the package (`UE2NetModContent::EnsureConverted`, 15 - 25 ms per
  texture, once per cache).
- **Messages**: the server's `ReceiveLocalizedMessage`, `ClientMessage` and `TeamMessage` to our controller go to the
  script HUD the way UE2's PlayerController passes them on (`LocalMessage.static.ClientReceive(PC, Switch, PRI1, PRI2,
  OptionalObject)`, which a mod's message class may override, and `HUD.Message(PRI, S, Type)`), so its own lists and
  layout show them (`FUE2NetScriptHUD::FeedMessage`), and the message classes' own code plays their sounds and
  announcements; ours stays silent and blank meanwhile (`AArenaPlayerController::MessageDisplayHold`). A message whose script
  errs, and every message while the script HUD has fallen back, is ours. The controller's calls that only show or say
  something run by script, too (`RunKnownCall`, `OfPlayer`: `PlayWinMessage`, `SetProgressMessage`, `PlayAnnouncement`,
  `ClientVoiceMessage` with its portrait and text, ...).
- **Typing**: while the player types, `PlayerController.Typing` tells the server, `Pawn.bIsTyping` makes the others see a player with
  a hand at the ear (`idle_chat`, when the loop that plays has ended), and the script HUD draws the prompt.
- **What stays ours**: our HUD (`ArenaHUDUT`) draws the notices about joining and the network, and stands in for a script HUD that
  fails: after 5 script errors, 120 (60) frames without a draw call or a runaway frame (over 5 M tokens), for the HUD and the
  scoreboard each on its own; unsupported natives log once and return zero. `-UE2ScriptHUD=mods` leaves UT2004's own
  classes to our HUD, `-UE2ScriptHUD=0` all of them.
- **Traces** of a script (`Trace` with `bTraceActors`) meet players as UT2004's do: an upright cylinder of the pawn's collision
  radius and height, wider by the trace's box, but not whom the line begins in, nor the tracer and its owner. The place told is a thousandth
  of the line before the surface (`MeetPlayers` in `UScriptNativesEngine.cpp`; measured with the lists `ra1` and `ra2` of the
  test rig). That is how the HUD knows whose name to show at the crosshair.
- **Arithmetic** is the processor's, as in the original: a division by zero gives infinity, `FMin`, `FMax` and `FClamp` compare in
  the original's order, and numbers out of range become -2147483648 as integers.
- **Exclusions** apply to other anti-cheat packages (`itsfake`, `UTSecure`, `ACE*`, ...) and packages named in
  `-UE2ScriptDeny=Pkg,Pkg`. These packages stay out of the script mirror.

### Mods' client code

The client mirror in `Net/UE2NetScriptHUD.cpp` runs the client code of replicated mod actors. The
`-UE2ScriptClient=0` switch disables it. The mirror runs a mod's `ReplicationInfo` and `Security`
subclasses, and every other actor a server opens a channel for, mutators among them (also UT2004's own `Mutator`s; not
controllers and HUDs, and not the denied packages, see "Exclusions" above). That is how many mutators reach the player: their
`Tick` adds an `Interaction` once (a vote menu, a talking icon, IK_STORM_V4b's zoom with the mouse wheel) and then stops
itself, or `BeginPlay` takes away what the level has made (Instagib and IK_STORM_V4b: the sparks above the weapon bases).
Our interactions get the fire keys and, while zoomed, the wheel; other keys reach a mod only through its binds. HUDs and
the local controller have their own event paths. The local controller runs through `SetInitialState` before the initial properties
arrive. It handles the opening calls, including `ClientSetHUD`, before `PostNetBeginPlay`. The viewport,
console and GUI controller are then connected for `InitInputSystem`. A mod can rename the parameters in
`ClientSetHUD` and other overrides. The mirror matches each argument by its position in the original declaration.
The server-selected HUD and scoreboard remain available to script even when native drawing is active.
If script sends `ServerSetReadyToStart` there, the native
startup code skips the duplicate ready call and still requests a restart.

The local controller receives `PlayerTick` with movement, mouse and fire input. The mirror then clears the
axes, advances state code and runs the controller's timer. The native physics loop owns prediction and
replication for the base `Engine.PlayerController.ReplicateMove` function. Script overrides still receive
the call. Both paths share one `ServerShortTimeout` request. The local pawn's body and head volumes come
from the map's physics brushes, falling back to the level's default volume.

Replicated mod actors receive the spawn events from `PreBeginPlay` through `SetInitialState` before their initial
properties. After applying those fields the client runs `PostNetReceive` for actors with `bNetNotify`, then
`PostNetBeginPlay`. Each frame the client runs an actor's `Tick`, its state code and its timer, in that order, then
its `LifeSpan` and its movement (`USActors::Tick`, `Age`; measured in UT2004's client). So the code of a state that something
outside has sent it to runs before a timer still going from the state before: with the timer first, a space fighter that was
shot down blew up at once instead of falling. What an actor makes has its first `Tick` in the same frame (`USActors::FRound`),
and a `Sleep` ends in the frame nearest to its time (less than half a frame left). Changes to `bClientTrigger` and
`FlashCount` trigger `ClientTrigger` and `FlashMuzzleFlash` or `ThirdPersonEffects` respectively.
Replicated actors that belong to the channel receive `Destroyed` when the channel closes.
The VM follows UE2's role rule (`USVM::IsSkippedOnProxy`): on a simulated proxy only simulated functions and the code
of simulated states run (natives and static functions always). The mirror's actors are placed where ours show them
each frame (their channel's component: a pawn, a vehicle's body or gun, a weapon attachment's third-person weapon), so
script reads the right `Location` / `Rotation` and `GetBoneCoords`.

- **What it spawns** (client-side actors, `Role` Authority on our side) is drawn by `Net/UE2NetScriptVisuals`: meshes
  (`DT_Mesh`, playing what `PlayAnim` / `LoopAnim` ask: `UScript/UScriptPresentation.h`), static meshes, sprites
  (`DT_Sprite`), `Emitter` and `xEmitter` classes (their own emitters: `ArenaUE2Effects`, also from a mod's package); with
  `Skins`, scale, `bHidden`, the light of `bDynamicLight`, on its `Base`'s bone (`AttachToBone`), behind its owner
  (`PHYS_Trailer`) or where it is. An emitter lives as long as its script actor. What script sets on it or calls while it
  plays counts for the particles to come: a weapon's muzzle flash starts some more with every shot (`mStartParticles`,
  `Trigger`, `SpawnParticle`). `LifeSpan`, `Emitter.Kill` / `AutoDestroy` and xEmitters without `mRegen` end them, and what
  shows an actor goes in the same step as the actor (`FUE2NetScriptVisuals::Forget`). Before, a flash or a spark that had
  just ended stayed listed by its address for one more frame: a summary in the log in that frame, as when the player leaves
  the server, crashed the client. The presentation natives (`SetDrawType`, `SetStaticMesh`, `LinkMesh`, `SetDrawScale3D`, `SetRelative*`,
  `AttachToBone`, `DetachFromBone`, `GetBoneCoords`, `GetBoneRotation`) keep the actor's own UE2 properties;
  `PlaySound`, traces and `FastTrace` (world geometry) work in the mirror (the map's world).
- **How they move** (`Net/UE2NetScriptMovement`): `PHYS_Projectile`, `PHYS_Falling` and `PHYS_Rotating` as measured in
  UT2004 ("How things fall" below): what has `bBounce` falls at half the gravity; with an `Acceleration` a Projectile gets no faster than its
  `MaxSpeed` and any other actor no faster than the size of its acceleration. The level stops what has `bCollideWorld`, and
  script is told (`HitWall`, `Landed`). Players do not stop it: whom a shot hits is for the server to say.
- **Script budget**. Three script errors or a call exceeding its token budget stop the actor's client code.
  A normal call has a million tokens. An incoming replicated call that walks the object table can use
  up to 1,024 extra tokens per visited entry from a shared reserve of 128 million tokens per connection.
  The reserve refills at 8 million tokens per second. Timer and tick callbacks use the normal limit.
  The VM's recursion and runaway loop limits still apply. The log records the error count and the size
  and limit of the last call.
- **Stand-ins retired**: what the VM shows replaces a targeted stand-in when it is at least as good: an attachment a
  vehicle weapon's client code attaches (the Odin's ion cannon) removes the class-defaults stand-in
  (`FUE2NetWorld::RetireClientAttachmentStandIn`). Freeze Tag's frozen look is the mod's own as soon as its code has set skins;
  ours covers a frozen player only without them (`AUE2NetPawn::UpdateIce`).
- **Replicated calls**. On a proxy with a live channel, `USVM::EvalNetCondition` evaluates the original
  declaration's replication condition at `RepOffset` using the actor's actual role and `bNetOwner`.
  A client has a single server connection. The server checks ownership on receipt, even when it omits
  the proxy's `Owner` field. At the beginning of each bunch the client follows the owner chain to the top
  player controller and checks for a local viewport. A replicated `bNetOwner` can then override that value.
  A true condition sends the function to the server. Dynamic actors use channels,
  classes and static objects use negotiated package exports, and names use the shared name table.
  `RunClientFunction` delivers calls to mod actors and new replicated functions declared by a mod on the
  local player controller. The native handlers keep responsibility for stock controller functions such as
  movement. `RunMenuFunction` handles the menu calls. The mirror marks the call it is delivering to avoid
  sending it back to the server.
- **Order in a bunch** follows the order of fields on the wire. `FUE2NetConnection::ReceivedActorBunch` publishes
  each group of properties and delivers the following call before applying any later fields. Actors with
  `bNetNotify` also receive `PostNetReceive` before consecutive calls with no properties between them.
  A weapon's `ClientWeaponSet` can therefore use its mirror in the opening bunch. The weapon's
  `PendingClientWeaponSet` state waits for its `Owner` if it arrives later.
- **Destroying and tearing off**: as UE2's `ULevel::DestroyActor`, client script cannot destroy a replicated actor it
  is not the authority of (only `bNetTemporary` ones and its own); a destroyed mirror leaves `Mirrors`, `ChannelOf` and
  every other map that keeps it before the world frees it (`Forget`, `ForgetDestroyed` before each `CleanupDestroyed`:
  a BW sticky mine torn off and destroyed by its client code crashed the client when its channel closed later).
  `bTearOff` makes a mirror running client code `ROLE_Authority`, detaches it from its channel and calls `TornOff`; it
  goes on as a client-side actor.
- **Weapon switching** from and to mod weapons running their own code (BW's script weapons, UTComp's and 3SPN's NewNet
  stand-ins, IK Storm): the weapon in the hands does the whole change, as in UE2. If that one runs its code, our switch
  sets `Pawn.PendingWeapon` and calls its `PutDown`; its timer calls `Pawn.ChangedWeapon` once it is down, which sends
  `ServerChangedWeapon` and brings the new one up (`FUE2NetScriptHUD::ScriptPutDown`, `ScriptChangedWeapon`). If it is one of
  ours, the play layer counts the time and then lets the script's `ChangedWeapon` run when the new one is a mod's. So
  exactly one `ServerChangedWeapon` goes out. What script chooses by itself (`ClientWeaponSet` on spawn) is followed
  (`GetScriptsChoice`). `BringUpTime` / `PutDownTime` are the mod's (IK Storm: 0.025 s); see "Changing weapons".
- **Unpossessed, not dead** (Freon's frozen body: the server's `Controller.Pawn` is None, the pawn a simulated proxy
  and not torn off): ours lets go of it after a quarter second and the world layer shows it as any other pawn, so
  the server's `ClientSetViewTarget(<our frozen pawn>)` / `ClientSetBehindView(True)` view it from behind (the
  frozen body in its ice, the thaw message, its health counting up), as the 3369 client does. Before, our local pawn
  stayed and the camera sat inside the wall.
- **Third person of a script weapon** (our behind view, a spectator or frozen view of us): the weapon's
  `AttachmentClass` mesh, placement (`RelativeLocation` / `RelativeRotation` / `DrawScale`) and skins in the right hand
  (UE2's `ThirdPersonActor`); other players' attachments without a stock relative (Ballistic Weapons') are drawn
  from their own class defaults too (`UE2NetModWeapons::FindAttachment` against `Engine.WeaponAttachment`).
- **Vehicle weapons running their own code** (the Odin's ion cannon, a MantaMirage's plasma gun): our fire / alt
  fire in the vehicle also calls their `ClientStartFire` / `ClientStopFire` as `ONSVehicle.Fire` does on the driving
  client (`OwnerEffects`: the Odin's charge-up sound, `IonTurretAttachment.PlayChargeUp`, its charge beams
  `FX_Turret_IonCannon_ChargeBeam`); their `FireCountdown` runs down between presses.
- **Vehicle camera**: the seat's own code (`SpecialCalcView`), a mod's too: "What one sees from a seat".
- **Level**: `Level.GRI` is the mirrored GRI and `Level.DefaultGameType` the server's game class (a real client has
  the map's), so `AnnouncerVoice.PrecacheAnnouncements` (in the controller's `PostBeginPlay`, before the GRI arrives)
  finds `Level.GetGameClass()` (it logged "Accessed None" on every join).
- **Mod pickups' PrePivot**: a mod pickup in place of a stock one draws its item at `-PrePivot` against the stock
  pickup's (Ballistic Weapons' `AP_6Magnum` 70 UU, `AP_MRS138Box` 32 UU); placed and mutator pickups (drawn as their
  static mesh) already used it.
- **Dying mod pawns** (UTComp's `UTComp_xPawn`, Freon's pawns): a torn-off pawn's mirror goes on running its code
  (`TornOff`, `PlayDying`: its sounds and effects), but its body is our native pawn's (ragdoll, gibs, the death
  camera's corpse): it is not drawn again as a client-side actor from its own mesh. It was, unanimated, so every
  dead player stood in the reference pose next to its ragdoll or where its gibs flew (and our own death showed it
  as a dark shape at the camera). `Actor.BoneRefresh` (xPawn.AssignInitialPose) is a no-op.
- **`PlayerController.PlayBeepSound`** (the HUD's chat beep, `MenuSounds.selectJ`, `HUD.bMessageBeep`) plays as on a 3369
  client.
- **Whom a player looks like** is settled once for each life, with the name the player's record has then
  (`xPawn.PostNetReceive`, `AUE2NetPawn::SetCharacter`); a character chosen meanwhile shows after the next start.
- **Spawning players**: a pawn whose PRI has not named its character yet is not drawn until its model is applied
  (at most a second, then the stock pick), and the model's skins and team colours are applied with the mesh, not
  on the next tick (a frame of the converted mesh's own, untextured materials). Our own corpse is drawn as before.
- **Shadows**: a pawn's code does not spawn its `ShadowProjector` (`bPlayerShadows` / `bShadowCast` off in the mirror):
  our renderer casts the shadows. UTComp's pawns made one per spawn ("InitShadow: Failed to allocate texture", 75 in
  two minutes), which stayed in the mirror.
- **Object variables**: `Object.Class` and `Object.Name` hold the object's class and name (`FUSWorld::ConstructObject`):
  `class.default.X = ...` (BW's `InitClientVars`) and `Other.Class == class'X'` work.
- **Sounds**: the first play of each sound by script (`PlaySound` / `PlayOwnedSound`) is logged (`UScript: <actor> plays
  <sound>`); announcements of a message class come from `AnnouncerSounds[Switch]` or `MessageAnnouncements[Switch]`
  (`ONSOnslaughtMessage`: "Red PowerCore vulnerable") and are logged as `announcer <name>`.
- **Mod weapons' HUD ammo**: a mod weapon class overriding `GetAmmoCount` / `GetHUDAmmoText` gives our HUD's ammo
  number (BW: the magazine) and a small line with its text (BW: the reserve).
- **Mod weapons without a stock relative** (Ballistic Weapons: `Net/UE2NetScriptWeapon.h`, `AWeap_UE2Script`): our
  player holds an actor that shows the mod's weapon (its first-person mesh, skins and placement from the class
  defaults, against `Engine.Weapon`'s; its icon on the weapon bar under its `InventoryGroup`) while the mirror runs the
  weapon itself: equipping calls `BringUp` / `PutDown`, fire presses `ClientStartFire` / `ClientStopFire` (which call the
  server through the bridge above), and each frame `WeaponTick` and the fire modes as UE2's native weapon code runs them
  on the owning client (`ModeTick`, the fire mode's own timer, while `WS_ReadyToFire` the shots: `ModeDoFire` each time
  `NextFireTime` passes, `bWaitForRelease` once per press, `bFireOnRelease` modes `ModeHoldFire` then fire on release).
  The weapon in our hands is the one ticked, whichever way it came up (the server's `ClientWeaponSet` brings it up
  through its own code). The animations the script plays on the weapon play on our view model (and `AnimEnd(0)` goes
  back when one ends; one our view model cannot play ends after half a second, or script waiting for it, BW's cocking
  and reloads, would wait forever; `HasAnim` answers from the converted animation set), its ammo is our HUD's (see
  "Mod weapons' HUD ammo"), and what its
  fire modes attach to the weapon (`FlashEmitter` on `tip`) is drawn on the first-person view model. `Pawn.IsLocallyControlled`
  holds for our pawn (its controller's `Player` is a `Viewport`).
- **First-person meshes**: Ballistic Weapons' (`BallisticAnims2.X3`, `Katana`, `MRT6Shotgun`, `M290Shotgun`,
  `M763Shotgun`, `A909Blades` ...) ship without their base mesh, with LODs that mix packed soft-skinned sections
  (`SkinningData`) and rigid ones (a vertex stream on one bone each). The converter decoded only LODs with soft
  sections alone; it now decodes the soft part (the LOD's first points) and adds the rigid sections
  (`AppendRigidStream`). Script packages' assets are exported again once (`ScriptAssetsVersion` 3).
- **Mod fire timing for stand-ins**: for a mod weapon our stand-in plays (it has a stock relative), its fire modes run
  alongside ours (`ModeTick` each frame with `bIsFiring` as held, `ModeDoFire` for each shot ours plays) and their
  `FireRate` after that is our stand-in's refire time (a spin-up, ProSniperFire's rate set in `ModeDoFire`).
- **Emitters script changes while they play** (the Odin's charge beams: `IonTurretAttachment.UpdateChargeBeam`): a
  client-side `Emitter` gets its own copies of its `ParticleEmitters` (the class defaults hold shared shells), and each
  frame their `StartSizeRange`, `StartLocationOffset`, `BeamDistanceRange`, `Opacity`, `ParticlesPerSecond` and
  `Disabled` go to our emitter when script changed them.
- **Console**: `ModExec <command> [args]` runs an exec function of the mod's code (our controller, pawn or weapon in the
  mirror, as UE2's console does: a weapon's reload or special bind); `Mutate <text>` is UT2004's (the controller's
  `Mutate` exec, else `ServerMutate`).
- **Saved settings**: `SaveConfig` / `StaticSaveConfig` write the object's config values to OpenUT2k4's own per-user
  ini (`<Saved>/UE2Config/User.ini`, UT2004's section names), which config reads look at before the player's UT2004 ini
  files; the UT2004 install is never written.
- **Menus**: see "Mod menus" below.
- **Pawns' skins**: what a pawn's client code sets as `Skins` is shown on our pawn (bright skins, team skins, ice), full
  bright with `bUnlit`, and so is its `OverlayMaterial`. Materials that script makes while the game runs (`new
  class'Combiner'`, UTComp's and 3SPN's skins) are calculated by the same compiler as a map's
  (`FArenaMaterialProgram`): `FUE2NetScriptVisuals::GetMaterialPath` gives each content a name of its own
  (`MadeByScript.Combiner7`; the log says what it is made of). A material whose numbers script changes in every frame would make
  a new one each time. Of a `Combiner` that is a skin by itself, UT2004 lights only what it draws first: a `Combiner` among its two
  materials, else a constant colour, else `Material1`. The rest is added or multiplied as it is. So the colour of a bright
  skin gets brighter in the light, and the texture under it doesn't (`FArenaMaterialProgram`, measured on a board of all kinds).
- **Pickup bases** that the server hides as soon as we join (3SPN's `ClientKillBases`) are not shown, nor their sparks. Hidden
  later (IK_STORM_V4b's `BeginPlay`), only the sparks go: a level that is running goes on showing what is static, as the
  original does.
- **Detail**: `Level.DetailMode` is "Effects Detail" of our settings (0 Low, 1 High, 2 Super high), not what the map was saved with.
- **Net speed**: `netspeed <n>` and `PlayerController.SetNetSpeed` tell the server, from 1801 to 100000.
- **Weapons**: for the local player's mod weapons (they play as our stand-in), the fire modes' `FlashEmitterClass`
  (the mod's muzzle flash on the barrel) and `SelectSound`; other players' mod weapon attachments run their own
  `ThirdPersonEffects` (muzzle flashes, tracers, shell and hit effects: Ballistic Weapons' `TraceEmitter`s).
- Results (local 3369.3 servers): ONS-Tek-)o(-Randomizer-V13 with 10 bots, 240 s: 413 replicated mod actors started,
  701 client-side actors spawned, 0 stopped, about 16 ms of script per second; the Odin's ion cannon spawned by
  `OdinIonTurret.PostNetBeginPlay` on its gun's `PlasmaGunBarrel` (the stand-in retired). DM-Rankin with AK47Bin2L and
  3 bots: the AK47's own muzzle flash (`AK47BinPMuzFlash`, mesh particles) on our first-person barrel, the bots'
  projectiles' smoke rings. Freon (WS3SPN_V30): 73 messages fed to `Freon_HUD` in 110 s, the frozen look and thaw
  unchanged. Ballistic Weapons V25 with 3 bots: the bots' tracers and impacts (`TraceEmitter_*`, `BG_ShellHit`).
- Statistics: `-UE2ScriptHUDLog` logs frames, average time and tokens, mirrored actors and resources every 5 s; the
  summary line `UE2NetScriptHUD summary` is logged when the connection ends.

Results (local 3369.3 servers, client at 1280x720):

| Server | Drawn by the script VM | Cost |
|---|---|---|
| WS3SPN_V6 TAM + WSUTComp_V6 (DM-Rankin, DM-TrainingDay, 4 bots) | `TAM_HUD` (timer, team scores with team symbols, adrenaline, health / shield, weapon bar with ammo bars, ammo with icon, the weapon's custom crosshair, spectator bar) and `TAM_Scoreboard` (header with score limit / stats / server skill / date, both teams with NOT RDY, ranks and the TAM logo, elapsed and round time) | 0.1 - 0.25 ms, 2000 - 4000 tokens per frame |
| WSUTComp_V6 on stock TDM | `UTComp_HudCTeamDeathmatch`, `UTComp_ScoreBoard` (UTComp logo, per player ping / PL / time, location names), the team overlay interaction runs | 0.2 - 0.3 ms, about 5000 tokens |
| Replica of a popular Vehicle CTF server (stock VCTF HUD, RezQ scoreboard, 16 bots) | `RZQ_ScoreBoardTeamDeathMatch` (per player stats, denied / flag kills, location names, times) | 1.3 ms per scoreboard frame |
| Stock TDM | `HudCTeamDeathMatch` / `ScoreBoardTeamDeathMatch` | 0.12 ms |

Compared with the OldUnreal 3374 client on the same TAM server (screenshots of the other test round): HUD layout,
widget sizes, scoreboard layout, fonts, date line and team scores match, and so do the HUDs of all nine kinds of game that UT2004
has (test rig: `hmset.sh`).

### Mod menus

A mod's in-game menus (UTComp's settings menu, WSUTComp's, a mod's voting or configuration pages: GUI2K4 / XInterface
`GUIPage` classes) run as the mod's own UnrealScript. In UE2 the menu system is half script, half C++: the script half
runs in the VM unchanged (`GUIController.OpenMenu` / `ReplaceMenu` / `CloseMenu` / `CreateMenu`, the styles registry,
focus, every widget's `InitComponent`, value and key handling, the mod's pages and delegates); the C++ half is ours
(`UScript/UScriptGUI.h/.cpp`, `Net/UE2NetModMenus.h/.cpp`):

- **Controller**: the mirror's viewport gets a `GUI2K4.UT2K4GUIController` (UT2004.ini's `GUIController`) as
  `Player.GUIController`, with its 60 styles (`STY2*`) and 11 fonts; `PlayerController.ClientOpenMenu` /
  `ClientReplaceMenu` / `ClientCloseMenu` (from the server, or the mod's own exec function: UTComp's `MyMenu`) open
  pages through it. `GetMainMenuClass` is empty and `MainNotWanted` set: closing the last page never opens UT2004's
  main menu. xVoting's pages stay ours (`UE2NetMapVote`, the mid-game menu's Map Voting tab): xVoting's
  `VotingReplicationInfo` is answered natively and none of its script runs, so the runner does not take it over; a
  script map vote of another mod (UT2Vote, UTComp's voting pages) runs like any other page.
- **Instancing**: GUI classes are `instanced` in UE2: an object made with `new` gets its own copies of the component
  subobjects (`Begin Object` in defaultproperties, loaded from the template exports), recursively, with delegates bound to
  the copy or to the object that owns it. Delegate defaults are read from packages now (`__OnClick__Delegate`, the class
  or a subobject as object); `FUSWorld::ConstructObject` binds the ones naming the class to the instance.
- **Natives**: `GUIComponent` (`ActualLeft / Top / Width / Height`, `Relative*`, `SetTimer` / `KillTimer`,
  `PlayerOwner`, `AutoPosition` / `AutoPositionOn`, `UpdateOffset`, `GetMenuPath`, `SpecialHit`), `GUIMultiComponent`
  (`InitializeControls`: the `automated` components, single, static arrays and dynamic arrays, in RenderWeight order;
  `RemapComponents`; `FindComponentIndex`), `GUIController` (`GetStyle` with AlternateKeyName, `GetMenuFont`,
  `GetCurrentRes`; the designer, profiles, demo and OGG lists are stubs), `GUIStyles` (`Draw`, `DrawText`, `TextSize`
  with their `OnDraw` / `OnDrawText` delegates), `GUIList.SortList`, `GUIMultiColumnList` (sort data, `GetListIndex`),
  `GUIToolTip.SetTip`, `GUIController.PlayInterfaceSound`, `GUIFont.GetFont` and `GetFontB`
  (one font per screen: steps at 600, 768, 960 and 1200 lines; the width counts only where no height was ever given).
- **Positions** (measured): values in (-2, 2) are relative unless `bNeverScale`: a size to the owner's with `bScaleToParent`, a place to the
  owner's box with `bBoundToParent`, else to the screen. `bStandardized`: the height is `StandardHeight` of the screen's; `ScalingType` / `BoundingType` per axis. `ClientBounds` are
  the bounds less the style's `BorderOffsets`. The screen is the whole canvas (UE2 stretched its 4:3 menus too).
- **Layout UE2 did in C++** (each frame, before drawing): menu options (caption and control by `CaptionWidth`,
  `ComponentWidth`, `bSquare`, `bFlipped`, `ComponentJustification`, `bVerticalLayout`), combo boxes (edit, button, the
  list below or above), list boxes (list, scroll bar when needed, multi-column header), scroll bars (buttons, zone, grip
  from `GripPos` / items per page), numeric edits (edit and spinner), tab controls (buttons in rows as wide as their
  captions, `bFillSpace`, docked panels, a pending tab made active; a docked panel without a height of its own, BW's
  config tabs, fills to the bottom as `bFillHeight` does), title bars (`GUITitleBar` / `GUIHeader`: `bUseTextHeight`
  sizes it to its caption, its `DockedTabs` sit under it by `DockAlign`; drawn with its style and caption), lists (`ItemHeight`, `ItemsPerPage`), scroll text
  (word wrap into `StringElements`), the slider's knob width.
- **Drawing** (the canvas backend of the mod HUDs): page backgrounds and the darkening under a popup page, labels
  (style or font, colours, shadow, multi-line), images (all `ISTY_` styles, sub-images, drop shadows), buttons, graphic
  and check box buttons (`CheckedOverlay`), edit boxes (masked text, caret, selection, scrolling), sliders (bar, fill,
  knob, caption), lists (rows, selection, sections, hot tracking, `OnDrawItem`), multi-column lists and headers, scroll
  text (teletype), tab buttons, section backgrounds, scroll zones; the `OnPreDraw` / `OnDraw` / `OnRender` /
  `OnRendered` delegates around each component; an open combo list drawn over the page; UT2004's mouse cursor.
- **Input** (`Net/UE2NetModMenus`): while a page is open, an input pre-processor gives it the mouse buttons, the wheel and
  the keys as UE2 `EInputKey` / `EInputAction` and typed characters as `KeyType`; the console key stays ours; the
  cursor position comes from our controller each frame; our pawn's fire is released. Routing as UE2's controller:
  hover (`MSAT_Watched`), press (focus, `MSAT_Pressed`, `OnMousePressed`), release (`OnMouseRelease`, `OnClick` /
  `OnDblClick`, `bRequireReleaseClick`, `bIgnoreNextRelease`), held repeat buttons, captured moves
  (`OnCapturedMouseMove`: sliders), right click, clicks on the page background (`OnInvalidate`: open combo lists
  close), `OnKeyEvent` / `OnKeyType` up the focus chain, Tab / Up / Down move the focus, Escape closes the top page.
  Tool tips: the hovered control's `GUIToolTip` text (or its `Hint`, a menu option's for its label and control) once
  the mouse rests on it 0.6 s, under the cursor in the `MouseOver` style. Interface sounds: a click plays the
  component's `OnClickSound` and hovering one with `bMouseOverSound` the hover sound, the controller's `ClickSound`,
  `EditSound` ... (`2K4MenuSounds`), as `PlayInterfaceSound` from script does.
  A multi-component taking input (UTComp's empty tab control over its button row) is hit only where none of its or its
  siblings' parts is.
- **Opening a menu**: the mod's own way (UTComp: `mymenu`, F5 once bound). A console command we do not know runs an
  exec function of a mod's class (`mymenu` in the console); `ModBind <key> <command>` binds a key (`ModBind F5 mymenu`),
  and a mod's own `ConsoleCommand("set input F5 MyMenu")` does the same. The binds are kept in our per-user ini
  (`[OpenUT2k4.ModBinds]`) and run only while playing on a UT2004 server, not while typing or in our menus.
- **ConsoleCommand from script** supports `set input`, `set` / `get <class> <property>` (class defaults),
  `mutate`, `say` / `teamsay`, `getcurrentres` and `isfullscreen`. Bare `FixedFPS` resumes real-time simulation
  for the session. `Obj Garbage` requests collection at the next script cleanup. `Obj Linkers` lists the VM's active
  packages and loader statistics. `DIR` accepts a basename pattern in the virtual game directories and mounted cache.
  Both queries use game filenames and keep host paths private. Other commands can run a mod exec function.
- **The controller's info actors** can be found by the mod's `PlayerTick`. When a controller property of a mod's
  `ReplicationInfo` subclass is still empty, the mirror looks for an actor linked from our PRI
  (`CustomReplicationInfo` chain), owned by us, or the only instance of its class.
- Settings: what the pages save (`SaveConfig`) goes to our per-user ini (see "Mods' client code"), as before.
- Not done: context menus, drag and drop between lists, animations (`Animate` / `Resize`), the 3D previews of the pages (`SpinnyWeap` actors: UTComp's skin / model preview),
  `GUIController.GetMapList` / `GetWeaponList` (empty: UE2 fills them from the install's .ucl files, which a
  download-only client has none of for a mod), a button for the mods' menus in our own mid-game menu.
- **Multi-column lists**: `AddedItem` / `RemovedItem` count `ItemCount` (MapVoteMultiColumnList fills itself through
  them), `InitializeColumns` sets `ColumnWidths` from `InitColumnPerc` while `bInit` and when the list's width changes,
  the sort keys come from the `GetSortString` delegate or the list class's own function of that name (an unbound
  delegate calls it), a click on a header column makes it the `SortColumn` (descending first, so the list's
  `OnSortChanged` flips it to ascending) or flips the order, and hovering a column shows its `ColumnHeadingHints`.
- **`RelativeLeft / Top / Width / Height`** keep a value that is already relative ((-2, 2)): FloatingWindow's
  `SetDefaultPosition` passes its `DefaultWidth=0.8` through them (xVoting's map voting window was a pixel wide).
- **The console** (`Player.Console`): the viewport has one as in UE2, the class UT2004.ini names (`[Engine.Engine]
  Console`, `XInterface.ExtendedConsole`), added through `InteractionMaster.AddInteraction` as a global interaction
  with its `ViewportOwner`, and ticked before the local interactions; its keys, messages and drawing stay ours.
  UT2Vote's map vote page (`UT2VoteMenuMap`, opened by the server's `ClientOpenMenu` at the end of a match) closes the
  typing line through it (`TypingClose`, `ConsoleClose`) and sends its vote and close commands with
  `Console.DelayedConsoleCommand`, which `Console.Tick` runs through the controller's `ConsoleCommand` ("mutate
  <code>UT2VOTE=<map>"). Without it, its `HandleParameters`, `OnClickSubmit` and `OnClose` stopped on "Accessed
  None" and no vote reached the server. `Interaction.ConsoleCommand` (a mod interaction's command) works like the
  controller's. Captions in the log and the test hooks are shown without their colour codes.
- **`SetOwner`** calls the old owner's `LostChild` and the new one's `GainedChild` (UE2's `AActor::SetOwner`):
  `PlayerController.GainedChild` links its `VoteReplicationInfo`.
- Test hook `-UE2ScriptVoting` (development builds): xVoting's `VotingReplicationInfo` runs its client code in the
  mirror too (its calls to the server dropped, our native map vote answers it), so `ModMenuOpen xVoting.MapVotingPage`
  opens the stock script page with the server's maps and game types.
- Off with `-UE2ScriptMenus=0`. Test hooks (development builds): `ModMenuOpen <class>`, `ModMenuDump` (the top page's
  components with captions, values, states and bounds), `ModMenuClick <name or caption>`, `ModMenuKey <EInputKey>`,
  `ModMenuType <text>`, `ModMenuClose`, `ModDisasm <class> <function>`, `ModRef <hex>`, `arena.ModPCProp <property>`;
  `-UE2NetPlayScript` takes `exec=<command>` steps (`+` for spaces).

Results (local 3369.3 server, DM-Rankin, utcompv17a, 1 bot, client at 1024x768):

- `mymenu` (console, script step and F5 after `ModBind F5 mymenu`, pressed through the X server) opens
  `UTComp_Menu_OpenedMenu`: logo, server settings, Ready / Not Ready, the eight page buttons; every page opens
  (Skins/Models, Colored Names, Team Overlay, Crosshairs, Hitsounds, Voting, Auto Demo/SS, Misc).
- Real mouse and keyboard (xdotool on the test's own Xvfb display): clicking Misc, then the "Use UTComp enhanced
  scoreboard" check box, unchecks it; `UTComp_Settings.bUseDefaultScoreboard=True` is written to
  `<Saved>/UE2Config/User.ini`, and the scoreboard shown after it is UTComp's default style one instead of its enhanced
  one (screenshots before / after). A Team Overlay slider dragged from 0.003 to 0.41; a combo box list opened and an
  item picked; "Automatically record a demo" checked, which enables the demo mask box; typing `-x9X` at its end (End,
  characters, Shift) saved `demorecordingmask=%d-(%t)-%m-%p-x9X`. Escape closes the page.
- WSUTComp_V30 on DM: its OpenedMenu and Extra, HUD, Team Overlay, Skins/Models and Misc pages open and draw with its
  own styles.
- Cost: the GUI controller is made in about 18 ms when joining.
- Server-sent menus: Ballistic Weapons' `Mut_Loadout` answers "Mutate Loadout" with `ClientOpenMenu`, which opens
  `BallisticLoadOutMenu` (the weapon slots with their pictures, Done / Stats / Cancel).
- Tab controls: `BallisticConfigMenu` (seven tabs in two rows under its `GUIHeader`, which shows "Ballistic Settings |
  Preferences"): its panels were 0 pixels high (no height of their own) and are now docked to the bottom; clicking
  Preferences and Loadout shows their check boxes, sliders, combo boxes, check lists and buttons. WS3SPN_V30's
  `Menu_Menu3SPN` (`Menu3SPN`, through `ModExec`): its title bar, Info / Settings / Ranks tabs; Ranks shows the legend
  with its scroll bar.
- Long lists: UT2Vote61's mutator page, 18 items: wheel, scroll buttons and End move the grip and the selection.
- Multi-column list with data (`-UE2ScriptVoting`, xVoting map voting on a DM server): `xVoting.MapVotingPage` with
  its 46 DM maps under Map Name / Played / Seq headers; clicking the Map Name header twice sorts descending, then
  ascending (screenshots).
- Tool tips: hovering BW's Preferences tab button shows its hint under the cursor; menu sounds
  (`2K4MenuSounds.Generic.msfxMouseOver`, `msfxEdit`) logged on hover and click.

### Downloads

`Net/UE2NetDownload.h/.cpp` (`FUE2NetDownloader`). The pass runs between `WELCOME` and `JOIN`, while the connection
keeps ticking: keep-alives and acks go out, and the server waits for `JOIN`.

1. **Stock packages are never downloaded.** `UE2NetDownload::GetStockPackageNames` builds the list of UT2004's own
   packages for each join. The log says which rule was used.
   - **The installer's manifest**: the install's `System/Manifest.ini`, plus any other `System` ini with a `[Setup]`
     section, `MasterProduct=UT2004` and `File=` lines. Its `File=Folder\Name.ext` lines are the files UT2004's
     installer put there. The user's retail install lists 1465 files, 831 of them packages, including the Bonus Pack
     and ECE (`DM-BP2-Calandras`, `ONSTorlanREDONE`). Mods the player copied into the UT2004 folder (UCMP, CBP maps,
     UTComp...) are not in it.
   - **Fallback, only without a manifest** (no install found, or none written): the install's package folders, and
     what the content cache was converted from (its asset folders, `scripts/System`, `scripts/Maps`). The custom
     content and net cache conversions are left out (their `state.json`).
   - A mod in the UT2004 folder whose GUID differs from the server's is downloaded like any other package. The
     downloaded `.u` is opened in the script runtime right away, so the runtime uses it rather than the same-named
     file in the install.
   Servers flag stock resource packages as downloadable, and a 3374 server offers them over the file channel, but
   refuses each request.
   - A stock package without a local file of the same GUID is `SKIP`ped and reported once in the log. A non-blocking
     notice, `UE2NetDownload::GetJoinNotice()`, also appears in the connecting status and the spectator bar: "N UT2004
     packages missing or another version (install not found or mismatch)". The HUD draws it above the spectator
     bar, on a dark band (`ArenaHUDUT.cpp`).
   - A stock **code** package found locally with another GUID cancels the join: "Version mismatch: the server's X is
     another version than your UT2004 install's". Its classes would not decode, and UT2004 refuses such servers too.
   - Live, before this rule: a 3374 ONS server joined without the install path got 137 stock packages (283 MB) queued.
     The join never reached `JOIN`.
2. **What is downloaded**: other USES entries without a local file of the same GUID. The package's `FLAGS` must have
   `PKG_AllowDownload` (0x1), its `FNAME` must be a safe file name (below), and `SIZE` must be within
   `UE2NetDownload::MaxPackageBytes` (512 MB). A local file of the same name but another GUID counts as missing, as in
   UT2004: the server's version goes to the net cache, and the install is never touched.
3. **Methods**, in the order of the server's `DLMGR` lines:
   - `DLMGR CLASS=IpDrv.HTTPDownload PARAMS=<RedirectToURL> COMPRESSION=<UseCompression>`. The server sends it only
     when its `[IpDrv.HTTPDownload] RedirectToURL` is set. The client GETs `<URL>/<FNAME>.uz2`, or `<URL>/<FNAME>`
     without compression, with the engine's HTTP module. Only `http://` and `https://` URLs are used. The response is
     capped only by the 1 GB sanity limit (`MaxPackageBytes`); UT2004 has no limit, and maps of 30 to 150 MB are
     common. Before unpacking, the uz2 chunk headers' declared sizes are added up and checked against the cap. A
     redirect copy is judged by its **GUID**: with the server's GUID but another size it is used with a warning
     (UT2004 compares GUIDs only); with another GUID it is a stale version on the redirect, rejected, and the file
     channel is tried. ProTheory's redirect holds such a stale `DM-Rankin-NE2` (31.7 MB, another GUID than the
     server's 25.9 MB map).
   - `DLMGR CLASS=Engine.ChannelDownload PARAMS=Enabled COMPRESSION=0`: the file channel. It is used when there is no
     redirect, or the redirect fails (HTTP error, wrong size or GUID, no answer, a stall).
   - **A dead redirect.** A redirect that sends neither a status line nor data within 10 s, that cannot be reached at
     all, or that stops sending for 20 s is given up for the rest of the pass, as UT2004 does: every following file
     goes straight to the file channel instead of waiting on the redirect again. An HTTP error (404) only moves that
     one file to the channel. The status says so ("redirect not answering: using the server (slower)").
   - **Failing fast.** A file request must get an answer (data or a refusal) within 10 s. After 3 requests in a row
     without any answer, the file channel is given up for this join. A stall during a transfer ends it after 30 s.
     The whole pass has a time limit: 30 min, or `-UE2NetDownloadTimeLimit=<s>`. Live servers cap the file channel
     at 10 to 20 KB/s, so a 25 MB map takes about 20 minutes over it, as it does in UT2004. After 15 s of file
     channel transfer, the channel's own measured rate projects the time still needed over the channel: the current
     file, plus the following files when there is no redirect (with a redirect they try it first). A pass that cannot
     make it cancels the join at once with "Join cancelled: downloading the server's packages would take too long
     (X MB left over the file channel at Y KB/s, limit Z min; ...)". The join does not go on after a cancel.
     Redirect bytes never enter the channel rate; before this fix a failed redirect download inflated it (ProTheory
     showed "129 KB/s" when the channel ran at 21 KB/s). During channel downloads the status shows the rate and the
     time left ("21 KB/s, about 17:30 left").
   - A package that cannot be downloaded either way is `SKIP`ped at `JOIN`, as before.
   - **Progress and Cancel.** The download band shows the file (N of M, MB, speed and time left), the total MB of the
     pass and any note, a progress bar and a CANCEL button that leaves the server. The menu draws it on every page,
     not only in the server browser, and the page under it does not take the band's clicks.
   - **UE1 style packages** (version < 68, UT99-era sounds and textures such as `AmbOutside.uax`) have no GUID in
     the summary: UE2 takes the last entry of the heritage table (`HeritageCount` at 36, `HeritageOffset` at 40), and
     so do the package reader (`UE2ReadPackageHeader`, also for the net cache and local matching) and the converter.
     Before, these read as GUID 0, so a correct redirect copy was rejected as "another version".
4. **The file channel**, worked out from the 3369 server (stripped binary: confirmed by traffic and results):
   - Request: the client opens a new channel of type 3 with a reliable `bOpen` bunch. Its data is the package GUID
     as four little-endian DWORDs (16 bytes), the same layout as `UChannelDownload::ReceiveFile` in UE1 / UE2.
   - Reply: the file's raw bytes, uncompressed, in reliable bunches on that channel. The last bunch has `bClose`.
   - Refusal: a `bClose` bunch without data. The server answers this way when its `[IpDrv.TcpNetDriver]
     AllowDownloads` is `False`. It still announces `ChannelDownload ... PARAMS=Enabled` then. It also refuses
     GUIDs that are not in the connection's package map.
   - **Each request uses a new channel index.** The server keeps a closed channel until our ack of its close
     arrives, and silently drops an open bunch for that index meanwhile. That was seen as a 30 s stall when a request
     reused the index right after a refusal. On the live 3374 server, a build without this fix got refusals and
     30 s timeouts in strict alternation.
   - Speed: the server sends at the connection's net speed. `NETSPEED` is clamped by the server's
     `MaxInternetClientRate` (10000 by default, even for 127.0.0.1), so a stock server sends about 9 KB/s, whatever
     the client asks for. That is why real servers use redirects. During channel downloads the client asks for
     `NETSPEED 1000000`, then goes back to its setting. With `MaxInternetClientRate=1000000` on the test server, 49.5 MB
     took 56 s. A real client sends its configured net speed (default 20000 in 3374, 10000 in 3369); asking for more is the best a client
     can do, and the server's limit is final.
5. **`.uz2`** (the output of `ucc compress`, which also runs on the native Linux server): no header, just a series of
   chunks. Each chunk is an `int32` compressed size, an `int32` uncompressed size (32768 except for the last one),
   then a zlib stream (with the zlib header) of that chunk. Unpacked with `FCompression::UncompressMemory(NAME_Zlib)`.
   Checked against `ucc compress` output: 523 chunks for a 17 MB map, byte-identical after unpacking.
6. **Checks** before a file is kept:
   - the unpacked size equals the USES `SIZE`;
   - the header is an Unreal package with the USES GUID;
   - it has at least the server's number of generations.
   The file is written to `<name>.part` first, then renamed.
7. **Net cache** (per user: `<user data>/NetCache`, or `-UE2NetCache=<dir>`), indexed by GUID:
   - `scripts/<GUID>/<Package>.u`: code packages;
   - `packages/<GUID>/<Package>.<ext>`: maps (`.ut2`) and resources (`.utx .usx .ukx .uax`);
   - `index.json`: GUID to name, file, size, generations, and the download and last-use times.
   Several versions of a package (from different servers) live side by side. There is no size limit or eviction yet.
8. **Use**:
   - After the downloads the package map matches again: entries found by GUID in the net cache count as local, so
     `HAVE` / `SKIP` and the object numbering include them.
   - Downloaded `.u` files are added to the UnrealScript runtime (`FUSRuntime::AddPackageFiles`), and so are the net
     cache's `.u` files of this server when nothing had to be downloaded: the runtime resolves imports between mods by
     package name (WS3SPN's `Misc_Player` extends WSUTComp's `BS_xPlayer`), and a class whose super class does not
     resolve gets a short replicated field table, so its function calls decode as other functions. Mod classes then
     decode through the existing loader, metadata only: no downloaded script is run, and no native code is ever
     loaded.
   - Maps and resources are converted into the content cache by the custom content converter, on a worker thread:
     `ArenaConvUserContent::Run` with `StateDirName="netcache"`, so its state is `<content cache>/netcache/state.json`,
     separate from the custom content folder's. Its inputs:
     - `Files`: every package in the net cache, one version per name. This server's versions come first, then the
       most recently used.
     - `ReferencePackages`: the custom content folder's packages, which are found but never converted or removed here.
     - `bMaintenance=false`.
     The conversion is incremental (MD5 per file): rejoining converts nothing. A map converted with errors by an older
     converter revision is converted again once (`ArenaConvUserContent::ErrorRetryVersion`, the record's
     `error_retry`): DM-Big_City-Final-(Eisbaer) lost a static mesh whose `Materials` array is stored with a size 90
     bytes short (the converter now reads a struct array element by element up to the object's end, as UE2 does). A
     package with the name of a stock one is never converted over it (the converter's shadowing rule).
   - Then `ArenaRuntimeContent::ResetCacheIndex` and `AArenaLevelBuilder::RefreshImportedLayouts` run, and the
     server's map loads like any converted map.
9. **Progress**:
   - `ArenaNet::GetJoinProgress` gives the text and fraction, for example
     "Downloading DM-CBP2-Griffin.ut2 (1 of 3): 4.1 / 28.8 MB" or "Converting downloaded content: ...".
   - The server browser draws it as a band with a bar over the list. Its status line and
     `ArenaNet::GetConnectionStatus()` show the same text.
10. **Safety**:
   - Only package extensions are accepted (`.u .ut2 .utx .usx .ukx .uax`), never `.so` / `.dll` (UT2004 never
     downloads native code either).
   - `FNAME` must be exactly `<PKG>.<ext>`. Only letters, digits and `- _ . [ ] ( ) ! + ~ =` are allowed: no `/`,
     `\`, `:`, leading dot or `..`.
   - The destination folder is the GUID's own folder, checked to be inside the net cache.
   - Sizes are capped, and redirect URLs must be http(s).
   - `-UE2NetDownloadSelfTest` checks these rules and the `.uz2` decoder (24 checks).

## Step 3: the server's game state in our world

`FUE2NetWorld` (`Net/UE2NetWorld.h`) is created when our copy of the map has loaded and JOIN goes out, and gets the
connection's `OnActorOpened / OnActorUpdated / OnActorClosed / OnFunctionCall`. Values come from the received
properties with the class defaults below them (the UScript loader's default objects: `DefaultText`); the server's
roles are used as they come (the client's: see "Notes for step 3"). Actors are classified by their class chain:

| UE2 class (chain) | Ours |
|---|---|
| `PlayerReplicationInfo` | an `AArenaPlayerState` (name, score, deaths, team, bot, spectator, out of lives, ping): the HUD, scoreboard and spectator bar use it. Our own PRI (the PlayerController's `PlayerReplicationInfo`) is the local spectator's player state |
| `GameReplicationInfo` | `AArenaGameState`: goal score, time limit, remaining time (counted down locally between `RemainingMinute` updates like UE2's `GRI.Timer`), match phase (`bMatchHasBegun`, `Winner`, `ClientGameEnded`), winner |
| `TeamInfo` | `AArenaGameState::TeamScores`; the team index of PRIs, flags and DOM points |
| `Pawn` (xPawn) | `AUE2NetPawn`: our character body with the player model and skins of the PRI's `CharacterName` (the install's player lists, `System/*.upl`: mesh, `BodySkin`, `FaceSkin`; team skins `<skin>_0 / _1`; the animation set from the cache's mesh record), moved between two words of the server as UT2004's client does it ("Other players" below), turned and bent as `Docs/UE2Look.md` ("How players move") says, crouching by `bIsCrouched` / `CollisionHeight`, `AnimAction` weapon switches, hits from `HitFxTicker` and death on `bTearOff`, both as xPawn's own code shows them (`ProcessHitFX`, `PlayDyingAnimation`, `DoDamageFX`: blood, glows, torn limbs, gibs, the throw with `TearOffMomentum`; next section); the body then lives by the rules of its class (`ArenaCorpse.*`). Camera: "Spectators" below |
| `WeaponAttachment` | the third-person weapon of its `Instigator` (attachment class -> our weapon art), fire animation, flash, smoke and light on `FlashCount` (`ThirdPersonEffects`), bullet tracers and what the shot leaves where it ends (`ArenaHits`) from `mHitLocation` / `SpawnHitCount` (assault rifle, minigun; for our own attachment, which gets no `FlashCount`, the hits only: our weapon draws the tracer). A second assault rifle (`AssaultAttachment.bDualGun`, `TwinGun`) goes into the left hand (`AUE2NetPawn::SetNetSecond`) |
| `ShockBeamEffect`, `NewLightningBolt` | the shock / instagib / lightning beams of the packages with their flash, coil and ring (`ArenaBeams.*`, `ArenaWeaponEffects`; our own from our first-person weapon) |
| `ShieldEffect3rd` (RED, BLUE, mods') | the shield about its player (`Instigator`): `UArenaHeldEffects::HoldShield` places it by the player's yaw and `ViewPitch` as UE2's `AimedAttachment` does (`Docs/UE2Look.md`, "Weapon effects"). It is up while not `bHidden`; each `HitCount` after the first shows the hit skin and sparks. Our own shield is `ShieldEffect` before the eyes; a hit on it comes as the RPC `ClientTakeHit` |
| Effects with `bNetTemporary` (`Effects`, `Emitter`, `xEmitter`, `Projector`, `UT2k4Assault*.FX_*`): hits, explosions, blood, the shock combo, the Redeemer's nuke, the flash of a player who appears, teleports or translocates (`NewTransEffect*`, `NewTransDeres*`) | a script actor of the class in the effects world (`FUE2NetWorld::ShowEffect`, `ArenaScriptEffects`) with the replicated place, rotation, `Instigator` and values; its simulated `PostBeginPlay` / `PostNetBeginPlay` do the rest. `ShowEffectByRecipe` is for want of the packages |
| `LinkBeamEffect`, `PainterBeamEffect`, `ONSMineLayerTargetBeamEffect` (other players') | `AUE2NetBeam` from the player's third-person weapon to the replicated `EndEffect` while it exists (the mine laser until `bCancel`); the beams are camera-facing quads of the effect's texture and width (xEmitter beam textures run lengthwise, so `XEffectMat.Ion.painter_beam`'s stripe runs along the beam; an xEmitter beam is 1.5 x `mSizeRange` across, the painter's 12 UU, a BeamEmitter 2 x `StartSizeRange`; an xEmitter beam's colour is `mColorRange` x 2 x 1.8: UE2 adds it to the frame in gamma space, we add it in linear light, which over the mid-tone ground under a painted spot came out about 0.6 as bright as 3369). The painter's beam is dim where it starts, as 3369 draws it (measured against 3369 in the same view: 0.12 as bright at the start, closing on full as 1 - exp(-UU along / 38), from quads along its first 110 UU; `PainterBeamEffect` is the one PT_Beam xEmitter with a non-zero `mAttenKa`, the cause is native). Our own first-person beam starts where `PainterBeamEffect.Tick` puts it: the eye + `CalcDrawOffset` (`PlayerViewOffset` x 0.9 / `DisplayFOV` x 100, Y x Hand) + its `EffectOffset` (-5, 15 x Hand, -7) in the view axes (the pawn's location for the hidden hand); seen from outside, and other players', at the third-person weapon's tip. The painter's brightness and width (`mSizeRange`) follow `TargetState` as `PainterBeamEffect` does (40 aiming, up to 250 once marked; acquired: 250 and widening to 16 UU for its 0.4 s, then the `Cancelled` fade to 40 and 1 UU, since `TargetState` stays acquired on the wire), with its `MarkSound` / `AquiredSound` and its hum (`AmbientSound` TAGFireA, `SoundVolume` 45, `SoundRadius` 120, off once acquired). On a dedicated server the beam is gone 4 game seconds after it came (its xEmitter `mLifeRange`, as measured against 3369; the cause is native) unless a strike ended it first: painting on without a mark then shows no beam, ours included. Ours: our own weapon draws the beam while we hold fire and until our `PainterBeamEffect` closes (released: `TargetState` cancelled, its 0.4 s fade at the last end); our painter takes `TargetState` from it. A strike puts the painter down at once (`ClientSwitchToBestWeapon`: the best other weapon with ammo), so our beam ends there (stock UT2004 would point it at the new weapon's missing `EndEffect`) |
| `ShockCombo` | also takes the place of the shock core's own explosion (the core's close waits 0.1 s for it) |
| `Projectile` | `AUE2NetProjectile` with the mesh or sprite, trail, light and flight sound of its class (`UArenaProjectileLook`), flown along the replicated velocity with gravity when falling, or by its own script when it steers itself (next section). **`bNetTemporary` projectiles** (rockets, flak, link plasma...) are sent once and their channel closes at once: the client flies them itself until they hit something or their `LifeSpan` ends. What happens then (`HitWall`, `ProcessTouch`, `Landed`, `Explode`, `Timer`, `Destroyed`) is the class's own code in the effects world; it also says how they bounce and stick. The others go when their channel closes; if the client's own copy has not hit anything by then, nothing shows that it exploded. (A shock ball now and then ends so at a wall.) `CollisionRadius` and `CollisionHeight` are sent when they change; with `bSwitchToZeroCollision` (shock ball, goop, sticky grenade) the touch of its box makes a projectile a point, which flies on until its exact way hits. A box meets what stops players, a point what stops shots (`ArenaDamage::TraceLevel`): the two may differ. A velocity of 0 does not stop what still falls: it falls on to the floor (the server's places are whole units, so it may start inside of that by a fraction). `TransBeacon` (the translocator's disc) runs its `Timer` every 0.3 s, which shows its sparks once the replicated `Disruption` is above 65 |
| `Pickup` | the map's `AArenaPickup` nearest to the replicated location (pickups are spawned actors in UE2): shown / hidden by `bHidden` (taken / respawned). One that stands for none of the map's (`FUE2NetWorld::FindPickup`), because a mutator has put it there, is drawn and turned by its own script (next section) |
| `Mover` (map actors) | the map's `AArenaMover` of the same export name (`ArenaUE2World::FindActorByName`), moved by `SimInterpolate` (X = 100 * alpha, Y = 100 * rate, Z = 256 * previous key + key) and `RealPosition / RealRotation`. In `?UE2Net=1` worlds every mover is the server's from the start: our pawns standing on it, bumping it, local triggers and encroachment do nothing |
| `CTFFlag` | our `AArenaFlag` of its team: home, carried by the pawn of `HolderPRI` (attached like ours), dropped at its location |
| `xDomPoint` | our `AArenaDOM_ControlPoint` with the same letter: `ControllingTeam`, locked while not `bControllable` |
| `Vehicle` (ONS vehicles, Assault vehicles and turrets) | `AUE2NetVehicle`: the class's own skeletal mesh (`Mesh` default), or its static mesh when drawn as one. When the mesh is one of our vehicle types' (`ArenaArtVehicles.h`: Manta, Scorpion, Goliath, Raptor, Hellbender), our art rig draws it (team skins, wheels spinning with the forward speed and steering from the yaw rate, tank rollers, thruster glows); other classes (Leviathan, SPMA, Paladin, mods ...) get their mesh with `RedSkin` / `BlueSkin`, and their wheels from the class's `SVehicleWheel` subobjects (`BoneName`, `WheelRadius`, `SteerType`; read from the package's saved subobject properties) spin, steer and follow the ground. Wheel suspension is not replicated: every wheel (ours and the rig's) traces the ground under it each frame and moves along the chassis up axis within its travel (60 % of the radius). Moved by the KRigidBody state struct (`ChassisPosition`, `ChassisQuaternion`; `ChassisLinVel` is 10 x the velocity in UU/s, see below), extrapolated and eased; turrets, which only turn, show each told rotation at once. Lit as its class says (`GetLight`), and solid for our pawn ("Vehicles" in step 4). `Driver` rides along (seated, see `ONSWeaponPawn`); `AmbientSound` / `SoundVolume` is the engine loop; `bDestroyAppearance` swaps in the class's `DestroyedVehicleMesh` (still moved by its rigid body), `bDisintegrateVehicle` leaves nothing; explosions (`ExplosionCount`), smoke and fire by `Health` and the burning wreck are the class's own (next section) |
| `ONSWeaponPawn` (gunner seats; `ONSStationaryWeaponPawn` turrets) | the gunner (`Driver`) is seated on its `Gun` of `VehicleBase` when the class draws it (`bDrawDriverInTP`, at `DrivePos` / `DriveRot`), in the model's `Vehicle_Driving` pose (pool models and the 2004 characters' own animation sets); a model without one keeps its idle stance, as UE2 does when `PlayAnim(DriveAnim)` finds nothing. A stationary turret (no `VehicleBase`) is a vehicle of its own: its pawn, which turns with the view, is not seen, its gun stays as it was put up, and the wreck has the pawn's rotation |
| `ONSWeapon` (turrets, gun pods) | its own mesh (class `Mesh`, `RedSkin` / `BlueSkin`) on the vehicle's `AttachmentBone`; `YawBone` / `PitchBone` turn towards the replicated `CurrentHitLocation` (at most a few degrees per frame, like UE2's turret rotation rate), within the class's `PitchUpLimit` / `PitchDownLimit` and `YawStartConstraint` .. `YawEndConstraint` (the Manta's guns: -45 .. 45); a gun whose yaw and pitch bone are the same bone (Manta, Raptor) gets both on it. A gun our rig already draws (same mesh) drives the rig's driver or rear turret instead; a rig gun the rig keeps fixed (the Hellbender's side gun) is replaced by an aimed one. What `FlashCount` and `HitCount` with `LastHitLocation` show is the gun's own code (next section) |
| `GameObjective`: `ONSPowerCore` / `ONSPowerNode` | our `AArenaONS_PowerNode` made from the same map actor (`UE2SourceName`, the export name): `CoreStage` (0 active, 2 constructing, 1 / 4 neutral), `DefenderTeamIndex`, `Health` of `DamageCapacity` (construction progress counts it up), `bUnderAttack` / falling health (the HUD's flashing), `bPoweredByRed` / `bPoweredByBlue` (attackable / buildable). The node's own built / destroyed effects play on the changes; local construction, touch and damage are off (`SetNetState`). The ONS HUD (minimap, links, core health) reads the nodes |
| `GameObjective` (Assault) | our `AArenaAS_Objective` made from the same map actor (all of the server's: in `?UE2Net=1` worlds our rules keep bot-only and unreachable ones). Current, as UT2004 works on them: active (`bActive`, not `bDisabled`) objectives of the highest `DefensePriority` (our stage; several when they share it, e.g. AS-Glacier's two consoles) plus active bonus objectives; completed = `bDisabled`. `DestroyableObjective` `Health` (the map's `DamageCapacity` is not replicated: the full health is the highest reported, or the map's when none was sent), `bIsCritical` / `bIsUnderAttack`. Hold / use progress is not replicated (only `HoldObjective.bIsHeld`; `SavedObjectiveProgress` is the round's saved total): while held, it is counted locally over the objective's time. `ASGameReplicationInfo.ObjectiveProgress` (objectives completed this round) is our stage counter. `ASGameReplicationInfo`: `bTeamZeroIsAttacking` (attacking team), `CurrentRound`, and the time left of the round: `RoundTimeLimit` - (`RoundStartTime` - `RemainingTime`), for `RoundStartTime` is the match's remaining time when the round began; once the round is over the clock stands. Objectives our rules left out (bot-only helpers, unreachable ones) are not shown |
| `xBombFlag` (bombing run ball) | our `AArenaBR_Ball` (`AArenaCarryable::SetNetState`): carried by the `HolderPRI`'s pawn (our local pawn for our own PRI), thrown (falling with a velocity: flown locally between updates, bouncing), dropped, home. Loose, it shows its replicated `StaticMesh` at its `DrawScale` (`E_Pickups.BombBall.FullBomb`, 1.5); carried, our ball model on the carrier. No rules run (no pickups, scoring or returns here). Whoever looks through the carrier's eyes does not see it. `ExplodeNow` of an `xBombDelivery` makes our goal explode Other `GameObject`s: a placeholder with their static mesh |
| Everything else | ignored. Known infrastructure (inventory, squads, emitters, `LevelInfo`...) silently, the rest counted as unknown (mod classes) |

### What shots, wounds and wrecks look like

Of all this a server sends little more than counters; the client's own simulated code makes the picture and the sound of
them. We run that code, from the packages of the install, instead of copying it:

- **In the mirror** ("Mods' client code") run, besides mods' classes, of UT2004's own: the guns of vehicles (`ONSWeapon`:
  `OwnerEffects`, `FlashCount`, `HitCount`: flashes, tracers, beams, what is hit, hums), Assault's turrets, sentinels and
  space fighters with their weapons and attachments (`ASVehicle`; they build themselves of base, swivel and gun), effects
  that last (`FUE2NetWorld::IsLastingEffect`), short ones on something that is drawn there (`HangsOnDrawn`: a space fighter's
  shield), pickups that somebody has dropped or a mutator has put into the level, and the projectiles that steer themselves:
  `SeekingRocketProj`, a `RocketProj` with a `FlockIndex`, `ONSAVRiLRocket`, `ONSAttackCraftMissle`,
  `ONSBomberRocketProjectile`, `ONSDualACRocket`, `PROJ_SpaceFighter_Rocket`, `ONSMineProjectile` (`IsFlownByScript`).
- **In the effects world** (`ArenaScriptEffects.*`; `Docs/UE2Look.md`, "Hits, explosions, marks"), which own games use as
  well, run the ends of the other projectiles, what a shot leaves on walls and bodies, and burning and exploding vehicles.
  For a server's actors only simulated functions run, and `Actor.EffectIsRelevant` decides as on a client: what nobody has
  had in view within the last 3 s, or what lies too far behind the viewer, shows nothing.

What one has to know of the wire for it:

- **Projectiles**: a `SimulatedProxy` gets `Location`, `Rotation` and `Velocity` in its first bunch only (or while
  `bUpdateSimulatedPosition`), a `DumbProxy` always. Of the Scorpion's web only the first plasma ball (`Leader`) and the
  `ProjNumber` of the others say which strands belong together; the client ties them itself.
- **Weapons and beams**: the server sends a weapon's `Owner`, never its `Instigator`. A weapon whose owner is a vehicle is
  not one of ours. The link turret's beam is found by its `Instigator`, begins at `FPVAdjustBeamStart` when we man it
  ourselves, and gets its `EndEffect` from `LinkFire.ModeTick` on our side.
- **Wounds**: `HitFx[8]` is a ring, `HitFxTicker` its newest entry; the client shows all since the last one it has shown
  (`xPawn.ProcessHitFX`). A body is torn only by an entry with `bSever`; so the hits that come with `bTearOff` have to be
  shown before the ragdoll is made of the body. `GetGibClass` is not simulated: a client that has torn the pawn off has
  Role Authority over it and may call it.
- **Dropped weapons** are announced once (`PHYS_Falling`, a velocity). The client lets them fly, spin and lie by itself; after
  some 9 s `ClientTrigger` shows the cloud in which they go.
- **Pickups of the map** have a `NetUpdateFrequency` of 0.1: who joins learns of them within 10 s, not at once.
- **Pawns**: for the others' the struct `PawnPosition` {`Location`, `Rotation`, `Velocity`} is sent while they move; who
  stands still on a base is told with `base` and `Location` alone. Their yaw then stays what it was.
- **Power nodes and cores**: shields, beams, building sparks and sounds follow `CoreStage` (0 active, 1 destroyed, 2 being
  built, 3 reset, 4 neutral, 5 coming back, 255 not in this setup) and the change from the last one.
- **Sounds**: the `Id` of `ClientHearSound` is actor number x 16 + slot x 2 + `bNoOverride`. A sound in a slot ends the
  one the same actor plays in it, unless that one must not be overridden (rules in `ArenaSounds.h`).

### Calls on our PlayerController

`ReceiveLocalizedMessage` (xDeathMessage: the console kill line from the damage type's
`DeathString` / suicide string in the install's `.int` files; FirstBlood, KillingSpree, MultiKill, SpecialKill,
xKillerMessagePlus, xVictimMessage, TimerMessage, StartupMessage: our UT2004 local messages and fonts; CTFMessage:
centre message in the team colour; **every other class** (`ONSOnslaughtMessage`, `ONSVehicleKillMessage`,
`xBombMessage`, Assault and mod messages, `GameMessage`): the class's static `GetString` is run by the UScript VM with
the received switch, transient script stand-ins for the related PRIs (their `PlayerName`, `PlayerID`, `Team`) and the
optional object (a team, a PRI, or a static object / class), and shown with the class's own look: `GetColor`,
`GetFontSize`, `GetLifeTime` per switch where the class has them, else its `DrawColor`, `FontSize`, `Lifetime`, plus
`PosX` / `PosY`, `DrawPivot`, `StackMode`, `bIsUnique`, `bFadeMessage` (UT2004 fonts, our local message list);
not `bIsSpecial` (or `bIsConsoleMessage`) ones go to the console lines; `AnnouncerSounds[Switch]` is played when the
class has one), `TeamMessage` / `ClientMessage` (console lines; team chat in the team colour),
`PlayStartupMessage` (its stages beep or play the fanfare; "Play!" is announced only where `Level.Game` is, so never on a
client), `ClientHearSound` (positional, the same sound id only once; `Parameters` = (Volume * 1000,
Radius, Pitch * 1000), see below; with `Attenuate` False from the pawn we look through or from what it owns, its gun, it is in the
middle) and `ClientPlaySound` (always in the middle),
`ClientSetViewTarget`, `ClientSetBehindView`, `ClientGameEnded`. The announcer: first blood, flag taken / dropped /
returned / scores, and the sprees, multi kills and head shots of the followed player (AnnouncerMale2K4).

The local game mode runs no rules or timers in `?UE2Net=1` worlds (the server's state drives the match), and
`?SpectatorOnly=1` logins get our `AArenaPlayerController` (`ReplaySpectatorPlayerControllerClass`; the engine default,
a plain `APlayerController`, had no HUD messages or input).

Spectator controls (`ArenaNet::HandleSpectatorFire`, called first by the player controller's fire handlers): fire sends
`ServerViewNextPlayer`, alt fire always `ServerViewSelf` (one's own camera). The server answers with `ClientSetViewTarget`. Its reference is None when the new target's pawn is not yet
relevant to us (actors without an open channel serialize as None): like a UE2 client we then call
`ServerVerifyViewTarget`, and the answer names the pawn, which is open by then. A pawn named before its channel opens
is followed when it opens. Whatever happens to a player whom one follows, the server names what to look at next ("Spectators" in
step 4). When the cycle reaches our own controller, the view is the free camera. The bar is UT2004's own (`DrawSpectatingHud`,
"HUDs and scoreboards"); without the script HUD ours shows "Now viewing <name>" with the
player's score and health (`Pawn.Health` is replicated to everyone; ammo, inventory, adrenaline and the weapon only to
the pawn's owner, so HudCDeathmatch's other widgets have nothing to show for a spectator), else "Spectating <server> -
Fire: view a player, Alt-Fire: free camera".

Values confirmed from captures:

- `ChassisLinVel` (all KRigidBody vehicle states) is 10 x the velocity in UU/s: the velocity from successive
  `ChassisPosition`s of a Manta over 1.5 s is 0.08 .. 0.11 x `ChassisLinVel` (ONSVehicle packs it with 10 x and unpacks
  it with 0.1 x).
- `ClientHearSound` `Parameters` = (Volume * 1000, Radius, Pitch * 1000): xPawn landing sounds (volume
  `FMin(1, ...)`) top out at 1000, `TransientSoundVolume` 0.3 (pickups, weapon switches) arrives as 300, ONS vehicle
  guns' `FireSoundVolume` 160 / 255 as 627, `LightningGunChargeUp` (pitch 1.1) as 1100; radii are the actors'
  `TransientSoundRadius` (300 by default, 400 .. 600 for weapons and vehicle collisions). The falloff per radius: full
  volume within half the radius, logarithmic over 8 radii (approximated; UE2's audio is not reproduced exactly).
  Levels follow UE2's gain staging: the whole mix plays at UT2004's default effects volume (`SoundVolume` 0.3,
  `arena.AudioMixLevel`), so volumes above 1 (up to 1 / 0.3, OpenAL's gain cap) stay louder; ambient loops use
  `SoundVolume / 255` times ALAudio's `AmbientVolume` (0.5) in place of the effects volume, and map `AmbientSound`
  actors also their class's `AmbientVolume` (0.25).

Every 30 s and at the end the log has a `UE2NetWorld summary`: live / opened actors per kind, projectiles flown and
their average distance, pawn updates with the distance between the shown and the received position, pickups matched,
messages, kill lines, sounds, unknown classes and message classes not shown; a second line (`game objects`): power
nodes matched / updates, Assault objectives matched / updates, ball updates, vehicle aim updates, weapon flashes, seats
shown, wrecks and script-run messages. `-UE2NetSpectateScript` `ball` views the bombing run ball (its carrier, else the
free camera at it). The game-object line includes an **aim check**: every 2 s, for each vehicle gun whose aim point
is within its limits and that has turned onto it, the angle between the barrel bone's X axis and the direction to the
replicated `CurrentHitLocation`.

## Step 4: playing on the server

`FUE2NetPlay` (`Net/UE2NetPlay.h`) is created with the world layer and gets every connection event first; it handles
what is about our own player and passes the rest on (`UE2NetJoin.cpp`). All UE2 rules below come from the 3369
scripts in the player's install (`Engine.PlayerController`, `UnrealGame.UnrealPlayer`, `XGame.xPlayer` / `xPawn`,
`Engine.Weapon`), disassembled for this step; the physics constants were measured against the 3369.3 server.

### Our pawn

- The server possesses a pawn for us with `ClientReStart(NewPawn)` / `GivePawn(NewPawn)`. `NewPawn` is often None,
  because the pawn's channel opens in the same packet, so the PlayerController's replicated `Pawn` and any xPawn whose
  role is AutonomousProxy also name it. We spawn an `AUE2NetLocalPawn` there: an `AArenaCharacter`, with our UE2
  movement (`UArenaCharacterMovement`), first-person camera, view models and HUD. The local player possesses it, and
  its player state stops being a spectator.
- **`ServerAcknowledgePossession(Pawn, Handedness, bAutoTaunt)`** must follow: until then 3369's `ServerMove` returns
  early (`AcknowledgedPawn != Pawn`) and only calls `GivePawn` again. Handedness is the settings' weapon hand minus one.
- The pawn is a proxy (`AArenaCharacter::bNetProxy`). It takes no damage, never dies or picks anything up by itself,
  and gets no default inventory. Pickups, flags and damage are the server's. The other players' stand-ins
  (`AUE2NetPawn`) are not obstacles for it: the server's own pawn collisions come back as corrections.
- The world layer leaves our xPawn's channel alone (`FUE2NetPlay::IsOwnPawnChannel`, one check in `ApplyPawn`).
- **Death**: `bTearOff` on our xPawn. Our pawn is replaced by a ragdoll `AUE2NetPawn` (the death camera, behind the
  body: "Dying, and the end of a match" below), and the HUD's bar shows "You were killed. Press Fire to respawn!". Fire
  sends `ServerReStartPlayer`. The first spawn
  happens the same way: once joined, the client sends `ServerSetReadyToStart` and `ServerReStartPlayer`, as UT2004
  does when its login menu closes. The server starts a new player in `PlayerWaiting` (`bWaitingPlayer`). Before the
  match begins (`DeathMatch.PendingMatch`: waiting for `MinNetPlayers` / `NetWait`, or for ready signals when
  `bPlayersMustBeReady`), `ServerReStartPlayer` is the ready signal (`bReadyToPlay`): the server's `StartupMessage`
  stages show as local messages ("Waiting for other players.", the count down) and the spectator bar says "You are
  READY - waiting for the match to begin"; the match start spawns us. If the server leaves us a pawn without weapons
  while its controller is in `PlayerWaiting` (a player agreement answered after a match began), Fire sends
  `ServerReStartPlayer` as `PlayerWaiting.Fire` does, and the restart hands out the inventory.
- **Waiting for the next round**: round games (3SPN / Freon, `ArenaMaster.PostLogin`) put a player who joins
  mid-round out of lives (`PRI.bOutOfLives`) and into `Spectating`, and spawn them only when the next round starts;
  `ServerReStartPlayer` does nothing until then. Without a pawn the client sends the spectator's `ServerMove`
  (UE2 `BaseSpectating.PlayerMove` does in `PlayerWaiting` and `Spectating` too), and the server's corrections carry
  its controller state. While our PRI is out of lives or the state is `Spectating`, Fire / Alt-Fire are the
  spectator's (`ServerViewNextPlayer` / `ServerViewSelf`) and the bar says the player joins at the next round.
- **Out of lives** (Last Man Standing) one is still in the state `Dead` at first. There Fire and Alt-Fire send `ServerSpectate`
  (`UnrealPlayer.Dead.Fire`), which makes one a spectator and shows the next player from behind.
- **Put somewhere** (`FUE2NetPlay::PutUs`): `ClientSetLocation(NewLocation, NewRotation)` (a new round of Assault, after a goal in
  Bombing Run, warp zones) moves pawn and view at once; `ClientSetRotation` (after every spawn, teleporters) only turns the view.
  The pitch of the pawn is kept within its `RotationRate`. `ClientRestart` turns nobody.
- **The first weapon**: 0.05 s after the pawn is there, the weapon that was given last is taken up, and then a better one if there is
  one (`ClientWeaponSet`, which asks again every 0.05 s while its owner is missing: `TickWaitingWeapons`).

### Time

UT2004 games run at `Level.TimeDilation` 1.1 (`GameInfo.SetGameSpeed`; the LevelInfo default in 3369). Our world runs
at the same dilation while joined, so world seconds are the server's game seconds: move time stamps, the server's
speed hack check and all replicated velocities line up. However long a frame takes, the clock goes on by 0.4 game seconds at
most (`AWorldSettings::MaxUndilatedFrameTime`), and our pawn by 0.125 x TimeDilation (`FUE2NetPlay::GetMoveLimit`, the server's
`MaxResponseTime`). So after a long hitch the pawn is behind its clock, and the server's next correction puts it where it
belongs; UT2004's client does the same.

### Moves (`ReplicateMove` / `CallServerMove`)

Every physics step of our pawn is a saved move: time stamp, delta, acceleration, input flags (`AArenaCharacter::
LastStepInput`: the dodge direction `DoubleClickMove`, jump press, double jump, walk, duck), view rotation and the
resulting location and velocity. Moves are sent like UE2 does:

| Call | When | Parameters |
|---|---|---|
| `ServerMove` | one move | `TimeStamp, InAccel, ClientLoc, NewbRun, NewbDuck, NewbJumpStatus, NewbDoubleJump, DoubleClickMove, ClientRoll, View, [OldTimeDelta, OldAccel]` |
| `DualServerMove` | two moves in one bunch (more than one frame since the last send) | `TimeStamp0, InAccel0, PendingCompress, DoubleClickMove0, View0, TimeStamp, InAccel, ClientLoc, DoubleClickMove, ClientRoll, View, [OldTimeDelta, OldAccel]` |
| `ShortServerMove` | a move without acceleration, dodge or double jump | `TimeStamp, ClientLoc, NewbRun, NewbDuck, NewbJumpStatus, ClientRoll, View` |
| `TurretServerMove`, `DualTurretServerMove` | in a gunner's seat or a manned turret (state `PlayerTurreting`) | `TimeStamp, ClientLoc, NewbDuck, ClientRoll, View` (twice) |
| `SpaceFighterServerMove`, `DualSpaceFighterServerMove` | in a space fighter (`PlayerSpaceFlying`) | `TimeStamp, InAccel, ClientLoc, NewbDuck, ViewPitch, ViewYaw, ViewRoll` |

The dead and the spectators, also those who follow somebody, send moves as well, without acceleration (`Dead.PlayerMove` from one second
on, `BaseSpectating.PlayerMove`; `SendSpectatorMove`). The answers are how a client learns the state of its controller.

- `InAccel` is the acceleration in UU/s² times 10, because vectors travel as whole numbers. It is the acceleration we
  simulated with (`AccelRate` 2048 at full input). The 3374 client sends the input acceleration capped at 3072
  (`SavedMove.SetMoveFor`, 30720 on the wire at full input); its own positions (and the server's) show that the
  native physics limits it to `AccelRate`, so both arrive at the same motion.
- `NewbJumpStatus` toggles with each jump press (the server compares it with its last value).
  `PendingCompress` = run0 1, duck0 2, jump status0 4, double jump0 8, run 16, duck 32, jump status 64, double jump 128.
- `View` = `(32767 & (Pitch / 2)) * 32768 + (32767 & (Yaw / 2))`.
- `OldTimeDelta` (500 per second) / `OldAccel` repeat an important move of the past half second, in case its packet
  was lost: as UE2's `ReplicateMove` picks `OldMove` among the moves not yet confirmed, the newest jump / dodge move,
  else the newest one whose acceleration turned (dot product of the directions < 0.95). `OldAccel` packs
  `CompressAccel(0.05 * accel + 0.5)` per axis at bits 23 / 15 / 7, plus 64 run, 32 double jump, 16 jump and the
  dodge direction. (Before: jump and dodge moves only.)
- **Cadence**: a move is held back and sent with the next one (`DualServerMove`) while less than `NetMoveDelta` has
  passed since the last send, counting game time * `TimeDilation` * 0.91 as UE2 does. `NetMoveDelta` follows the
  OldUnreal 3374 script: `FMax(0.011, 2 * MoveRepSize (42) / CurrentNetSpeed)`, the net speed capped by the server's
  `ClientCapBandwidth` (stock servers: 10000), so 0.011 s. 3369 used `FMax(0.0222, ...)` unless the net speed was
  above 10000 with at most 10 players, so we sent at most every 1/45 s and below 45 fps two frames per packet. The
  3374 client measured at 50 fps sends one `ServerMove` per frame; ours now does the same. A jump or dodge goes at
  once. `-UE2NetLegacyMoves` (test hook) brings the old cadence and the old `OldMove` choice back for A/B runs.
- UE2 does not combine moves the way we save them (one per physics step): its `ReplicateMove` merges a held-back
  walking move into the next one when the acceleration direction is the same. That only changes how many moves a
  packet carries, not where the pawn goes.
- `ClientLoc` is our location in UU plus the measured offsets below.
- **Zero parameters**: like UE2's `UNetDriver::ProcessRemoteFunction`, a parameter equal to zero (0, 0.0, a zero
  vector or struct, None, an empty string) is sent as a single 0 bit (`FUE2NetConnection::SendFunction`); the
  receiver zeroes it. Before, we sent zeros in full: `ServerStopFire(0)` took 15 bits instead of the 3374 client's 7,
  a ShortServerMove's zero `ClientRoll` 9 instead of 1.

### Corrections (`ClientAdjustPosition` and its short forms)

The server answers a move whose `ClientLoc` is more than √3 UU off (squared error > 3) with `ClientAdjustPosition`
(time stamp, state, physics, location, velocity, base), `ShortClientAdjustPosition` (no velocity),
`VeryShortClientAdjustPosition` (walking) or `LongClientAdjustPosition` (with the floor). **3369 has no
`ClientAckGoodMove`**: saved moves older than an adjustment, or than 2 s, are dropped.

On an adjustment the client does what `LongClientAdjustPosition` / `ClientUpdatePosition` do. If the saved move of that
time stamp is already within 3 UU and 3 UU/s ("already matching"), nothing happens. Otherwise the pawn takes the
server's physics, location and velocity (relative to a mover base) and **replays every newer saved move**:
`UArenaCharacterMovement::SimulateNetStep`, with the move's inputs through `AArenaCharacter::StepInputOverride` and
`DoJumpUE2(bUpdating)` (no double jump from a replayed jump press, as in UE2). The log counts the corrections and their
size, and every 30 s prints a `UE2NetPlay summary`. Test runs log each correction with its details.

On a mover or a vehicle, `NewLoc` is the pawn's place less the base's, along the world's axes. With the same base it matches within 3 UU,
on a vehicle within 30 UU if the pawn hardly moves. If the vehicle is gone by then, the correction is left out.

### What the server's physics turned out to be

`-UE2NetPlayProbe` makes the server report its pawn's state for every move. The client logs it next to its own. What
that showed, and what our pawn now does to match:

| Finding | Our pawn |
|---|---|
| A walking xPawn (height 44) rests 5.85 UU above our floor; our capsule rests 1.07 UU above it. Falling, it lands when it touches (lower) and rises over the next moves | walks with a 4.78 UU taller capsule, falls with the plain one, and is lifted when it lands (`AUE2BoxPawn::ApplyNetCollision`). Only its foot gets longer, the head stays where a UT2004 pawn has it: with a higher one ours stopped under DM-Rankin's leaning planks, where the server's pawn walked on |
| Walking velocity is computed once per move, for the whole DeltaTime; only the movement is split | no movement substeps (`MaxSimulationTimeStep` 0.15) |
| Braking without input (`APawn::calcVelocity`, read from the server binary): while more than 0.03 s remain, `V -= V * 0.06 * Friction` per 0.03 s step, the result being the average velocity of the steps whose velocity still points the old way; the last step `V -= 2 * V * Friction * rest`; zero when it reverses or falls below 10 UU/s | `UArenaCharacterMovement::bUE2ServerBraking` (this loop, no fit) |
| Falling (jumps, dodges, double jumps, gravity) matches our midpoint integration to 0.01 UU | as before; volumes with a gravity of their own, water and the speed limit: "How things fall" below |
| Landing on a slope: the edge of the box meets it first, and that is enough | `UArenaCharacterMovement::IsValidLandingSpot`: a box lands on whatever it meets that is level enough, if there is a floor under it. The engine doesn't count what only the very edge touches, so our pawn went on falling down the slope |
| UE2 collides a pawn with the world (BSP, static meshes, terrain) as an axis-aligned box of half size (R, R, H); the cylinder is only for actor against actor | `UUE2NetBoxCollision`: our pawn's collision is that box (it does not turn with the view). `-UE2NetCapsuleCollision` brings the capsule back (A/B) |
| `ULevel::MoveActor` extends each move's trace by 2 UU and pulls a hit back by 2 UU along the move (`TestAdjust`: the constant 2.0 next to the hit time in the binary); a hit within 2 UU does not move the actor. Pawns stop up to 2 UU off walls and land one step early | `UArenaCharacterMovement::bUE2MoveBackoff`: the same for falling moves and mostly horizontal walking moves. `-UE2NetNoBackoff` turns it off (A/B) |
| The floor height differs by surface (BSP, each static mesh, terrain) and steepness | a height offset learned per floor component and steepness class from height-only corrections; the class average for a surface not seen yet. The eye stands on it, and a jump starts from it (`StandAtServers`), otherwise each jump from terrain cost a correction |
| On a lift the adjustment's location is relative to the lift, and the two copies of the lift move on their own clocks | matching compares our location relative to our lift at the end of that move |
| Swimming at part input: UE2 `calcVelocity` has no analog speed limit (a part input reaches `WaterSpeed` / `GroundSpeed`, only more slowly) | net play skips the engine's `AnalogInputModifier` limit in `UArenaCharacterMovement::CalcVelocity` (a 0.6 input swam 88 UU/s slower than the server) |
| Falling while pressing into a wall (jumps, dodges and falls along walls): the server's pawn gets no air control at all. Its horizontal velocity stays exactly as it was (0 into the wall, unchanged along it, also above the maximum speed during a dodge), so it never drifts closer than where it took off. physFalling's `TestWalk` check (the next step's horizontal move with air control) cuts air control when it would hit something: to 0.05 on a walkable slope, to 0 on a wall | `UArenaCharacterMovement::GetAirControl`: 0 when the test move (with the pawn's own collision shape, the box in net play) hits a wall. Ours drifted up to 2 UU into the wall's 2 UU gap during every jump and slid along it with air control: one correction after another while jumping along walls |
| Air control at the maximum speed: the server's horizontal speed is bound only while it is already above the maximum (`BoundSpeed`); from at or below it, one step may go past it (440 → 444.7 UU/s at 7 ms steps, 448.4 at 11 ms) | `CalcVelocity` (falling) binds to the current speed only when that is above the maximum |
| Floors under the box: UE2 finds the floor with the pawn's box (physWalking's drop to the floor, physFalling's landing), so a contact anywhere under the bottom face counts, also at a corner (up to √2 R from the centre). The engine's capsule rules (a contact within the radius; its flat-base floor check is an octagon inside the capsule) rejected those: our pawn hung in the falling state at the floor after landing on a corner contact (often next to a wall, 3.9 UU below the server's walking pawn, until the next correction or jump), and walked off ledges the server's pawn still stood on (on DM-Rankin the server's pawn walked 32 UU higher along a ledge for 40 s while ours dropped back after every correction: 964 corrections) | for a box pawn `UArenaCharacterMovement::FloorSweepTest` sweeps the box (a walkable contact is the floor; where the box only catches a step's edge with a contact normal that is not walkable, the engine's own floor sweep decides, or the pawn slid down stairs it pressed against) and `IsWithinEdgeTolerance` accepts the whole bottom face (less the engine's 0.15 cm margin) |
| Terrain does not meet a pawn's box at all, only the point under the middle of its foot | "Terrain" below |
| `PHYS_None` in an adjustment (Assault's `RoundEnded`, the end of a match): the server's pawn stands still | our pawn stops too (`DisableMovement`); before, it kept falling or walking and drew a correction every move until the next round |

### How things fall

Measured on the stock 3369.3 server with a test mutator that throws pawns, weapons, health packs, flags, the ball, grenades and shells through a map's
volumes and logs place and velocity of every tick. One step of `PHYS_Falling` (UU, s):

```
V' = V x (1 - f x dt) + s x (Gravity + Acceleration) x dt
Location += (V + V') / 2 x dt
V' is made no longer than TerminalVelocity
```

`Gravity`, `FluidFriction` and `TerminalVelocity` are those of the volume it is in, `Acceleration` is a pawn's air control.

| In | f, what it loses | s, its share of the pull |
|---|---|---|
| the level's default volume, and any whose `Gravity.Z` is what the default volume has at that moment | 0 | 1; with `bBounce` 1/2 |
| a volume with another `Gravity.Z` | `FluidFriction`; with `bBounce` half of it | pawns 1/2 (of the gravity and of the air control), other things 1, with `bBounce` 1/2 |
| water | 2 x `FluidFriction`; with `bBounce` 1 x | 1; with `bBounce` 1/2 (a pawn swims at once) |

- `TerminalVelocity` limits the whole velocity, whichever way it goes, but only what a step ends with, not the step. BR-Colossus' tubes have a limit of 200
  and a gravity of 30000 sideways: they carry at 200 + 1/2 x s x 30000 x dt. Nothing limits what has `bBounce` or `bIgnoreTerminalVelocity`
  (the tank's shell). The default is 2500; 35 of the 155 stock maps have no default volume of their own that could say so.
- A pawn that is faster sideways than it could run (440) gets no faster sideways, whatever pulls it. One that isn't may get past that within a step.
- A pawn doesn't bounce, whatever its `bBounce` says. Flags that somebody drops, weapons and health packs fall as things, the ball of Bombing Run bounces.
- A step of more than 0.05 s is done in equal parts.
- `MutLowGrav` gives every volume the same gravity, the default one included: nobody falls at half of it.

This is what makes a jump on DM-Morpheus3 (-375) so much longer than its number says. DM-HyperBlast2, DM-Phobos2, DM-Plunge, DM-Sulphur, DM-Gael,
DM-TokaraForest and the tubes of BR- and CTF-Colossus have such volumes too. Ours fell at the full gravity there, twice as fast as a UT2004 server's pawn.

In the code: `AArenaPhysicsVolume::GetFallFriction` and `GetPawnPullShare`, `ArenaWorldZones::NewFallVelocity` (things), `UArenaCharacterMovement::NewFallVelocity`,
`GetGravityZ` and `PhysFalling` (pawns), `ArenaNavGraph.cpp` (`RatioOf`: how far bots can jump there).

Our own pawn on local 3369.3 servers, put at the same places with the same keys, corrections by the server before and with this law
(and the head and the landing on slopes above):

| Map, what it does there | Before | Now |
|---|---|---|
| DM-Morpheus3, running and jumping | 223 | 26 (2.0 UU on average) |
| DM-Plunge, jump pads that throw at 2605 | 205 | 24 (1.5 UU) |
| BR-Colossus, through the tubes | 209 (14.6 UU) | 88 (4.3 UU) |
| ONS-Torlan, jumping on slopes | 38 | 8 (1.2 UU) |
| DM-Rankin, under the leaning planks | 82 | 22 (1.9 UU) |

What is left: in the tubes the places where one volume ends and the next begins (a step more or less in there is 200 UU/s), on DM-Morpheus3 landings a
step earlier or later, and after a second in the air a drift of 1 to 2 UU (the server corrects from 1.7 on).

### Steps

Measured on the same server with the same mutator. It moves a player's pawn step by step (`AutonomousPhysics(0.0122)`, 440 UU/s) against boxes of any height
and lean, and at places of DM-Rankin, ONS-Torlan and CTF-Face3 (UU):

| What it walks into | What it does |
|---|---|
| a step with upright sides | Up to 42 high it goes up, 43 is too high: it raises itself by 37 (`MaxStepHeight` 35, and 2) from the 5.85 at which it walks above its floor. If the step is higher than 37, it comes up the rest at 2.15 per move |
| the far end of it | 34 down it steps, from 35 it falls |
| a wall that leans back by up to 4.5 degrees (normal Z below 0.08) | It tries a step and comes down again along the wall. So it stays on its floor, up to 1.7 nearer to the wall |
| a wall that leans back by 5 degrees or more | It doesn't try. Straight on it stops about 2 before it, at an angle it goes along it at full speed |
| something steep (normal Z 0.08 to 0.7) on top of what it steps up on: the boards that lean on DM-Rankin's walls | It falls from where it has met that, 20 or 37 higher than before |
| a wall beside it on the way downhill (DM-Rankin's plank ramps) | It walks on, on the ramp |
| something overhead (DM-Rankin's leaning planks) | It raises itself as far as that lets it, and comes down the whole 37: 4.6 lower than it walks |

In the code: `UArenaCharacterMovement::StepUp`, for everybody, in our own games too. The engine's own step up comes first, with a reach of 42.85. What it
refuses goes by the rule above: up, on, along what it meets, and down, also along the wall. If that ends no higher and no further on than sliding along the
barrier would, or caught beside something upright, it was no step. Before, ours hopped a whole step up into the air wherever it met no level floor on the way
down.

### Terrain

Measured on the stock server with 31,000 traces down and 8,000 sideways on DOM-SepukkuGorge, CTF-Grassyknoll and DM-DesertIsle, and with a pawn that walks:

- A box that is traced against a terrain meets it where a line does that starts 44 UU under the box's middle: one point, whichever way it goes, with the
  same normal. 99 of 100 agree within 0.001 UU downwards and 0.004 UU sideways.
- A pawn walks 2.00 to 2.15 UU above that point, on every slope up to 45 degrees (5.85 UU above every other floor).
- Where it has walked onto a part that is too steep, it doesn't fall. In the same step it goes down along that part, 2.1 UU over it, to 0.36 UU above the
  floor beside it. With the next step it is at its usual height again. So along the foot of a steep bank it goes to and fro by 2 to 3 UU.

In the code: `UArenaCharacterMovement::MeetsExactly` and `MoveExactly`, `MoveAlongFloor` for the steep part, for our pawn on a server and for the pawns of
those who join our games. An inverted terrain (a ceiling) still meets the box. Bots and players of our own games are capsules and use a lowered copy
(`PawnTerrain`).

**Flat walls**: a box that slides along a flat wall can catch on the edge between two of the wall's triangles in our engine, and stood still for one step.
`UArenaCharacterMovement::IsSeam` looks at the wall ahead of that place and behind it. If both are one plane, the move goes along it and nothing sticks out of
it there, the move goes on.

Corrections by the server with the same places and keys, before and now:

| Map | Before | Now |
|---|---|---|
| DOM-SepukkuGorge, six places | 254 | 17 and 25 in two runs (2.5 UU) |
| CTF-Grassyknoll, three places | 42 | 4 and 5 (0.9 UU) |
| CTF-Face3, around the pillars | 27 | 2 (1.1 UU) |
| DM-Rankin, along the long wall | a stop at the seam at x 1460 | none there |

### Placed meshes with a cylinder

Some placed meshes have `bUseCylinderCollision`: 146 in 8 of the 155 stock maps, among them the pillars of CTF-Face3 and the trunks of DOM-SepukkuGorge.
Measured with `TraceThisActor`: neither players nor shots meet such a mesh or its collision model, but an upright cylinder of `CollisionRadius` and
`CollisionHeight` (half of its height) around its place. A player's own cylinder goes around it, `CollisionRadius` + 25 from its middle at every angle.
Blocking volumes with the same flag still block with their brush.

In the code: `BuildCylinder` in `ArenaRuntimeMap.cpp` for shots and for bodies that are capsules. What our box pawn meets is worked out, not swept:
`UArenaCharacterMovement::MeetsExactly`. Vehicles still go by the mesh (not measured).

Corrections by the server with the same places and keys, without and with both rules (and their average):

| Map, what it does there | Before | Now |
|---|---|---|
| DM-Rankin, down the plank ramps beside a wall | 59 (37.9 UU) | 4 (3.5 UU) |
| DM-Rankin, a door, a leaning board, another ramp | 24 (34.9 UU) | 5 (10.9 UU) |
| CTF-Face3, around the pillars | 226 (34.5 UU) | 27 (1.5 UU) |
| CTF-Face3, steps, a jump pad's foot, asteroids, a pillar | 118 (17.8 UU) | 54 (3.0 UU) |

### What still differs from the server's pawn

- Walls: a server's pawn that meets one in the middle of a falling step still has some of its speed after it (385 of 440 UU/s in one that was measured), ours
  loses it at once.
- The boards that lean on DM-Rankin's walls (`testsheet1`): the server's pawn climbs their side and slips off, ours mostly slides past. One correction each time.
  Under the planks there the server's pawn is pushed down by 4.6 UU, ours stays on its floor.
- The curved, leaning walls of ONS-Torlan's platforms: about 2.5 UU at every second or third update.

Remaining differences are mostly geometry. Static meshes with a UE2 collision model collide with that model since map
schema 7 (the pillar `PF_Ancient_Pillar2` on DM-1on1-Spirit: a correction every move while pushing into it before,
one now). Some still differ: AS-BP2-Outback's `painting1` (the server's pawn stops 5 - 8 UU before ours).
Test runs log each correction's
blocker (`wall probe`) and a `details` line: our and the server's velocity, the move's length, walking or falling,
and our floor component.

### Firing, weapons, HUD

**Ping**: like a 3369 client, ours measures its ping from the adjustments (the age of the move each one answers:
`ExactPing`, smoothed and spikes capped as `PlayerController.ClientAdjustPosition` does), sets its own
`PlayerReplicationInfo.Ping` (a quarter of the ms; the server replicates it to the other players only) and sends
`ServerUpdatePing(1000 * ExactPing)` every 4 s, which sets it on the server. Our ping showed as 0 on scoreboards (ours
and UTComp's) before.

- **Fire / alt fire**: `Weapon.ServerStartFire(Mode)` on press and `ServerStopFire(Mode)` on release, on the current
  weapon's channel. NewNet weapons send their own timestamped start fire instead, once the weapon is ready (see
  "NewNet"). The local weapon plays the shot's sound, muzzle flash and view animation at its fire rate while
  the button is held (`AArenaWeapon::PlayNetFireEffects`; UE2 clients play their own shots too), and the assault
  rifle's and minigun's tracers along our view. Charged modes (shield gun, bio and assault rifle alt, rocket load) play
  their shot on release (the shield gun also when a pawn is in front of it, as `ShieldFire.Timer` does on the owning
  client every 0.15 s of the hold, and not again when the button comes up); the shield (with the 15 energy it needs), the link beam, the mine layer's laser and the painter's beam show
  while held (`AArenaWeapon::SetNetFireHeld`). Zooms are the client's own as in UE2 ("Zoom" below). The AVRiL locks (`ONSAVRiL.WeaponTick`, server
  side) through `Controller.PickTarget`, which only finds pawns with a controller: driven vehicles, not empty ones (in
  team games only the other team's). The translocator plays one throw / recall per
  press with its charges from `TransLauncher.RepAmmo` (full until it first comes) and whether `TransBeacon` is out;
  the translocations themselves are the server's (`NewTransEffect*` / `NewTransDeres*`). Projectiles, beams, bullet impacts,
  hits and kills come from the server.
- **The minigun** starts only when its barrels have come to rest from both modes (`MinigunFire`: states Idle, WindUp, FireLoop, WindDown;
  `AArenaWeapon::MayStart`).
- **Two assault rifles**: `AssaultRifle.bDualMode` puts the second one into our hands (`AWeap_Carbine::SetDual`) and doubles the ammo that
  one can carry. Our own rhythm of fire stays that of one rifle, only the server's gets shorter, as in UT2004.
- **When a shot may begin** (`Weapon.ReadyToFire`, `FUE2NetPlay::IsReadyToFire`, asked again in every frame while the button is
  down): not while the other mode fires, if this one is `bModeExclusive`, with ammo, and not before `NextFireTime` - `PreFireTime`.
  A shot puts the `NextFireTime` of its own mode on by the `FireRate`, and starting a mode waits for the other one's too. A click
  that comes and goes before that is no shot.
- **Berserk** (`xPawn.bBerserk`, the super berserk of `GRI.WeaponBerserk`) follows the `StartBerserk` of each fire mode
  (`FArenaFireMode::bBerserkRate`, `bBerserkCharge`, `bBerserkDamage`): most fire a third faster, but the assault rifle, the minigun
  and the link beam hit harder instead, and the shield gun, the bio rifle's load and the assault rifle's grenades charge faster.
- **Guided Redeemer**: alt fire makes the server possess a `RedeemerWarhead` (`ClientRestart`, then our autonomous
  pawn): we fly it like `PlayerController.PlayerRocketing` (`AArenaGuidedWarhead` in net mode: its
  `UpdateRocketAcceleration` and view) and send `RocketServerMove(TimeStamp, Accel * 10, Location, bDuck,
  ClientRoll, View)` as often as other moves; the server's corrections (`ClientAdjustPosition`) are replayed with our
  moves since. What lies over the picture is the warhead's own `DrawHUD`: the mirror's warhead is placed where ours flies
  (`PlaceWarhead`), and its scope and altitude scale turn and run with it. Fire / alt fire send `RedeemerWarhead.ServerBlowUp`; `bStaticScreen` shows the static until the server
  gives us our pawn back (`ClientRestart`). Meanwhile our old body is an ordinary replicated pawn. Other players'
  warheads are shown as the missile (projectile kind).
- **Weapons**: weapons are replicated to their owner only; each is our inventory. The class is mapped with
  `UE2NetActors::WeaponClassFor`, and `InventoryGroup` / `Priority` come from the class defaults.
  - `Weapon.ClientWeaponSet(bPossiblySwitch)` brings the first weapon up, and a better one when `bPossiblySwitch`.
  - Next / previous weapon and the number keys pick from that list ("Changing weapons" below).
  - Ammo is the weapon's `Ammo[0]` (an `Ammunition` actor's `AmmoAmount`) or `AmmoCharge`, plus `ClientForceAmmoUpdate(Mode,
    NewAmount)`, which sets that mode's `AmmoCharge` only.
- **Owner-only values** go into our pawn for the HUD:
  - xPawn: `Health`, `ShieldStrength` / `SmallShieldStrength`, and `GroundSpeed`, `JumpZ`, `AirControl`, `AccelRate`,
    `WaterSpeed` (speed combo, mutators).
  - PlayerController: `Adrenaline`.
- **Hits**: `UnrealPlayer.NewClientPlayTakeHit` gives the HUD's damage direction indicator.
- **Other input**:
  - Use: `ServerUse`. Suicide: `Suicide`, the PlayerController's own reliable function.
  - Team: the `SwitchTeam [n]` console command sends `ServerChangeTeam`.
  - Ready: the `Ready` command sends `ServerSetReadyToStart`, and `ServerReStartPlayer` while waiting. 3369 has no
    "not ready" call.
  - Combos: the adrenaline key sequences of `AArenaCharacter` send `xPlayer.ServerDoCombo(<combo class>)`, the class
    as a static object reference.
- **Chat**: `Say` / `TeamSay` (the player controller's commands and the T / Y typing line, `ArenaChat`) end in
  `FUE2NetPlay::Say`, which sends `ServerSay` / `ServerTeamSay`. The test script's `say` can chat only to a server on
  this machine.
- **Our name**: the server may change the name we log in with (`Net Tester` becomes `Net_Tester`, a taken name gets a
  number). The PlayerName of our own PRI replaces our player state's name, so kill lines, the scoreboard and the HUD
  use it (`UE2NetPlay: the server calls us "..."`).

### Changing weapons

As `Pawn` and `Weapon` have it; each step was compared with 3374 in both what one sees and what the server is told:

- **The change**: the weapon in the hands is put down first (`PutDown`: what it fires stops, its animation at
  `PutDownAnimRate`), and `PutDownTime` later `ServerChangedWeapon(Old, New)` goes out and the new one comes up. It is ready
  after `BringUpTime`. While the old one goes down only the one to come is exchanged, so scrolling past five weapons takes
  no longer than one change. `bFastWeaponSwitching` of the GRI lifts the wait for a reload (`MinReloadPct`).
- **The wheel** goes by `InventoryGroup`, then `GroupOffset`, past weapons without ammo. **A number key** picks the next
  weapon with ammo of that group in the order of the inventory; none says "<ItemName> has no ammo", and group 10 without a
  translocator sends `ServerNoTranslocator`. Key 0 is group 0 (Redeemer, painters), Q group 10.
- **`ClientSwitchToBestWeapon`** comes after every spawn, after a weapon was thrown, after a painter's strike and on leaving
  the ball: the weapon in the hands takes part, and only a strictly better one wins.
- **The HUD** counts the old one's ammo until it is down, while the bar marks the coming one at once, and names it for 1.5 s
  (`HudBase.DrawWeaponName`). The bar's slot is the server's `InventoryGroup`.
- Weapons that run a mod's code do it by that code: "Weapon switching" in "Mods' client code".

### Zoom

The zoom belongs to the player's controller, not to the weapon (`PlayerController.ToggleZoomWithMax`, `ToggleZoom`,
`StopZoom`, `EndZoom`, `AdjustView`): alt fire starts it, letting go stops it where it is, the next press ends it. The level
grows by 1 in a second up to the weapon's maximum (0.9 for the stock rifles, painter and Zoom Instagib), `DesiredFOV` =
90 - 88 x level, and the view follows it. A server may bring a controller of its own (IK_STORM_V4b's zooms 1.88 times as
fast), so the mirror's controller is the one that counts: its values are read back in every frame (`ArenaZoom.h` holds the
rules for own games). Nothing of it goes to the server. The AVRiL zooms while the server's `ONSAVRiL.bLockedOn` and
`HomingTarget` say that it is locked, and turns the view to its target. In vehicles the tank's driver (up to 0.5), its second
gunner, the Hellbender's rear gunner and stationary turrets zoom with alt fire. A mod's scope is drawn by its own
`RenderOverlays`, once per frame.

### Vehicles, ladders, lifts, death camera

- **Vehicles**: Use (`ServerUse`) near a vehicle. The server possesses the vehicle (`ClientRestart` / `GivePawn` with
  a Vehicle), and we acknowledge it with `ServerAcknowledgePossession` like any pawn (without it the server keeps
  sending `GivePawn`). Our pawn hides, stops moving and hands our xPawn to the world layer, which shows us as the
  driver. The camera is the seat's ("What one sees from a seat" below). Driving sends `ServerDrive(aForward, aStrafe, aUp, bJump, View)` as
  `PlayerDriving` does (throttle = aForward / 5000): with every frame, also when nothing changes, because the update is
  unreliable and the next one makes up for a lost one. Only below a net speed of 10000 every second one within 1/45 s is
  left out, unless a key was pressed. Fire
  is `VehicleFire(bAlt)` / `VehicleCeaseFire(bAlt)`; the server aims turrets from `View`. Vehicles are not predicted
  (UE2 clients do not either): the vehicle is the server's. Leaving (Use again) gives us our xPawn back, with another
  `ServerAcknowledgePossession`.
- **Who gets in (3369 script)**: `PlayerController.ServerUse` (no parameters) leaves the vehicle we drive
  (`KDriverLeave`); on foot it walks `Pawn.VisibleCollidingActors(class'Vehicle', VehicleCheckRadius = 700)` and asks each
  one `FindEntryVehicle(Pawn)` then `TryToDrive(Pawn)`. `Vehicle.FindEntryVehicle`: our pawn's centre within
  `EntryRadius` of `Location + (EntryPosition >> Rotation)` (3D). `ONSVehicle.FindEntryVehicle`: an empty driver seat
  first (that radius, or any `WeaponPawns[x]` radius picks the driver seat too); with a driver, the nearest free gunner
  seat in range. `EntryRadius`: Scorpion 160, Manta 140, Hellbender 190 (`EntryPosition` (20,-60,10)), Raptor 210,
  Goliath 375. So the pawn has to stand against the vehicle, at its side for a Scorpion. `TryToDrive` refuses a crouched
  pawn, a vehicle with a driver, `bNonHumanControl`, a dead vehicle and `GameInfo.CanEnterVehicle` (mutators);
  `bTeamLocked` vehicles (parked ones; `bEnterringUnlocks` unlocks them at the first entry) take only their team,
  others get `VehicleLocked` (`ONSOnslaughtMessage` 4, "Vehicle is Locked!"). `ONSVehicle.TryToDrive` flips an
  upside-down vehicle instead (`NeedsFlip`, `Flip`), and an unlocked enemy vehicle with a gunner cannot be stolen.
  `KDriverEnter` then `Possess`es the vehicle, which reaches us as `ClientRestart` / `GivePawn` (above).
  ColorfulVehiclesFixV6 changes none of this for its Scorpion / Hellbender / Manta / Raptor / Goliath.
- **No phantom vehicles**: watching or playing on a server (`?UE2Net=1`), our ONS rules make no vehicle bays
  (`UArenaRules_ONS::SpawnFactories`), as the Assault rules already did. Before, our own `AArenaONS_Vehicle`s stood at the
  map's factories next to the server's vehicles, and stayed there when the server's were driven away: they looked like
  vehicles to get in (Use found nothing on the server) and blocked our pawn where the server had nothing, so the server
  kept correcting us (ONS-Lolkheim: about 30 UU while standing still, "wall probe: our blocker ArenaONS_Vehicle_...").
- **Vehicles are solid** on our side as they are on the server: our pawn's box meets the boxes on the vehicle's bones, the ones that
  shots meet (`ArenaHitBoxes`), so that it can be pushed by one, stand on it and ride along. What it is inside of doesn't hold it
  back. A vehicle that runs into somebody is the server's business. `-UE2NetNoVehicleBlocks` leaves all of it to the server, and
  costs corrections.
- **Prompt**: stock UT2004 shows none near a vehicle. The only hints are the Onslaught tutorial line "The 'USE' key gets
  in or out of vehicles." (`ActionMessage_ONS`, training only), the loading hints, "Vehicle is Locked!", and the
  vehicle's name for 1.5 s after getting in (`HudCDeathmatch.DrawVehicleName`). Use is `E` (also `U` and `Enter`) in
  `DefUser.ini`; ours is `E` and the gamepad's left face button.
- **Ladders**: the server's `PHYS_Ladder` (11) in an adjustment puts our pawn in a ladder mode
  (`UArenaCharacterMovement::CustomLadder`). `PlayerClimbing` sends `Acceleration = aForward * ClimbDir`; our pawn
  climbs along it at `LadderSpeed` (200 UU/s) and steps off onto a walkable floor going down. Our level has no ladder
  volumes, so the first move on a ladder comes from the server.
- **Lifts**: movers in a joined world move only with the server's `SimInterpolate` / `RealPosition` (world layer).
  The adjustment's location is relative to its `NewBase` (a mover, also on a dynamic channel, or a vehicle that we stand on).

### What one sees from a seat

The script of the seat says it, run on its mirror (`FUE2NetScriptHUD::GetSeatView`, `RunSeat`), so mods' vehicles are right too:

- **Getting in**: `ClientKDriverEnter(PC)` comes first, then `ClientRestart`: `bBehindView = Pawn.PointOfView()`, the server is told
  (`BehindView`), `POVChanged`. **Getting out**: `ClientKDriverLeave`, `FixPCRotation` if one sat inside a vehicle with
  `bPCRelativeFPRotation`, then the `ClientRestart` of the pawn. `ClientSetRotation` is obeyed at any time.
- **From behind** (`Vehicle.SpecialCalcBehindView`): `TPCamLookat`, `TPCamWorldOffset`, `TPCamDistance` of the seat, from the
  vehicle for its driver, from the gun for a gunner. Walls pull the camera in; so does the own hull, but for gunners only. The
  wheel moves it by 100 units within `TPCamDistRange`, one step more at the near end changes to the view from inside, and the
  distance is saved with the seat's class as in UT2004.
- **From inside** the cockpit of a manned turret is the gun's own mesh; `HUDOverlay` is drawn where a class has one.
- **How far one can look** is `ONSWeapon.LimitPitch`, tilted with the vehicle. The reticle turns green while the gun points
  where one looks (`bCorrectAim`). The HUD shows the own and the vehicle's health, no weapon bar, a charge bar where the
  gun has one, and the seat's name for 1.5 s. The number keys change seats (`ServerChangeDriverPosition`).
- **A server's Assault turrets** are pawns of the player themselves (state `PlayerTurreting`): the client turns them with
  inertia (`ASTurret.UpdateRocketAcceleration`) and sends `TurretServerMove(TimeStamp, ClientLoc, bDuck, ClientRoll, View)`,
  not `ServerDrive`. They hold a real `Weapon`, whose fire modes run like a hand weapon's. Forward and back zoom, next and
  previous weapon ask for the next turret (`ServerSwitchTurret`). What script builds around them blocks our pawn as it does
  on the server (`SetBlocksPawns`). An empty turret turns by the server's word alone, step by step. Who gets in looks where it pointed.
- **Gunners' seats** (`ONSWeaponPawn`) send `TurretServerMove`, too. Gunners sit on their gun and turn with it (`DrivePos`, scaled with the
  gun), a driver in the vehicle (`DrivePos`, not scaled). A body that falls out starts from there (`UpdateSeat`, `NetDie`).
- **Space fighters** are flown by their own script here (`UpdateRocketAcceleration`; `FUE2NetPlay::Fly`, `FUE2NetScriptHUD::FlySeat`), and
  their flight is UT2004's: 2 x Acceleration as speed, then turned and braked by 0.15 a second, never slower than `MinFlySpeed`
  (1100), never faster than `AirSpeed` (2000). The moves go out as `SpaceFighterServerMove`; the server corrects every 0.3 s even
  if nothing is wrong, and moves not confirmed are flown again. Next and previous weapon change the target. Shot down it falls
  by the script's `ShotDown`, with its own thrust kept, and the camera stays with it. In AS-MotherShip one starts in a fighter:
  the vehicle comes first and says who its `Driver` is (`TakeDriver`). Test step: `stick=<yaw>,<pitch>`.

### Dying, and the end of a match

- **On foot**: the server does not send its corpse of us in a usable form. The body is a ragdoll at our predicted place with
  the server's momentum, hit place and `HitFx`. As in the state `Dead`, the view turns down to a pitch of 56000, 225 units
  behind the body (9 x `CollisionRadius`), stands for a second and can then be turned around it. Once our pawn has been torn
  off, its channel is remembered (`CorpseChannel`): what the server still says of it means the body.
- **In a vehicle** the camera follows the vehicle while it is there (`Vehicle.SpectatorSpecialCalcView`), then stays, and after a second it
  goes to the place that the server names. A gunner whose vehicle is destroyed is told so by `ClientSetViewTarget(<the vehicle>)` alone
  (`FUE2NetPlay::LoseSeat`). Where the pawn itself goes away on the client (gunners' seats, Assault's own vehicles) its controller's
  `PawnDied` runs there, too, and turns the view towards the middle of the map (yaw of `-Location`): a quirk of UT2004 that shows.
  Assault's fighter and ion cannon show the wreck along its own rotation. Drivers who are shot out of a vehicle are followed as bodies.
- **Link and ball turrets** let their gunner out alive (`ClientKDriverLeave`, twice `FixPCRotation`), so nothing of this happens there.
- **Hits** shake the view (`ClientDamageShake`: `ShakeView` with UT2004's numbers), also of who follows somebody else.
- **A match ends** with `ClientSetBehindView(True)`, `ClientSetViewTarget(x)` and `ClientGameEnded`, an Onslaught or Assault
  round with `ClientRoundEnded` in its place. x is the winner's pawn (which may be ours), the winners' flag base, the lost
  power core, or in Assault the camera that belongs to the objective, with `ClientSetFixedCamera(True)`. Things of the map
  come as references into its package, not by a channel (`FUE2NetScriptHUD::GetPlaceOf`). The view looks down at x from 9
  times its class's `CollisionRadius`; only the map itself stops the camera. Every pawn keeps the pose of that moment
  (`Pawn.TurnOff`), ours included, which goes over to the world layer (`FUE2NetPlay::EndMatch`). The bar shows Assault's
  `GetRoundWinnerString` or how to change the view, never that one was killed. `ClientReset` begins the next round.
- **Assault's clock** shows `RoundTimeLimit` - `RoundStartTime` + `RemainingTime` (`RoundStartTime` is what was left of the match
  when the round began), and `RoundOverTime` once the round has a winner.

### Spectators

A spectator's `ServerMove` moves the server's spectator by `SpectateSpeed * Normal(InAccel) * DeltaTime`
(`BaseSpectating.ProcessMove`, colliding with the world). In the free camera the client steers the server's
spectator toward the camera, and the server's corrections tell it where that spectator is. The server computes
relevancy from its spectator's location, so far players are replicated around the free camera too.

- **Whom one looks at** the server says with `ClientSetViewTarget`: the player's pawn, vehicle or seat, again whenever they get in, out
  or to another seat, and their new body after a respawn. `None` means that our client doesn't know the target yet: it asks with
  `ServerVerifyViewTarget` until it does.
- **How**: `ClientSetBehindView`. From behind the camera goes by our own mouse. Through the eyes of the player it goes by `TargetViewRotation` and
  `TargetEyeHeight`, which come in steps on our controller's channel (`BlendRot`: 24 of the difference per second, at once above 4096
  units). A vehicle or a seat shows its own view (`SpectatorSpecialCalcView`; `AUE2NetSeatView`), and from inside what its driver sees.
- **A driver who can't be seen** (tank, Raptor) is sent only to who follows that vehicle.
- **When they die on foot** the view stays with the body until that is gone, and from inside in its falling eyes; the body itself isn't drawn
  then. Afterwards one looks from one's own place until the server names the new pawn.
- **`ServerViewSelf`** leaves the spectator where the target is, with one's own rotation. Who turns spectator gets the free camera at
  once here; UT2004 looks out of the dead body for some 3 s first.

### Other players

A pawn that somebody else steers gets a place and a speed from the server some ten to twenty times a second. In between UT2004's client moves
it by rules of its own, measured there with a script that logged place, speed, physics and base of each frame.
`FUE2NetSimulatedPawn` does the same (units; the pawn's box is 25 x 25 x 44):

- **Each frame** it goes on first, with the speed it had, and only then the server's word counts.
- **Walking**: along its speed over the floor, up steps of 37, down as far as 25 (else it falls), around other players. An upward speed
  makes it fall at once.
- **Falling**: its place goes on by the speed, then the speed by half of the zone's gravity. Going down, it lands as soon as a floor is
  8 below it. If it walks over an edge, it starts with 0.15 of the gravity.
- **Swimming and flying** (`bSimulateGravity` False): straight on, swimming if the volume it is in is water, else flying. Who first turns up
  inside a volume is taken to be outside of any until they cross a border: such swimmers show the poses of a jump.
- **The server's word** T: a pawn that is at rest is put exactly there and looks for no floor. Otherwise it aims at 2 above T: at once if less
  than 4 are missing, else by half of the way, at most by its radius (25; a fighter 60). If there is no room, exactly T. A speed alone
  changes nothing but the speed.
- **On a mover or a vehicle** the server says the base and how far from it (`RelativeLocation`), and it is carried along in between.
- **Crouching** the place drops by 15.

So others hover by 14 to 24 above the ground downhill, hop a little, and sink by some 4 uphill. It is not pretty, but one shoots at what one sees,
and the server's trace uses its own places in either case.

### Rotations

Scripts carry on with what the engine's functions for rotations give, and some of it goes to the server in steps of 256 units: with a yaw of
1791 instead of 1792 a space fighter's rockets leave 1.4 degrees further to the left. So `USRotation` (`UScript/UScriptRotation.*`)
computes as UT2004 does, measured with 1286 rotations and directions:

- All of it is in single precision, the sine and cosine of the angle as it is, without cutting off full circles first.
- `rotator(V)` counts 65535 units to a circle and cuts off the fraction: the direction of a rotation comes back one unit lower.
- `OrthoRotation` counts 65536, computes the angle in double precision and cuts off the fraction, too. `QuatToRotator` goes that way.
- `QuatFromRotator` goes by the matrix, also where W gets small.

`string(rotator)` shows the angles within one circle, whatever they are.

### Results (local 3369.3 servers, editor `-game` build)

The machine ran several other agents' game instances at the same time (load average 8 to 24), so frame rates varied
from 9 to 140 fps between runs.

| Run | Moves | Corrections | Average / max error | Notes |
|---|---|---|---|---|
| Empty DM-Rankin, route over 12 pickups (nav graph), jump, double jump, two dodges, 73 s, 137 fps | 7132 | **31 (0.4 %)** | 4.2 / 9.3 UU | ledges / landings 13, walls 8, stairs 7, other 3 |
| Same route, two more runs (13-20 fps) | 1436, 940 | 151, 167 | 2.6, 3.6 UU | more moves end in a wall or on a ledge at large frame times |
| Same route with `-UE2NetLag=100`, 73 s, 2 runs | 1880, 8569 | 126, 402 | 2.5, 12.4 UU | the second run got stuck at a wall for a while; the first is like the runs without lag |
| DM-Rankin with 3 bots, route + `hunt=1`, 150 s, 32 fps | 3741 | 201 (5.4 %) | 6.7 / 254 UU | being hit (momentum) and walls; the 254 UU one is a hit. Server log `TestBots scores Player=4/0`; 4 client kill lines "... rode Player's lightning" / "ventilated by Player's assault rifle"; picked up the sniper rifle, health to 199 |
| Standing jump and double jump, 4 standing dodges (9 fps) | 183 | 0 for the jumps, 5 for the dodges | 8.2 / 15.2 UU | dodges land up to a frame apart from the server |
| CTF-Face3, no bots, `route=flag` | | | | "Player took the blue flag!", "Player captured the blue flag!"; the server then changed maps, and the client rejoined CTF-MoonDragon and captured again |
| Spectator, free camera flying across DM-Rankin for 60 s | 874 spectator moves | | | the server's spectator stays 26-82 UU behind the camera across the map (`-UE2NetNoSpectatorMoves`: it stays at the start) |

Also tested:
- Respawn after death and after `suicide`.
- Weapon switching by slot, next and previous (`ServerChangedWeapon`).
- Fire and alt fire (assault rifle ammo 100 to 86, shield gun charge 100 to 75 and back).
- `ServerUse`, `ServerChangeTeam`, `Ready`.
- Chat: `Say` and `TeamSay` came back from the server as `TeamMessage` (logged as `UE2NetPlay: chat from the server`).
- `ServerDoCombo` is sent (not triggered: it needs 100 adrenaline).
- The HUD shows health, adrenaline, the weapon bar, ammo, the first-person weapon and our score.

Regression after the call ordering, role and weapon switching changes (Shipping-equivalent development build, local
3369.3 servers, `-UE2NetTrace`; every run: no crash, 0 bunch errors, only client-to-server functions sent):
- DM-Rankin, no bots, `route=weapons` (every weapon base of the map, the play script's new route) then each slot's fire
  and alt fire: `ServerStartFire` / `ServerStopFire` for the shield gun, assault rifle, bio rifle, shock rifle, link
  gun, minigun, flak cannon, rocket launcher and lightning gun (its alt fire zooms here, nothing sent); self damage
  from point blank shock combos and shield blasts as on UT2004. With 3 bots: deaths and respawns
  (`ServerRestartPlayer`), corrections as before. A long run followed the server's map changes (DM-Corrugation,
  DM-DE-Grendelkeep) with `ServerSetReadyToStart` and went on playing.
- CTF-Face3: take, carry, capture; "Player dropped the blue flag!", "The blue flag was returned!".
- ONS-Torlan / ONS-Crossfire with 2 bots: Hellbender driven about 1400 UU and its gun fired (`VehicleFire`), Manta
  driven and fired, the manual gun turret entered, the minimap and node messages; the announcer now plays the node /
  core announcements (`MessageAnnouncements`, "Blue_powernode_under_construction", "Red_PowerCore_vulnerable").
- Spectating (`?SpectatorOnly=1`, clicks through the X server): `ServerViewNextPlayer`, `ServerVerifyViewTarget`,
  `ServerViewSelf`, the view player bar. The scoreboard (Tab held through the X server) draws, the HUD hidden under it.
- BR-Bifrost with 2 bots: spawn, ball messages ("Othello has the ball!", "dropped the ball", "The ball was
  returned!"), `ServerUse`. AS-Convoy with 2 bots: the objectives, respawns, assault rifle fire; the server's map
  rotation went on to AS-FallenCity and AS-Mothership, where we spawned in a space fighter
  (`ASVehicle_SpaceFighter_Human`, driven until it was shot down).
- Modded ONS (ONS-Tek-)o(-Randomizer-V13, `Mutate TestSpawn`): an Odin driven, fire and alt fire (`VehicleFire`
  / `VehicleCeaseFire`), its charge-up sound and charge beams from its own code; a MantaMirage driven, fired and
  jumped. ONS-Torlan: a manual gun turret destroyed with us in it (`Mutate TestDamage 2000 self`): its gun hidden
  (`ONSManualGun.bHidden`), the base left standing.
- Freon: frozen by the bots, our frozen body seen from behind until a teammate thawed us.

MangoHud (first 30 s of a run, 1280x720 window, editor build, shared machine): empty-server route 137.6 fps average;
DM-Rankin with 3 bots 32 fps; CTF-Face3 21 fps.

Strings: 8-bit strings from the server go through the browser's decoder (`ArenaServerBrowser::DecodeBytes(...,
true)`). The bytes are UTF-8 only when valid UTF-8, else Windows-1252; U+FFFD characters are dropped. Colour codes
(ESC R G B) are kept, in 8-bit and UTF-16 strings, and drawn as coloured runs: `FArenaDraw::TextUT` (HUD, scoreboard,
chat, messages) and `FGUI::Text` (menus, server browser) split a string at each code and draw each run in its colour
with the UT2004 fonts and the caller's alpha. Sizes, sorting and logs use the text without codes
(`StripColourCodes`, `ArenaServerBrowser::StripColours`).

Round 2 (box collision, exact braking, per-surface floor offsets, MoveActor back-off, lifts, vehicles, ladders):

| Run | Moves | Corrections | Average / max error | Notes |
|---|---|---|---|---|
| Empty DM-Rankin route, capsule and no back-off (`-UE2NetCapsuleCollision -UE2NetNoBackoff`), 3 runs | 1475, 2049, 7351 | 213, 81, 168 | 2.8 - 4.9 / 21 UU | 57 of the 168 against walls |
| Same route, box, no back-off, 2 runs | 6053, 2222 | 67, 38 | 8.3, 8.1 UU | 16 and 3 against walls, the server about 2 UU off ours |
| Same route, box and back-off (final build), 4 runs | 9543, 2533, 1673, 6198 | 27, 58, 71, 52 | 3.8 - 8.6 UU | 2 - 11 against walls, 1.7 - 3.2 UU |
| AS-BP2-Outback, walking diagonally into a BSP wall, 50 s | | no back-off 113, back-off 28 | | wall corrections 83 → 10 |
| Movement test (jumps, double jumps, 10 dodges), DM-Rankin | | before 41 (6.0 / 67 UU), after back-off in the air 44 (**2.2 / 11.5 UU**) | | dodge landings now within 1 - 3 UU; most of the rest are jumps against a wall (1.5 UU) |
| DM-1on1-Spirit lift, riding it up and down, 55 s | | **268 → 1** | 8.9 UU → one of 16 UU as the lift starts | comparing relative to the lift; the server drives our movers |
| ONS-Torlan: Manta, Hellbender (driven about 3300 / 1400 UU, in and out), the manual gun turret | | | | `ServerDrive`, the vehicle camera; no corrections while driving (the vehicle is the server's) |
| ONS-Torlan, 2 bots, walk to a Scorpion, Use, drive 13 s, Use to get out, walk on; stock and with ColorfulVehiclesFixV6 (`ColorfulScorpion`) | | walking up to the vehicle: before the phantom fix 24 (25 / 41.5 UU), our pawn against our own `ArenaONS_Vehicle` at the server's vehicle; after it 14 (3.5 / 4.2 UU) | | in on the 2nd Use (1.4 s apart, the first one from 400 UU), `GivePawn` of the vehicle, the chase camera, about 6000 UU driven, out on Use and walking again; the mod run the same |
| DM-CBP2-KillbillyBarn ladder (a server given the client's map paths), climbed 1260 UU at 200 UU/s | | climbing: 0 - 0.3 UU after the first | | the terrain around it: 10 - 30 UU height corrections (world side) |
| DM-Rankin with `TestAdrenaline=1` | | | | `ServerDoCombo`: Speed ("Speed!", GroundSpeed 440 → 616 → 440), Booster (health 150 → 199), Berserk |
| Login name `Net Tester` | | | | the server renames it `Net_Tester`; our player state follows |

Swimming (CTF-Face3's pool, `goto` laps inside it for 33 s; `goto=water` now picks the deepest point of a water
volume's UE2 brush, using the pawn's own collision): before the analog fix, 251 corrections in about 525 moves at a
0.6 input (a constant 88 UU/s speed difference); after it, **38 corrections in 2473 moves (1.5 %), 1.5 UU on
average**. On DM-Antalus the lake's deep part is behind terrain the server's pawn cannot pass either.

Map schema 7 (static mesh collision models, hidden collision meshes, invisible BSP collision), same tests:

| Run | Moves | Corrections | Average / max | Notes |
|---|---|---|---|---|
| DM-Rankin route, 3 runs | 2118, 1051, 925 | 235, 39, 57 | 8.4 / 41, 7.0 / 40, 6.1 / 47 UU | the 235 run spent 30 s stuck at the `houredoorframe` collision model (191 falling corrections); the others have 0 and 19 wall corrections |
| DM-1on1-Spirit pillar push | 368 | **1** (was one per move) | 6.4 UU | the pillar's collision model |
| AS-BP2-Outback wall push | 1673 | 253 (was 28) | 4.4 / 8.9 UU | the server stops at `painting1` 5 - 8 UU before ours |
| Movement test (jumps, dodges) | 2736 | **20** (was 44) | 2.7 / 9.0 UU | |

### Real client reference (OldUnreal 3374)

The reference: OldUnreal's 3374 Linux patch (preview 23) applied to a scratch copy of the player's install (`System/`
copied, the other folders linked read-only), run with its own HOME on its own Xvfb display and driven with xdotool on
that display only. It runs without a CD key (it makes its own `System/cdkey` in that HOME). A UDP logging proxy sat
between it and the server; a small decoder (packet and bunch framing, control strings, function calls by field index
with the parameter types of the scripts) read the captures, and our client went through the same proxy. Servers, all
local 3369.3 dedicated servers on 127.0.0.1 without uplink or stats: stock DM-Rankin, a WS3SPN TAM server with
WSUTComp_V6 (its stats link off), and a Vehicle CTF profile with NewNet weapons (its anti-cheat packages are not part
of it). None of this is in the repository.

| Topic | 3374 client | Ours before | Ours now |
|---|---|---|---|
| Handshake | `HELLO MINVER=3180 VER=3374`; HAVE in USES order, then `PETE`, `REPEAT`, `JOIN`, `OPENVOICE` | HAVE / SKIP in USES order, `JOIN` | unchanged (see "Control channel") |
| Move cadence | `NetMoveDelta` 0.011 s: one `ServerMove` per frame at 50 fps | at most one packet per 1/45 s: below 45 fps two frames per `DualServerMove` | the 3374 rule, capped by `ClientCapBandwidth` |
| Redundant old move | the newest jump / dodge move, else one whose acceleration turned | jump / dodge moves only | as the 3374 client |
| Zero parameters | one 0 bit | sent in full | one 0 bit |
| `InAccel` | the input capped at 3072 UU/s² | `AccelRate` (2048) | unchanged: the native physics caps it to `AccelRate`, the motion is the same |
| NewNet fire | `NewNet_ServerStartFire` with the class's own parameters (stamp, `DT`, view, eye location, believed hit) | the same | unchanged |

Movement against the same servers was compared with `-UE2NetPlayProbe` (the server's state for every move): standing
at a wall on DM-1on1-Spirit and jumping while pressing into it, the server's pawn kept its distance from the wall and
landed walking; ours drifted 2 UU towards the wall in every jump (air control) and then hung in the falling state at
the floor 3.9 UU too low (the box's corner contact refused as a landing). Both are fixed (see "What the server's
physics turned out to be"); the same test now matches to 0.05 - 0.15 UU in height and 0.2 UU from the wall.

Correction rates, our client through the route script (`route=pickups`, CTF-Face3 `route=flag`, with jumps, double
jumps and dodges) for 110 s on an empty local 3369.3 server, editor build:

| Map | Before: corrections / moves (falling) | After (falling) | Average / max error before → after | Left (after) |
|---|---|---|---|---|
| DM-Rankin | 80 / 13881, 0.58 % (42) | 32 / 8736, 0.37 % (13) | 5.6 / 45.5 → 2.4 / 10.8 UU | `houredoorframe` and a step down that block our box where the server's pawn passes, once per lap |
| DM-1on1-Spirit (lifts) | 92 / 16077, 0.57 % (61) | 64 / 6848, 0.93 % (19) | 2.1 / 13.9 → 6.5 / 39.2 UU | a 37 UU step the server's pawn steps up and ours does not (7, depending on the route), stairs walls |
| CTF-Face3 (jump pads) | 92 / 12948, 0.71 % (14) | 75 / 9889, 0.76 % (14) | 11.7 / 39.0 → 10.3 / 38.2 UU | pillar and door frame collision models, jump pad launches one move apart, floor heights of BSP sections |
| ONS-Torlan (terrain) | 83 / 12624, 0.66 % (30) | 76 / 9507, 0.80 % (9) | 4.1 / 20.8 → 4.8 / 12.9 UU | height only (43): the road trims' collision model is flat where the server's floor rises and falls 3 - 10 UU |
| AS-Convoy | 207 / 9589, 2.16 % (59) | 49 / 10330, 0.47 % (22) | 3.0 / 38.2 → 7.9 / 38.3 UU | before: a correction every move after `RoundEnded` (`PHYS_None`); walls of the spawn trucks |

"Before" is the build with the old physics, run with `-UE2NetLegacyMoves`; "after" sends at the 3374 cadence, so the server
checks more moves per second (a `DualServerMove`'s first move is never checked), and the frame rate (so the number of
moves) differed with the load other work put on the machine (60 - 145 fps). The falling corrections (jumps, dodges,
falls along walls, landings) dropped on four of the five maps (CTF-Face3: 14 and 14); most of what is left is geometry (collision models, BSP edges and
terrain under static meshes), checked per spot with the correction log's `details` line (our and the server's
velocity, the move's length, our floor component).
The offline movement rig (`DM-1on1-Spirit -MoveTest=all,weapons -benchmark -fps=60`) passes all its checks with
these changes (297 on 2026-12-30).

### Step 4 open problems

- Static meshes with a UE2 collision model, and terrain, differ from our runtime collision (see above). A wall the
  server's pawn stops at a few UU away from ours gives a correction every checked move while we push into it.
- Swimming at the surface (in and out of the water) is a few UU apart from the server.
- Jump pads launch our pawn one move later than the server's (the pad's actor tick, not the move), and replayed
  moves do not touch pads.
- UE2 merges a held-back walking move into the next one (`ReplicateMove`); we send each physics step as its own move.
- No "not ready" call exists in 3369; tournament ready-up uses `ServerReStartPlayer` while the match waits.

### Offline gameplay in server worlds

A server's world (`?UE2Net=1`) is a standalone world: `HasAuthority()` is true in it, and the server's GRI phase
makes `IsPlaying()` true too, so neither keeps our offline gameplay code from running there. That code checks
`ArenaUE2World::IsUE2NetWorld(World)` (the `UE2Net` URL option) or the character's `bNetProxy` (our own
`AUE2NetLocalPawn` and every remote `AUE2NetPawn`). What is left to the server, and why:

| System | Online | Why |
|---|---|---|
| Pickups (`AArenaPickup`) | every map pickup is spawned (no local rule filter) but starts hidden and not available; `ApplyPickup` shows the one it matches to a server pickup (one server pickup per local one), its `bHidden` hides it, a closed channel hides it again. `GiveTo` refuses `bNetProxy` pawns: no local health, shield, damage amp, weapon, auto switch, sound, pickup message or respawn timer | UE2 clients have only the pickups the server replicates (`bAlwaysRelevant`, `bOnlyReplicateHidden`); the server gives the item. Before, a server with `MutInstaGib` (no pickups) showed all of ours, and walking over them gave us health and ammo the server never had |
| Damage and deaths | `AUE2NetPawn` sets `bNetProxy`; `AArenaCharacter::Die` returns for `bNetProxy`; `AArenaGameMode::Killed` returns in a server world | volume pain and other code went around `AUE2NetPawn::TakeDamage` (`ArenaDamage::ApplyDamage` -> `ReceiveArenaDamage`): a bot in lava died locally (ragdoll, local score, kill line, rules) |
| Pain, lava and heal volumes | `AArenaPhysicsVolume::CausePainTo` does nothing | UE2 `PhysicsVolume.CausePainTo` is server code (its `PainTimer` is the authority's) |
| Events | `UArenaEventSubsystem::TriggerEvent` / `UntriggerEvent` do nothing (the net layer never calls them) | `TriggerEvent` runs in non-simulated code on the server; what events do (movers, objectives, volumes) arrives as actor state |
| Triggers | event actors only test our own pawn; `AArenaTrigger::Touch` does nothing (no event, no `Message`) | `Trigger.Touch` is server code; its message comes as `ClientMessage` |
| Scripted triggers | `AArenaScriptedTrigger::Run` does nothing | server code |
| Teleporters | no local teleport, not even of our pawn | `Engine.Teleporter` is `bStatic` with `RemoteRole = ROLE_SimulatedProxy`: on a client its `Role` is `SimulatedProxy`, and its `Touch` (which queues the simulated `PostTouch`) is not simulated, so UE2 clients never predict a teleport. The server moves us (`ClientAdjustPosition`, `ClientSetRotation`). Several exits are picked with `rand` anyway |
| Jump pads | only our own pawn is launched (prediction, as before); the server's pawns are skipped | the server launches its pawns; before, every remote pawn on a pad played the pad's sound |
| Map UScript | `ArenaUScriptHooks::LevelBuilt` is not called (no `FUSGameWorld`, no map script actors with `Role` 4) | the server runs them; the script mirror (`UE2NetScriptHUD`) has its own simulated copies and does not use `FUSGameWorld` |
| DOM | `EnsureReachable` (moving points to where bots reach them) does not run, so our points stay where the map has its `xDomPointA` / `xDomPointB`. A map's points are static actors and the server sends no `Location` for them; should one ever come, `ApplyDomPoint` moves our point onto the floor under it when they are more than 1.5 m apart | before, DOM-Access's points were drawn 37-38 m away from the server's (`DOM: point A ... is not reachable for bots, moved to ... (3809 away)`) |
| ONS links | the client asks for the server's links as `ONSHUDOnslaught` does: `ServerSendPowerLinks` on our `ONSPlayerReplicationInfo`; the answer (`ClientReceivePowerLink(From, To)`, `ClientRemovePowerLink`, `ClientPrepareToReceivePowerLinks` for a new setup) replaces our node links and link beams (`UArenaRules_ONS::NetAddLink` ...). A node with `CoreStage` 255 (not in the server's setup, `PowerCoreDisabled`: `bHidden`) is hidden, without collision, and left off the HUD map | the link setup is not a replicated property: `ONSPowerCore.PowerLinks` is built per machine, and servers pick any setup (`?LinkSetup=`, custom setups); our map's "Default" setup was drawn before |
| Invasion HUD | the wave number from `InvasionGameReplicationInfo.WaveNumber` + 1; no local wave count, countdown, monsters left, team lives or boss bar; the UT HUD radar shows the server's monsters (`AUE2NetPawn::bNetMonster`) | our wave state does not run there (it showed "0 / 16", "0 s"); the server's wave messages (`InvasionMessage`, `InvasionTimerMessage`) come as messages |
| Nav graph | not built, unless the play script walks (`route=`, `goto=`) or `-UE2NetNavGraph` is given; every `GetNavGraph()` user takes null | it is for bots (ONS-Dria: 14 s, 213233 nodes) |
| ONS vehicle bays | none (`SpawnFactories`) | see "Vehicles, ladders, lifts, death camera" |

## Testing, evidence, open problems

Tested against local dedicated servers (`Scripts/ut2004-test-server.sh`, native Linux 3369.3, bound to
127.0.0.1, no uplink), plus single approved spectator joins on a live 3374 ONS server.

| Check | Result |
|---|---|
| Handshake | HELLO, CHALLENGE, LOGIN, USES (204), WELCOME, JOIN; server log `Open myLevel ...`, `New Player Player` |
| Decoding | DM-Rankin, 3 bots, 80 s: 403 actors opened, 5444 properties, 401 function calls, **0 bunch errors**; GRI, PRI names, pawn locations sane |
| Stay connected, disconnect | 80 s connected, then the server logs `Close TcpipConnection` at our quit |
| Map changes | two server travels followed, 0 errors |
| Missing packages | with no install (178 packages missing), SKIP keeps the numbering right: GRI and PlayerController decode |
| Client to server call | `ServerViewNextPlayer` answered by `ClientSetViewTarget` |
| Downloads, HTTP redirect | 3SPN TAM server (`3SPNv3141.TeamArenaMaster`) on the custom map DM-CBP2-Griffin; the client's install has neither the map, its texture package `R3tex` nor `3SPNv3141.u`. All three were fetched as `.uz2` from a local `python3 -m http.server`, GUIDs match, files byte-identical. The map converted in 0.4 s, loaded and rendered. `3SPNv3141.Misc_Player`, `Misc_Pawn`, `Misc_PRI`, `TAM_GRI`, `TAM_TeamInfo`... decode with 0 bunch errors |
| Downloads, file channel | the same 49.5 MB with `-UE2NetNoRedirect`: 56 s at `MaxInternetClientRate=1000000` (about 9 KB/s at the stock 10000), then converted, loaded and joined with 0 bunch errors. A redirect 404 falls back to the file channel |
| Download refused | `AllowDownloads=False`: each request is answered by an empty close; the packages are `SKIP`ped and the join goes on (228 packages) |
| No install, stock packages | the client's "install" is an empty folder. 202 stock packages were skipped at once with the warning, and only the 3 custom packages were downloaded; JOIN after under 1 s. Live, on a 3374 ONS server (ONS-Torlan, file channel only) without the install: 137 stock packages skipped, no download requests, JOIN after 9 s (map load), 78 actors, 0 bunch errors |
| Mod in the UT2004 folder, other version | the install's `3SPNv3141.u` replaced by another package (not in `Manifest.ini`): it is downloaded, and its classes decode (24 actor opens, 0 bunch errors) |
| Stock version mismatch | the install's `XGame.u` replaced by another package: the join is cancelled with "Version mismatch: the server's XGame is another version ..." |
| Time limit | stock server rate (10000), `-UE2NetDownloadTimeLimit=120`: cancelled after 15 s with "49.4 MB left at 7.2 KB/s"; the join does not go on |
| Large map over the redirect | a 114 MB map (DM-CBP2-Griffin padded with 80 MB of random data, a 96 MB `.uz2`) while the server announced the original 30 MB file with the same GUID: used with the size warning, converted, loaded and joined, 0 bunch errors |
| Map names with "][" and other characters | local replica of a VCTF server on `VCTF-Arcade][Blocktastic]-Rev2`: the map converts, `ArenaRuntimeMap::GetMapDir` finds its folder (the converter's file-safe name, `maps/VCTF-Arcade__Blocktastic_-Rev2`), it loads and renders, and the join decodes 214 actors with 0 bunch errors. Download names may use any printable ASCII except `/ \ : * ? " < > |` (`{V][M}`, `(v4Fix)`, `R!P`, spaces) |
| Live, ProTheory (WS3SPN_V6 TAM + WSUTComp_V6) | 11 missing packages, 61.8 MB. The redirect's `DM-Rankin-NE2` has another GUID (stale) and is rejected, so the map came over the file channel at 21 KB/s (the server's cap) in 20 min. The other 10 came from the redirect in seconds; `itsfake.u` and `AntiTCC_2026r4.u` 404 there and came over the channel. All GUIDs match. The map converted in 1.0 s (0 errors) and loaded, and the join reached JOIN. Over 3 min spectating: `WS3SPN_V6` (`Misc_Player`, `Misc_PRI`, `TAM_GRI`, `TAM_TeamInfo`, `TAM_Mutator`, `TAM_Warmup`, pickups...) and `WSUTComp_V6` (`UTComp_PRI`, `NewNet_PRI`, `UTComp_ServerReplicationInfo`, `TimeStamp_Pawn`...) decode, 2880 properties and 4023 calls, 0 bunch errors. The old 10 min limit had cancelled the first try; the limit is now 30 min |
| Net cache reuse | rejoining with the filled net cache: 0 missing, conversion "1 unchanged" in 0.0 s, map loaded |
| Step 3, DM-Rankin, 4 bots | 95 s spectating: 520 actors, 0 bunch errors; bots shown with their own characters and skins, running and shooting; the followed bot changes on fire, alt fire gives the free camera and back; 269 projectiles flown (average 39 m); shown vs received pawn position at each update: average 20 cm, max 2.2 m; 63 of 67 pickups matched (the rest: dropped weapons); 8 kill lines. The scores and deaths the client logged at 70 s and 90 s (`-UE2NetSpectateScript` `scores`) equal the server's (`TestBots scores` log lines); the 8 kill lines equal the 8 deaths on the server in that time |
| Step 3, CTF-Face3, 6 bots | 120 s: 649 actors, 0 bunch errors; flags carried by their holders, dropped, returned; CTF messages and announcer; team skins; scoreboard with names, scores, team scores (0 - 1), score limit and remaining time; client scores at 105 s and 115 s equal the server's |
| Step 3, DOM-Access, 6 bots | 80 s: 0 bunch errors; the HUD's A / B points follow `ControllingTeam` (white, blue, red, blue), team scores |
| Step 3, ONS-Torlan, 8 bots | 90 s before the `Quat` fix: 4300 struct read errors on vehicle state structs. After it: 1171 actors, 23697 properties, **0 bunch errors**; vehicles with their meshes, orientation from the quaternion, drivers inside them (camera behind the vehicle), 798 projectiles. One live join (3374 ONS server, spectator, 150 s): 0 bunch errors, the parked vehicles' states decode to unit quaternions and neutral inputs |
| Step 3, FPS (MangoHud, 1280x720 window, editor binary, other agents' work on the same GPU) | DM-Rankin 69.7 average, CTF-Face3 74.6, ONS-Torlan 79.3 |
| Step 3 game objects, ONS-Torlan, 10 bots | 95 s: 1016 actors, 26755 properties, 0 bunch errors; all 7 cores / nodes matched by map actor name, their stage / team / health follow the server (logged per change: nodes constructing, built, destroyed and rebuilt; the minimap and core health 100 / 89 follow); vehicles with their art (rig types) and other meshes, 1104 turret aim updates, 470 weapon flashes, 13 seated drivers / gunners (Manta riders, turret gunners), 6 wrecks; ONSOnslaughtMessage texts and colours from the class's own `GetString` / `GetColor` ("Red Team PowerNode is under Attack!" ...) |
| Step 3 game objects, BR-Colossus, 8 bots | 80 s: the ball carried by its holders, thrown, dropped (loose: `FullBomb` at 1.5), as the HUD's ball icon; `xBombMessage` from `GetString` ("Motig has the ball!", "... dropped the ball!") |
| Step 3 game objects, AS-Convoy, 8 bots | 100 s: 5 of the server's 8 objectives matched (the other 3 are left out by our rules), active / completed / critical from the server, the round time pod counting `RoundTimeLimit` down |
| Step 3 regression, CTF-Face3, 6 bots | 75 s: 0 bunch errors, flags, CTF messages, 161 of 161 pickups matched |
| Step 3 game objects, live 3374 ONS server (spectator, 150 s, nobody playing) | 0 bunch errors; 7 / 7 nodes matched (neutral nodes, active cores at full health), 13 turret seats and 9 turret guns |
| Step 3 follow-up, ONS-Torlan, 10 bots | turret aim check (settled guns within their limits, 67 checks in 90 s): the barrel is **2.7 deg** off the server's aim point on average (Scorpion 1.9 .. 2.6, Manta 0 .. 0.5, Hellbender rear gun, turret 2.9 .. 3.5; max 28 on a moving vehicle). Before the per-class limits and the shared yaw / pitch bone the Manta's guns were 22 deg off |
| Step 3 follow-up, ONS-Adara, 10 bots | SPMA (ONSArtillery) 6 of 6 and Paladin (ONSShockTank) 8 of 8 wheels found from the class's wheel subobjects; screenshots show their wheels on the ground. Riders with the 2004 characters' own `Vehicle_Driving` |
| Step 3 follow-up, AS-Convoy / AS-Glacier, 8 bots | all **8 of 8** (Convoy) and **13 of 13** (Glacier) server objectives matched; Convoy: the Lock Panel and the bonus Gate Terminal current, then the Bridge Controls after the panel was completed; Glacier: the two "Operate" objectives of one priority current at once, completed in turn; the bot-only HoldObjective0 inactive |
| Step 3 game objects, FPS (MangoHud, same setup, heavier GPU sharing than the row above) | ONS-Torlan 24.0 average, BR-Colossus 19.7, AS-Convoy 17.4, CTF-Face3 22.8 (CTF has no vehicles: the drop from the earlier row is the shared GPU) |
| Offline gameplay off in server worlds (see "Offline gameplay in server worlds"), local 3369.3 servers | DM-Deck17 + `MutInstaGib`: before, our 72 pickups all shown with the server sending none, and walking the pickup route gave "Health Vial" / "Carbine Ammo" and health 115 → 130 → 145; after, "72 of ours, 0 matched, 0 shown, 72 hidden", health 100. DM-Deck17 stock: 87 of 87 matched, hidden ones shown again on respawn (17 hidden at 30 s, 8 at 60 s), 1 server pickup not ours drawn from its mesh; 0 local events; walked into `Teleporter3`: no local teleport, the server's correction put us at `Teleporter4` (4650 UU); our jump pad launch still predicted. ONS-Dria with `?LinkSetup=Four_Nodes`: 6 links from `ClientReceivePowerLink` replace our 10 "Default" ones, 4 nodes `CoreStage` 255 hidden, HUD map shows the server's setup; a Scorpion (`ONSRV`) entered and left with Use; 73 of the server's 87 pickups matched. DOM-Access: our points no longer moved 37-38 m. Invasion: wave from `WaveNumber` ("Wave 4 in Grendelkeep" on the scoreboard), radar dots for the server's monsters. No local `Kill:` line in any server run; 0 bunch errors. Offline DM-Deck17 / ONS-Dria / DOM-Access with 6 bots unchanged: lava kills, bot jump pad launches, teleports, weapon pickups, nodes built, vehicles, DOM points moved for bots and claimed |

Open problems:

- ClientValidate response not seen live (no server asked); its format is read from the 3374 client. The 3369
  server triggers it natively (`PlayerController.ClientValidate` is a native event); no local server setting that
  sends it was found, so it is still untested.
- Mod HUDs, scoreboards, their message lists, mods' client code and mods' menus run in the script VM ("Mod HUDs and
  scoreboards", "Mods' client code", "Mod menus"; what the menus leave out is listed there). Not done:
  keys for interactions other than fire and the wheel,
  `Canvas.DrawActor` overlays (a script weapon's own first-person drawing, sniper zoom in script: ours draws the view
  model), other structs than vectors and rotators in calls to the server. The script weapons, the stand-ins' fire timing
  and the emitter changes are not tested yet. Player characters that exist only in a server's packages: UE2 finds a character
  by its `.upl` record, which is never downloaded, so a stock client shows the default model as we do.
- The real client reference (see "Real client reference") covers the handshake, moves and NewNet fire. Not compared
  yet: vehicles (`ServerDrive`), spectator moves in the free camera, and the 3374 client against a 3374 server.
- Downloads: no size limit or eviction for the net cache yet.
- The live 3374 server's answers to file requests are only seen through refusals from a build without the index
  rotation fix. With the fix, no live request was made: every missing package there was stock. Locally, 3369 refusals
  of 3 requests in a row on channels 1, 2 and 3 take 0.1 s in total.
- Stock packages come from the installer's `Manifest.ini`. Without an install there is no manifest: the content cache's
  folder rule then also counts mods that were in the UT2004 folder at conversion time as stock. The content cache does
  not copy `Manifest.ini` yet (`ArenaConvScripts` could).
- Packages added by the OldUnreal 3374 patch are not in the retail manifest. A server's version of one, if missing
  locally, is requested like a mod package; the server refuses it in about 0.1 s.
- Resources used only by mod classes are converted on demand (see "Mod client-side code"): sounds, textures,
  materials and fonts. Static meshes and animations of mod packages are not.
- Only one converted copy per package name: a downloaded package with the name of one in the custom content folder
  uses the custom content's conversion. Two servers with different versions of the same package name re-convert it
  when the other one is joined.
- Converting a map also re-exports the stock material json files it uses into the content cache (the exporter
  rewrites them; the output is the same for the same converter version). The custom content scan does the same.
- **Map identity**: the converter writes the map package's GUID into `map.json` (`package_guid`). At `WELCOME` the
  client compares it with the server's map GUID (caches from before that field: the GUID of the install's map of
  that name). Another map with the same name is not shown: the join fails and says so ("The server's DM-Rankin is
  another version than the converted one (GUID ..., ours ...)"; during a map change the loading screen says it). Checked with a local
  server whose `DM-Rankin.ut2` was another map. A server's map is never replaced by another layout either: before,
  a VCTF map (prefix "VCTF", not "CTF") failed our CTF rules' check and the client built CTF-Face3 in its place, so the
  pawn walked in the wrong level (5360 corrections in 180 s on the replica server); VCTF maps now count as CTF maps,
  and `?UE2Net=1` worlds always use the server's map.
- Not tested against real UT2004 redirect servers (only the local `http.server`).
- `CompressedPosition`'s first byte stayed 0 in step 3 as well (the pitch comes with `ViewPitch`); the yaw byte is
  right (bots face where they run).
- Generic struct serialization is checked with `AnimRep`, `HitFXData` and the ONS vehicle states (with the `Quat`
  rule), and Assault's turrets and sentinels. A function call named `Server...` arriving from the server
  marks a misread bunch: the rest of the bunch is dropped instead of acting on garbage.
- Step 3 gaps: (the free camera's position now steers the server's spectator through `ServerMove`, see "Step 4".)
  Alt fire back from the free camera follows the next player,
  not the previous one (UE2 has no "view this player" call). Turret aim is checked against the server's aim point (see the aim check row). Wheel
  suspension is local (ground traces), not the server's. The hold / use progress bar is counted locally while the
  server says an objective is held. Mod message classes run through the VM as far as it runs their `GetString`; a class
  whose `GetString` returns nothing stays counted as not shown.
- The order of HAVE / SKIP relative to JOIN is settled by the 3374 client's capture (all before `JOIN`, see
  "Control channel"). The file channel request is confirmed by working downloads from the 3369 server.
- While loading a map the game thread does not tick the connection. The server waits for `JOIN`, so this is fine for
  the 2 s loads seen; a very slow load could hit the 20 s timeout of map-change reconnects.

## Hosting: the UE2 server

Host Game (LISTEN and DEDICATED) hosts the match with OpenUT2k4's own server for the UE2 protocol (`Net/UE2Server*`).
Real UT2004 clients (retail 3369 and OldUnreal 3374) and OpenUT2k4 clients, which use the UE2 client above, join it
the same way. UE5's net driver is not used. The server is the mirror image of the client: the same packets, bunches,
channels and package map, with the roles reversed.

### Starting it

| Option | Effect |
|---|---|
| `?UE2Host=1` | `AArenaGameSession` starts `FUE2Server` for the match (its `BeginPlay`) and stops it with the match |
| `?UE2Port=<n>` | UDP game port (default 7777). Server queries are answered on n + 1, the LAN broadcast on 10777 |
| `?UE2Dedicated=1` | no local player of our own: the listen flag in queries is off |
| `?ServerName= ?GamePassword= ?MaxPlayers= ?MaxSpectators= ?LANServer=` | as before (`ArenaHost::BuildServerOptions`) |
| `?Advertise=1` | the master server uplink, only when the option is given (Host Game: "Show in Server Browsers", off by default) |
| `-UE2ServerTrace` | logs every control line, opened / closed channel and function call (`UE2ServerTrace:`) |
| `-UE2ServerBind=<ip>` | binds the game port to one address (default: all) |
| `-UE2NoUplink` | never starts the master server uplink, whatever the options say (tests) |
| `-UE2UplinkMaster=<host:port>` | the uplink talks to this master only (tests with a local stand-in; not in Shipping) |
| `?MapList=A,B,C` | the map rotation (else every stock map of the game type in the install) |
| `?ServerPackages=A,B,C` | replaces the install's `[Engine.GameEngine] ServerPackages` in the USES list (dedicated server ini) |
| `?ShortName= ?AdminName= ?AdminEmail= ?MOTD=<lines joined by \|>` | the GRI's server info (`MessageOfTheDay`) |
| `-UE2ServerTestDrive=<s>` | test hook (not in Shipping): after that time the remote players' pawns enter the nearest free vehicle (tried every second until one is in); with `-UE2ServerTestDriveSeats` only vehicles with a gunner seat |
| `-UE2ServerTestMessages=<s>` | test hook (not in Shipping): from then on, one message every 2 s to each remote player through the game's own path: head shot, multi kills 1..3, then sprees (its own, another player's, that spree ended by it) |
| `-UE2ServerTestGunner=<s>` | test hook (not in Shipping): a bot on foot takes the gunner seat of the free multi-seat vehicle nearest to the first remote player, again whenever it is left |

- **LISTEN** (Host Game page) opens the match with `?UE2Host=1?UE2Port=<HostPort>` and the server options; the local
  player plays in the hosted match.
- **DEDICATED** starts the dedicated server mode of the same executable (`-OpenUT2k4Server -nullrhi -nosound`,
  `Server/Docs/DedicatedServer.md`: no local player, admin console, `MinPlayers` bots) with a UT2004 command line built from
  the Host Game options (`<Map>?game=<class>?MaxPlayers=..?ServerName=..?GamePassword=..?MinPlayers=<bots>?GoalScore=
  ?TimeLimit=?GameDifficulty=?Mutator=?Translocator=?Instagib=`, `-port=<HostPort>`); its log is `OpenUT2k4Server.log`.
  The menu stays open.
- The map must be a UT2004 package the clients have: the converted stock maps (`Imported:<Map>`), or a custom map
  from the custom content folder. A procedural layout cannot be hosted for UT2004 clients (the server does not start,
  and the match runs offline: "Host: the UE2 server could not start").
- Server browsers: the query answers have no `ArenaHost::OpenServerFlag` any more, so OpenUT2k4's browser joins with the
  UE2 client, like any UT2004 server. The players query lists bots and local players too.

### Handshake (server side)

```
client: HELLO REVISION=0 MINVER=3180 VER=3374            (OldUnreal 3374; 3369 clients send VER=3369)
server: CHALLENGE VER=3369 CHALLENGE=<random> STATS=0 SEC=1 GZ=<10..99>   (UPGRADE MINVER=3369 VER=3369 for older clients)
client: AUTH HASH=... GM=... USERNAME= PASSWORD=          NETSPEED <n>     LOGIN RESPONSE=<n> URL=<options>
server: USES ... (one per package)   DLMGR CLASS=Engine.ChannelDownload PARAMS=Enabled COMPRESSION=0   WELCOME LEVEL=<map> GAME=<class> LONE=0
        or FAILCODE NEEDPW / WRONGPW / SERVERFULL / CHALLENGE, then FAILURE <text>, and the control channel closes
client: HAVE GUID=<guid> GEN=<n> (3374 clients send one for every package of theirs with more generations)
        PETE PKT=1 PKG=1, REPEAT <bytes>   (3374 additions: ignored)
        JOIN
```

- `RESPONSE` must be the engine's scramble of the challenge (see "Control channel"); a wrong one gets `FAILCODE
  CHALLENGE`.
- **AUTH**: the server keeps what the stock server makes of `HASH` for kick and ban lists: `MD5("1230asadkgjk358dmvmbjt6838320yjkdhnchjg4958" + HASH)`
  (the salt and format of `UNetConnection::SecureCDKeyHash`, read from the 3374 `Engine.so`). It is stored on the
  connection (`PlayerHashId`) and never logged.
- `NETSPEED` is kept (clamped to 1800..25000, 1000000 on LAN servers). Password and capacity are checked at `LOGIN`
  (`?Password=`, `MaxPlayers` for players and `MaxSpectators` for `?SpectatorOnly=1` logins; bots and the host's own
  players do not count). Tested: our client gets `NEEDPW` / `WRONGPW`, the 3374 client logs `FailCode SERVERFULL`.
- File channels (package downloads) are refused with an empty close: every package of the list is stock (or the
  player's own custom content).
- A packet from an unknown address that does not open the control channel (a refused client's last ack) is dropped
  instead of becoming a connection.

### Package list (USES)

The list is built once per match from the player's install, in the order of UE2's `UPackageMap::AddLinker`: the map
package, then each package it imports (depth first, a package before the ones it imports), then the install's
`[Engine.GameEngine] ServerPackages` (`UT2004.ini`, else `Default.ini`, else the retail list) with their imports, and
the game class's package. Packages flagged server-side only (0x4) are left out, as UE2 does. Each line has the file's
own GUID, package flags, file size and generation count:

```
USES GUID=D17879374594705756AB7D88C47FDF11 PKG=DM-Rankin FLAGS=33 SIZE=13400320 GEN=1 FNAME=DM-Rankin.ut2
USES GUID=17158B3B4FF9A24F520996A03FACE2BE PKG=Engine FLAGS=1 SIZE=2720630 GEN=62 FNAME=Engine.u
...
```

DM-Rankin gives 205 packages (the stock 3369.3 server: 204), CTF-Face3 210. The GUIDs are the ones the stock server
sends; texture packages have one generation in the retail install and two on the dedicated server build, and other
sizes (the server's are stripped), which clients do not mind (they match by GUID). OldUnreal 3374 clients have the
same GUIDs with more generations (Engine 83 against our 62) and answer with `HAVE`, so both sides number by our
generation. Each connection gets its own `FUE2PackageMap` from these lines, `HAVE` / `SKIP` applied at `JOIN`; class
field tables are per connection too, so a client with fewer generations of a package gets the numbering it expects.

### Replication

Every replicated actor is an `FUE2SvActor`: class (or map actor), spawn location and rotation, relevancy (always,
owner only, or by distance) and a bag of property values by key (`"Health"`, `"Teams[1]"`), each with a condition
(everyone, owner only, everyone but the owner, initial bunch only) and whether it is a movement value. `FUE2ServerWorld`
refreshes the bag from our native game every tick; each connection then sends what changed:

- **Shadows**: a channel keeps the encoded bits of every value the client has. A value goes out when its encoding
  differs. A new channel's shadow starts from the class defaults (the UScript loader's default objects), so the
  initial bunch carries only non-default values, as UE2's does.
- **Roles**: the stock server sends `Role` from the client's side (it was seen as `xPlayer.Role = 3` in captured
  traffic: AutonomousProxy, not the server's Authority). Our server does the same: `Role = 3` for the owner's
  PlayerController and pawn, the default (SimulatedProxy) otherwise; the shadow of `Role` starts from the class's
  default `RemoteRole`. `bNetOwner = True` goes to the owner's controller.
- **Reliability**: open bunches and ordinary values are reliable. Movement values (`PawnPosition`, `ViewPitch`,
  moving projectiles, the dropped ball) are unreliable; when their packet is lost (a nak) their shadow is dropped, so
  they go out again if they still differ. Unreliable updates wait until the open bunch is acknowledged (the client drops
  bunches for channels it has not opened). A channel with 48 reliable bunches in flight gets no new updates.
- **Relevancy** (UE2 `ServerTickClients`): always relevant actors (game info, PRIs, teams, pickups, flags,
  objectives), the owner's own actors, map actors, and the rest when the viewer sees them: a line of sight test
  against the level's static geometry from the viewer's eyes (the pawn, the followed player, the spectator) to the
  actor and a little above it, every 0.2 s, kept relevant 5 s after the last sight (`RELEVANT_TIMEOUT`). Attachments,
  link beams, shields and vehicle guns follow their pawn or vehicle (`RelevancyParent`). Channels of actors that stay
  out of sight close after those 5 s.
- **Bandwidth** (`NETSPEED`): each client has a byte budget refilled at its net speed (clamped to 1800 .. 25000, LAN
  servers up to 1000000), at most half a second ahead; everything queued for it (bunches, calls) is charged. Actors due
  for an update are sent in order of priority x time since their last update (UE2 `NetPriority`: pawns and the
  controller 3, projectiles 2.5, attachments 2, pickups 1.4, PRIs and the GRI 1; the owner's actors x2); once the
  budget is spent the rest wait for the next tick, except the client's own controller and pawn and the game info.
  The summary log counts the ticks that ran out (`saturated ticks`).
- **No partial bunches**: a long initial bunch is split into the open bunch and further reliable bunches (3600 bits
  each).
- **References**: an actor reference is written as its channel on that connection, None while the actor has no channel
  there (like UE2). Before a function call that names an actor (a PRI in a message, the pawn in `ClientRestart`), the
  actor's channel is opened first.
- `bNetTemporary` classes (rockets, flak, link plasma ...) are sent once and closed at once; the client flies them.
  Dead pawns get `bTearOff` (with `TearOffMomentum`, `TakeHitLocation`, `HitDamageType`) and their channel closes 2 s
  later; the client keeps the ragdoll. Either way the actor is never opened again for that client.
- Order: the PlayerController, the game info, level info, teams and PRIs first, then pawns, weapons and attachments,
  then the rest. On join, the GRI, level info, teams and PRIs are sent before the controller, its pawn and weapons
  (the 3374 client's `Weapon.PutDown` reads the GRI: without this it logged `Accessed None 'GRI'`).

| Our actor | Stock UT2004 actor | Values |
|---|---|---|
| the map | `<Map>.LevelInfo0` (map actor) | none (as the stock server) |
| `AArenaGameState` | `Engine.GameReplicationInfo` | `GameName`, `GameClass`, `bTeamGame`, `ServerName`, `ShortName`, `GoalScore`, `TimeLimit` (min), `RemainingTime`, `ElapsedTime`, `RemainingMinute` (once a minute), `bMatchHasBegun`, `bStopCountDown`, `Teams[]`, `TeamSymbols[]` (initial: the signs beside the scores), `Winner`, `FlagState[]`. Invasion is a team game there, its players are all red |
| team scores | `XGame.xTeamRoster` | `TeamIndex`, `Score`, `HomeBase` (the flag base) |
| `AArenaPlayerState` | `XGame.xPlayerReplicationInfo` (`Owner` is the player's own controller: only an owner's calls come through) | `PlayerName`, `Score`, `Deaths`, `CharacterName`, `bIsFemale` (the .upl record's `Sex`), `PlayerID`, `bBot`, `bNoTeam`, `Team`, `TeamID`, `bIsSpectator`, `bOnlySpectator`, `bOutOfLives`, `Ping`, `HasFlag`, `PlayerZone` / `PlayerVolume` (the pawn's zone and named volume as static map references: `GetLocationName` for team chat and the scoreboard) |
| a remote player | `XGame.xPlayer` (owner only) | `Role`, `bNetOwner`, `PlayerReplicationInfo`, `GameReplicationInfo`, `Pawn`, `Adrenaline` |
| `AArenaCharacter` | `XGame.xPawn`; in Mutant `BonusPack.xMutantPawn` (the glow; `MutantPRI` of the GRI says whose) | `PawnPosition` (not owner; `GetPlace`, where a UE2 pawn would be), `ViewPitch`, `AmbientSound`, `SoundVolume`, `SoundRadius` (what its weapon hums: `GetHum`), `Physics` (initial), `PlayerReplicationInfo`, `Health`, `ShieldStrength`, `bIsCrouched`, `bInvis`, `AnimAction` (weapon switch), owner: `Owner`, `Controller`, `Inventory`, `bBerserk`, `GroundSpeed`, `AirSpeed`, `WaterSpeed`, `JumpZ`, `AirControl`; death: `bTearOff`, `TearOffMomentum`, `TakeHitLocation`, `HitDamageType` |
| current weapon | its attachment (`XWeapons.RocketAttachment` ...) | `Instigator`, `Base`, `FlashCount` and `FiringMode` (each shot, from `AArenaWeapon::NetShotCount`), `mHitLocation` / `SpawnHitCount` (assault rifle, minigun) |
| instant hit shots | `XWeapons.ShockBeamEffect`, `SuperShockBeamEffect`, `NewLightningBolt` (short-lived) | spawned at the shot's start, `mSpawnVecA` (end), `HitNormal`, `Instigator` |
| `AArenaWeapon` (remote players' own) | the stock weapon (`XWeapons.RocketLauncher` ...), owner only | `Owner`, `Instigator`, `Inventory` (the next weapon), `AmmoCharge[0..1]`, `ThirdPersonActor` |
| `AArenaProjectile` | `XWeapons.RocketProj`, `FlakChunk`, `FlakShell`, `ShockProjectile`, `LinkProjectile`, `BioGlob`, `Grenade`, ONS projectiles | `Velocity` (initial for `bNetTemporary` classes, else with `Location` while it flies), `Instigator` |
| `AArenaPickup` | `XPickups.*` / `XWeapons.*Pickup` / `*AmmoPickup` (always relevant) | `bHidden` while taken |
| `AArenaMover` | the map's mover (map actor, its own class from the map package) | `SimOldPos`, `SimOldRot*`, `SimInterpolate` (alpha, rate, keys at the start of each move: `AArenaMover::GetNetMoveState`), `RealPosition` / `RealRotation` at rest |
| `AArenaFlag` | `XGame.xRedFlag` / `xBlueFlag`; the map's `xRedFlagBase0` / `xBlueFlagBase0` | flag: `Team`, `bHome`, `bHeld`, `HolderPRI`, `Base` + `AttachmentBone FlagHand` while carried, `Location` when down; base: `bHidden` while the flag is away |
| `AArenaDOM_ControlPoint` | the map's `xDomPointA` / `xDomPointB` | `ControllingTeam`, `bControllable` |
| `AArenaBR_Ball` | `XGame.xBombFlag` | as the flag, with `StaticMesh`, `DrawScale`, `RepSkin`, `SecondRepSkin` and `LightType` of its state (the carrier's team); thrown or lying: `Location`, `Velocity`, `Physics` (2 only while it falls: of a pass UT2004 sends where it is). `bHidden` in the pause after a goal. The GRI's `FlagState[0..1]`, `FlagTarget` (who it is passed to) and `FlagPos` |
| the trail of the ball | `XGame.BombTrail` | `Base`: the ball |
| `AArenaBR_Goal` | the map's `xBombDelivery` | `ExplodeNow`: counts the goals, each makes the clients explode it |
| `AArenaONS_PowerNode` | the map's `ONSPowerNode*` / `ONSPowerCore*` (`UE2SourceName`) | `CoreStage`, `DefenderTeamIndex`, `Health` (as a fraction of the class's `DamageCapacity`, what the HUD shows), `bPoweredByRed`, `bPoweredByBlue` |
| `AArenaONS_Vehicle` | `Onslaught.ONSHoverBike` (Wisp), `ONSRV` (Dustrunner), `ONSHoverTank` (Bulwark), `ONSAttackCraft` (Kestrel), `ONSPRV` (Caravan) | the class's KRigidBody state (`CarState` / `HoverState` / `TreadState` / `CopState`: `ChassisPosition`, `ChassisQuaternion`, `ChassisLinVel` x 10, the driver's controls as range bytes `ServerGas` / `ServerBrake` / `ServerSteering` / `ServerGear` or `ServerThrust` / `ServerStrafe` / `ServerTurn` / `ServerRise`, `ServerViewPitch` / `ServerViewYaw`). The position is the stock vehicle's origin, its mesh's origin: our actor location plus the art's `MeshOffset` (ArenaArtVehicles). Sent at our collision box centre, the clients' Karma chassis floated about 20 UU above the ground and the 3374 client showed "Daredevil!" stunt messages while standing still. `Team`, `bDriving`, `Driver`, `Health`, `bTeamLocked`, `bVehicleDestroyed` / `bDestroyAppearance` / `ExplosionCount`; owner: `Role` 3, `Owner`, `Controller`. Its guns: the class's default `DriverWeapons` (`ONSWeapon` actors on their `WeaponBone`), `CurrentHitLocation` (to everyone but the driver: our turret's aim, 5000 cm out) so the turret turns on the other clients. The Caravan's gunner seat: its `PassengerWeapons` pawn (`VehicleBase`, `Driver`, `Gun`) and that pawn's own gun (its `GunClass`, `ONSPRVSideGun`, on the vehicle's `WeaponBone`, as `ONSWeaponPawn.BeginPlay` / `AttachToVehicle`), with `CurrentHitLocation` from our rear turret's aim. Drivers: `xPawn.DrivenVehicle` |
| `AArenaINV_Monster` | `SkaarjPack.SkaarjPupae`, `RazorFly`, `Manta`, `Krall`, `EliteKrall`, `GasBag`, `Brute`, `Behemoth`, `Skaarj`, `IceSkaarj`, `FireSkaarj`, `Warlord` | as a pawn (`PawnPosition`, `Health`, death) |
| `AArenaAS_Objective` | the map's objective (`UE2SourceName`) | `bActive`, `bDisabled` (done), `DefenderTeamIndex`, `bIsCritical`, `Health` (destroyable ones) |
| the game's own info (the class that `GameReplicationInfoClass` names) | `UT2k4Assault.ASGameReplicationInfo` (`bTeamZeroIsAttacking`, `CurrentRound`, `MaxRounds`, `ObjectiveProgress`), `SkaarjPack.InvasionGameReplicationInfo` (`WaveNumber`, `BaseDifficulty`), `BonusPack.MutantGameReplicationInfo` (who is the Mutant, who the last); LMS: GRI `MaxLives`; ONS players: `Onslaught.ONSPlayerReplicationInfo` | |
| link gun beam / shield | `XWeapons.LinkBeamEffect` while the beam fires (`StartEffect`, `EndEffect`, `bHitSomething`, `Links`, `LinkColor` 0 / team + 1 while linked to a team mate, `LinkedPawn`, `bLockedOn`); `LinkAttachment.Links` and `LinkColor` (`LC_Red` / `LC_Blue` while linking a team mate, `LC_Gold` when powered by links, `LC_Green`); `ShieldEffect3rd(RED/BLUE)` on the shield gun's attachment, shown while the shield is up, `HitCount` with each hit it takes; the owner gets `ClientTakeHit(Drain)` on the weapon's channel | |

Who gets the ball is told to take the launcher (`ClientSetWeapon`), at once and every half second until his `ServerChangedWeapon` names it, as
`BallLauncher.Tick` does; when it leaves him, `ClientSwitchToBestWeapon`. The launcher itself goes a second later, so that his game can put it
away. Joined players' controllers are no `APlayerController`: rules that ask whether somebody is a player must ask for `AAIController` instead.

Onslaught: `ONSPlayerReplicationInfo.ClientShowMap` opens the map of a joined player (after a death, or by the use key at a node), his
`SetStartCore` and `TeleportTo` come back; a wisp is a `WillowWhisp` of his own with its `WayPoints`; Esc opens the login menu of his game
after `ClientReceiveLoginMenu`. Gun turrets (`ONSManualGunPawn`) go out as vehicles with their weapon, breakables as the map's own actors.

Weapon, attachment, pickup and damage type classes come from tables in `UE2ServerWorld.cpp` (our weapon class to the
stock names). Fire sounds come from the stock classes themselves: the weapon's `FireModeClass[mode]` default and its
`FireSound` / `TransientSoundVolume` / `TransientSoundRadius`.

Calls to the clients:

- on join: `ClientSetHUD` (the game's stock HUD and scoreboard), `ReceiveLocalizedMessage(Engine.GameMessage, 1)` ("entered
  the game") to everyone; on leave switch 4
- each new pawn: `ClientRestart(pawn)`, `ClientSetRotation`, then `ClientWeaponSet` once per weapon; `GivePawn` when the
  client asks (`AskForPawn`) or moves without having acknowledged its pawn
- `ClientGotoState('Dead' / 'Spectating' / 'GameEnded')` and `ClientGameEnded` on changes without a pawn
- `ReceiveLocalizedMessage`: kills (`XGame.xDeathMessage`: switch 0 killer / victim / damage type, switch 1 suicides with
  `Engine.Suicided`, `Engine.Fell` ...; `xKillerMessagePlus` to the killer, `xVictimMessage` to the victim), first blood
  (`UnrealGame.FirstBloodMessage`), sprees (`UnrealGame.KillingSpreeMessage`), multi kills (`XGame.MultiKillMessage`, to
  the killer), CTF (`UnrealGame.CTFMessage`: 0 captured, 1 returned, 2 dropped, 3 returned by itself, 4 taken)
- `TeamMessage(PRI, text, 'Say' / 'TeamSay')`: chat, relayed to everyone (team chat to the team; in a game without
  teams `ServerTeamSay` is plain chat, as `PlayerController.ServerTeamSay`). The listen host's own player types with
  T / R (see "In-game chat" below), its lines go out through `UE2ServerHooks::Chat`, and remote players' lines show
  in its console (`ArenaChat::ShowChat`)
- `ClientHearSound(actor, id, sound, location, (volume * 1000, radius, pitch * 1000), attenuate)`: other players' shots
  (PlayOwnedSound: not to the shooter, and `attenuate` False, which puts them into the middle for who looks through the shooter)
- spectators: `ClientSetViewTarget` + `ClientSetBehindView`
- head shots (`XGame.SpecialKillMessage`), picked up items (the pickup's `MessageClass` with its class), the countdown
  (`PlayStartupMessage` 2..4, 5 when the match begins), the end of the match (`PlayStatusAnnouncement` of the game
  class's `EndGameSoundName[0]` to the winners, `[1]` to the others)
- sounds (`ClientHearSound`, from the stock classes' defaults): pickups taken (`PickupSound`), pain, death, landing and
  jumping (`PainSounds`, `DeathSounds`, `Sounds[EST_Land / EST_Jump]` of the character's own sound group: the species of
  its .upl record (`Species=xGame.SPECIES_Merc` ...), its `MaleSoundGroup` / `FemaleSoundGroup` default by the record's
  `Sex`, as `SpeciesType.Setup`: female voices, `xBotSoundGroup` for robots, Juggernauts, Skaarj ...); what hums goes with the pawn
- vehicles: `ClientRestart(vehicle)` and `Vehicle.ClientKDriverEnter(PC)` when a remote player gets in,
  `ClientKDriverLeave` when they get out
- match end: `ClientTravel(<NEXTMAP>, TRAVEL_Relative, false)` to everyone, then the next map loads (below)
- movement: `ClientAdjustPosition` / `ShortClientAdjustPosition` (below)

### Remote players and their input

A client that joins becomes `AUE2RemoteController` (an `AController` with a player state) in our game, its pawn an `AUE2ServerPawn`: it gets a name
(unique like `GameInfo.ChangeName`), its `?Character=`, a team (`?Team=` or the smaller team), and spawns through the
game mode's `RestartPlayer`, so scoring, kills, respawns, team games and bots treat it like any player. It leaves
with `Logout` when the connection closes.
Unreal Engine marks the player state of every controller that isn't an `APlayerController` as a bot's, so `SpawnRemotePlayer` takes that back. Joined
players otherwise get no announcements, voice messages or kill messages of their own.

Moves (`PlayerController.ServerMove`, `DualServerMove`, `ShortServerMove`, read in the formats of
`Net/UE2NetPlay.cpp` and the stock script):

- Moves older than the last one are dropped. A move before `ServerAcknowledgePossession` names the current pawn is
  not applied (the client is sent `GivePawn`), like UE2.
- `OldTimeDelta` / `OldAccel` (a lost move resent in compressed form) are run first.
- View: pitch and yaw from `View` (15 bits each, halved): the controller's rotation, the pawn's yaw.
- Each move is one physics step of the pawn (UE2 `MoveAutonomous`): `UArenaCharacterMovement::SimulateNetStep` with the
  step's inputs (`AArenaCharacter::StepInputOverride`: run, duck, jump pressed when `bJumpStatus` toggles, double jump,
  dodge direction) and `InAccel / 10` as the acceleration. The remote pawn's movement component does not tick by itself.
- `AUE2ServerPawn` goes through the level with UE2's box, landing and height while walking, as our own pawn does on a UT2004 server ("What the server's
  physics turned out to be"). What others shoot at and run into is its cylinder.
- Then the client's `ClientLoc` is compared with our pawn (with the place UT2004's would have: `AArenaCharacter::GetPlace`). UE2 itself corrects anything
  above sqrt(3) UU. Our movement follows UE2's rules but is not bit-identical, so we do it like this:
  - **Something has pushed our pawn since their last move** (a hit, a blast: its velocity is not what that move left): ours is right. They are told with
    UE2's own rule (more than sqrt(3) UU off, and 180 / net speed seconds since the last time) until their moves have ended where ours do for 0.15 s,
    for 2 s at most.
  - **More than 48 UU off**: corrected.
  - **Else their place is right.** Ours goes there (up to a wall, if whole units have put them a bit into it), except when it walks and only the height
    differs by less than 12 UU: it stays on its floor.
  - **Their speed**: their places tell it. If our pawn gets ahead of theirs or falls behind, over 0.1 or 0.4 s and by more than rounding can explain, it gets
    their speed (not on a lift, whose two copies start at different times).
  - **Landing**: they may have landed a move earlier. If their places are equally high, 2 to 10 UU, above a floor for three moves while our pawn falls, it
    has landed too.
- `ClientAdjustPosition` (or `ShortClientAdjustPosition` when our velocity is zero) is sent at the end of the tick, at most one per player and
  tick, unreliable, as UE2's `SendClientAdjustment`, with place, velocity and physics as they were after the move it answers.
- `TurretServerMove`, `DualTurretServerMove` (a gunner of an original client) turn the view.
- UE2 also confirms the position at least every 0.3 s. That is where a client learns its ping from (`LongClientAdjustPosition` sets `PRI.Ping`; without
  it a client on a fast connection shows "999"). A confirmation carries our velocity, and the client corrects itself if that differs by 3 UU/s or more. So
  ours confirms a move once both have gone alike (less than 2 UU/s apart) for 0.4 s. Dead and spectating players get a `ShortClientAdjustPosition`
  every 0.3 s (their state and view point).

Other calls:

| Client call | Effect |
|---|---|
| `Weapon.ServerStartFire(mode)` / `ServerStopFire(mode)` | the pawn fires its weapon (switching to it first if needed) |
| `xPawn.ServerChangedWeapon(old, new)` | weapon switch |
| `ServerReStartPlayer` | respawn when dead (`AArenaGameMode::RequestRespawn`) |
| `ServerUse`, `Suicide`, `ServerChangeTeam(n)` (team games: switches and dies, like UT2004) | as in our game |
| `ServerSay` / `ServerTeamSay` | chat |
| `xPlayer.ServerDoCombo(class)` | speed / berserk / booster / invisibility combo |
| `ServerViewNextPlayer`, `ServerViewSelf` | spectators and who is out of lives: follow the next player (`CanSpectate`: who is out of lives sees the living only, in team games those of their team), free camera from where that one was |
| `ServerSpectate` | (Fire after the last death) watching the others from now on |
| `ServerVerifyViewTarget` | the client is told its view target again |
| `ONSPlayerReplicationInfo.ServerSendPowerLinks` | `ClientReceivePowerLink` for every link: without it the radar map of Onslaught stays empty |
| `ServerUpdatePing`, `ChangeName`, `AskForPawn`, `ServerAcknowledgePossession` | as UE2 |
| `PlayerController.ServerDrive(forward, strafe, up, jump, view)` | the driven vehicle's controls (UE2 `ProcessDrive`: / 5000) and aim (`GArenaONSExternalInput` in `ArenaONS_Vehicle.h`) |
| `Vehicle.ServerChangeDriverPosition(n)` (number keys while driving) | seat change: 1 the driver's seat, 2 the gunner seat (`LeaveSeat` + `EnterSeat`, when the seat is free) |
| `Vehicle.VehicleFire(alt)` / `VehicleCeaseFire(alt)` | the vehicle's (or gunner seat's) guns |
| `ServerUse` in a vehicle | gets out |
| `xPawn.ServerThrowWeapon` | throws the weapon in hand (`Weapon.CanThrow`): it flies, lies down on the floor and can be picked up, by the one who threw it once it has left them |
| `PlayerController.ServerDropFlag` | the flag flies off, tumbles, lies on its side and goes home after 25 s |
| `Vehicle.ServerPlayHorn(n)` | the vehicle's horn, for everybody, at most every 3 s. Horn 0 of a driver with a free gunner's seat calls the first bot of the team on foot who sees them within `TransientSoundRadius` (600 UU): the bot follows and gets in when near enough (`SquadAI.CheckVehicle`), and has its old orders back when it leaves the seat. Both fire buttons of the Hellbender's driver (`ONSPRV`) are horn 0 |
| `UnrealPlayer.ServerTaunt(name)` | the gesture, seen by everybody, if the player's species has it (`xPawn.FindValidTaunt`) |
| `PlayerController.BecomeSpectator` | during the match: the pawn dies (with it the vehicle that it drives), the player leaves the team and watches. Refused while watching already or without room (`MaxSpectators`) |
| `PlayerController.BecomeActivePlayer` | from watching to playing: the smaller team, no score, state `PlayerWaiting`; Fire (`ServerRestartPlayer`) brings the pawn, as on UT2004's own servers (measured). Refused while playing, without room (`MaxPlayers`) or with limited lives |
| `PlayerController.ServerSpeech(type, index, callsign)` | voice messages, taunts and orders. Bots take orders and answer |
| `ONSPlayerReplicationInfo.SetStartCore`, `TeleportTo` | the node to start at in Onslaught's map window, and the teleport from node to node |

Throwing, dropping the flag, horns, gestures and voice messages are one piece of code for joined players, the host and own games:
`ArenaCommands.*`. Who dies on foot drops the weapon in hand (`Pawn.Died`: `HolderDied`, then `TossWeapon`), bots included.

The voice messages are chosen in UT2004's own speech menu (`XInterface.ExtendedConsole`, state `SpeechMenuVisible`), which runs as script in
`FArenaScriptPlayer`: `ToggleSpeechMenu`, `SpeechMenuKey` (`KeyEvent`), `DrawSpeechMenu` (`PostRender`). In own games what it asks of a server ends in
`ArenaCommands` (`CallRemote` in `ArenaScriptHUD.cpp`), on UT2004 servers it goes to the server. The match menu's Spectate / Join button sends
`BecomeSpectator` / `BecomeActivePlayer` (`FUE2NetPlay::SwitchSpectating`).

### Match end and map rotation

When the match ends every remote player goes to `GameEnded` (`ClientGameEnded`, with or without a pawn, as `PlayerController.GameHasEnded`), when a round
does to `RoundEnded` (`ClientRoundEnded`). They see what the player at this computer sees (`AArenaGameMode::ShowEnd`): the winner, the winners' flag base,
the core that blew up, or one of the map's cameras (Assault) (`ClientSetBehindView` / `ClientSetFixedCamera`, `ClientSetViewTarget`; that actor is then
always relevant), and hear the game class's end announcement. `ClientReset` begins the next round. Every pawn
stops where it is (`AArenaGameMode::EndMatch`: velocity 0 and no movement, as `Pawn.TurnOff`), bots included. The
stock client does not open the scoreboard by itself in `GameEnded` (only its `Dead` state does, once the view target
stops): F1 (ShowScores) shows it, with the final scores. Monster deaths
send no death message (`GameInfo.Killed`: only `bIsPlayer` victims); Invasion's death messages use
`SkaarjPack.InvasionDeathMessage` ("a monster").

At the end of the match (20 s after it ended, as before) a hosting game mode asks `UE2ServerHooks::TravelToNextMap`:
the next map of the rotation (`?MapList=`, else every stock map of the game type in the install, in name order;
`TravelToMap` goes to a given one), the same options with that map, `ClientTravel(<MAP>, 2, false)` to every client
(the stock server's form: map name upper case, `TRAVEL_Relative`) and `OpenLevel`. The server stops with the old world
and starts with the new one on the same port; clients reconnect and get the new `WELCOME`. Tested: DM-Rankin, then
DM-Rrajigar, then DM-Rustatorium, with the 3374 client and ours following both changes.

### Kick and ban (host admin)

The pause menu of a hosting game has an **Admin** tab (UT2004's `UT2K4Tab_AdminPlayerList` idea): the connected
UE2 players with their ping and the start of their player id, **Kick** and **Ban** for the selected one, and the ban
list with **Unban**. A ban keeps the player id from AUTH (the stock server's salted CD key hash), so it holds across
names; a banned player gets `FAILCODE LOCALBAN` ("You are banned from this server.") at login. Bans are saved in
`UArenaUserSettings::HostBannedPlayers` ("id|name"); a dedicated server keeps its own (`ArenaHost::SetUE2BanStore`).
API: `ArenaHost::GetUE2Players / KickUE2Player / GetUE2BanList / UnbanUE2 / UE2ServerSay`. Test hook in a match's
`-AutoMenuScript`: `AdminKick=<name>`, `AdminBan=<name>`. Tested: our client kicked ("You have been kicked from this
server."), the 3374 client banned and then refused (its log: `FailCode LOCALBAN`, the stock "Your IP address has been
banned on this server." dialog).

Pings come from the server's own measure (the time from a packet to its ack, smoothed), since UE2 clients report
theirs only after position corrections, which a trusted client rarely gets.

Game events reach the server through `UE2ServerHooks` (called from `AArenaGameMode::Killed` and the flag events).

### Master server uplink

`FUE2MasterUplink` (`Net/UE2ServerUplink.*`) registers the server with the OldUnreal master servers
(`[IpDrv.MasterServerLink] MasterServerList` of the 3374 patch, `ArenaServerBrowser::GetMasterServers`). It is created
only with `?Advertise=1` (Host Game "Show in Server Browsers", `UArenaUserSettings::bHostAdvertise`, now off by default)
and never with `-UE2NoUplink`. The protocol was read from the 3374 `IpDrv.so` (`FMasterServerUplinkLink`; the enum
names from `IpDrv.u`):

- TCP to the master (28902), every message framed as `[int32 length][payload]` in UE2 archive encoding. The master
  speaks first: a challenge string.
- The server answers: CD key hash, `MD5(key + challenge)`, `"UT2K4SERVER"`, int version (3369), byte platform (8 on
  Linux), language `"int"`, int match id (-1), byte bIgnoreUTANBans. The key is the install's CD key, generated into it
  when it has none, as for the client (`UE2NetCDKey`).
- `"APPROVED"`: the server sends int behind-NAT (0) and int GameSpy link (0). `DENIED` / `UPGRADE` end the uplink for
  the match; anything else retries after 30 s with the next master of the list.
- The master asks for UDP heartbeats (`byte 0, byte type, int code`); each is answered from the matching socket
  (type 0: the query port, 1: the game port) with `80 00 00 00, type, code` to the master's address at its TCP port.
  `byte 1, int period, 3 dwords` ends that phase.
- Then the server sends `STM_MD5Version` (`byte 4, int -1`) and `STM_GameState` (`byte 1`, the connected clients'
  addresses, the server line: ports, name, map, game type, players, max players, flags, rules, players) every 60 s.
- Master commands: client CD key challenges (`ClientValidate` to that client; its `ServerValidationResponse` goes
  back as `STM_ClientResponse` with its AUTH hash), kicks (auth failed, banned, duplicate key, modified client),
  match id, `CheckOption` (answered with an empty value). `UpdateOption` (a master changing the server's ini) and MD5
  updates are ignored.

Test (local only): `-UE2UplinkMaster=127.0.0.1:<port>` (not in Shipping) replaces the master list with a stand-in
master, a small Python script on 127.0.0.1 that plays the master's side. The server logged in (32-digit hash and
response, `UT2K4SERVER`, 3369, platform 8), answered both heartbeat requests from UDP 7787 (game) and 7788 (query),
sent its MD5 version, a 258-byte game state (name, map, `xDeathMatch`, rules) and answered `CheckOption`.

The uplink keeps one link per master group (the masters of a group share their lists). One real test, approved by the
user: a dedicated, password-protected DM-Rankin server without bots named "OpenUT2k4 uplink test - do not join", listed
for 10 minutes. Both groups accepted it (`ut2004master.333networks.com` and `utmaster.openspy.net`: challenge,
`APPROVED`, heartbeat phase with a 120 s period and no UDP heartbeat requests, game state sent), and a list query found
it on both (333networks: "<address> 7787 7788 OpenUT2k4 uplink test - d DM-Rankin", openspy: the full name). No
query came back from the internet to the query port in those 10 minutes, and 333networks' web list (which shows the
servers its query daemon reaches) did not show it: the router's NAT most likely drops incoming UDP to the game and
query ports. Nothing was changed on the router or the system. After the stop, openspy dropped the server at once,
333networks after its own timeout.

### In-game chat (ArenaChat.h)

Our game has UT2004's chat input for its local player (`Source/OpenUT2k4/ArenaChat.h/.cpp`), offline, hosting and on
UT2004 servers:

- **Keys**: T = `Talk`, R = `TeamTalk` (the stock `DefUser.ini` bindings), Y also opens team chat. They open the typing
  line with `Say ` / `TeamSay ` typed, as `Console.Talk` / `TeamTalk`; Enter sends it (a line that is not a Say /
  TeamSay runs as a console command, like the stock console), Escape clears the line and then closes it, Up / Down
  step through the last 16 lines, Left / Right / Home / End / Backspace / Delete edit. While it is open an invisible
  widget holds keyboard focus (characters with the keyboard layout and IME), the game gets no keys; keys held when
  it opened are released (`FlushPressedKeys`). The pause menu closes it.
- **Look**: `HUD.DrawTypingPrompt`: `(> Say hello_` in the console font and `HUD.ConsoleColor` (153, 216, 253), one
  line under the console messages (`AArenaHUD::DrawKillFeed`).
- **Console**: `say <text>` / `teamsay <text>` (exec functions of `AArenaPlayerController`), also `Talk` / `TeamTalk`.
- **Routing** (`ArenaChat::Send`, 128 characters, colour codes stripped as `GameInfo.StripColor`): on a UT2004 server
  `FUE2NetPlay::Say` (`ServerSay` / `ServerTeamSay`; the server's `TeamMessage` echo shows it); hosting UT2004
  clients `UE2ServerHooks::Chat` (relayed as `TeamMessage`) and the local console; offline the local console only
  (bots do not read chat). Team chat in a game without teams is plain chat.
- **Display** (`ArenaChat::ShowChat`, `HudBase.Message`): `Name: text` for Say, `Name(location): text` for TeamSay
  (`PlayerReplicationInfo.GetLocationName`: volume / zone name, else Dead / Spectating); colours as the 3374 client
  shows them: Say yellow (255, 255, 0) without teams, else the speaker's team colour (red 255, 64, 64 / blue 64,
  192, 255); TeamSay light green (128, 255, 128).
- **Tests never chat on public servers**: with `-saveddirsuffix=`, `AutoMenuScript=` or `-unattended` on the command
  line, `Send` refuses a UT2004 server that is not on this machine or a private network (and netplay's
  `-UE2NetPlayScript` `say` only works on local servers).
- **Test hooks** (`-AutoMenuScript`, in a match): `Talk`, `TeamTalk`, `ChatType=<text>` (`_` = space), `ChatKey=<key>`.

Checked: the host's typing line on screen, its lines reaching the 3374 client and our client, their lines reaching
the host. Not checked: typing with a real keyboard (all runs feed the same handlers through the test hooks; our game
cannot run on the test display), so whether the viewport keeps the mouse captured while the line is open is unverified.

### Tests

All local (127.0.0.1, no uplink). Real client: the OldUnreal 3374 Linux client (`OldUnreal-UT2004Patch3374-Linux`,
preview 23) on a copy of the install's `System/` with the patch's `System/` over it, the install's other folders
linked read-only, its home folder (`~/.ut2004`) redirected to a scratch folder, on its own `Xvfb` display with SDL
forced to X11 (SDL3 otherwise picks the desktop's Wayland session even under `xvfb-run`), joined by command line
(`ut2004-bin-amd64 127.0.0.1:<port>`). It gets no input: it stands where it spawned.

| Check | Result |
|---|---|
| 3374 client, DM-Rankin, 3 bots | joins (HELLO VER=3374, 205 USES, 28 HAVE, JOIN), loads the map, HUD (health, weapon bar, ammo), assault rifle and shield gun in hand, the bots' kill lines in its console, takes damage, dies (ragdoll, death camera on its corpse) and respawns. Its log: no script warnings once the GRI goes out before its weapons. 2325 moves in 70 s, 0 corrections, 0 bunch errors |
| 3374 client, CTF-Face3, 4 bots | CTF HUD with both flags' states, "The enemy has your flag, recover it!" (CTFMessage), kill lines; 0 script warnings |
| 3374 client, DOM-Access / BR-Anubis | in the match, 0 script warnings (DOM: 2873 moves, 0 corrections) |
| our client, DM-Rankin, playing (netplay's `-UE2NetPlayScript` `route=pickups`, `fire`, `hunt=1`) | 102 s: 3662 moves, 1 correction (52 UU), 4 spawns, 3 deaths, 16 fire commands, weapon pickups and switches, score 2; 0 bunch errors |
| our client, CTF-Face3, `route=flag` | 120 s: 2631 moves, 4 corrections, flags and bases shown, deaths and respawns, 0 bunch errors |
| our client, spectator (`?SpectatorOnly=1`, `-UE2NetSpectateScript`) | follows the next player (behind view), free camera, team scores, a remote player's chat line |
| chat / team | `say`, `teamsay` relayed (`UE2Server chat:`), `team=1` switches team and suicides |
| Host Game LISTEN from the menu (`HostStart=1`) | the server starts; our client's LAN tab lists "Menu Host DM-Rankin" and `BrowserJoin` joins through the UE2 client |
| Host Game DEDICATED (`HostStart=2`) | a headless second process hosts CTF-Face3; the 3374 client joins it |
| refusals | `?GamePassword=`: our client gets "This server needs a password." / "Wrong password."; `MaxPlayers=1`: the 3374 client logs `FailCode SERVERFULL` |
| 3374 client and our client together, DM-Rankin (final build) | 3374 client: 3511 moves, 0 corrections, 0 script warnings; ours: shoots and is shot, 0 corrections, beams arrive (39 beam actors) |
| 3374 client, ONS-Torlan | the Onslaught HUD with both cores and the radar map, link gun; 0 script warnings (vehicles are not replicated) |
| master server uplink | local stand-in, then one real test with both master groups (above) |
| relevancy / NETSPEED | DM-Rankin with both clients: no saturated ticks at NETSPEED 20000, 0 bunch errors; pawns out of sight close after 5 s |
| map rotation | DM-Rankin, DM-Rrajigar, DM-Rustatorium (`Time=1`): both clients followed each `ClientTravel` |
| kick / ban | Admin tab: our client kicked, the 3374 client banned and refused at its next join (`FailCode LOCALBAN`) |
| ONS vehicle | 3374 client put in a Kestrel (`ONSAttackCraft`) with `-UE2ServerTestDrive=60`: `ClientKDriverEnter`, behind view of the Raptor with its HUD, 2587 `ServerDrive` calls, 0 script warnings |
| ONS driving (round 3) | 3374 client, ONS-Torlan, no bots, `-UE2ServerTestDrive=50 -UE2ServerTestDriveSeats`, keys and mouse on its own Xvfb display: put in a Caravan (Hellbender), W / A / D drive and steer it (server speed up to 1600 cm/s; dust from the wheels on the client), mouse aim, `VehicleFire`, key 2 moves it to the gunner seat and key 1 back (`ServerChangeDriverPosition`, both ways); 0 script warnings |
| Assault (round 3) | 3374 client, AS-Convoy, 4 bots: objectives on the HUD ("Defend the boarding platform", "Defend the door"), spawns and plays; only the map's own two script warnings (HoldObjective without MoverTag / Event, stock map data). Our client: in the match, 0 bunch errors |
| Invasion (round 3) | 3374 client and our client, DM-Rankin, 2 bots: waves 1 and 2, monsters on the radar and in view, deaths, "The swarm overran the team" end; 0 script warnings |
| Last Man Standing (round 3) | 3374 client and our client, DM-Rankin, 3 bots: lives on the HUD, out of lives -> spectating, the end view stays on the winner (Dace), then map rotation to DM-Rrajigar with both clients; 0 script warnings |
| messages on screen (round 3) | 3374 client: "Head Shot!!", "Double Kill!", "Multi Kill!", "Mega Kill!" (`-UE2ServerTestMessages`), "Korrin drew first blood!", "The match has begun!" after a map change, "Player2 entered the game", "You picked up 10 Flak Shells." / "You picked up lightning ammo.", "You were killed by Vexa!", kill lines; end of match: behind view of the winner, then the next map |
| gunner seat (round 3) | 3374 client driving a Caravan, a bot in its gunner seat (`-UE2ServerTestGunner`): `ONSPRVSideGun` opens with the seat pawn, the gunner sits at it and its barrels turn between frames on the driver's client; 0 script warnings |
| sprees (round 3) | 3374 client: "Killing Spree!" (its own), "Player is on a rampage!", "Player's killing spree ended by Player2" |
| end of match (round 3) | 3374 client: behind view of the winner (Korrin), who stands still over 8 s of frames; F1 shows the stock scoreboard (DeathMatch in Rankin, final scores). Ours offline (DM, `Time=1`): our UT2004 scoreboard with "Dace wins the match!" / "You've lost the match." comes up by itself |
| chat (round 3) | the 3374 client's own T / R lines go through (`ServerSay` / `ServerTeamSay`), the host's typed lines reach it ("Player: host public"); our client's `say` / `teamsay` reach the host, the host's line reaches our client; the host shows Player2's line in the blue team colour |
| the ten game types once more, with the joined players' pawn that moves by UE2's rules (2026-12-30) | 3374 client with keys and mouse on a nested display of its own, bots, 40 to 60 s each, twelve games: it joined every one and played on, no crash; script warnings in two only, both UT2004's own (`ScoreBoardLMS`, AS-Convoy's `HoldObjective`) |
| pushes | `arena.UE2Game push x,y,z` pushes the joined player's pawn: 300,0,400 / 0,-500,200 / 60,0,0 / 0,0,700 UU/s arrive as they are (0,0,700 as 675 after one step). Before, no hit, blast or shield jump ever moved a joined player |
| their speed | standing, running and falling on CTF-FaceClassic and ONS-Torlan, one move every 0.3 s compared: our pawn's speed was 3 UU/s or more off theirs in 73 of 825 (four runs), before in 119 of 244 |
| end of a match and of a round | Deathmatch, Capture the Flag, Onslaught, Assault (both rounds), Last Man Standing: the winner, the flag base, the core, the map's camera; the next round begins for everyone |
| Host Game DEDICATED (server mode) | `-OpenUT2k4Server` started from the menu (`HostStart=2`): "Dedicated Host" DM-Rankin, MinPlayers 7; the 3374 client joined, 0 script warnings |

Gaps:

- ONS: driving was checked with the 3374 client (our client's driving is netplay's); flying (Raptor) was entered but
  not flown in these runs. Our Caravan creeps about 11 cm/s at rest on Torlan's base slope (vehicle
  physics, not the net code).
- Sounds: ambient map sounds are the clients' own (as in UE2); projectile explosions are simulated by the clients
  (as in UE2).
- The dedicated server's `say` uses `ArenaHost::UE2ServerSay`.
- The master server query-back was not seen (likely NAT, see above).

## Test server

`Scripts/ut2004-test-server.sh` runs a stock UT2004 dedicated server locally for testing the server browser
(`Source/OpenUT2k4/Net/ArenaServerBrowser*`) and the UE2 client. It is test tooling only: no UT2004 files are
shipped or committed, and the server install is never written to.

```
Scripts/ut2004-test-server.sh [-m Map] [-g GameClass] [-p Port] [-b Bots] [-n Name] [-o "?Extra=Options"] \
    [-r ServerRoot] [-c ClientRoot] [-w] [-f] <scratch dir>
```

- **Server root** (`-r`, `$UT2004_SERVER_ROOT`): a UT2004 dedicated server, read only. The default is the native
  Linux 3369.3 server with the Bonus Pack, extracted from the user's archive into the session scratchpad
  (`System/ucc-bin-linux-amd64`). A Windows install with `System/UCC.exe` works as a fallback under Wine
  (`-w` forces Wine).
- **Scratch dir**: one per server instance. The script copies `System/` there (about 100 MB, so the inis and
  logs are written to the copy), symlinks every other folder of the root (Maps, Textures, ...) and writes
  `server.pid`, `server.stdout` and `System/server.log`. The native 3369 binary buffers its log and writes
  `server.log` when it exits.
- **LAN only**: bound to 127.0.0.1 (`-multihome=127.0.0.1`). The ini copy has `DoUplink`, `UplinkToGamespy` and
  `SendStats` off (`[IpDrv.MasterServerUplink]`), and the web admin is disabled. The server never contacts a
  master server.
- **Ports**: the game port is `-p` (default 7777, UDP). The query port is the game port + 1 (UDP), and the LAN
  beacon is UDP 10777: a `0x80 0 0 0 0` server info query sent there is answered from the query port.
- **Bots** (`-b N`): stock dedicated servers wait for a human before they start a match, add `MinPlayers` bots
  only for connected players, and leave bots out of the players query. `-b` adds `?MinPlayers=N` and our test
  mutator `OUTestBots.TestBots` (`Scripts/ut2004-test-server/TestBots.uc`). The mutator starts the match, keeps N bots
  in it and lists them in the players query, with ping 0. The server info reply still counts only humans
  (`CurrentPlayers` 0). `ucc make` does not run on Linux, so the mutator is compiled once per scratch dir with
  the Windows `UCC.exe` of a full UT2004 install (`-c`, `$UT2004_CLIENT_ROOT`, default the user's install) under
  Wine, in a temporary copy of its `System/`. The result is cached in `<scratch dir>/testbots/`.
- The server caches its query replies, so player changes show in queries after 30 to 60 seconds.
- **Stopping**: `kill "$(cat <scratch dir>/server.pid)"` stops only that server.
- **Scores**: with `-b`, the mutator also logs every player's score / deaths (and the team scores) whenever they
  change (`ScriptLog: TestBots scores Name=score/deaths ... teams=r-b`), to compare a client's view with the server's.
  With `-o "?TestAdrenaline=1"` it also gives human players 100 adrenaline every second while no combo runs
  (`TestBots adrenaline ...`), for combo tests. `Mutate TestSpawn <Package.Class> [distance]` spawns that class in
  front of the sender (a mod vehicle a map's randomizer rarely hands out: `OdinV2Omni.OdinV2Omni`, a map's own
  `MantaMirage`), `Mutate TestDamage <amount> [self]` damages the vehicle in front of the sender, or the one it sits
  in (a manual gun turret destroyed); `Mutate TestBring` moves a bot 400 UU in front of the sender, `Mutate TestKill
  <amount> [self]` damages that bot (or the sender: deaths, ragdolls and gibs on demand), `Mutate TestGod 1|0` makes
  the sender invulnerable (bots cannot interrupt a test); all log `TestBots ...`. Mutators given with `-o
  "?mutator=..."` join TestBots' in one `?Mutator=` list (UE2 reads only the first).

Examples:

```
# DM-Rankin deathmatch with 4 bots on 127.0.0.1:7777 (query port 7778)
Scripts/ut2004-test-server.sh -b 4 /path/to/scratch/srv-dm
# Bombing Run on another port
Scripts/ut2004-test-server.sh -m BR-Anubis -g XGame.xBombingRun -p 7787 -b 6 /path/to/scratch/srv-br
# Capture the Flag with a short time limit, in the foreground
Scripts/ut2004-test-server.sh -m CTF-FaceClassic -g XGame.xCTFGame -o "?TimeLimit=5" -f /path/to/scratch/srv-ctf
```

The common game classes are `XGame.xDeathMatch`, `XGame.xTeamGame`, `XGame.xCTFGame`, `XGame.xBombingRun`,
`XGame.xDoubleDom`, `XGame.xLastManStandingGame`, `XGame.xMutantGame`, `SkaarjPack.Invasion`,
`Onslaught.ONSOnslaughtGame` and `UT2k4Assault.ASGameInfo`.

**Testing downloads**: the script copies the server root's `System/` for each run. To test downloads, use a server
root of your own with `-r`: symlinks to the server's folders, a copy of `System/`, and `Maps/` / `Textures/` folders
that also link the custom map and its packages. Then edit that copy's `UT2004.ini`:

- `ServerPackages=<mod>` in `[Engine.GameEngine]`; a mod game type's package is in USES anyway;
- `[IpDrv.HTTPDownload] RedirectToURL=http://127.0.0.1:<port>/`, with `UseCompression=True`;
- `[IpDrv.TcpNetDriver] AllowDownloads`, and `MaxInternetClientRate` for a file channel faster than 10 KB/s.

Make the `.uz2` files with the server's own `ucc-bin-linux-amd64 compress <file>` (it writes `<file>.uz2` next to it).
Serve them with `python3 -m http.server <port> --bind 127.0.0.1 --directory <dir>`. Point the client at an install
copy without those files (`-UT2004Dir=`), and at a test net cache (`-UE2NetCache=`) and content cache (`-ContentCache=`).

In OpenUT2k4, open the server browser on its LAN tab (`-AutoMenuPage=ServerBrowser -AutoBrowserTab=LAN`), or
use Open IP with `127.0.0.1:7777`.
