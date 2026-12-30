/* The libdettato V1 contract a host relies on.
 *
 *   dettato_abi_test LIBRARY VERSION                                 no model: the CTest
 *   dettato_abi_test LIBRARY VERSION MODEL [DEVICE]                  also transcribe four plucked notes
 *   dettato_abi_test LIBRARY VERSION MODEL DEVICE AUDIO.f32 RATE     also print the notes of a mono float32 file
 *
 * LIBRARY (an absolute path) is loaded at run time and only dettato_get_api is resolved, as a plugin does; nothing
 * links against it. Run from a folder without ggml, this is the DAW case: the library must find its ggml backends
 * beside itself. Pure C on purpose: the public header has to stay C-clean.
 */
#include "dettato/libdettato_v1.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <windows.h>
#else
#  include <dlfcn.h>
#endif

typedef const dettato_api_v1* (DETTATO_CALL *get_api_fn)(uint32_t);

static int failures = 0;

static void check(int ok, const char* what) {
    printf("  %-70s %s\n", what, ok ? "ok" : "FAIL");
    if (!ok) failures++;
}

static get_api_fn load(const char* library) {
#ifdef _WIN32
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%s", library);
    for (char* p = path; *p; p++) if (*p == '/') *p = '\\';
    HMODULE m = LoadLibraryExA(path, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!m) { fprintf(stderr, "LoadLibraryEx(%s) failed: %lu\n", path, GetLastError()); return NULL; }
    return (get_api_fn)(void*)GetProcAddress(m, "dettato_get_api");
#else
    void* m = dlopen(library, RTLD_NOW | RTLD_LOCAL);
    if (!m) { fprintf(stderr, "dlopen(%s) failed: %s\n", library, dlerror()); return NULL; }
    return (get_api_fn)dlsym(m, "dettato_get_api");
#endif
}

typedef struct { int reports; float last; int went_back; int cancel; } watcher;

static void DETTATO_CALL on_progress(void* user, const dettato_progress_v1* p) {
    watcher* w = (watcher*)user;
    if (p->size < DETTATO_PROGRESS_V1_MIN_SIZE || p->fraction < w->last) w->went_back = 1;
    w->last = p->fraction;
    w->reports++;
}

static int32_t DETTATO_CALL should_cancel(void* user) { return ((watcher*)user)->cancel; }

/* C4, E4, G4 and C5, plucked, one every 1.5 s. */
static float* plucks(uint64_t n, double rate) {
    static const int pitches[] = {60, 64, 67, 72};
    float* x = (float*)calloc((size_t)n, sizeof(float));
    for (int k = 0; x && k < 4; k++) {
        const double f0 = 440.0 * pow(2.0, (pitches[k] - 69) / 12.0);
        const uint64_t from = (uint64_t)((0.5 + 1.5 * k) * rate), to = from + (uint64_t)(1.4 * rate);
        for (uint64_t i = from; i < to && i < n; i++) {
            const double s = (double)(i - from) / rate;
            double v = 0;
            for (int h = 1; h <= 8; h++) v += sin(6.283185307179586 * f0 * h * s) / h * exp(-s * (1.5 + 0.6 * h));
            x[i] += (float)(0.25 * v * (s < 0.003 ? s / 0.003 : 1.0));
        }
    }
    return x;
}

static float* read_floats(const char* path, uint64_t* n) {
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    const long bytes = ftell(f);
    fseek(f, 0, SEEK_SET);
    float* x = (float*)malloc((size_t)bytes);
    *n = x ? fread(x, sizeof(float), (size_t)bytes / sizeof(float), f) : 0;
    fclose(f);
    return x;
}

