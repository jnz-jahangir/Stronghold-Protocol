#pragma once

#include "win-util.h"
#include <WebView2.h>
#include <filesystem>
#include <unordered_map>

class OnlineAssets {
public:
  void load(const std::filesystem::path& root, const std::filesystem::path& index);
  void attach(ICoreWebView2* web, ICoreWebView2Environment* environment, const std::wstring& origin);

private:
  struct Asset {
    std::filesystem::path file;
    std::wstring mime;
  };
  std::unordered_map<std::wstring, Asset> files_;
};
