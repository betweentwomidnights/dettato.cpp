// The V1 C ABI over dtt::Pipeline. See dettato/libdettato_v1.h for the contract.
#define DETTATO_BUILD_DLL
#include "dettato/libdettato_v1.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "dettato/dettato.hpp"

struct dettato_context {
    dtt::Pipeline pipeline;
    std::string fallback_reason;
};

namespace
{

/** What a dettato_result_v1 points into. */
struct Owned {
    dtt::Transcription heard;
    std::vector<dettato_note_v1> notes;
    std::vector<dettato_track_v1> tracks;
};

template <typename T>
bool sized(const T* p, uint32_t min)
{
    return p != nullptr && p->size >= min;
}

/** Zeroes a size-tagged struct up to the end of what this library knows of it. */
template <typename T>
bool clear(T* p, uint32_t min)
{
    if (!sized(p, min)) {
        return false;
    }

    const uint32_t size = p->size;
    std::memset(static_cast<void*>(p), 0, std::min<size_t>(size, sizeof(T)));
    p->size = size;
    return true;
}

dettato_status_v1 fail(dettato_error_v1* e, dettato_status_v1 code, const std::string& message)
{
    if (sized(e, DETTATO_ERROR_V1_MIN_SIZE)) {
        e->code = code;
        std::snprintf(e->message, sizeof(e->message), "%s", message.c_str());
    }

    return code;
}

dettato_status_v1 fail(dettato_error_v1* e, dtt::Error error, const std::string& reason)
{
    dettato_status_v1 code = DETTATO_STATUS_INTERNAL_ERROR_V1;

    switch (error) {
        case dtt::Error::FileNotFound:
            code = DETTATO_STATUS_IO_ERROR_V1;
            break;
        case dtt::Error::InvalidCheckpoint:
        case dtt::Error::UnsupportedCheckpointVersion:
            code = DETTATO_STATUS_MODEL_ERROR_V1;
            break;
        case dtt::Error::DeviceUnavailable:
            code = DETTATO_STATUS_DEVICE_UNAVAILABLE_V1;
            break;
        case dtt::Error::OutOfMemory:
            code = DETTATO_STATUS_OUT_OF_MEMORY_V1;
            break;
        case dtt::Error::Cancelled:
            return fail(e, DETTATO_STATUS_CANCELLED_V1, "cancelled");
        case dtt::Error::InvalidArgument:
            code = DETTATO_STATUS_INVALID_ARGUMENT_V1;
            break;
        case dtt::Error::Internal:
            break;
    }

    return fail(e, code, reason.empty() ? dtt::describe(error) : std::string(dtt::describe(error)) + ": " + reason);
}

/** Runs f and turns what it throws into an error. */
template <typename F>
dettato_status_v1 guarded(dettato_error_v1* err, F&& f)
{
    try {
        return f();
    } catch (const std::bad_alloc&) {
        return fail(err, DETTATO_STATUS_OUT_OF_MEMORY_V1, "out of memory");
    } catch (const std::exception& e) {
        return fail(err, DETTATO_STATUS_INTERNAL_ERROR_V1, e.what());
    } catch (...) {
        return fail(err, DETTATO_STATUS_INTERNAL_ERROR_V1, "unknown exception");
    }
}

const std::vector<dtt::Device>& devices()
{
    static const std::vector<dtt::Device> list = dtt::availableDevices();
    return list;
}

dettato_device_type_v1 typeOf(const dtt::Device& d)
{
    return d.backend == "CPU" ? DETTATO_DEVICE_CPU_V1
        : d.integrated        ? DETTATO_DEVICE_INTEGRATED_GPU_V1
                              : DETTATO_DEVICE_GPU_V1;
}

bool sameText(std::string_view a, std::string_view b)
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) {
        return std::tolower(x) == std::tolower(y);
    });
}

const char* DETTATO_CALL runtime_version()
{
    return "dettato.cpp " DETTATO_VERSION " (libdettato abi 1)";
}

void DETTATO_CALL error_init(dettato_error_v1* e)
{
    clear(e, DETTATO_ERROR_V1_MIN_SIZE);
}

void DETTATO_CALL device_init(dettato_device_v1* d)
{
    clear(d, DETTATO_DEVICE_V1_MIN_SIZE);
}

void DETTATO_CALL context_config_init(dettato_context_config_v1* c)
{
    clear(c, DETTATO_CONTEXT_CONFIG_V1_MIN_SIZE);
}

