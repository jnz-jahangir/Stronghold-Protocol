#include "local-game.h"
#include "online-assets.h"
#include "strings.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <urlmon.h>
#include <wrl.h>
#include <algorithm>
#include <fstream>
#include <iterator>
#include <optional>

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

namespace {

constexpr int Solo = 100;
constexpr int Address = 101;
constexpr int Home = 102;
constexpr int Fullscreen = 103;
constexpr UINT PageError = WM_APP + 3;
constexpr UINT ToggleFullscreen = WM_APP + 4;
constexpr UINT_PTR StartTimer = 1;
constexpr COLORREF Background = RGB(12, 17, 21);
constexpr COLORREF Panel = RGB(20, 28, 33);
constexpr COLORREF Field = RGB(13, 20, 24);
constexpr COLORREF Ink = RGB(234, 241, 238);
constexpr COLORREF Muted = RGB(163, 178, 182);
constexpr COLORREF Accent = RGB(118, 225, 194);
constexpr COLORREF Border = RGB(48, 66, 72);
constexpr COLORREF ErrorInk = RGB(255, 169, 149);

Gdiplus::Color color(COLORREF value) {
  return Gdiplus::Color(GetRValue(value), GetGValue(value), GetBValue(value));
}

void drawBlock(Gdiplus::Graphics& graphics, const RECT& rect, int radius, COLORREF fill, COLORREF edge) {
  Gdiplus::GraphicsPath shape;
  const int diameter = radius * 2;
  shape.AddArc(rect.left, rect.top, diameter, diameter, 180.f, 90.f);
  shape.AddArc(rect.right - diameter, rect.top, diameter, diameter, 270.f, 90.f);
  shape.AddArc(rect.right - diameter, rect.bottom - diameter, diameter, diameter, 0.f, 90.f);
  shape.AddArc(rect.left, rect.bottom - diameter, diameter, diameter, 90.f, 90.f);
  shape.CloseFigure();
  Gdiplus::SolidBrush brush(color(fill));
  Gdiplus::Pen pen(color(edge));
  graphics.FillPath(&brush, &shape);
  if (edge != fill) graphics.DrawPath(&pen, &shape);
}

LRESULT CALLBACK buttonHover(HWND button, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR, DWORD_PTR) {
  if (message == WM_MOUSEMOVE) {
    TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, button, 0};
    TrackMouseEvent(&tracking);
    if (!GetPropW(button, L"hover")) {
      SetPropW(button, L"hover", reinterpret_cast<HANDLE>(1));
      InvalidateRect(button, nullptr, FALSE);
    }
  } else if (message == WM_MOUSELEAVE) {
    RemovePropW(button, L"hover");
    InvalidateRect(button, nullptr, FALSE);
  }
  return DefSubclassProc(button, message, wparam, lparam);
}

const wchar_t* t(Text message) {
  const LANGID locale = GetUserDefaultUILanguage();
  size_t language = 1;
  switch (PRIMARYLANGID(locale)) {
    case LANG_CHINESE:
      language = (SUBLANGID(locale) == SUBLANG_CHINESE_SIMPLIFIED ||
                  SUBLANGID(locale) == SUBLANG_CHINESE_SINGAPORE) ? 0 : 4;
      break;
    case LANG_JAPANESE: language = 2; break;
    case LANG_KOREAN: language = 3; break;
  }
  return translations[language][static_cast<size_t>(message)];
}

class BString {
public:
  ~BString() { SysFreeString(value); }
  BSTR value = nullptr;
};

struct ServerAddress {
  std::wstring url;
  std::wstring origin;
};

