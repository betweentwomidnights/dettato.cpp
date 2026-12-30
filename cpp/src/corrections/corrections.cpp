#include "corrections/corrections.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "dsp/resample.hpp"

namespace dtt
{

namespace
{
    constexpr double RATE = 2000.0; // enough for the harmonics OctaveProbe reads
    constexpr double HIGHEST_HZ = 0.47 * RATE;
    constexpr double NOTHING_DB = -180.0;
    constexpr double SKIP_S = 0.02; // the attack
    constexpr double LONGEST_S = 0.5, SHORTEST_S = 0.1; // how much of a note is read

    constexpr double HEARD_DB = -45.0; // OctaveProbe::below: the lower octave is what sounds
    constexpr double CARRIES = 0.05; // OctaveProbe::share: the note is not just a trace
    constexpr double BLEED = 0.05; // of the level of the part's loud notes
    constexpr double TOGETHER_S = 0.05; // two notes struck together
    constexpr double SAME_HIT_S = 0.03; // two drum hits that are one stroke

    double overlap(const RepairedNote& a, const RepairedNote& b)
    {
        return std::min(a.offset, b.offset) - std::max(a.onset, b.onset);
    }

    /** Whether b sounds for at least half of a. */
    bool soundsThrough(const RepairedNote& a, const RepairedNote& b)
    {
        return overlap(a, b) >= 0.5 * (a.offset - a.onset);
    }

    /** Whether an interval in semitones is that of a harmonic: the 2nd to the 8th. */
    bool isHarmonic(int semitones)
    {
        for (int h: {12, 19, 24, 28, 31, 34, 36}) {
            if (semitones == h) {
                return true;
            }
        }

        return false;
    }

    bool earlier(const RepairedNote& a, const RepairedNote& b)
    {
        return a.onset != b.onset ? a.onset < b.onset : a.pitch < b.pitch;
    }
} // namespace

OctaveProbe::OctaveProbe(const float* x, size_t n, int threads)
    : mAudio(resample(x, n, 16000.0, RATE, threads))
{
}

OctaveProbe::Harmonics OctaveProbe::read(double on, double off, int pitch) const
{
    const size_t first = std::min(mAudio.size(), static_cast<size_t>(std::max(0.0, on) * RATE));
    const size_t last = std::min(mAudio.size(), static_cast<size_t>(std::max(on + SHORTEST_S, off) * RATE));
    const size_t n = last - first;
    const double f = 440.0 * std::exp2((pitch - 69) / 12.0);
    std::array<double, 6> db {};
    std::vector<double> x(n); // through a Hann window
    double energy = 0.0;

    for (size_t i = 0; i < n; i++) {
        x[i] = mAudio[first + i] * (0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * (i + 0.5) / n));
        energy += x[i] * x[i];
    }

    for (int h = 1; h <= 6; h++) {
        double most = 0.0;

        if (f * h > HIGHEST_HZ) {
            db[h - 1] = NOTHING_DB;
            continue;
        }

        // the loudest within 2%, a third of a semitone: strings are neither quite in tune nor quite harmonic
        for (int step = -4; step <= 4; step++) {
            const double w = 2.0 * std::numbers::pi * f * h * (1.0 + 0.005 * step) / RATE;
            const double c = 2.0 * std::cos(w);
            double s1 = 0.0, s2 = 0.0; // Goertzel

            for (size_t i = 0; i < n; i++) {
                const double s = x[i] + c * s1 - s2;
                s2 = s1;
                s1 = s;
            }

            most = std::max(most, s1 * s1 + s2 * s2 - c * s1 * s2);
        }

        db[h - 1] = 10.0 * std::log10(most + 1e-18);
    }

    const double loudest = *std::max_element(db.begin(), db.end());

    for (double& v: db) {
        v -= loudest;
    }

    // a lone sine's peak is a third of n times its energy
    return {db, energy > 0.0 ? std::min(1.0, 3.0 * std::pow(10.0, loudest / 10.0) / (n * energy)) : 0.0};
}

double OctaveProbe::below(double on, double off, int pitch) const
{
    const double end = std::min(off, on + LONGEST_S);
    const double middle = 0.5 * (on + end);
    double least = 0.0;

    // over the note, and over its second half, where a drum struck with it has died away
    for (const double from: {on + SKIP_S, middle}) {
        const std::array<double, 6> v = read(from, end, pitch - 12).db;
        least = std::min(least, v[0] + std::max(v[2], v[4]));
    }

    return least;
}

