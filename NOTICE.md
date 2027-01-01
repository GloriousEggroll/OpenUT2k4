# Notices

## Not affiliated with Epic Games

OpenUT2k4 is an unofficial fan project. It is not affiliated with, endorsed by, sponsored by or approved by
Epic Games, Inc. Unreal, Unreal Tournament, Unreal Engine and their logos are trademarks or registered
trademarks of Epic Games, Inc. in the United States and elsewhere. All other trademarks belong to their owners.

## No game data included

OpenUT2k4 contains no Unreal Tournament 2004 content: no maps, textures, models, sounds, music or text from
the original game. To play, you need your own copy of UT2004. The game converts that copy on your computer
the first time it starts, and the converted files stay on your computer. If you choose "Download UT2004 from
OldUnreal", the game downloads the installer image from OldUnreal's servers to your computer; the Epic Games
Terms of Service (https://legal.epicgames.com/en-US/epicgames/tos) apply to that download and to the game data.

## Licences

- OpenUT2k4's own source code, scripts and generated content are released under the MIT licence (`LICENSE`).
- OpenUT2k4 is built with Unreal Engine. Unreal Engine is licensed separately by Epic Games under the Unreal
  Engine EULA (https://www.unrealengine.com/eula); its source code is not part of this project, and its own
  third-party notices ship with packaged builds (`NOTICES.txt`).
- The OpenUT2k4 Validator's cryptography (`Source/OpenUT2k4/Net/UE2NetValidatorCrypto.*`, `Server/Validator/Classes/`,
  `Tools/openut2k4_signing.py`: SHA-256 / SHA-512 per FIPS 180-4, RSA PKCS#1 v1.5 per RFC 8017, Ed25519 per RFC 8032,
  minisign's signature file format) is OpenUT2k4's own code under the MIT licence; no third-party crypto library is
  included.
- The InstallShield cabinet reader in `Source/OpenUT2k4/Download/ArenaDlCab.*` is a C++ port of parts of
  unshield (https://github.com/twogood/unshield), Copyright (c) 2003 David Eriksson, MIT licence
  (`Source/OpenUT2k4/Download/ThirdParty/unshield-LICENSE.txt`).
- The FSR 3.1 upscaler in `Plugins/ArenaUpscaling` compiles shader code of the AMD FidelityFX SDK v1.1.4
  (https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK), Copyright (C) 2024 Advanced Micro Devices, Inc., MIT
  licence (`Plugins/ArenaUpscaling/Shaders/Private/FidelityFX/LICENSE.txt`; modifications listed in
  `Plugins/ArenaUpscaling/NOTICE.md`). AMD FidelityFX and FSR are trademarks of Advanced Micro Devices, Inc.; OpenUT2k4
  is not affiliated with or endorsed by AMD. No AMD binaries are included.
- The voice chat packs speech with Speex 1.1.2 (https://www.speex.org), Copyright (C) 2002-2003 Jean-Marc Valin and the
  Xiph.org Foundation, BSD licence (`Source/OpenUT2k4/ThirdParty/Speex/COPYING`).
