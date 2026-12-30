# dettato.cpp

A C++ port of [dettato](https://github.com/kobimusic/dettato), KobiMusic's audio to MIDI transcriber, on
[ggml](https://github.com/ggml-org/ggml). It runs all four models of dettato with no Python, on the CPU, Metal or Vulkan. I
made it so dettato can be a backend for [NeuralNote](https://github.com/DamRsn/NeuralNote) next to
[muscriptor.cpp](https://github.com/DamRsn/muscriptor.cpp), so the API is close to that one.

> **This is betweentwomidnights' fork** of [hidude562/dettato.cpp](https://github.com/hidude562/dettato.cpp), taken at
> commit `705b4f2`. The models, the port and nearly all of the code are upstream's. This fork adds what
> [gary4juce](https://github.com/betweentwomidnights/gary4juce) and
> [mrt.cpp](https://github.com/betweentwomidnights/mrt.cpp) need to ship it:
>
> - a C ABI, [`libdettato_v1.h`](cpp/include/dettato/libdettato_v1.h), so a plugin can load `dettato.dll` at run time
>   without building any of this;
> - ggml as a submodule ([betweentwomidnights/ggml](https://github.com/betweentwomidnights/ggml), the commit mrt.cpp
>   uses) instead of a download, and an option to load its backends at run time under names of their own;
> - a device order that skips integrated GPUs, which are slower than the CPU here: a discrete GPU, else the CPU;
> - in `dettato_cli`: every note in the JSON, devices by name (`--device Vulkan1`), `--version`, and paths in any language on
>   Windows;
> - two corrections to the notes: a mode for bass stems that gets the octaves right, and one hit for one drum stroke
>   ([docs/CORRECTIONS.md](docs/CORRECTIONS.md));
> - scripts that package it for Windows, Linux and macOS ([docs/RUNTIME_RELEASE.md](docs/RUNTIME_RELEASE.md)).
>
> The networks and their graphs are untouched. With upstream's own ggml and `--no-corrections` this fork writes the same MIDI files, byte for
> byte; [docs/PARITY.md](docs/PARITY.md#this-fork-against-upstream) has the check, and what the newer ggml changes.
> Measurements elsewhere in these docs are upstream's.

You give it a recording and it gives back the notes in instrument tracks, plus a drum track. A 4 minute song takes 12.2
seconds on an RTX 5060. The Python package takes 20.7 seconds on the same card.

## Status

All four models are ported. I checked each one against the PyTorch package ([docs/PARITY.md](docs/PARITY.md)). On the CPU
in float32 each stage matches to about 1e-6. On four of the dettato benchmark sets it scores 67.75 composite F1. The
Python package scores 67.51. That difference is inside the error bars, so I would call them equal.

The output is close to the package, but it is not the same, because I changed a few parts on purpose:

- The Python package runs the transcriber twice. It runs it on the recording for the notes, and then on the recording
  tuned to A440 for the grouper. dettato.cpp checks the tuning first, so the transcriber only makes one pass, on the tuned
  audio. For a song that is in tune this is the same. For a song that is off A440 the notes get better. For instance, the
  frame F1 on Dagstuhl ChoirSet goes from 79.2 to 81.2.
- The transcriber reads the song in windows of 8 seconds. The package moves the window by 2 seconds each time and
  dettato.cpp moves it by 4. This is faster, and the benchmark score stays the same.

On a 4 minute song 98% of the notes are the same as the package. The instrument tracks change more than the notes. If a
few notes change, a group of notes could all move to another track. The package has this too when its window step
changes. I also scored the tracks against the true instruments of the benchmark recordings, and they score close to the
package ([docs/BENCHMARK.md](docs/BENCHMARK.md)).

I ran it on Linux with Vulkan (an RTX 5060 and Intel integrated graphics) and on the CPU. CI builds and tests it on macOS
and on Windows, but only on the CPU, since the CI machines have no GPU that ggml could use. Oli Larkin ran it on an
Apple Silicon Mac, and found that the drum model could not run on Metal, so a song with drums failed there. His fix is
merged now (pull request #1). This fork also runs on Windows with Vulkan, on an RTX 5070 Laptop GPU.

## Speed

A 4 minute song (nine instruments and drums) on an RTX 5060:

| | time | speed |
|---|---|---|
| **dettato.cpp** | **12.2 s** | **19.7x** |
| dettato Python package (CUDA) | 20.7 s | 11.6x |
| MuScriptor small, muscriptor.cpp | 28.2 s | 8.5x |
| MuScriptor medium, muscriptor.cpp | 67.7 s | 3.5x |

The Python package is timed the way it ships, with the 2 second step and both passes. The drums run on the GPU at the
same time as the grouper. On the CPU the same song takes about 2.5 minutes with 8 threads.
[docs/BENCHMARK.md](docs/BENCHMARK.md) has the details.

## Build

You need CMake 3.24 and a C++23 compiler (GCC 13, Clang 19 or Visual Studio 2022). For the GPU you need the Vulkan SDK, or
Xcode for Metal. Without them it builds for the CPU.

```bash
git submodule update --init ggml
cd cpp
cmake --preset release
cmake --build --preset release --parallel 4
```

[docs/BUILDING.md](docs/BUILDING.md) has the presets and options.

## Weights

The weights are one GGUF file with all four models (74 MB in float16). They are on Hugging Face at
[kobimusic/dettato-gguf](https://huggingface.co/kobimusic/dettato-gguf).

```bash
python3 py/fetch.py models/
```

This downloads `dettato-f16.gguf` and checks its sha256. You could also make the same file yourself from the safetensors
with `py/convert.py`.

## Use

```c++
#include "dettato/dettato.hpp"

auto p = dtt::Pipeline::load("models/dettato-f16.gguf");   // a discrete GPU, else the CPU
if (!p) return fail(dtt::describe(p.error()));

auto r = p->transcribe(samples, 44100.0);                   // mono float32 at the recording's own rate
for (const dtt::Note& n : r->notes) {
    const dtt::Track& t = r->tracks[n.track];               // t.name, t.program, t.is_drum
}
```

`transcribe()` blocks until it is done, so a plugin would call it from a worker thread. It has a progress callback and a
cancel callback, like muscriptor.cpp. The drums only run when the recording is 40 kHz or more. [docs/API.md](docs/API.md)
has the rest.

## Command Line

```bash
build/tools/dettato_cli models/dettato-f16.gguf song.wav -o out/
```

It writes `out/song.mid` and `out/song.json`, which has every note as `[onset, offset, pitch, velocity]` in seconds. It only reads WAV, so I would convert other formats with ffmpeg first.

### Filter CLI output by instrument

Use `--only drums` to write only drum tracks, or `--only bass,piano` to keep
tracks whose instrument names contain either fragment (case-insensitive).
Filtering applies to MIDI output, JSON track entries, and the printed output
track/note counts. It does not skip pitched-instrument inference. Drum inference
is skipped when no requested fragment can match "drums"; `--no-drums` still
takes precedence. An empty filter is a usage error. If no tracks match, that
input fails without writing output and reports the available track names.

Use `--drums-only` to run only the drum model. It skips the pitched models, so
it is several times faster, and the output has the drum track alone.

Use `--bass-line` for a separated bass stem. It writes one bass track, one note at
a time, and gets more octaves right ([docs/CORRECTIONS.md](docs/CORRECTIONS.md)).

## Using It From a Plugin or Another Language

`dettato.dll` (`libdettato.so`, `libdettato.dylib`) has a C interface with one exported function, `dettato_get_api`.
[`libdettato_v1.h`](cpp/include/dettato/libdettato_v1.h) documents it, and
[`abi_test.c`](cpp/tests/abi_test.c) is a complete example. The contract is the one
[stems.cpp](https://github.com/betweentwomidnights/stems.cpp) has.

## Using It From CMake

```cmake
add_subdirectory(third_party/dettato.cpp/cpp)
target_link_libraries(my_app PRIVATE dettato_ggml)
```

If the host already builds ggml (NeuralNote builds it for muscriptor.cpp), add ggml first. Then dettato.cpp links to that ggml
instead of its submodule, since a binary can only have one ggml. It works with ggml v1.0.0 and with the older ggml
that muscriptor.cpp uses, so NeuralNote can build both on one ggml.

## Docs

| | |
|---|---|
| [API.md](docs/API.md) | the API, devices, errors, threads and memory |
| [BUILDING.md](docs/BUILDING.md) | presets, options, using it as a subproject |
| [MODEL.md](docs/MODEL.md) | the four models, what runs where, the GGUF format |
| [BENCHMARK.md](docs/BENCHMARK.md) | accuracy and speed |
| [PARITY.md](docs/PARITY.md) | how close each stage is to the PyTorch package |
| [TESTING.md](docs/TESTING.md) | the tests and the parity tools |
| [IMPLEMENTATION.md](docs/IMPLEMENTATION.md) | how the models map onto ggml |
| [RUNTIME_RELEASE.md](docs/RUNTIME_RELEASE.md) | the release packages and how a host loads them |

## Contributing

- Format C++ with the repo's `.clang-format`, which is NeuralNote's:

  ```bash
  git ls-files 'cpp/*.cpp' 'cpp/*.hpp' | xargs clang-format -i
  ```

- clang-format leaves comments and string literals alone: keep them within 120 columns as well, and put an empty line
  between logical blocks (after a closing brace, before a control statement, before a comment that starts the next step).
- The library (`cpp/src`, listed file by file in `cpp/CMakeLists.txt`) holds only what a `transcribe()` runs, and what
  it has to say goes through the log callback. Comparisons with the reference, measurements and anything else for
  development belong in `cpp/tools` and `cpp/tests`.
- `cpp/third_party/` is vendored: don't modify or reformat it (`.clang-format-ignore` keeps clang-format out of it).

## License

Apache-2.0, the same as dettato's code and weights. It includes pocketfft (BSD-3-Clause), builds
on ggml (MIT) and fetches Catch2 (BSL-1.0) for its tests. The packaging scripts and the shape of the C ABI come from
stems.cpp (MIT). The grouper's decode has a port of SciPy's `linear_sum_assignment` (BSD-3-Clause): it is credited
in NOTICE and its license is in `licenses/`.
