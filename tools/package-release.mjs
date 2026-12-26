import fs from 'node:fs';
import path from 'node:path';
import { createRequire } from 'node:module';
import { fileURLToPath } from 'node:url';
import { FOLDER, formatSummary, isJunk, makeStage, plan, posixRel, scanFiles, themePackPlans, zipFolder } from './package.mjs';
import { smokePackage } from './package-smoke.mjs';
import { packPlugin } from '../server/plugins/pack.js';
import { readVanillaAssets, scanPlugins } from '../server/plugins/registry.js';

const root = fileURLToPath(new URL('..', import.meta.url));
const skinsId = 'arknights-official-skins';
const bundledPlugins = [skinsId, 'personal-draws'];

function bundledPluginFiles() {
  const files = new Set();
  for (const id of bundledPlugins) {
    const folder = path.join(root, 'plugins', id);
    if (!fs.lstatSync(folder, { throwIfNoEntry: false })?.isDirectory()) throw new Error(`Missing plugin folder: plugins/${id}`);
    for (const entry of fs.readdirSync(folder, { recursive: true, withFileTypes: true })) {
      const file = path.join(entry.parentPath, entry.name);
      if (path.relative(folder, file).split(path.sep).some((part) => part.startsWith('.'))) continue;
      if (entry.isSymbolicLink()) throw new Error(`Plugin contains a symbolic link: ${posixRel(path.relative(root, file))}`);
      const rel = posixRel(path.relative(root, file));
      if (entry.isFile() && !isJunk(rel)) files.add(rel);
    }
    if (!files.has(`plugins/${id}/plugin.json`)) throw new Error(`Missing plugin manifest: plugins/${id}/plugin.json`);
  }
  return files;
}

function stripSpineExportPaths(bytes) {
  const { BinaryInput } = createRequire(import.meta.url)('@pixi-spine/base');
  const input = new BinaryInput(bytes, [], 0, new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength));
  input.readString();
  if (!input.readString()?.startsWith('3.8.')) return bytes;
  input.index += 16;
  if (!input.readBoolean()) return bytes;
  input.index += 4;
  const fields = [];
  for (let index = 0; index < 2; index++) {
    const start = input.index;
    const value = input.readString();
    if (/^(?:[A-Za-z]:[\\/]|\/|\\\\)/.test(value ?? '')) fields.push({ start, end: input.index });
  }
  let result = bytes;
  for (const { start, end } of fields.reverse()) {
    result = Buffer.concat([result.subarray(0, start), Buffer.from([1]), result.subarray(end)]);
  }
  return result;
}

function prepareSkinPlugin(stage, files) {
  let changed = false;
  for (const rel of files) {
    if (!rel.startsWith(`plugins/${skinsId}/`) || !rel.endsWith('.skel') || !scanFiles(stage, [rel]).length) continue;
    const file = path.join(stage, rel);
    const bytes = fs.readFileSync(file);
    const cleaned = stripSpineExportPaths(bytes);
    if (cleaned === bytes) continue;
    fs.writeFileSync(file, cleaned);
    changed = true;
  }
  const folder = path.join(stage, 'plugins', skinsId);
  if (changed && fs.existsSync(path.join(folder, 'plugin.lock.json'))) {
    const dataDir = path.join(stage, 'data');
    const result = packPlugin(folder, { dataDir, vanilla: readVanillaAssets(dataDir) });
    const problems = [...result.build.problems, ...(result.check?.problems ?? [])];
    if (!result.wrote || problems.length) throw new Error(`Failed to repack ${skinsId}:\n${problems.join('\n')}`);
  }
}

async function main([action, work, value, option]) {
  if (!work || !value) throw new Error('Expected stage <work> <version> [--allow-dirty] or server <work> <zip>');
  const stage = path.join(work, FOLDER);
  if (action === 'stage') {
    const pluginFiles = bundledPluginFiles();
    const [theme] = themePackPlans(root, { groups: ['themes/ac_s_closur'] });
    if (theme.problems.length) throw new Error(theme.problems.join('\n'));
    const payload = { ...plan(root, {
      allowDirty: option === '--allow-dirty', includeHeldThemes: true, bundledPluginFiles: pluginFiles,
    }), version: value };
    console.log(formatSummary(payload));
    if (payload.problems.length) throw new Error('Game package validation failed');
    const required = ['data/local-assets.json', 'data/local-fx.json', 'public/fonts/fonts.css'];
    const missing = required.filter((file) => !payload.art.includes(file));
    if (missing.length) throw new Error(`Prepare the native client resources first: ${missing.join(', ')}`);
    makeStage(root, payload, stage, { install: true, env: process.env, log: console.log,
      prepare: (dir) => prepareSkinPlugin(dir, pluginFiles) });
    const { plugins, skipped } = scanPlugins({ publicDir: path.join(stage, 'public'), dataDir: path.join(stage, 'data'),
      packsDir: path.join(stage, 'packs'), pluginsDir: path.join(stage, 'plugins') }, { app: value });
    const unavailable = bundledPlugins.filter((id) => !plugins.some((plugin) => plugin.id === id && plugin.status === 'loaded' && plugin.source === 'plugins'));
    if (unavailable.length) throw new Error(`Bundled plugins unavailable: ${unavailable.join(', ')}\n${skipped.flatMap((plugin) => plugin.problems).join('\n')}`);
    console.log(`Bundled ${theme.group} and ${bundledPlugins.join(', ')} (${pluginFiles.size} plugin files)`);
  } else if (action === 'server') {
    const version = JSON.parse(fs.readFileSync(path.join(stage, 'package.json'), 'utf8')).version;
    zipFolder(work, path.resolve(value));
    await smokePackage(value, { version, logPath: path.join(work, 'server-smoke.log') });
  } else {
    throw new Error(`Unknown packaging action: ${action}`);
  }
}

main(process.argv.slice(2)).catch((error) => {
  console.error(error.message);
  process.exitCode = 1;
});