std::optional<ServerAddress> parseAddress(std::wstring value) {
  const auto first = value.find_first_not_of(L" \t\r\n");
  if (first == value.npos) return std::nullopt;
  value = value.substr(first, value.find_last_not_of(L" \t\r\n") - first + 1);
  const auto authority = value.find(L"://");
  if (authority == value.npos || value.find(L'\\') != value.npos) return std::nullopt;
  const auto authorityEnd = value.find_first_of(L"/?#", authority + 3);
  const auto hostPort = value.substr(authority + 3, authorityEnd - authority - 3);
  if (hostPort.empty() || hostPort.back() == L':' || hostPort.find_first_of(L"@% \t\r\n") != hostPort.npos)
    return std::nullopt;

  ComPtr<IUri> uri;
  if (FAILED(CreateUri(value.c_str(), Uri_CREATE_NO_DECODE_EXTRA_INFO, 0, &uri))) return std::nullopt;
  DWORD scheme = 0;
  if (uri->GetScheme(&scheme) != S_OK || (scheme != URL_SCHEME_HTTP && scheme != URL_SCHEME_HTTPS))
    return std::nullopt;
  DWORD port = 0;
  if (uri->GetPort(&port) == S_OK && (port == 0 || port > 65535)) return std::nullopt;
  BString absolute;
  if (uri->GetAbsoluteUri(&absolute.value) != S_OK) return std::nullopt;
  std::wstring url(absolute.value);
  const auto end = url.find_first_of(L"/?#", url.find(L"://") + 3);
  auto origin = url.substr(0, end);
  const auto defaultPort = scheme == URL_SCHEME_HTTP ? L":80" : L":443";
  if (origin.ends_with(defaultPort)) origin.resize(origin.size() - wcslen(defaultPort));
  return ServerAddress{std::move(url), std::move(origin)};
}

fs::path executableDirectory() {
  std::wstring path(32768, L'\0');
  const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
  if (!length || length >= path.size()) return {};
  path.resize(length);
  return fs::path(path).parent_path();
}

fs::path profileDirectory() {
  PWSTR folder = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &folder))) return {};
  ComString base(folder);
  return fs::path(base.get()) / L"StrongholdProtocol";
}

std::wstring withCode(Text message, unsigned long code) {
  return std::wstring(t(message)) + L" (" + std::to_wstring(code) + L")";
}

class Launcher {
public:
  Launcher() : directory_(executableDirectory()), profile_(profileDirectory()) {}
  ~Launcher() {
    if (font_) DeleteObject(font_);
    if (titleFont_) DeleteObject(titleFont_);
    if (labelFont_) DeleteObject(labelFont_);
    if (panelBrush_) DeleteObject(panelBrush_);
    if (fieldBrush_) DeleteObject(fieldBrush_);
    if (backgroundBrush_) DeleteObject(backgroundBrush_);
  }

  int run(HINSTANCE instance, int show);

private:
  static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
  LRESULT dispatch(UINT message, WPARAM wparam, LPARAM lparam);
  HWND control(const wchar_t* type, const wchar_t* label, DWORD style, int id = 0, DWORD extended = 0);
  void createControls();
  void setFonts();
  void layout();
  void paintBackground();
  void paintButton(const DRAWITEMSTRUCT& item) const;
  void setPending(const wchar_t* message);
  void home(const std::wstring& message = {});
  void startLocal();
  void connect();
  void createView(ServerAddress address);
  void readyView(ServerAddress address);
  void releaseView();
  void toggleFullscreen();

  enum class Mode { Home, StartingLocal, Connecting, Game };
  const fs::path directory_;
  const fs::path profile_;
  HWND window_ = nullptr;
  HWND solo_ = nullptr;
  HWND addressLabel_ = nullptr;
  HWND address_ = nullptr;
  HWND connect_ = nullptr;
  HWND status_ = nullptr;
  HWND home_ = nullptr;
  HWND fullscreen_ = nullptr;
  HFONT font_ = nullptr;
  HFONT titleFont_ = nullptr;
  HFONT labelFont_ = nullptr;
  HBRUSH panelBrush_ = CreateSolidBrush(Panel);
  HBRUSH fieldBrush_ = CreateSolidBrush(Field);
  HBRUSH backgroundBrush_ = CreateSolidBrush(Background);
  std::unique_ptr<Gdiplus::Image> art_;
  RECT hero_{};
  RECT form_{};
  RECT input_{};
  bool statusError_ = false;
  UINT dpi_ = USER_DEFAULT_SCREEN_DPI;
  bool full_ = false;
  bool local_ = false;
  bool loaded_ = false;
  bool indexLoaded_ = false;
  WINDOWPLACEMENT placement_{sizeof(WINDOWPLACEMENT)};
  WPARAM session_ = 0;
  Mode mode_ = Mode::Home;
  LocalGame game_;
  OnlineAssets assets_;
  ComPtr<ICoreWebView2Environment> environment_;
  ComPtr<ICoreWebView2Controller> controller_;
  ComPtr<ICoreWebView2> web_;
};

