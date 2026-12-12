// Runs vector_worker.exe for one rendering (CLAUDE.md §3.2, §9): Ghostscript never runs in the
// host process.
//
// The worker is started in a new job object: killed when the job handle closes (also when the
// host process dies), at most 2 processes (worker + Ghostscript), 1 GiB of committed memory for
// the whole job, UI restrictions, and a wall-clock limit enforced by TerminateJobObject. Only the
// two pipe ends and NUL are inherited (PROC_THREAD_ATTRIBUTE_HANDLE_LIST).
#pragma once

#include <windows.h>

#include <cstddef>
#include <span>
#include <string>

#include "wickit/core/image.h"
#include "vector/backends.h"

namespace wickit::vector
{

inline constexpr DWORD kWorkerTimeoutMs = 10'000;
inline constexpr uint64_t kWorkerJobMemory = 1024ull * 1024 * 1024;

struct WorkerRequest
{
    std::wstring workerExe;      // full path of vector_worker.exe
    std::wstring ghostscriptExe; // full path of gswin64c.exe
    uint32_t width = 0;
    uint32_t height = 0;
    detail::BoundingBox box;
    std::span<const std::byte> postscript;
    DWORD timeoutMs = kWorkerTimeoutMs;
};

// BGRA (straight alpha) of exactly width x height. HRESULT_FROM_WIN32(ERROR_TIMEOUT) when the
// limit was reached (the worker and Ghostscript are killed).
[[nodiscard]] HRESULT renderWithWorker(const WorkerRequest& request, ImageBuffer& out) noexcept;

// <folder of img_vector.dll>\vector_worker.exe
[[nodiscard]] std::wstring defaultWorkerPath();

} // namespace wickit::vector
