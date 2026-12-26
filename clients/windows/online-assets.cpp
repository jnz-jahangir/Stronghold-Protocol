#include "online-assets.h"

#include <shlwapi.h>
#include <wrl.h>
#include <algorithm>
#include <fstream>
#include <mutex>
#include <optional>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

namespace {

class RangeStream final : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IStream, Microsoft::WRL::FtmBase> {
public:
  RangeStream(ComPtr<IStream> file, ULONGLONG start, ULONGLONG length)
      : file_(std::move(file)), start_(start), length_(length) {}

  STDMETHODIMP Read(void* data, ULONG amount, ULONG* read) override {
    std::lock_guard lock(mutex_);
    ULONG actual = 0;
    const auto requested = static_cast<ULONG>(std::min<ULONGLONG>(amount, length_ - position_));
    const HRESULT result = requested ? file_->Read(data, requested, &actual) : S_OK;
    position_ += actual;
    if (read) *read = actual;
    return FAILED(result) ? result : actual == amount ? S_OK : S_FALSE;
  }

  STDMETHODIMP Seek(LARGE_INTEGER offset, DWORD origin, ULARGE_INTEGER* result) override {
    std::lock_guard lock(mutex_);
    LONGLONG base = 0;
    switch (origin) {
      case STREAM_SEEK_SET: break;
      case STREAM_SEEK_CUR: base = static_cast<LONGLONG>(position_); break;
      case STREAM_SEEK_END: base = static_cast<LONGLONG>(length_); break;
      default: return STG_E_INVALIDFUNCTION;
    }
    if (offset.QuadPart < -base || offset.QuadPart > static_cast<LONGLONG>(length_) - base)
      return STG_E_INVALIDFUNCTION;
    const auto position = static_cast<ULONGLONG>(base + offset.QuadPart);
    LARGE_INTEGER absolute{};
    absolute.QuadPart = static_cast<LONGLONG>(start_ + position);
    const HRESULT status = file_->Seek(absolute, STREAM_SEEK_SET, nullptr);
    if (SUCCEEDED(status)) {
      position_ = position;
      if (result) result->QuadPart = position;
    }
    return status;
  }

  STDMETHODIMP Stat(STATSTG* stat, DWORD) override {
    if (!stat) return STG_E_INVALIDPOINTER;
    *stat = {};
    stat->type = STGTY_STREAM;
    stat->cbSize.QuadPart = length_;
    return S_OK;
  }

  STDMETHODIMP Write(const void*, ULONG, ULONG*) override { return STG_E_ACCESSDENIED; }
  STDMETHODIMP SetSize(ULARGE_INTEGER) override { return STG_E_ACCESSDENIED; }
  STDMETHODIMP CopyTo(IStream*, ULARGE_INTEGER, ULARGE_INTEGER*, ULARGE_INTEGER*) override { return E_NOTIMPL; }
  STDMETHODIMP Commit(DWORD) override { return E_NOTIMPL; }
  STDMETHODIMP Revert() override { return E_NOTIMPL; }
  STDMETHODIMP LockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
  STDMETHODIMP UnlockRegion(ULARGE_INTEGER, ULARGE_INTEGER, DWORD) override { return E_NOTIMPL; }
  STDMETHODIMP Clone(IStream**) override { return E_NOTIMPL; }

private:
  ComPtr<IStream> file_;
  ULONGLONG start_;
  ULONGLONG length_;
  ULONGLONG position_ = 0;
  std::mutex mutex_;
};

std::optional<ULONGLONG> parseNumber(std::wstring_view text) {
  if (text.empty() || text.size() > 19) return std::nullopt;
  ULONGLONG value = 0;
  for (const auto digit : text) {
    if (digit < L'0' || digit > L'9') return std::nullopt;
    value = value * 10 + (digit - L'0');
  }
  return value;
}

struct ByteRange { ULONGLONG start; ULONGLONG end; };

std::optional<ByteRange> parseRange(std::wstring_view text, ULONGLONG size) {
  if (!size || !text.starts_with(L"bytes=")) return std::nullopt;
  text.remove_prefix(6);
  const auto separator = text.find(L'-');
  if (separator == text.npos) return std::nullopt;
  const auto first = text.substr(0, separator);
  const auto last = text.substr(separator + 1);
  const auto end = parseNumber(last);
  if (first.empty()) {
    if (!end || !*end) return std::nullopt;
    return ByteRange{size - std::min(size, *end), size - 1};
  }
  const auto start = parseNumber(first);
  if (!start || *start >= size || (!last.empty() && (!end || *end < *start))) return std::nullopt;
  return ByteRange{*start, end ? std::min(size - 1, *end) : size - 1};
}

std::wstring requestPath(std::wstring_view url, const std::wstring& origin) {
  if (!url.starts_with(origin)) return {};
  url.remove_prefix(origin.size());
  if (url.empty() || url.front() != L'/') return {};
  std::wstring path(url.substr(0, url.find_first_of(L"?#")));
  DWORD size = static_cast<DWORD>(path.size() + 1);
  if (FAILED(UrlUnescapeW(path.data(), nullptr, &size, URL_UNESCAPE_INPLACE | URL_UNESCAPE_AS_UTF8))) return {};
  path.resize(wcslen(path.c_str()));
  const auto count = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, path.data(),
                                   static_cast<int>(path.size()), nullptr, 0, nullptr, nullptr, 0);
  std::wstring lower(count, L'\0');
  if (count) LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, path.data(),
                           static_cast<int>(path.size()), lower.data(), count, nullptr, nullptr, 0);
  return lower;
}

}

