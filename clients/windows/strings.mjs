import { existsSync, readFileSync, writeFileSync } from 'node:fs';

const messages = {
  title: '卫戍协议',
  solo: '离线单人',
  address: '服务器地址',
  connect: '连接服务器',
  home: '返回启动页',
  fullscreen: '全屏（F11）',
  restore: '退出全屏（F11）',
  starting: '正在启动本地游戏…',
  connecting: '正在连接服务器…',
  invalidAddress: '请输入完整的 HTTP 或 HTTPS 服务器地址。',
  missingGame: '未找到本地游戏或 Node.js。请检查客户端目录。',
  localFailed: '本地游戏启动失败。',
  localStopped: '本地游戏已停止。请重新启动。',
  timeout: '本地游戏启动超时。',
  pageFailed: '无法打开游戏页面。',
  pageStopped: '游戏页面已停止。请重新连接。',
  runtimeMissing: '请安装 Microsoft Edge WebView2 Runtime 后重新打开客户端。',
  profileFailed: '无法创建 Windows 客户端的用户数据目录。',
};

const packs = ['zh', 'en', 'ja', 'ko', 'zh-TW'].map((code) => {
  if (code === 'zh') return messages;
  const file = new URL(`../../public/i18n/${code}.json`, import.meta.url);
  const pack = JSON.parse(readFileSync(file, 'utf8'));
  for (const key of Object.values(messages)) {
    if (!pack[key]) throw new Error(`Missing Windows UI translation in ${code}: ${key}`);
  }
  return Object.fromEntries(Object.entries(messages).map(([name, key]) => [name, pack[key]]));
});
const rows = packs.map((pack) => `  { ${Object.values(pack).map((value) => 'L' + JSON.stringify(value)).join(', ')} }`);
const header = `#pragma once
enum class Text { ${Object.keys(messages).join(', ')} };
inline constexpr const wchar_t* translations[][${Object.keys(messages).length}] = {
${rows.join(',\n')}
};
`;
const output = process.argv[2];
if (!existsSync(output) || readFileSync(output, 'utf8') !== header) writeFileSync(output, header);
