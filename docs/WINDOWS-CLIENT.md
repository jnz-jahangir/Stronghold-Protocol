# Windows 原生客户端

运行 `Stronghold-Protocol-v<版本>-windows-x64-setup.exe`，再从开始菜单打开 Stronghold Protocol。安装程序默认安装到 `%LOCALAPPDATA%\Programs\Stronghold Protocol`，并提供桌面快捷方式和卸载入口。选择「离线单人」启动本地游戏，填写完整的 HTTP 或 HTTPS 地址连接已有服务器。客户端会记住服务器地址，联机时使用该服务器提供的游戏版本。游戏中按 F11 切换全屏，按窗口顶部的「返回启动页」结束当前会话。

客户端使用 C++/Win32 和系统 Microsoft Edge WebView2 Runtime，适用于 Windows 10 1809 或更新版本及 Windows 11 x64。安装包自带 WebView2 离线安装程序，检测到机器缺少运行时时执行。启动页使用 Win32 控件，进入游戏时才加载 WebView2。启动页根据 Windows 显示语言选择简体中文、英文、日文、韩文或繁体中文。

## 构建与运行

同时构建 Android、Windows 安装包和服务器 ZIP 时，使用仓库根目录的[一键发布脚本](DEPLOY.md#一键构建-androidwindows-和服务器)。

构建机需安装 Visual Studio 2022 或更新版本的「使用 C++ 的桌面开发」工作负载、CMake 3.24 或更新版本和 Node.js 22 或更新版本。在仓库根目录运行 PowerShell 脚本。

```powershell
npm ci
./clients/windows/build.ps1 -Workspace
```

脚本会打印生成的 EXE 路径，位于 `out/windows/workspace-*/`。这个开发版本直接读取当前工作区的游戏文件、依赖和已准备的素材，移动或分发该目录会断开其中的目录联接。

构建安装包还需要 Inno Setup 6.4 或更新版本。如编译器在自定义位置，用 `-Iscc` 传入 `ISCC.exe` 的路径。在构建前，按 [素材准备说明](../README.md) 准备公开素材和本地客户端素材。脚本会检查游戏资源是否齐全，再复制文件并生成安装包。正式打包使用干净的检出，开发构建可加 `-AllowDirty`。

```powershell
./clients/windows/build.ps1
```

构建输出位于 `out/windows/Stronghold-Protocol-v<版本>-windows-x64-setup.exe`，包含游戏和生产依赖、便携 Node.js、完整可分发素材、已准备的语音、战斗特效和主题。素材范围沿用仓库的本机字体、皮肤和图鉴发布规则。安装程序把游戏文件释放到 `app/`，把便携 Node.js 释放到 `node/`。构建时生成联机素材索引，并从 Microsoft 下载及校验 WebView2 离线安装程序。也可以用 `-WebView2Installer` 指定已有的 Microsoft 签名 x64 离线安装程序。

## 运行行为

- 离线游戏只监听 `127.0.0.1:34083`，用固定端口让昵称、设置及本地记录保存在同一个浏览器来源下。返回启动页或退出客户端时，Windows Job Object 回收本地服务。端口已被占用时，启动页会显示错误。
- 联机只在请求的同源素材哈希与本地索引匹配时读取本地文件，支持单段范围请求。其他素材、网页代码、WebSocket 和游戏数据由服务器提供。
- 用户数据（含游戏设置和服务器地址）保存在 `%LOCALAPPDATA%\StrongholdProtocol`，卸载时保留。
- 已有的 [Windows 开服便携包](WINDOWS.md) 用于局域网开服，仍可从浏览器访问。