int Launcher::run(HINSTANCE instance, int show) {
  INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES};
  InitCommonControlsEx(&controls);
  WNDCLASSW cls{};
  cls.hInstance = instance;
  cls.lpfnWndProc = windowProc;
  cls.lpszClassName = L"StrongholdProtocol";
  cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
  cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  if (!RegisterClassW(&cls)) return 1;
  const UINT dpi = GetDpiForSystem();
  RECT workArea{};
  SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
  const int width = workArea.right - workArea.left;
  const int height = workArea.bottom - workArea.top;
  if (!CreateWindowW(cls.lpszClassName, t(Text::title), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                     CW_USEDEFAULT, CW_USEDEFAULT,
                     width > 0 ? std::min<int>(width, MulDiv(1140, dpi, 96)) : MulDiv(1140, dpi, 96),
                     height > 0 ? std::min<int>(height, MulDiv(670, dpi, 96)) : MulDiv(670, dpi, 96),
                     nullptr, nullptr, instance, this)) return 1;
  ShowWindow(window_, show);
  SetFocus(solo_);
  MSG message{};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    if (mode_ == Mode::Game && message.message == WM_KEYDOWN && message.wParam == VK_F11) {
      if (!(message.lParam & (1L << 30))) toggleFullscreen();
      continue;
    }
    if (mode_ == Mode::Home && IsDialogMessageW(window_, &message)) continue;
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  return static_cast<int>(message.wParam);
}

LRESULT CALLBACK Launcher::windowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  if (message == WM_NCCREATE) {
    const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
    const auto launcher = static_cast<Launcher*>(create->lpCreateParams);
    launcher->window_ = window;
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(launcher));
  }
  const auto launcher = reinterpret_cast<Launcher*>(GetWindowLongPtrW(window, GWLP_USERDATA));
  return launcher ? launcher->dispatch(message, wparam, lparam) : DefWindowProcW(window, message, wparam, lparam);
}

LRESULT Launcher::dispatch(UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_CREATE: createControls(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paintBackground(); return 0;
    case WM_DRAWITEM:
      paintButton(*reinterpret_cast<const DRAWITEMSTRUCT*>(lparam));
      return TRUE;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
      const auto dc = reinterpret_cast<HDC>(wparam);
      const auto child = reinterpret_cast<HWND>(lparam);
      const bool edit = child == address_;
      SetTextColor(dc, child == status_ && statusError_ ? ErrorInk
                       : edit ? Ink : Muted);
      SetBkMode(dc, edit ? OPAQUE : TRANSPARENT);
      SetBkColor(dc, edit ? Field : Panel);
      return reinterpret_cast<LRESULT>(edit ? fieldBrush_ : panelBrush_);
    }
    case WM_GETMINMAXINFO: {
      auto& min = reinterpret_cast<MINMAXINFO*>(lparam)->ptMinTrackSize;
      min = {MulDiv(750, dpi_, 96), MulDiv(530, dpi_, 96)};
      return 0;
    }
    case WM_DPICHANGED: {
      dpi_ = HIWORD(wparam);
      setFonts();
      const auto& rect = *reinterpret_cast<const RECT*>(lparam);
      if (!full_) SetWindowPos(window_, nullptr, rect.left, rect.top, rect.right - rect.left,
                               rect.bottom - rect.top, SWP_NOZORDER | SWP_NOACTIVATE);
      layout();
      return 0;
    }
    case WM_SIZE:
      if (controller_) controller_->put_IsVisible(wparam != SIZE_MINIMIZED);
      if (wparam != SIZE_MINIMIZED) layout();
      return 0;
    case WM_MOVE:
      if (controller_) controller_->NotifyParentWindowPositionChanged();
      return 0;
    case WM_COMMAND:
      if (LOWORD(wparam) == Address && (HIWORD(wparam) == EN_SETFOCUS || HIWORD(wparam) == EN_KILLFOCUS))
        InvalidateRect(window_, &input_, FALSE);
      if (HIWORD(wparam) == BN_CLICKED) {
        switch (LOWORD(wparam)) {
          case Solo: if (mode_ == Mode::Home) startLocal(); return 0;
          case IDOK: if (mode_ == Mode::Home) connect(); return 0;
          case Home: home(); return 0;
          case Fullscreen: if (mode_ == Mode::Game) toggleFullscreen(); return 0;
        }
      }
      break;
    case WM_TIMER:
      if (wparam == StartTimer && mode_ == Mode::StartingLocal) home(t(Text::timeout));
      return 0;
    case LocalReady:
      if (wparam == session_ && mode_ == Mode::StartingLocal) {
        KillTimer(window_, StartTimer);
        createView(*parseAddress(LocalUrl));
      }
      return 0;
    case LocalExited:
      if (wparam == session_ && local_) {
        std::wstring messageText = t(mode_ == Mode::StartingLocal ? Text::localFailed : Text::localStopped);
        const auto detail = game_.error();
        if (!detail.empty()) messageText += L" " + detail;
        home(messageText);
      }
      return 0;
    case PageError:
      if (wparam == session_) home(lparam ? withCode(Text::pageFailed, static_cast<unsigned long>(lparam))
                                         : t(Text::pageStopped));
      return 0;
    case ToggleFullscreen:
      if (mode_ == Mode::Game) toggleFullscreen();
      return 0;
    case WM_DESTROY:
      ++session_;
      KillTimer(window_, StartTimer);
      releaseView();
      game_.stop();
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(window_, message, wparam, lparam);
}

