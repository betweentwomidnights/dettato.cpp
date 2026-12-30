#pragma once

// What this fork corrects in the networks' notes. None of it is in upstream: TranscribeOptions::bass_line asks for
// bassLine, and TranscribeOptions::corrections turns mergeDoubledHits off.

#include <array>
#include <cstddef>
#include <vector>

#include "drums/drums.hpp"
#include "evidence/evidence.hpp"

namespace dtt
{

/**
 * Reads how much of a low note's sound belongs to the note an octave below it.
 *
 * A low bass string is often louder at twice its frequency than at the frequency itself, and the transcriber then hears
 * the note an octave high. The odd multiples of the lower frequency settle it: a note that is really the higher one has
 * nothing there.
 */
class OctaveProbe
{
public:
    /** x: the 16 kHz audio the notes are timed on. */
    OctaveProbe(const float* x, size_t n, int threads);

    /** The pitches below() can judge: the octave under B1 is a five-string bass's lowest note, and that under E4 still
        has its harmonics below 1 kHz. */
    static constexpr int LOWEST = 35, HIGHEST = 64;

    /**
     * How strongly the note an octave below `pitch` sounds from `on` to `off` seconds, in dB: the level of its
     * fundamental plus that of its third or fifth harmonic, each against the loudest of its first six. Measured on 770
     * notes of bass parts: -47 or less for a right note, -55 to 0 for one written an octave high.
     */
    double below(double on, double off, int pitch) const;

    /** The part of the sound below 1 kHz from `on` to `off` that the loudest of the note's harmonics has: 0 to 1. */
    double share(double on, double off, int pitch) const;

    /** How loud the recording is from `on` to `off`: its RMS level below 1 kHz. */
    double loudness(double on, double off) const;

private:
    std::vector<float> mAudio; // at RATE

    struct Harmonics {
        std::array<double, 6> db; // against the loudest
        double share;
    };

    Harmonics read(double on, double off, int pitch) const;
};

/**
 * The notes as one bass part, for a recording that is known to be one: of the notes struck together the lowest that
 * carries the sound, in its right octave, and one note at a time. Notes 26 dB under the part's loud ones are what a
 * separated stem still has of the other instruments, and go.
 *
 * Only for a bass on its own. In a full mix a kick drum and the chords put sound where the lower octave's would be: of
 * 620 low notes in 13 mixes, no limit on OctaveProbe::below fixed more than it broke.
 */
std::vector<RepairedNote> bassLine(const OctaveProbe& probe, std::vector<RepairedNote> notes);

/**
 * One hit for one stroke on a drum kit. The kit model has a lane for each General MIDI key and often answers on two for
 * the same drum: acoustic and electric snare, closed and pedal hi-hat, neighbouring toms.
 */
std::vector<DrumHit> mergeDoubledHits(const std::vector<DrumHit>& hits);

} // namespace dtt