int main(int argc, char** argv) {
    if (argc < 3 || argc == 6) {
        fprintf(stderr, "usage: dettato_abi_test LIBRARY VERSION [MODEL [DEVICE [AUDIO.f32 RATE]]]\n");
        return 2;
    }
    const char* model = argc > 3 ? argv[3] : NULL;
    get_api_fn get_api = load(argv[1]);
    if (!get_api) { printf("FAIL: no dettato_get_api in %s\n", argv[1]); return 1; }

    printf("api table\n");
    const dettato_api_v1* api = get_api(DETTATO_ABI_VERSION_1);
    check(api != NULL, "dettato_get_api(1) returns the V1 table");
    if (!api) return 1;
    check(get_api(2) == NULL, "dettato_get_api(2) returns NULL");
    check(api->abi_version == DETTATO_ABI_VERSION_1 && api->size >= DETTATO_API_V1_MIN_SIZE,
          "abi_version 1, size covers the frozen V1 table");
    printf("  runtime_version: %s\n", api->runtime_version());
    check(strstr(api->runtime_version(), argv[2]) != NULL, "runtime_version names the project version");

    dettato_error_v1 err;
    memset(&err, 0, sizeof err); err.size = sizeof err; api->error_init(&err);

    printf("devices\n");
    const uint32_t n_devices = api->device_count();
    uint32_t defaults = 0;
    dettato_device_v1 device;
    memset(&device, 0, sizeof device); device.size = sizeof device; api->device_init(&device);
    for (uint32_t i = 0; i < n_devices; i++) {
        if (api->device_info(i, &device, &err) != DETTATO_STATUS_OK_V1) { check(0, "device_info"); break; }
        printf("  %-8s %-7s %s%s\n", device.id, device.backend, device.name, device.is_default ? " [default]" : "");
        if (device.is_default) {
            defaults++;
            check(device.type != DETTATO_DEVICE_INTEGRATED_GPU_V1, "the default is not an integrated GPU");
        }
    }
    check(n_devices >= 1 && device.type == DETTATO_DEVICE_CPU_V1 && strcmp(device.id, "CPU") == 0, "the last is the CPU");
    check(defaults == 1, "one is the default");
    check(api->device_info(n_devices, &device, &err) == DETTATO_STATUS_INVALID_ARGUMENT_V1 && err.message[0],
          "device_info past the end is INVALID_ARGUMENT, with a message");

    printf("initializers and argument checks\n");
    dettato_context_config_v1 cfg;
    memset(&cfg, 0, sizeof cfg); cfg.size = sizeof cfg; api->context_config_init(&cfg);
    dettato_context* ctx = NULL;
    check(api->context_create(NULL, &ctx, &err) == DETTATO_STATUS_INVALID_ARGUMENT_V1 && !ctx,
          "context_create(NULL config) is INVALID_ARGUMENT");
    dettato_context_config_v1 truncated = cfg;
    truncated.size = 4;
    check(api->context_create(&truncated, &ctx, &err) == DETTATO_STATUS_INVALID_ARGUMENT_V1 && !ctx,
          "context_create with a too-small size is INVALID_ARGUMENT");
    cfg.model_path = "this/model/does/not/exist.gguf";
    dettato_status_v1 st = api->context_create(&cfg, &ctx, &err);
    check(st == DETTATO_STATUS_IO_ERROR_V1 && !ctx && err.message[0], "a missing model is IO_ERROR, with a message");
    printf("    (%s)\n", err.message);
    cfg.device = "Vulkan99";
    check(api->context_create(&cfg, &ctx, &err) == DETTATO_STATUS_DEVICE_UNAVAILABLE_V1 && !ctx,
          "an unknown device is DEVICE_UNAVAILABLE");

    dettato_request_v1 req;
    memset(&req, 0, sizeof req); req.size = sizeof req; api->request_init(&req);
    check(req.pitched == 1 && req.drums == 1 && !req.samples, "request_init asks for pitched notes and drums");
    check(req.corrections == 1 && req.bass_line == 0, "request_init corrects the notes and expects no bass line");
    dettato_result_v1 res;
    memset(&res, 0, sizeof res); res.size = sizeof res; api->result_init(&res);
    check(api->transcribe(NULL, &req, &res, &err) == DETTATO_STATUS_INVALID_ARGUMENT_V1,
          "transcribe(NULL context) is INVALID_ARGUMENT");
    api->result_free(&res);
    api->result_free(&res);
    check(1, "result_free is safe on an empty result, twice");

    if (model) {
        printf("transcription with %s\n", model);
        cfg.model_path = model;
        cfg.device = argc > 4 ? argv[4] : NULL;
        st = api->context_create(&cfg, &ctx, &err);
        check(st == DETTATO_STATUS_OK_V1 && ctx, "context_create with the model");
        if (!ctx) { printf("    (status %d: %s)\n", (int)st, err.message); return 1; }
        dettato_context_info_v1 info;
        memset(&info, 0, sizeof info); info.size = sizeof info; api->context_info_init(&info);
        check(api->context_info(ctx, &info, &err) == DETTATO_STATUS_OK_V1, "context_info");
        printf("  on %s (%s)%s%s\n", info.device_id, info.device_name, *info.fallback_reason ? ": " : "",
               info.fallback_reason);

        const double rate = 44100;
        const uint64_t n = (uint64_t)(8 * rate);
        float* x = plucks(n, rate);
        watcher w = {0, 0, 0, 0};
        req.samples = x;
        req.n_samples = n;
        req.sample_rate = 8000;
        req.callback_user = &w;
        req.on_progress = on_progress;
        req.should_cancel = should_cancel;
        check(api->transcribe(ctx, &req, &res, &err) == DETTATO_STATUS_INVALID_ARGUMENT_V1,
              "a rate under 16 kHz is INVALID_ARGUMENT");
        req.sample_rate = rate;
        w.cancel = 1;
        check(api->transcribe(ctx, &req, &res, &err) == DETTATO_STATUS_CANCELLED_V1 && !res.owner,
              "should_cancel ends it with CANCELLED and no result");
        w.cancel = 0;
        w.last = 0;
        w.reports = 0;
        st = api->transcribe(ctx, &req, &res, &err);
        check(st == DETTATO_STATUS_OK_V1, "transcribe works after that");
        if (st != DETTATO_STATUS_OK_V1) printf("    (status %d: %s)\n", (int)st, err.message);
        check(w.reports > 2 && !w.went_back && w.last == 1.0f, "progress goes up to 1");
        static const int expected[] = {60, 64, 67, 72};
        int found = 0, valid = 1;
        for (uint64_t i = 0; i < res.n_notes; i++) {
            const dettato_note_v1* note = &res.notes[i];
            if (note->track < 0 || (uint32_t)note->track >= res.n_tracks || note->offset <= note->onset) { valid = 0; break; }
            if (!res.tracks[note->track].is_drum)
                for (int k = 0; k < 4; k++)
                    if (note->pitch == expected[k] && fabs(note->onset - (0.5 + 1.5 * k)) < 0.1) found |= 1 << k;
        }
        check(valid, "every note has a track and a length");
        check(found == 15, "the four plucked notes are there");
        api->result_free(&res);
        check(!res.notes && !res.owner, "result_free empties the result");
        req.bass_line = 1;
        req.drums = 0;
        st = api->transcribe(ctx, &req, &res, &err);
        check(st == DETTATO_STATUS_OK_V1 && res.n_tracks == 1 && res.tracks[0].program == 33 && res.n_notes >= 4,
              "a bass line is one track");
        api->result_free(&res);
        req.bass_line = 0;
        req.drums = 1;
        free(x);

        if (argc > 6) {
            uint64_t count = 0;
            x = read_floats(argv[5], &count);
            req.samples = x;
            req.n_samples = count;
            req.sample_rate = atof(argv[6]);
            req.on_progress = NULL;
            st = api->transcribe(ctx, &req, &res, &err);
            check(x && st == DETTATO_STATUS_OK_V1, "transcribe the file");
            for (uint32_t t = 0; t < res.n_tracks; t++)
                printf("track %u %d %d %s\n", t, res.tracks[t].is_drum ? 0 : res.tracks[t].program,
                       res.tracks[t].is_drum, res.tracks[t].name);
            for (uint64_t i = 0; i < res.n_notes; i++)
                printf("note %.4f %.4f %d %d %d\n", res.notes[i].onset, res.notes[i].offset, res.notes[i].pitch,
                       res.notes[i].velocity, res.notes[i].track);
            api->result_free(&res);
            free(x);
        }
        api->context_destroy(ctx);
    }

    if (failures) printf("FAIL: %d check(s)\n", failures);
    else printf("PASS\n");
    return failures ? 1 : 0;
}