HWND Launcher::control(const wchar_t* type, const wchar_t* label, DWORD style, int id, DWORD extended) {
  return CreateWindowExW(extended, type, label, WS_CHILD | style, 0, 0, 0, 0, window_,
                         reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
}

void Launcher::createControls() {
  dpi_ = GetDpiForWindow(window_);
  constexpr DWORD immersiveDarkMode = 20;
  const BOOL dark = TRUE;
  DwmSetWindowAttribute(window_, immersiveDarkMode, &dark, sizeof(dark));
  solo_ = control(L"BUTTON", t(Text::solo), BS_OWNERDRAW | WS_TABSTOP, Solo);
  addressLabel_ = control(L"STATIC", t(Text::address), SS_LEFT);
  address_ = control(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, Address);
  connect_ = control(L"BUTTON", t(Text::connect), BS_OWNERDRAW | WS_TABSTOP, IDOK);
  status_ = control(L"STATIC", L"", SS_LEFT | SS_NOPREFIX);
  home_ = control(L"BUTTON", t(Text::home), BS_OWNERDRAW | WS_TABSTOP, Home);
  fullscreen_ = control(L"BUTTON", t(Text::fullscreen), BS_OWNERDRAW | WS_TABSTOP, Fullscreen);
  for (auto button : {solo_, connect_, home_, fullscreen_}) SetWindowSubclass(button, buttonHover, 1, 0);
  const auto artPath = directory_ / L"app/public/assets/local/ui/season/act3autochess/bg_season_on.png";
  auto art = std::make_unique<Gdiplus::Image>(artPath.c_str());
  if (art->GetLastStatus() == Gdiplus::Ok && art->GetWidth() && art->GetHeight()) art_ = std::move(art);
  SendMessageW(address_, EM_SETLIMITTEXT, 4096, 0);
  SendMessageW(address_, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"https://game.example.org"));
  if (!profile_.empty()) {
    std::ifstream input(profile_ / L"server.txt", std::ios::binary);
    if (input) {
      std::string value(4096, '\0');
      input.read(value.data(), static_cast<std::streamsize>(value.size()));
      value.resize(static_cast<size_t>(input.gcount()));
      SetWindowTextW(address_, fromUtf8(value).c_str());
    }
  }
  setFonts();
  home();
}

