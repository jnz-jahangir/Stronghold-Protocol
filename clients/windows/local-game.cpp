#include "local-game.h"

#include <algorithm>
#include <array>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

DWORD LocalGame::start(HWND window, WPARAM session, const fs::path& directory, const fs::path& cacheFile) {
  stop();
  output_.clear();
  const auto node = directory / L"node/node.exe";
  const auto script = directory / L"stronghold-local.mjs";
  const auto app = directory / L"app";
  std::error_code error;
  if (!fs::is_regular_file(node, error) || !fs::is_regular_file(script, error) ||
      !fs::is_regular_file(app / L"server/index.js", error)) return ERROR_FILE_NOT_FOUND;

  Handle job(CreateJobObjectW(nullptr, nullptr));
  if (!job) return GetLastError();
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  if (!SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits))) return GetLastError();

  SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
  HANDLE readPipe = nullptr;
  HANDLE writePipe = nullptr;
  if (!CreatePipe(&readPipe, &writePipe, &security, 0)) return GetLastError();
  Handle input(readPipe);
  Handle output(writePipe);
  if (!SetHandleInformation(input.get(), HANDLE_FLAG_INHERIT, 0)) return GetLastError();
  HANDLE nullFile = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                &security, OPEN_EXISTING, 0, nullptr);
  if (nullFile == INVALID_HANDLE_VALUE) return GetLastError();
  Handle nullInput(nullFile);

  SIZE_T required = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &required);
  std::vector<std::byte> storage(required);
  const auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
  if (!InitializeProcThreadAttributeList(attributes, 1, 0, &required)) return GetLastError();
  const std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>,
                        decltype(&DeleteProcThreadAttributeList)> attributeList(attributes, DeleteProcThreadAttributeList);
  HANDLE inherited[] = {nullInput.get(), output.get()};
  if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                 inherited, sizeof(inherited), nullptr, nullptr)) return GetLastError();

  STARTUPINFOEXW startup{};
  startup.StartupInfo.cb = sizeof(startup);
  startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  startup.StartupInfo.hStdInput = nullInput.get();
  startup.StartupInfo.hStdOutput = output.get();
  startup.StartupInfo.hStdError = output.get();
  startup.lpAttributeList = attributes;
  PROCESS_INFORMATION child{};
  std::wstring command = L"\"" + node.wstring() + L"\" \"" + script.wstring() + L"\" \"" + cacheFile.wstring() + L"\"";
  if (!CreateProcessW(node.c_str(), command.data(), nullptr, nullptr, TRUE,
                      EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_SUSPENDED,
                      nullptr, app.c_str(), &startup.StartupInfo, &child)) return GetLastError();

  Handle process(child.hProcess);
  Handle thread(child.hThread);
  if (!AssignProcessToJobObject(job.get(), process.get())) {
    const DWORD failure = GetLastError();
    TerminateProcess(process.get(), failure);
    return failure;
  }
  if (ResumeThread(thread.get()) == static_cast<DWORD>(-1)) return GetLastError();
  output.reset();
  process_ = std::move(process);
  job_ = std::move(job);
  try {
    reader_ = std::thread(&LocalGame::readOutput, this, std::move(input), window, session);
  } catch (const std::system_error&) {
    stop();
    return ERROR_NOT_ENOUGH_MEMORY;
  }
  return ERROR_SUCCESS;
}

void LocalGame::readOutput(Handle pipe, HWND window, WPARAM session) {
  std::array<char, 4096> buffer;
  std::string pending;
  DWORD count = 0;
  bool ready = false;
  while (ReadFile(pipe.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr) && count) {
    if (!ready) {
      pending.append(buffer.data(), count);
      size_t newline = 0;
      while ((newline = pending.find('\n')) != std::string::npos) {
        if (pending.compare(0, newline, "STRONGHOLD_READY 34083") == 0) {
          ready = true;
          PostMessageW(window, LocalReady, session, 0);
          break;
        }
        pending.erase(0, newline + 1);
      }
      if (ready || pending.size() > buffer.size()) pending.clear();
    }
    std::lock_guard lock(outputMutex_);
    output_.append(buffer.data(), count);
    if (output_.size() > buffer.size()) output_.erase(0, output_.size() - buffer.size());
  }
  PostMessageW(window, LocalExited, session, 0);
}

void LocalGame::stop() {
  job_.reset();
  if (reader_.joinable()) reader_.join();
  if (process_) WaitForSingleObject(process_.get(), 5000);
  process_.reset();
}

std::wstring LocalGame::error() {
  std::lock_guard lock(outputMutex_);
  if (output_.find("EADDRINUSE") != std::string::npos) return L"EADDRINUSE (127.0.0.1:34083)";
  const auto start = output_.find("Error");
  if (start == std::string::npos) return {};
  return fromUtf8(output_.substr(start, std::min(output_.find('\n', start) - start, size_t{160})));
}
