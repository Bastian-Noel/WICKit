#include "vector/worker_client.h"

#include <atomic>
#include <cmath>
#include <thread>
#include <vector>

#include <wil/resource.h>
#include <wil/result_macros.h>

#include "wickit/core/side_by_side.h"
#include "vector/worker_protocol.h"

namespace wickit::vector
{
namespace
{

HRESULT writeAll(HANDLE pipe, const void* data, size_t size) noexcept
{
    const auto* p = static_cast<const uint8_t*>(data);
    while (size > 0)
    {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(size, 1u << 20));
        DWORD written = 0;
        RETURN_IF_WIN32_BOOL_FALSE(WriteFile(pipe, p, chunk, &written, nullptr));
        RETURN_HR_IF(E_FAIL, written == 0);
        p += written;
        size -= written;
    }
    return S_OK;
}

HRESULT readAll(HANDLE pipe, void* data, size_t size) noexcept
{
    auto* p = static_cast<uint8_t*>(data);
    while (size > 0)
    {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(size, 1u << 20));
        DWORD got = 0;
        if (!ReadFile(pipe, p, chunk, &got, nullptr) || got == 0)
        {
            return HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE);
        }
        p += got;
        size -= got;
    }
    return S_OK;
}

HRESULT makeJob(wil::unique_handle& job) noexcept
{
    job.reset(CreateJobObjectW(nullptr, nullptr));
    RETURN_LAST_ERROR_IF(!job);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
                                              JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION |
                                              JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_JOB_MEMORY;
    limits.BasicLimitInformation.ActiveProcessLimit = 2; // worker + Ghostscript
    limits.JobMemoryLimit = static_cast<SIZE_T>(kWorkerJobMemory);
    RETURN_IF_WIN32_BOOL_FALSE(
        SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)));
    JOBOBJECT_BASIC_UI_RESTRICTIONS ui{};
    ui.UIRestrictionsClass = JOB_OBJECT_UILIMIT_DESKTOP | JOB_OBJECT_UILIMIT_DISPLAYSETTINGS |
                             JOB_OBJECT_UILIMIT_EXITWINDOWS | JOB_OBJECT_UILIMIT_GLOBALATOMS |
                             JOB_OBJECT_UILIMIT_HANDLES | JOB_OBJECT_UILIMIT_READCLIPBOARD |
                             JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS | JOB_OBJECT_UILIMIT_WRITECLIPBOARD;
    RETURN_IF_WIN32_BOOL_FALSE(SetInformationJobObject(job.get(), JobObjectBasicUIRestrictions, &ui, sizeof(ui)));
    return S_OK;
}

} // namespace

std::wstring defaultWorkerPath()
{
    const std::wstring folder = thisModuleFolder();
    return folder.empty() ? std::wstring{} : folder + L"vector_worker.exe";
}