void Launcher::setFonts() {
  const auto regular = CreateFontW(-MulDiv(11, dpi_, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                   0, 0, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  const auto title = CreateFontW(-MulDiv(30, dpi_, 72), 0, 0, 0, FW_HEAVY, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 0, 0, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  const auto label = CreateFontW(-MulDiv(10, dpi_, 72), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 0, 0, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
  for (auto child : {solo_, address_, connect_, status_, home_, fullscreen_})
    SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(regular), TRUE);
  SendMessageW(addressLabel_, WM_SETFONT, reinterpret_cast<WPARAM>(label), TRUE);
  if (font_) DeleteObject(font_);
  if (titleFont_) DeleteObject(titleFont_);
  if (labelFont_) DeleteObject(labelFont_);
  font_ = regular;
  titleFont_ = title;
  labelFont_ = label;
}

void Launcher::layout() {
  RECT rect{};
  GetClientRect(window_, &rect);
  const auto px = [this](int value) { return MulDiv(value, dpi_, 96); };
  const bool playing = mode_ == Mode::Game;
  const int bar = full_ ? 0 : px(46);
  InvalidateRect(window_, nullptr, FALSE);
  ShowWindow(home_, mode_ != Mode::Home && !full_ ? SW_SHOWNA : SW_HIDE);
  ShowWindow(fullscreen_, playing && !full_ ? SW_SHOWNA : SW_HIDE);
  MoveWindow(home_, px(12), px(7), px(160), px(32), TRUE);
  MoveWindow(fullscreen_, rect.right - px(172), px(7), px(160), px(32), TRUE);
  for (auto child : {solo_, addressLabel_, address_, connect_, status_})
    ShowWindow(child, playing ? SW_HIDE : SW_SHOWNA);
  if (playing) {
    if (controller_) {
      rect.top = bar;
      controller_->put_Bounds(rect);
    }
    return;
  }

  const int width = std::min<int>(rect.right - px(48), px(1120));
  const int height = std::min<int>(rect.bottom - px(64), px(600));
  const int left = (rect.right - width) / 2;
  const int top = (rect.bottom - height) / 2 + (mode_ == Mode::Home ? 0 : px(10));
  const int heroWidth = width - px(18) - std::clamp(width * 37 / 100, px(280), px(386));
  hero_ = {left, top, left + heroWidth, top + height};
  form_ = {hero_.right + px(18), top, left + width, top + height};
  const int x = form_.left + px(28);
  const int y = top + (height - px(284)) / 2;
  const int controlsWidth = form_.right - x - px(28);
  input_ = {x, y + px(116), x + controlsWidth, y + px(162)};
  MoveWindow(solo_, x, y, controlsWidth, px(55), TRUE);
  MoveWindow(addressLabel_, x, y + px(92), controlsWidth, px(22), TRUE);
  MoveWindow(address_, x + px(11), y + px(128), controlsWidth - px(22), px(26), TRUE);
  MoveWindow(connect_, x, y + px(174), controlsWidth, px(48), TRUE);
  MoveWindow(status_, x, y + px(238), controlsWidth, px(60), TRUE);
}

void Launcher::paintBackground() {
  PAINTSTRUCT paint{};
  const auto dc = BeginPaint(window_, &paint);
  const auto px = [this](int value) { return MulDiv(value, dpi_, 96); };
  if (mode_ == Mode::Game) {
    if (!full_) {
      RECT bar{};
      GetClientRect(window_, &bar);
      bar.bottom = px(46);
      FillRect(dc, &bar, backgroundBrush_);
      RECT line{0, bar.bottom - 1, bar.right, bar.bottom};
      FillRect(dc, &line, panelBrush_);
    }
    EndPaint(window_, &paint);
    return;
  }

  RECT view{};
  GetClientRect(window_, &view);
  const auto buffer = CreateCompatibleDC(dc);
  const auto bitmap = CreateCompatibleBitmap(dc, view.right, view.bottom);
  const auto previous = SelectObject(buffer, bitmap);
  FillRect(buffer, &view, backgroundBrush_);
  {
    using namespace Gdiplus;
    Graphics graphics(buffer);
    graphics.SetSmoothingMode(SmoothingModeAntiAlias);
    drawBlock(graphics, form_, px(14), Panel, Border);
    drawBlock(graphics, input_, px(8), Field, GetFocus() == address_ ? Accent : Border);
    GraphicsPath crop;
    crop.AddRectangle(Rect(hero_.left, hero_.top, hero_.right - hero_.left, hero_.bottom - hero_.top));
    graphics.SetClip(&crop);
    const int heroLeft = hero_.left;
    const int heroTop = hero_.top;
    const int heroWidth = hero_.right - hero_.left;
    const int heroHeight = hero_.bottom - hero_.top;
    LinearGradientBrush ground(Point(hero_.left, hero_.top), Point(hero_.right, hero_.bottom),
                               Color(28, 48, 56), Color(10, 16, 19));
    graphics.FillRectangle(&ground, heroLeft, heroTop, heroWidth, heroHeight);
    if (art_) {
      const auto factor = std::max(static_cast<double>(heroWidth) / art_->GetWidth(),
                                   static_cast<double>(heroHeight) / art_->GetHeight());
      const int imageWidth = static_cast<int>(art_->GetWidth() * factor);
      const int imageHeight = static_cast<int>(art_->GetHeight() * factor);
      graphics.SetInterpolationMode(InterpolationModeHighQualityBicubic);
      graphics.DrawImage(art_.get(), heroLeft + (heroWidth - imageWidth) / 2,
                         heroTop + (heroHeight - imageHeight) / 2, imageWidth, imageHeight);
    } else {
      const int iconSize = std::min(heroWidth, heroHeight) / 2;
      DrawIconEx(buffer, hero_.left + (heroWidth - iconSize) / 2, hero_.top + (heroHeight - iconSize) / 3,
                 reinterpret_cast<HICON>(GetClassLongPtrW(window_, GCLP_HICON)), iconSize, iconSize, 0, nullptr, DI_NORMAL);
    }
    LinearGradientBrush shade(Point(hero_.left, hero_.top + heroHeight / 2), Point(hero_.left, hero_.bottom + 1),
                              Color(0, 9, 15, 17), Color(255, 9, 15, 17));
    graphics.FillRectangle(&shade, heroLeft, heroTop + heroHeight / 2, heroWidth, heroHeight / 2 + 1);
    SolidBrush accent(color(Accent));
    graphics.FillRectangle(&accent, static_cast<int>(hero_.left) + px(30), static_cast<int>(hero_.bottom) - px(127),
                           px(46), px(3));
    graphics.ResetClip();
    Pen edge(color(Border));
    graphics.DrawRectangle(&edge, static_cast<int>(hero_.left), static_cast<int>(hero_.top), heroWidth - 1, heroHeight - 1);
  }
  SetBkMode(buffer, TRANSPARENT);
  SetTextColor(buffer, Ink);
  const auto oldFont = SelectObject(buffer, titleFont_);
  RECT title{hero_.left + px(29), hero_.bottom - px(114), hero_.right - px(29), hero_.bottom - px(50)};
  DrawTextW(buffer, t(Text::title), -1, &title, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
  if (_wcsicmp(t(Text::title), L"Stronghold Protocol") != 0) {
    SelectObject(buffer, labelFont_);
    SetTextColor(buffer, Muted);
    RECT subtitle{hero_.left + px(30), hero_.bottom - px(44), hero_.right - px(30), hero_.bottom - px(22)};
    DrawTextW(buffer, L"STRONGHOLD PROTOCOL", -1, &subtitle, DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
  }
  SelectObject(buffer, oldFont);
  BitBlt(dc, paint.rcPaint.left, paint.rcPaint.top, paint.rcPaint.right - paint.rcPaint.left,
         paint.rcPaint.bottom - paint.rcPaint.top, buffer, paint.rcPaint.left, paint.rcPaint.top, SRCCOPY);
  SelectObject(buffer, previous);
  DeleteObject(bitmap);
  DeleteDC(buffer);
  EndPaint(window_, &paint);
}

void Launcher::paintButton(const DRAWITEMSTRUCT& item) const {
  const auto px = [this](int value) { return MulDiv(value, dpi_, 96); };
  const bool primary = item.CtlID == Solo;
  const bool focused = (item.itemState & ODS_FOCUS) != 0;
  const bool pressed = (item.itemState & ODS_SELECTED) != 0;
  const bool disabled = (item.itemState & ODS_DISABLED) != 0;
  const bool hover = GetPropW(item.hwndItem, L"hover") != nullptr;
  const bool formButton = primary || item.CtlID == IDOK;
  FillRect(item.hDC, &item.rcItem, formButton ? panelBrush_ : backgroundBrush_);
  auto rect = item.rcItem;
  InflateRect(&rect, -1, -1);
  const COLORREF fill = disabled ? RGB(34, 45, 47)
      : primary ? pressed ? RGB(94, 194, 163) : hover ? RGB(151, 239, 211) : Accent
                : pressed ? RGB(37, 55, 61) : hover ? RGB(33, 48, 54) : RGB(25, 37, 42);
  {
    Gdiplus::Graphics graphics(item.hDC);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    drawBlock(graphics, rect, px(8), fill, focused ? (primary ? Ink : Accent) : primary ? fill : Border);
  }
  SetBkMode(item.hDC, TRANSPARENT);
  SetTextColor(item.hDC, disabled ? Muted : primary ? Background : Ink);
  const auto previous = SelectObject(item.hDC, labelFont_);
  wchar_t label[128]{};
  GetWindowTextW(item.hwndItem, label, ARRAYSIZE(label));
  DrawTextW(item.hDC, label, -1, &rect, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
  SelectObject(item.hDC, previous);
}

void Launcher::setPending(const wchar_t* message) {
  statusError_ = false;
  EnableWindow(solo_, FALSE);
  EnableWindow(address_, FALSE);
  EnableWindow(connect_, FALSE);
  SetWindowTextW(status_, message);
  layout();
  SetFocus(home_);
}

void Launcher::home(const std::wstring& message) {
  ++session_;
  mode_ = Mode::Home;
  local_ = false;
  KillTimer(window_, StartTimer);
  releaseView();
  game_.stop();
  if (full_) toggleFullscreen();
  EnableWindow(solo_, TRUE);
  EnableWindow(address_, TRUE);
  EnableWindow(connect_, TRUE);
  statusError_ = !message.empty();
  SetWindowTextW(status_, message.c_str());
  layout();
  SetFocus(solo_);
}

void Launcher::startLocal() {
  std::error_code error;
  if (!profile_.empty()) fs::create_directories(profile_, error);
  if (profile_.empty() || error) {
    home(t(Text::profileFailed));
    return;
  }
  const auto status = game_.start(window_, ++session_, directory_, profile_ / L"asset-hashes.json");
  if (status != ERROR_SUCCESS) {
    home(status == ERROR_FILE_NOT_FOUND ? t(Text::missingGame) : withCode(Text::localFailed, status));
    return;
  }
  local_ = true;
  mode_ = Mode::StartingLocal;
  SetTimer(window_, StartTimer, 45000, nullptr);
  setPending(t(Text::starting));
}

void Launcher::connect() {
  std::wstring input(static_cast<size_t>(GetWindowTextLengthW(address_)) + 1, L'\0');
  input.resize(GetWindowTextW(address_, input.data(), static_cast<int>(input.size())));
  auto address = parseAddress(std::move(input));
  if (!address) {
    statusError_ = true;
    SetWindowTextW(status_, t(Text::invalidAddress));
    SetFocus(address_);
    return;
  }
  ++session_;
  std::error_code error;
  if (!profile_.empty()) {
    fs::create_directories(profile_, error);
    if (!error) std::ofstream(profile_ / L"server.txt", std::ios::binary | std::ios::trunc) << toUtf8(address->url);
  }
  createView(std::move(*address));
}

void Launcher::createView(ServerAddress address) {
  mode_ = Mode::Connecting;
  setPending(t(Text::connecting));
  if (profile_.empty()) {
    home(t(Text::profileFailed));
    return;
  }
  if (!local_ && !indexLoaded_) {
    assets_.load(directory_ / L"app", directory_ / L"online-assets.tsv");
    indexLoaded_ = true;
  }
  if (environment_) {
    readyView(std::move(address));
    return;
  }
  const auto data = profile_ / L"WebView2";
  const HRESULT result = CreateCoreWebView2EnvironmentWithOptions(nullptr, data.c_str(), nullptr,
      Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
          [this, session = session_, address = std::move(address)](HRESULT status, ICoreWebView2Environment* environment) mutable {
            if (session != session_) return S_OK;
            if (FAILED(status) || !environment) {
              home(status == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? t(Text::runtimeMissing)
                                                                     : withCode(Text::pageFailed, status));
              return S_OK;
            }
            environment_ = environment;
            readyView(std::move(address));
            return S_OK;
          }).Get());
  if (FAILED(result)) home(result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? t(Text::runtimeMissing)
                                                                              : withCode(Text::pageFailed, result));
}

void Launcher::readyView(ServerAddress address) {
  const HRESULT result = environment_->CreateCoreWebView2Controller(window_,
      Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
          [this, address = std::move(address), session = session_](HRESULT status, ICoreWebView2Controller* controller) {
            if (session != session_) {
              if (controller) controller->Close();
              return S_OK;
            }
            if (FAILED(status) || !controller) {
              home(withCode(Text::pageFailed, status));
              return S_OK;
            }
            controller_ = controller;
            if (FAILED(controller_->get_CoreWebView2(&web_))) {
              home(t(Text::pageFailed));
              return S_OK;
            }
            ComPtr<ICoreWebView2Controller2> colors;
            if (SUCCEEDED(controller_.As(&colors))) colors->put_DefaultBackgroundColor({255, 15, 23, 28});

            EventRegistrationToken token{};
            web_->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>(
                [this, origin = address.origin, session](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) {
                  LPWSTR raw = nullptr;
                  if (FAILED(args->get_Uri(&raw))) return S_OK;
                  const ComString uri(raw);
                  const auto parsed = parseAddress(uri.get());
                  if (!parsed || parsed->origin != origin) {
                    args->put_Cancel(TRUE);
                    if (!loaded_) PostMessageW(window_, PageError, session, ERROR_ACCESS_DENIED);
                  }
                  return S_OK;
                }).Get(), &token);
            web_->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) { return args->put_Handled(TRUE); }
                ).Get(), &token);
            web_->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>(
                [this, session](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) {
                  BOOL success = FALSE;
                  args->get_IsSuccess(&success);
                  if (success) {
                    ComPtr<ICoreWebView2NavigationCompletedEventArgs2> response;
                    int http = 0;
                    if (SUCCEEDED(args->QueryInterface(IID_PPV_ARGS(&response)))) response->get_HttpStatusCode(&http);
                    if (http >= 400) PostMessageW(window_, PageError, session, http);
                    else loaded_ = true;
                  } else {
                    COREWEBVIEW2_WEB_ERROR_STATUS error{};
                    args->get_WebErrorStatus(&error);
                    if (error != COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED) {
                      PostMessageW(window_, PageError, session, error ? error : ERROR_GEN_FAILURE);
                    }
                  }
                  return S_OK;
                }).Get(), &token);
            web_->add_ProcessFailed(Callback<ICoreWebView2ProcessFailedEventHandler>(
                [this, session](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs* args) {
                  COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
                  args->get_ProcessFailedKind(&kind);
                  if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED ||
                      kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED ||
                      kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_UNRESPONSIVE)
                    PostMessageW(window_, PageError, session, 0);
                  return S_OK;
                }).Get(), &token);
            controller_->add_AcceleratorKeyPressed(Callback<ICoreWebView2AcceleratorKeyPressedEventHandler>(
                [this](ICoreWebView2Controller*, ICoreWebView2AcceleratorKeyPressedEventArgs* args) {
                  UINT key = 0;
                  COREWEBVIEW2_KEY_EVENT_KIND kind{};
                  args->get_VirtualKey(&key);
                  args->get_KeyEventKind(&kind);
                  if (key == VK_F11 && kind == COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN) {
                    COREWEBVIEW2_PHYSICAL_KEY_STATUS state{};
                    args->get_PhysicalKeyStatus(&state);
                    if (!state.WasKeyDown) PostMessageW(window_, ToggleFullscreen, 0, 0);
                    args->put_Handled(TRUE);
                  }
                  return S_OK;
                }).Get(), &token);

            if (!local_) assets_.attach(web_.Get(), environment_.Get(), address.origin);
            mode_ = Mode::Game;
            layout();
            controller_->put_IsVisible(!IsIconic(window_));
            if (FAILED(web_->Navigate(address.url.c_str()))) home(t(Text::pageFailed));
            else controller_->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
            return S_OK;
          }).Get());
  if (FAILED(result)) home(withCode(Text::pageFailed, result));
}