void OnlineAssets::load(const fs::path& root, const fs::path& index) {
  files_.clear();
  std::ifstream input(index);
  for (std::string line; std::getline(input, line);) {
    const auto first = line.find('\t');
    if (first == line.npos) continue;
    const auto second = line.find('\t', first + 1);
    if (second == line.npos) continue;
    auto url = fromUtf8(std::string_view(line).substr(0, first));
    fs::path relative(fromUtf8(std::string_view(line).substr(first + 1, second - first - 1)));
    auto mime = fromUtf8(std::string_view(line).substr(second + 1));
    if (url.empty() || relative.empty() || relative.has_root_path() || mime.empty() ||
        mime.find_first_of(L"\r\n") != mime.npos ||
        std::find(relative.begin(), relative.end(), L"..") != relative.end()) continue;
    files_.emplace(std::move(url), Asset{root / relative, std::move(mime)});
  }
}

void OnlineAssets::attach(ICoreWebView2* web, ICoreWebView2Environment* environment, const std::wstring& origin) {
  if (files_.empty()) return;
  ComPtr<ICoreWebView2_22> sources;
  if (FAILED(web->QueryInterface(IID_PPV_ARGS(&sources)))) return;
  for (const auto* path : {L"/assets/~*", L"/fonts/~*", L"/media/~*", L"/p/*"}) {
    sources->AddWebResourceRequestedFilterWithRequestSourceKinds(
        (origin + path).c_str(), COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL,
        COREWEBVIEW2_WEB_RESOURCE_REQUEST_SOURCE_KINDS_ALL);
  }

  EventRegistrationToken token{};
  web->add_WebResourceRequested(Callback<ICoreWebView2WebResourceRequestedEventHandler>(
      [this, environment, origin](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
        COREWEBVIEW2_WEB_RESOURCE_CONTEXT context{};
        if (FAILED(args->get_ResourceContext(&context)) || context == COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT)
          return S_OK;
        ComPtr<ICoreWebView2WebResourceRequest> request;
        LPWSTR raw = nullptr;
        if (FAILED(args->get_Request(&request)) || FAILED(request->get_Uri(&raw))) return S_OK;
        const ComString url(raw);
        const auto file = files_.find(requestPath(url.get(), origin));
        if (file == files_.end() || FAILED(request->get_Method(&raw))) return S_OK;
        const ComString method(raw);
        if (wcscmp(method.get(), L"GET") != 0) return S_OK;

        ComPtr<ICoreWebView2HttpRequestHeaders> requested;
        if (FAILED(request->get_Headers(&requested))) return S_OK;
        for (const auto* name : {L"If-Range", L"If-Match", L"If-None-Match", L"If-Modified-Since", L"If-Unmodified-Since"}) {
          BOOL present = FALSE;
          if (SUCCEEDED(requested->Contains(name, &present)) && present) return S_OK;
        }

        ComPtr<IStream> stream;
        if (FAILED(SHCreateStreamOnFileEx(file->second.file.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE,
                                         0, FALSE, nullptr, &stream))) return S_OK;
        STATSTG stat{};
        if (FAILED(stream->Stat(&stat, STATFLAG_NONAME))) return S_OK;
        ULONGLONG length = stat.cbSize.QuadPart;
        auto headers = L"Content-Type: " + file->second.mime +
            L"\r\nAccept-Ranges: bytes\r\nCache-Control: public, max-age=31536000, immutable\r\n"
            L"X-Content-Type-Options: nosniff\r\nX-Stronghold-Asset-Source: windows\r\n";
        if (file->second.mime.starts_with(L"image/svg+xml"))
          headers += L"Content-Security-Policy: default-src 'none'; sandbox\r\n";
        BOOL hasRange = FALSE;
        if (SUCCEEDED(requested->Contains(L"Range", &hasRange)) && hasRange) {
          if (FAILED(requested->GetHeader(L"Range", &raw))) return S_OK;
          const ComString value(raw);
          const auto range = parseRange(value.get(), length);
          if (!range) return S_OK;
          headers += L"Content-Range: bytes " + std::to_wstring(range->start) + L"-" +
                     std::to_wstring(range->end) + L"/" + std::to_wstring(length) + L"\r\n";
          length = range->end - range->start + 1;
          LARGE_INTEGER start{};
          start.QuadPart = static_cast<LONGLONG>(range->start);
          if (FAILED(stream->Seek(start, STREAM_SEEK_SET, nullptr))) return S_OK;
          auto bounded = Microsoft::WRL::Make<RangeStream>(stream, range->start, length);
          if (!bounded) return S_OK;
          stream = std::move(bounded);
        }
        headers += L"Content-Length: " + std::to_wstring(length) + L"\r\n";
        ComPtr<ICoreWebView2WebResourceResponse> response;
        if (SUCCEEDED(environment->CreateWebResourceResponse(stream.Get(), hasRange ? 206 : 200,
                      hasRange ? L"Partial Content" : L"OK", headers.c_str(), &response))) {
          args->put_Response(response.Get());
        }
        return S_OK;
      }).Get(), &token);
}