double OctaveProbe::share(double on, double off, int pitch) const
{
    return read(on + SKIP_S, std::min(off, on + LONGEST_S), pitch).share;
}

double OctaveProbe::loudness(double on, double off) const
{
    const size_t first = std::min(mAudio.size(), static_cast<size_t>(std::max(0.0, on) * RATE));
    const size_t last = std::min(mAudio.size(), static_cast<size_t>(std::max(0.0, off) * RATE));
    double sum = 0.0;

    for (size_t i = first; i < last; i++) {
        sum += static_cast<double>(mAudio[i]) * mAudio[i];
    }

    return last > first ? std::sqrt(sum / (last - first)) : 0.0;
}

std::vector<RepairedNote> bassLine(const OctaveProbe& probe, std::vector<RepairedNote> notes)
{
    std::vector<double> loud;

    for (const RepairedNote& a: notes) {
        loud.push_back(probe.loudness(a.onset, a.offset));
    }

    if (!loud.empty()) {
        std::nth_element(loud.begin(), loud.begin() + loud.size() * 9 / 10, loud.end());
        const double least = BLEED * loud[loud.size() * 9 / 10];
        std::erase_if(notes, [&](const RepairedNote& a) { return probe.loudness(a.onset, a.offset) < least; });
    }

    std::sort(notes.begin(), notes.end(), earlier);
    std::vector<RepairedNote> line;

    for (size_t i = 0; i < notes.size();) {
        // the notes struck together, lowest first
        size_t end = i + 1;

        while (end < notes.size() && notes[end].onset - notes[i].onset <= TOGETHER_S) {
            end++;
        }

        std::sort(notes.begin() + i, notes.begin() + end, [](const RepairedNote& a, const RepairedNote& b) {
            return a.pitch < b.pitch;
        });
        auto it = std::find_if(notes.begin() + i, notes.begin() + end, [&](const RepairedNote& a) {
            return probe.share(a.onset, a.offset, a.pitch) >= CARRIES;
        });
        i = end;

        // only traces: harmonics of a note that was not heard itself
        if (it == notes.begin() + end) {
            continue;
        }

        RepairedNote note = *it;

        // the ring of a note that still sounds, not a new one
        if (!line.empty() && isHarmonic(note.pitch - line.back().pitch) && soundsThrough(note, line.back())) {
            continue;
        }

        while (note.pitch >= OctaveProbe::LOWEST && note.pitch <= OctaveProbe::HIGHEST &&
               probe.below(note.onset, note.offset, note.pitch) > HEARD_DB) {
            note.pitch -= 12;
        }

        line.push_back(note);
    }

    for (size_t i = 0; i + 1 < line.size(); i++) {
        line[i].offset = std::min(line[i].offset, line[i + 1].onset);
    }

    return line;
}

std::vector<DrumHit> mergeDoubledHits(const std::vector<DrumHit>& hits)
{
    static constexpr std::array<int, 6> TOMS = {41, 43, 45, 47, 48, 50};
    const auto tom = [](int key) { return std::find(TOMS.begin(), TOMS.end(), key) - TOMS.begin(); };
    const auto isTom = [&](int key) { return tom(key) < static_cast<long>(TOMS.size()); };

    /** Whether a gives way to b, struck with it. */
    const auto givesWay = [&](const DrumHit& a, const DrumHit& b) {
        switch (a.pitch) {
            case 35:
                return b.pitch == 36;
            case 40:
                return b.pitch == 38;
            case 42:
                return b.pitch == 46;
            case 44:
                return b.pitch == 42 || b.pitch == 46;
            default:
                return isTom(a.pitch) && isTom(b.pitch) && std::abs(tom(a.pitch) - tom(b.pitch)) == 1 &&
                    (a.velocity != b.velocity ? a.velocity < b.velocity : a.pitch > b.pitch);
        }
    };

    std::vector<DrumHit> out;
    out.reserve(hits.size());

    for (const DrumHit& a: hits) {
        DrumHit kept = a;
        bool doubled = false;

        for (const DrumHit& b: hits) {
            if (std::abs(a.onset - b.onset) <= SAME_HIT_S) {
                doubled = doubled || givesWay(a, b);

                if (givesWay(b, a)) {
                    kept.velocity = std::max(kept.velocity, b.velocity);
                }
            }
        }

        if (!doubled) {
            out.push_back(kept);
        }
    }

    return out;
}

} // namespace dtt