void Launcher::releaseView() {
  if (controller_) controller_->Close();
  web_.Reset();
  controller_.Reset();
  loaded_ = false;
}

void Launcher::toggleFullscreen() {
  if (full_) {
    full_ = false;
    SetWindowLongPtrW(window_, GWL_STYLE, GetWindowLongPtrW(window_, GWL_STYLE) | WS_OVERLAPPEDWINDOW);
    SetWindowPlacement(window_, &placement_);
    SetWindowPos(window_, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
  } else {
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetWindowPlacement(window_, &placement_) ||
        !GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    full_ = true;
    const auto& rect = monitor.rcMonitor;
    SetWindowLongPtrW(window_, GWL_STYLE, GetWindowLongPtrW(window_, GWL_STYLE) & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW));
    SetWindowPos(window_, HWND_TOP, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                 SWP_NOACTIVATE | SWP_FRAMECHANGED);
  }
  layout();
  if (controller_) controller_->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
}

}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
  SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
  Gdiplus::GdiplusStartupInput gdiplusInput;
  ULONG_PTR gdiplus = 0;
  const auto started = Gdiplus::GdiplusStartup(&gdiplus, &gdiplusInput, nullptr);
  int result = 1;
  if (started == Gdiplus::Ok) {
    const Handle running(CreateMutexW(nullptr, FALSE, L"Local\\StrongholdProtocol.Launcher"));
    Launcher app;
    result = app.run(instance, show);
  }
  if (gdiplus) Gdiplus::GdiplusShutdown(gdiplus);
  CoUninitialize();
  return result;
}
