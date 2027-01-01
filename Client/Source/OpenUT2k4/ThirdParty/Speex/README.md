Speex 1.1.2 (https://www.speex.org, tag `Speex-1.1.2` of https://github.com/xiph/speex), the parts that encode and decode.
Copyright (C) 2002-2003 Jean-Marc Valin and the Xiph.org Foundation; the licence is in `COPYING`.

UT2004's voice chat was built on this generation of Speex: narrow band at 4.8 kbit/s (`speex_nb_48k_mode`, taken out of Speex in
2007) and wide band at 9.6 kbit/s. Only `SpeexConfig.h` and the line that includes it are ours. See `../../ArenaVoiceCodec.h`.