void DETTATO_CALL context_info_init(dettato_context_info_v1* i)
{
    clear(i, DETTATO_CONTEXT_INFO_V1_MIN_SIZE);
}

void DETTATO_CALL request_init(dettato_request_v1* r)
{
    if (clear(r, DETTATO_REQUEST_V1_MIN_SIZE)) {
        r->pitched = 1;
        r->drums = 1;
        r->corrections = 1;
    }
}

void DETTATO_CALL result_init(dettato_result_v1* r)
{
    clear(r, DETTATO_RESULT_V1_MIN_SIZE);
}

uint32_t DETTATO_CALL device_count()
{
    try {
        return static_cast<uint32_t>(devices().size());
    } catch (...) {
        return 0;
    }
}

dettato_status_v1 DETTATO_CALL device_info(uint32_t index, dettato_device_v1* out, dettato_error_v1* err)
{
    return guarded(err, [&] {
        if (!clear(out, DETTATO_DEVICE_V1_MIN_SIZE)) {
            return fail(err, DETTATO_STATUS_INVALID_ARGUMENT_V1, "device is NULL or device.size is too small");
        }

        if (index >= devices().size()) {
            return fail(err, DETTATO_STATUS_INVALID_ARGUMENT_V1, "there is no device " + std::to_string(index));
        }

        const dtt::Device& d = devices()[index];
        out->type = typeOf(d);
        out->id = d.id.c_str();
        out->name = d.name.c_str();
        out->backend = d.backend.c_str();
        out->memory_total = d.memory_total;
        out->is_default = index == dtt::defaultDevice() ? 1 : 0;
        return dettato_status_v1 {DETTATO_STATUS_OK_V1};
    });
}

dettato_status_v1 DETTATO_CALL context_create(const dettato_context_config_v1* config,
                                              dettato_context** out,
                                              dettato_error_v1* err)
{
    if (out == nullptr) {
        return fail(err, DETTATO_STATUS_INVALID_ARGUMENT_V1, "out_context is NULL");
    }

    *out = nullptr;

    if (!sized(config, DETTATO_CONTEXT_CONFIG_V1_MIN_SIZE)) {
        return fail(err, DETTATO_STATUS_INVALID_ARGUMENT_V1, "config is NULL or config.size is too small");
    }

    if (config->model_path == nullptr || *config->model_path == '\0') {
        return fail(err, DETTATO_STATUS_INVALID_ARGUMENT_V1, "config.model_path is required");
    }

    return guarded(err, [&] {
        std::string reason;
        dtt::LoadOptions options;
        options.n_threads = std::max(config->cpu_threads, 0);
        options.error_detail = &reason;

        if (config->device != nullptr && *config->device != '\0') {
            const auto named = std::find_if(devices().begin(), devices().end(), [&](const dtt::Device& d) {
                return sameText(d.id, config->device);
            });

            if (named == devices().end()) {
                return fail(err, DETTATO_STATUS_DEVICE_UNAVAILABLE_V1, std::string("no device ") + config->device);
            }

            options.device = static_cast<size_t>(named - devices().begin());
        }

        const std::string_view utf8 = config->model_path;
        auto loaded = dtt::Pipeline::load(std::filesystem::path(std::u8string(utf8.begin(), utf8.end())), options);

        if (!loaded) {
            return fail(err, loaded.error(), reason);
        }

        *out = new dettato_context {std::move(*loaded), std::move(reason)};
        return dettato_status_v1 {DETTATO_STATUS_OK_V1};
    });
}

void DETTATO_CALL context_destroy(dettato_context* context)
{
    delete context;
}

dettato_status_v1 DETTATO_CALL context_info(dettato_context* context,
                                            dettato_context_info_v1* info,
                                            dettato_error_v1* err)
{
    if (context == nullptr) {
        return fail(err, DETTATO_STATUS_INVALID_ARGUMENT_V1, "context is NULL");
    }

    if (!clear(info, DETTATO_CONTEXT_INFO_V1_MIN_SIZE)) {
        return fail(err, DETTATO_STATUS_INVALID_ARGUMENT_V1, "info is NULL or info.size is too small");
    }

    const dtt::Device& d = context->pipeline.device();
    info->device_type = typeOf(d);
    info->device_id = d.id.c_str();
    info->device_name = d.name.c_str();
    info->backend = d.backend.c_str();
    info->fallback_reason = context->fallback_reason.c_str();
    return DETTATO_STATUS_OK_V1;
}