HRESULT renderWithWorker(const WorkerRequest& request, ImageBuffer& out) noexcept
try
{
    RETURN_HR_IF(E_INVALIDARG, request.width == 0 || request.height == 0 || request.width > worker::kMaxSide ||
                                   request.height > worker::kMaxSide);
    RETURN_HR_IF(E_INVALIDARG, request.postscript.empty() || request.postscript.size() > worker::kMaxInputBytes);
    RETURN_HR_IF(E_INVALIDARG, request.ghostscriptExe.empty() ||
                                   request.ghostscriptExe.size() > worker::kMaxExeChars || request.workerExe.empty());
    RETURN_HR_IF(E_INVALIDARG, !(request.box.width() > 0) || !(request.box.height() > 0));

    SECURITY_ATTRIBUTES inheritable{sizeof(inheritable), nullptr, TRUE};
    wil::unique_handle inRead, inWrite, outRead, outWrite;
    RETURN_IF_WIN32_BOOL_FALSE(CreatePipe(&inRead, &inWrite, &inheritable, 0));
    RETURN_IF_WIN32_BOOL_FALSE(CreatePipe(&outRead, &outWrite, &inheritable, 0));
    RETURN_IF_WIN32_BOOL_FALSE(SetHandleInformation(inWrite.get(), HANDLE_FLAG_INHERIT, 0));
    RETURN_IF_WIN32_BOOL_FALSE(SetHandleInformation(outRead.get(), HANDLE_FLAG_INHERIT, 0));
    wil::unique_hfile nul(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable,
                                      OPEN_EXISTING, 0, nullptr));
    RETURN_LAST_ERROR_IF(!nul);

    wil::unique_handle job;
    RETURN_IF_FAILED(makeJob(job));

    SIZE_T attributeBytes = 0;
    InitializeProcThreadAttributeList(nullptr, 2, 0, &attributeBytes);
    std::vector<std::byte> attributeBuffer(attributeBytes);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeBuffer.data());
    RETURN_IF_WIN32_BOOL_FALSE(InitializeProcThreadAttributeList(attributes, 2, 0, &attributeBytes));
    const auto deleteAttributes = wil::scope_exit([&] { DeleteProcThreadAttributeList(attributes); });
    HANDLE inherited[] = {inRead.get(), outWrite.get(), nul.get()};
    RETURN_IF_WIN32_BOOL_FALSE(UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                                         sizeof(inherited), nullptr, nullptr));
    HANDLE jobs[] = {job.get()};
    RETURN_IF_WIN32_BOOL_FALSE(
        UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, jobs, sizeof(jobs), nullptr, nullptr));

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = inRead.get();
    startup.StartupInfo.hStdOutput = outWrite.get();
    startup.StartupInfo.hStdError = nul.get();
    startup.lpAttributeList = attributes;

    std::wstring folder = request.workerExe;
    const size_t slash = folder.find_last_of(L"\\/");
    RETURN_HR_IF(E_INVALIDARG, slash == std::wstring::npos);
    folder.resize(slash + 1);
    std::wstring commandLine = L"\"" + request.workerExe + L"\"";
    PROCESS_INFORMATION process{};
    RETURN_IF_WIN32_BOOL_FALSE(CreateProcessW(request.workerExe.c_str(), commandLine.data(), nullptr, nullptr, TRUE,
                                              CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                                              folder.c_str(), &startup.StartupInfo, &process));
    wil::unique_handle processHandle(process.hProcess);
    wil::unique_handle threadHandle(process.hThread);
    // Our copies of the child's ends: the pipes break as soon as the worker exits.
    inRead.reset();
    outWrite.reset();
    nul.reset();

    // Watchdog: kills the whole job at the deadline, which also unblocks our pipe calls.
    wil::unique_event done(wil::EventOptions::ManualReset);
    std::atomic<bool> timedOut{false};
    std::thread watchdog([&] {
        if (WaitForSingleObject(done.get(), request.timeoutMs) == WAIT_TIMEOUT)
        {
            timedOut = true;
            TerminateJobObject(job.get(), ERROR_TIMEOUT);
        }
    });
    const auto stopWatchdog = wil::scope_exit([&] {
        done.SetEvent();
        watchdog.join();
        TerminateJobObject(job.get(), 0); // nothing of the rendering survives this call
    });

    worker::RequestHeader header;
    header.width = request.width;
    header.height = request.height;
    header.exeChars = static_cast<uint32_t>(request.ghostscriptExe.size());
    header.llx = request.box.llx;
    header.lly = request.box.lly;
    header.urx = request.box.urx;
    header.ury = request.box.ury;
    header.inputBytes = request.postscript.size();
    HRESULT writeHr = writeAll(inWrite.get(), &header, sizeof(header));
    if (SUCCEEDED(writeHr))
    {
        writeHr = writeAll(inWrite.get(), request.ghostscriptExe.data(), request.ghostscriptExe.size() * sizeof(wchar_t));
    }
    if (SUCCEEDED(writeHr))
    {
        writeHr = writeAll(inWrite.get(), request.postscript.data(), request.postscript.size());
    }
    inWrite.reset();

    worker::ResponseHeader response;
    HRESULT hr = readAll(outRead.get(), &response, sizeof(response));
    if (SUCCEEDED(hr))
    {
        if (response.magic != worker::kResponseMagic)
        {
            hr = WINCODEC_ERR_BADIMAGE;
        }
        else if (FAILED(response.status))
        {
            hr = response.status;
        }
        else if (response.width != request.width || response.height != request.height)
        {
            hr = WINCODEC_ERR_BADIMAGE;
        }
        else
        {
            hr = out.allocate(request.width, request.height, PixelFormat::Bgra8);
            if (SUCCEEDED(hr))
            {
                hr = readAll(outRead.get(), out.pixels.data(), out.pixels.size());
            }
        }
    }
    if (timedOut)
    {
        return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    }
    if (FAILED(hr) && FAILED(writeHr))
    {
        return writeHr == HRESULT_FROM_WIN32(ERROR_NO_DATA) ? hr : writeHr;
    }
    if (FAILED(hr))
    {
        out = {};
    }
    return hr;
}
CATCH_RETURN()

} // namespace wickit::vector
