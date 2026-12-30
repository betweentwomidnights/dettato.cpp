// The corrections this fork makes to the networks' notes, on synthetic sound. No weights needed.

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <initializer_list>
#include <numbers>
#include <vector>

#include "corrections/corrections.hpp"

namespace
{
constexpr double SR = 16000.0;

/** Three seconds of silence to play into. */
struct Sound {
    std::vector<float> x = std::vector<float>(static_cast<size_t>(3 * SR), 0.0f);

    /** A note whose harmonics have the given amplitudes, the fundamental first. */
    void play(int pitch, double on, double off, std::initializer_list<double> harmonics, double gain = 1.0)
    {
        const double f = 440.0 * std::exp2((pitch - 69) / 12.0);
        int h = 0;

        for (const double a: harmonics) {
            h++;

            for (size_t i = static_cast<size_t>(on * SR); i < static_cast<size_t>(off * SR); i++) {
                x[i] += static_cast<float>(0.2 * gain * a * std::sin(2.0 * std::numbers::pi * f * h * i / SR));
            }
        }
    }

    dtt::OctaveProbe probe() const { return dtt::OctaveProbe(x.data(), x.size(), 1); }
};

dtt::RepairedNote heard(int pitch, double on, double off)
{
    return {on, off, pitch, false, 0.9f};
}

dtt::DrumHit hit(int key, double at, float velocity = 0.5f)
{
    return {at, at + 0.1, key, velocity};
}

std::vector<int> keys(const std::vector<dtt::DrumHit>& hits)
{
    std::vector<int> k;

    for (const auto& h: hits) {
        k.push_back(h.pitch);
    }

    return k;
}

// a low string: louder at twice its frequency than at the frequency itself
const std::initializer_list<double> STRING = {0.3, 1.0, 0.5, 0.2, 0.1};
} // namespace

TEST_CASE("a bass note heard an octave high goes down", "[pure][corrections]")
{
    Sound s;
    s.play(31, 0.5, 1.2, STRING);
    const auto line = dtt::bassLine(s.probe(), {heard(43, 0.5, 1.2)});
    REQUIRE(line.size() == 1);
    CHECK(line[0].pitch == 31);
}

TEST_CASE("a bass note heard right stays", "[pure][corrections]")
{
    for (int pitch = 28; pitch <= 60; pitch++) {
        Sound s;
        s.play(pitch, 0.5, 1.2, STRING);
        const auto line = dtt::bassLine(s.probe(), {heard(pitch, 0.5, 1.2)});
        REQUIRE(line.size() == 1);
        CHECK(line[0].pitch == pitch);
    }
}

TEST_CASE("a bass line keeps the note and drops its harmonics", "[pure][corrections]")
{
    Sound s;
    s.play(36, 0.5, 1.2, STRING);
    const auto line =
        dtt::bassLine(s.probe(), {heard(36, 0.51, 1.2), heard(48, 0.5, 1.2), heard(64, 0.5, 1.1), heard(55, 0.7, 1.1)});
    REQUIRE(line.size() == 1);
    CHECK(line[0].pitch == 36);
}

TEST_CASE("a trace of a lower note does not take the place of the one that sounds", "[pure][corrections]")
{
    Sound s;
    s.play(40, 0.5, 1.2, STRING);
    const auto line = dtt::bassLine(s.probe(), {heard(34, 0.5, 1.2), heard(40, 0.5, 1.2)});
    REQUIRE(line.size() == 1);
    CHECK(line[0].pitch == 40);
}

TEST_CASE("a bass line plays one note at a time, and an octave jump is two notes", "[pure][corrections]")
{
    Sound s;
    s.play(33, 0.5, 1.0, STRING);
    s.play(45, 1.0, 1.5, STRING);
    const auto line = dtt::bassLine(s.probe(), {heard(33, 0.5, 1.1), heard(45, 1.0, 1.5)});
    REQUIRE(line.size() == 2);
    CHECK(line[0].pitch == 33);
    CHECK(line[0].offset == 1.0);
    CHECK(line[1].pitch == 45);
}

TEST_CASE("the bleed in a separated bass is not part of its line", "[pure][corrections]")
{
    Sound s;
    s.play(33, 0.5, 1.0, STRING);
    s.play(52, 1.5, 2.0, STRING, 0.01);
    const auto line = dtt::bassLine(s.probe(), {heard(33, 0.5, 1.0), heard(52, 1.5, 2.0)});
    REQUIRE(line.size() == 1);
    CHECK(line[0].pitch == 33);
}

TEST_CASE("a high harmonic heard on its own is not a bass note", "[pure][corrections]")
{
    Sound s;
    s.play(33, 0.5, 1.2, STRING);
    CHECK(dtt::bassLine(s.probe(), {heard(69, 0.5, 1.2)}).empty());
}

TEST_CASE("a bass line of silence, or of nothing, does not fail", "[pure][corrections]")
{
    CHECK(dtt::bassLine(Sound {}.probe(), {}).empty());
    CHECK(dtt::bassLine(Sound {}.probe(), {heard(40, 0.5, 9.0)}).size() <= 1);
    CHECK(dtt::bassLine(dtt::OctaveProbe(nullptr, 0, 1), {heard(40, 0.5, 0.6)}).size() <= 1);
}

TEST_CASE("one drum stroke is one hit", "[pure][corrections]")
{
    const auto merged = dtt::mergeDoubledHits({hit(38, 1.0, 0.4f), hit(40, 1.0, 0.7f), hit(42, 1.0), hit(44, 1.02)});
    CHECK(keys(merged) == std::vector<int> {38, 42});
    CHECK(merged[0].velocity == 0.7f);
    CHECK(keys(dtt::mergeDoubledHits({hit(42, 1.0), hit(46, 1.0), hit(44, 1.0)})) == std::vector<int> {46});
    CHECK(keys(dtt::mergeDoubledHits({hit(45, 1.0, 0.4f), hit(47, 1.0, 0.6f)})) == std::vector<int> {47});
}

TEST_CASE("different drums, and a roll, stay as they are", "[pure][corrections]")
{
    const std::vector<int> together = {36, 38, 39, 42, 49};
    std::vector<dtt::DrumHit> hits;

    for (int k: together) {
        hits.push_back(hit(k, 1.0));
    }

    CHECK(keys(dtt::mergeDoubledHits(hits)) == together);
    CHECK(dtt::mergeDoubledHits({hit(38, 1.0), hit(40, 1.06), hit(38, 1.12)}).size() == 3);
    CHECK(dtt::mergeDoubledHits({hit(40, 1.0)}).size() == 1); // an electric snare on its own
    CHECK(dtt::mergeDoubledHits({hit(41, 1.0), hit(48, 1.0)}).size() == 2); // toms far apart
}
