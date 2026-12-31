# Release packages

The packages follow the same contract as [stems.cpp's](https://github.com/betweentwomidnights/stems.cpp), so a host that
installs one can install the other: a pinned tag, flat zip files, and a `SHA256SUMS` file in the same release to check them
against. The model is not in them.

| Archive | Contents |
|---|---|
| `dettato-<tag>-windows-x64-core.zip` | `dettato.dll` and `libdettato_v1.h`, `dettato_cli.exe`, ggml and its CPU backends, the Visual C++ runtime, licences, `BUILD-INFO.json` and this document |
| `dettato-<tag>-windows-x64-vulkan.zip` | `dettato-ggml-vulkan.dll`, for NVIDIA, AMD and Intel GPUs |
| `dettato-<tag>-linux-{x64,arm64}-core.zip`, `-vulkan.zip` | the same with `libdettato.so` and `libdettato-ggml*.so` |
| `dettato-<tag>-macos-universal.zip` | `libdettato.dylib` (Metal and CPU for Apple Silicon, CPU for Intel), `dettato_cli`, the header, licences and `BUILD-INFO.json` |

Unpack core and Vulkan into one folder and keep the files together. Core alone runs on the CPU. `SHA256SUMS` covers the
Windows archives, `SHA256SUMS-linux-x64` and `SHA256SUMS-linux-arm64` the Linux ones, `SHA256SUMS-macos` the macOS one.

## The model

`dettato-f16.gguf`, 74 MB, from [kobimusic/dettato-gguf](https://huggingface.co/kobimusic/dettato-gguf) at revision
`73f622a5173c8c9112d7cf2081a0402d73746fc7`:

```
https://huggingface.co/kobimusic/dettato-gguf/resolve/73f622a5173c8c9112d7cf2081a0402d73746fc7/dettato-f16.gguf
sha256 73f08bfcad22c401c1e584229f2b49cb8097a9b539cc81fd29dca573d7585480
```

It is KobiMusic's and Apache-2.0, like the code. Its author says that some of the datasets the grouper and the drum
model were trained on do not allow commercial use: read the [model card](https://huggingface.co/kobimusic/dettato-gguf)
before you ship it in something commercial.

## Loading it in a host

```c
HMODULE m = LoadLibraryExW(L"C:\\...\\dettato\\v0.1.0\\dettato.dll", NULL,
                           LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
const dettato_api_v1* api = ((const dettato_api_v1* (*)(uint32_t))
                             GetProcAddress(m, "dettato_get_api"))(DETTATO_ABI_VERSION_1);
```

```c
void* lib = dlopen("/.../dettato/v0.1.0/libdettato.so", RTLD_NOW | RTLD_LOCAL);   /* or libdettato.dylib */
const dettato_api_v1* api = ((const dettato_api_v1* (*)(uint32_t))
                             dlsym(lib, "dettato_get_api"))(DETTATO_ABI_VERSION_1);
```

`libdettato_v1.h` documents the rest, and `cpp/tests/abi_test.c` in the repository is a complete program. In short:

- `context_config.device` NULL takes the first discrete GPU, or Apple's, and otherwise the CPU. An integrated GPU is only
  used when it is named, because it can be slower than the CPU. `context_info` says which device it became and, when a GPU
  was passed over, why.
- `transcribe()` blocks. Run it on a worker thread; it has a progress callback and a cancel callback.
- Give it the recording at its own sample rate. The drum model needs 40 kHz or more.
- The library loads its backends from its own folder, not from the host's folder or the working directory.

**The first run on a GPU is slow.** The graphics driver compiles the shaders and keeps the result, for each program by
itself: a 70 second recording took 21 seconds the first time and 4.4 after that, on an RTX 5070 Laptop GPU with NVIDIA's
driver. So a plugin waits once in every DAW. Upstream does the same.

**The ggml libraries have names of their own** (`dettato-ggml.dll`, `libdettato-ggml.so`). Windows binds an import to any
DLL of that name that is already loaded, from whatever folder. A DAW that has loaded another plugin's `ggml.dll` would
hand dettato that copy. On macOS ggml is linked into `libdettato.dylib`, which exports only `dettato_get_api`.

**Windows** needs nothing installed. The Visual C++ runtime is in core, and `dettato_cli.exe` loads it from its own folder.
Inside a host, `dettato.dll` uses the runtime the host has already loaded. **Linux** takes the Vulkan loader
(`libvulkan.so.1`) and the GPU driver from the system, and runs on the CPU without them. **macOS** 13.3 or later; the
Intel half needs AVX2, which every Intel Mac that runs 13.3 has.

## Building the packages

```powershell
$env:VULKAN_SDK = "C:\VulkanSDK\1.4.350.0"
ci\package-windows.ps1 -Version v0.1.0 -CheckModel dettato-f16.gguf
```

```bash
python3 ci/package-linux.py --version v0.1.0 --check-model dettato-f16.gguf
ci/package-macos.sh --version v0.1.0 --check-model dettato-f16.gguf
```

Each one builds, runs the tests, and then checks what it staged from another folder: that the version matches, that the
library finds its backends beside itself, and that it transcribes. The Linux and macOS scripts also refuse a package that
contains the build machine's folder paths. `.github/workflows/release.yml` runs all three when a release is published.
Started by hand without a tag, it is a dry run that publishes nothing.

Signing the macOS package takes these repository secrets, the same ones stems.cpp uses: `MACOS_CERT_P12`,
`MACOS_CERT_PASSWORD`, `APPLE_TEAM_ID`, `APPLE_NOTARY_KEY_P8`, `APPLE_NOTARY_KEY_ID`, `APPLE_NOTARY_ISSUER_ID`. A release
fails without them; a dry run is then only ad-hoc signed. When no hosted macOS runner is free, `macos_runner:
self-hosted` builds on the maintainer's Mac; stems.cpp's `docs/RUNTIME_RELEASE.md` has the setup.

To release: set `project(VERSION)` in `cpp/CMakeLists.txt`, run a dry run, then publish a GitHub release whose tag is that
version.
