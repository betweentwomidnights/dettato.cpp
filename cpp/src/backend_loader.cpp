#include "backend.hpp"

#include <string>

#include <ggml-backend.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace dtt
{

namespace
{
    /** The folder of the module this function is linked into, in UTF-8; empty when it cannot be found. */
    std::string moduleFolder()
    {
        static const char anchor = 0;
#if defined(_WIN32)
        HMODULE module = nullptr;

        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS
                                    | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(&anchor),
                                &module)) {
            return {};
        }

        std::wstring path(32768, L'\0'); // the longest path Windows has
        path.resize(GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size())));
        const size_t slash = path.find_last_of(L"\\/");

        if (slash == std::wstring::npos) {
            return {};
        }

        const int wide = static_cast<int>(slash);
        std::string folder(
            static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, path.data(), wide, nullptr, 0, nullptr, nullptr)), '\0');
        WideCharToMultiByte(
            CP_UTF8, 0, path.data(), wide, folder.data(), static_cast<int>(folder.size()), nullptr, nullptr);
        return folder;
#else
        Dl_info info;

        if (dladdr(&anchor, &info) == 0 || info.dli_fname == nullptr) {
            return {};
        }

        const std::string path = info.dli_fname;
        const size_t slash = path.find_last_of('/');
        return slash == std::string::npos ? "." : path.substr(0, slash);
#endif
    }
} // namespace

void loadBackends()
{
    if (const std::string folder = moduleFolder(); !folder.empty()) {
        ggml_backend_load_all_from_path(folder.c_str());
    }
}

} // namespace dtt
