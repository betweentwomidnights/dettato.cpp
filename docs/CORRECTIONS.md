# What this fork corrects

Two mistakes the networks make in a regular way, put right after them. The networks are untouched, and
`corrections = false` (`dettato_cli --no-corrections`) without `bass_line` gives the uncorrected notes, byte for byte.

## One stroke, one drum hit

The drum-kit model has a lane for each General MIDI key and often answers on two for one drum. In 14 test clips, 306 of
317 electric snares (40) were on top of an acoustic snare (38), and all 43 pedal hi-hats (44) on top of a closed one
(42). Played back, that is two samples at once. Hits within 30 ms of each other are now one when they are the same drum:

| Written together | Kept |
|---|---|
| 38 and 40 | 38 |
| 35 and 36 | 36 |
| 42, 44 and 46 | 46 if it is there, else 42 |
| neighbouring toms | the stronger |

An electric snare on its own stays one. On by default.

## Bass lines

`bass_line` (`--bass-line`) is for a recording that is known to be one bass part, such as a separated bass stem. It is
off by default: the library cannot tell.

A low bass string is often louder at twice its frequency than at the frequency itself, and the transcriber then hears it
an octave high. The odd multiples of the lower frequency give it away: a note that really is the higher one has nothing
there. `OctaveProbe` (`cpp/src/corrections/`) adds the level of the lower octave's fundamental to that of its third or
fifth harmonic, each against the loudest of the first six. Of 770 notes in 13 bass parts, the right ones came to -47 dB
or less and the ones an octave high to -55 to 0; the limit is -45.

A bass line also has one note at a time, so of the notes struck together only the lowest that carries at least 5% of the
sound stays, a note that is a harmonic of the one still sounding goes, and so does anything 26 dB under the part's loud
notes, which in a separated stem is bleed. The grouper does not run, because there is one instrument.

How much of the time the right bass note is written (F1 over 10 ms frames, against the pitch measured from the stem's
waveform; stems separated with HTDemucs):

| | Right note | Right note, any octave |
|---|---:|---:|
| 7 clips it was made with, before | 0.48 | 0.60 |
| 7 clips it was made with, `bass_line` | **0.92** | **0.94** |
| 9 other clips, before | 0.90 | 0.94 |
| 9 other clips, `bass_line` | **0.95** | **0.96** |

"Before" is every note dettato wrote up to A3 for the 9 clips, and the track it called a bass for the 7. None of the 9
got worse. Two bugs were found on one of them and fixed, so they are not entirely unseen.

### Not in a full mix

The same check on every low note of a full mix broke more notes than it fixed. A kick drum has sound where the lower
octave's fundamental would be, and a chord's fifth where its third harmonic would be: of 620 low notes in 13 mixes, no
limit separated the right from the wrong. Separate the bass first.
