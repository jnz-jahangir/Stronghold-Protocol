#pragma once

#include "win-util.h"
#include <filesystem>
#include <mutex>
#include <thread>

inline constexpr UINT LocalReady = WM_APP + 1;
inline constexpr UINT LocalExited = WM_APP + 2;
inline constexpr wchar_t LocalUrl[] = L"http://127.0.0.1:34083/";

class LocalGame {
public:
  ~LocalGame() { stop(); }
  DWORD start(HWND window, WPARAM session, const std::filesystem::path& directory,
              const std::filesystem::path& cacheFile);
  void stop();
  std::wstring error();

private:
  void readOutput(Handle pipe, HWND window, WPARAM session);

  Handle job_;
  Handle process_;
  std::thread reader_;
  std::mutex outputMutex_;
  std::string output_;
};