dettato_status_v1 DETTATO_CALL transcribe(dettato_context* context,
                                          const dettato_request_v1* request,
                                          dettato_result_v1* result,
                                          dettato_error_v1* err)
{
    if (context == nullptr) {
        return fail(err, DETTATO_STATUS_INVALID_ARGUMENT_V1, "context is NULL");
    }

    if (!sized(request, DETTATO_REQUEST_V1_MIN_SIZE)) {
        return fail(err, DETTATO_STATUS_INVALID_ARGUMENT_V1, "request is NULL or request.size is too small");
    }

    if (!sized(result, DETTATO_RESULT_V1_MIN_SIZE)) {
        return fail(err, DETTATO_STATUS_INVALID_ARGUMENT_V1, "result is NULL or result.size is too small");
    }

    if (request->samples == nullptr && request->n_samples > 0) {
        return fail(err, DETTATO_STATUS_INVALID_ARGUMENT_V1, "request.samples is NULL");
    }

    if (request->n_samples > SIZE_MAX / sizeof(float)) {
        return fail(err, DETTATO_STATUS_INVALID_ARGUMENT_V1, "request.n_samples is too large");
    }

    if (request->pitched == 0 && request->drums == 0) {
        return fail(err, DETTATO_STATUS_INVALID_ARGUMENT_V1, "request asks for neither pitched notes nor drums");
    }

    return guarded(err, [&] {
        dtt::TranscribeOptions options;
        options.pitched = request->pitched != 0;
        options.drums = request->drums != 0;
        options.bass_line = request->bass_line != 0;
        options.corrections = request->corrections != 0;

        if (request->should_cancel != nullptr) {
            options.should_cancel = [request] { return request->should_cancel(request->callback_user) != 0; };
        }

        if (request->on_progress != nullptr) {
            options.on_progress = [request](const dtt::Progress& p) {
                const dettato_progress_v1 progress {
                    sizeof(dettato_progress_v1), static_cast<dettato_stage_v1>(p.stage), p.stage_fraction, p.overall};
                request->on_progress(request->callback_user, &progress);
            };
        }

        auto heard = context->pipeline.transcribe(
            {request->samples, static_cast<size_t>(request->n_samples)}, request->sample_rate, options);

        if (!heard) {
            return fail(err, heard.error(), context->pipeline.lastErrorMessage());
        }

        auto owned = std::make_unique<Owned>();
        owned->heard = std::move(*heard);
        const dtt::Transcription& t = owned->heard;
        owned->notes.reserve(t.notes.size());
        owned->tracks.reserve(t.tracks.size());

        for (const dtt::Note& n: t.notes) {
            owned->notes.push_back({n.onset, n.offset, n.pitch, n.velocity, n.track, 0});
        }

        for (const dtt::Track& track: t.tracks) {
            owned->tracks.push_back({track.name.c_str(), track.program, track.is_drum ? 1 : 0});
        }

        clear(result, DETTATO_RESULT_V1_MIN_SIZE);
        result->n_tracks = static_cast<uint32_t>(owned->tracks.size());
        result->n_notes = owned->notes.size();
        result->notes = owned->notes.data();
        result->tracks = owned->tracks.data();
        result->seconds = t.seconds;
        result->tuning_cents = t.tuning_cents;
        result->drum_model = t.drum_model.c_str();
        result->owner = owned.release();
        return dettato_status_v1 {DETTATO_STATUS_OK_V1};
    });
}

void DETTATO_CALL result_free(dettato_result_v1* result)
{
    if (sized(result, DETTATO_RESULT_V1_MIN_SIZE)) {
        delete static_cast<Owned*>(result->owner);
        clear(result, DETTATO_RESULT_V1_MIN_SIZE);
    }
}

const dettato_api_v1 kApi = {
    sizeof(dettato_api_v1), DETTATO_ABI_VERSION_1, runtime_version, error_init,     device_init, context_config_init,
    context_info_init,      request_init,          result_init,     device_count,   device_info, context_create,
    context_destroy,        context_info,          transcribe,      result_free,    {},
};

} // namespace

extern "C" DETTATO_API const dettato_api_v1* DETTATO_CALL dettato_get_api(uint32_t abi_version)
{
    return abi_version == DETTATO_ABI_VERSION_1 ? &kApi : nullptr;
}
