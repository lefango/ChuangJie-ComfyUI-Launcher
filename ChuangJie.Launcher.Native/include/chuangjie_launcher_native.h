#pragma once

#include <cstddef>
#include <cstdint>

#if defined(_WIN32)
#    if defined(CHUANGJIE_LAUNCHER_NATIVE_BUILD)
#        define CJ_LAUNCHER_NATIVE_EXPORT __declspec(dllexport)
#    else
#        define CJ_LAUNCHER_NATIVE_EXPORT __declspec(dllimport)
#    endif
#    define CJ_LAUNCHER_NATIVE_CALL __cdecl
#else
#    define CJ_LAUNCHER_NATIVE_EXPORT
#    define CJ_LAUNCHER_NATIVE_CALL
#endif

extern "C" {

// ABI v1 requests and responses are UTF-8 JSON. Process operations include
// process.prepare/run/read/cancel and launch.start/status/logs/stop/release.
CJ_LAUNCHER_NATIVE_EXPORT std::uint32_t CJ_LAUNCHER_NATIVE_CALL cj_launcher_abi_version();

CJ_LAUNCHER_NATIVE_EXPORT void* CJ_LAUNCHER_NATIVE_CALL cj_launcher_invoke(
    const char* request,
    std::size_t* response_size
);

CJ_LAUNCHER_NATIVE_EXPORT void CJ_LAUNCHER_NATIVE_CALL cj_launcher_free(void* pointer);

}
