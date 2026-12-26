import fs from 'node:fs/promises';
import path from 'node:path';
import { createAssetIndex, ASSET_INDEX_ROOTS } from '../server/http/assetIndex.js';
import { mergeLocalChars, rewriteManifest, VIEW_MANIFESTS } from '../server/http/assetViews.js';
import { MIME } from '../server/http/files.js';
import { scanPlugins } from '../server/plugins/registry.js';
import { pluginFileUrl } from '../shared/plugins/visual.js';
import { hashedPath } from '../shared/assetPaths.js';
import { mediaUrl } from '../public/js/media.js';

const [, , root, output] = process.argv;
const publicDir = path.join(root, 'public');
const dataDir = path.join(root, 'data');
const index = createAssetIndex({ publicDir });
const routes = new Map();

function add(url, file) {
  const type = MIME[path.extname(file).toLowerCase()];
  if (!type || !/^(image\/|audio\/|video\/|font\/|application\/(json|octet-stream)|text\/plain)/.test(type)) return;
  const rel = path.relative(root, file).split(path.sep).join('/');
  if (/[\t\r\n]/.test(rel)) return;
  for (const route of [url, mediaUrl(url)]) {
    const key = decodeURIComponent(route).toLowerCase();
    if (!/[\t\r\n]/.test(key)) routes.set(key, `${rel}\t${type}`);
  }
}

async function readManifest(name) {
  try { return JSON.parse(await fs.readFile(path.join(dataDir, name), 'utf8')); }
  catch (error) { if (error.code === 'ENOENT') return null; throw error; }
}

try {
  await index.refresh();
  const publicFiles = new Map();
  for (const folder of ASSET_INDEX_ROOTS) {
    const names = await fs.readdir(path.join(publicDir, folder), { recursive: true }).catch((error) => {
      if (error.code === 'ENOENT') return [];
      throw error;
    });
    for (const name of names) {
      const rel = [folder, ...name.split(path.sep)].join('/');
      const hash = index.hashOf(rel);
      if (!hash) continue;
      const file = path.join(publicDir, rel);
      publicFiles.set(rel.toLowerCase(), file);
      add(hashedPath(`/${rel.split('/').map(encodeURIComponent).join('/')}`, hash), file);
    }
  }

  const local = await readManifest('local-assets.json');
  for (const name of VIEW_MANIFESTS) {
    const manifest = name === 'local-assets.json' ? local : await readManifest(name);
    if (!manifest) continue;
    const { models } = rewriteManifest(name === 'assets.json' && local ? mergeLocalChars(manifest, local) : manifest, name, index);
    for (const model of models) {
      const hash = index.modelHash(model);
      if (!hash) continue;
      for (const rel of model) {
        const file = publicFiles.get(rel.toLowerCase());
        if (file) add(hashedPath(`/${rel.split('/').map(encodeURIComponent).join('/')}`, hash), file);
      }
    }
  }

  const { version } = JSON.parse(await fs.readFile(path.join(root, 'package.json'), 'utf8'));
  const { plugins } = scanPlugins({ publicDir, dataDir, packsDir: path.join(root, 'packs'), pluginsDir: path.join(root, 'plugins') }, { app: version });
  for (const plugin of plugins) {
    for (const [rel, file] of plugin.visual?.served ?? []) {
      for (const hash of file.urlHashes) add(pluginFileUrl(plugin.id, hash, rel), file.abs);
    }
  }
  await fs.writeFile(output, [...routes].map(([url, file]) => `${url}\t${file}\n`).join(''));
  console.log(`Client online asset index: ${routes.size} URLs`);
} finally {
  index.close();
}
