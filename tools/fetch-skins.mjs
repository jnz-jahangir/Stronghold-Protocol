import { mkdir, readFile, rm, writeFile } from 'node:fs/promises';
import path from 'node:path';
import process from 'node:process';
import { fileURLToPath } from 'node:url';

const ROOT = path.resolve(fileURLToPath(new URL('..', import.meta.url)));
const SKIN_TABLE_URL = 'https://raw.githubusercontent.com/Kengxxiao/ArknightsGameData/master/zh_CN/gamedata/excel/skin_table.json';
const MODEL_BASE = 'https://raw.githubusercontent.com/fexli/ArknightsResource/main/spine';
const MODEL_MIRROR_BASE = 'https://cdn.jsdelivr.net/gh/fexli/ArknightsResource@main/spine';
const ART_BASE = 'https://raw.githubusercontent.com/yuanyan3060/ArknightsGameResource/master';
const PLUGIN_ID = 'arknights-official-skins';
const PLUGIN_DIR = path.join(ROOT, 'plugins', PLUGIN_ID);
const OVERLAY_FILE = 'skins.json';
const CONCURRENCY = 8;

const argValue = (name) => {
  const i = process.argv.indexOf(name);
  return i >= 0 ? process.argv[i + 1] : null;
};

const limit = Number(argValue('--limit') || 0);
const clean = process.argv.includes('--clean');
const includeIllust = process.argv.includes('--illust');
const log = (message) => process.stdout.write(`${message}\n`);

const fetchBytes = async (url) => {
  let lastError = null;
  for (let attempt = 0; attempt < 3; attempt++) {
    try {
      const response = await fetch(url, { redirect: 'follow' });
      if (!response.ok) throw new Error(`${response.status} ${response.statusText}`);
      return Buffer.from(await response.arrayBuffer());
    } catch (error) {
      lastError = error;
      if (attempt < 2) await new Promise((resolve) => setTimeout(resolve, 250 * (attempt + 1)));
    }
  }
  throw lastError;
};

const fetchJson = async (url) => JSON.parse((await fetchBytes(url)).toString('utf8'));

const safeFile = (value) => String(value).replace(/[^A-Za-z0-9._-]+/g, '_').replace(/^\.+|\.+$/g, '') || 'asset';

const ownerOf = (skin) => skin.tmplId || skin.charId;

const skinName = (skin, fallback) => {
  const value = String(skin.displaySkin?.skinName || fallback).replace(/\s+/g, ' ').trim();
  return value.slice(0, 64) || fallback;
};

const skinGroup = (skin) => String(skin.displaySkin?.skinGroupName || '').replace(/\s+/g, ' ').trim().slice(0, 64);

const modelStem = (skin) => {
  const stem = skin.battleSkin?.skinOrPrefabId;
  return stem && stem !== 'DefaultSkin' ? stem : null;
};

const copyAsset = async (url, target) => {
  await mkdir(path.dirname(target), { recursive: true });
  const bytes = await fetchBytes(url);
  await writeFile(target, bytes);
  return bytes.length;
};

const copyAtlas = async (url, target, pageName) => {
  const bytes = await fetchBytes(url);
  const atlas = bytes.toString('utf8').replace(/^[^\r\n]+\.png/u, pageName);
  await mkdir(path.dirname(target), { recursive: true });
  await writeFile(target, atlas);
};

const copyFromCandidates = async (urls, target, copy) => {
  let lastError = null;
  for (const url of urls) {
    try {
      await copy(url, target);
      return;
    } catch (error) {
      lastError = error;
    }
  }
  throw lastError;
};

const downloadPool = async (jobs) => {
  let next = 0;
  let done = 0;
  const worker = async () => {
    while (true) {
      const index = next++;
      if (index >= jobs.length) return;
      const job = jobs[index];
      try {
        await job.run();
        done++;
        if (done % 50 === 0 || done === jobs.length) log(`downloaded ${done}/${jobs.length}`);
      } catch (error) {
        job.failed = error;
      }
    }
  };
  await Promise.all(Array.from({ length: Math.min(CONCURRENCY, jobs.length) }, worker));
  return jobs.filter((job) => job.failed);
};

const sourcePath = (kind, id) => {
  if (kind === 'avatar') return `${ART_BASE}/avatar/${encodeURIComponent(id)}.png`;
  if (kind === 'portrait') return `${ART_BASE}/portrait/${encodeURIComponent(id)}.png`;
  return `${ART_BASE}/skin/${encodeURIComponent(id.replace(/^illust_/, ''))}b.png`;
};

const main = async () => {
  const assets = JSON.parse(await readFile(path.join(ROOT, 'data', 'assets.json'), 'utf8'));
  const installed = new Set(Object.keys(assets.chars || {}));
  const table = await fetchJson(SKIN_TABLE_URL);
  const rows = Object.values(table.charSkins || {})
    .filter((skin) => skin?.skinId?.includes('@') && installed.has(ownerOf(skin)))
    .sort((a, b) => a.skinId.localeCompare(b.skinId));
  const selected = limit > 0 ? rows.slice(0, limit) : rows;

  if (clean) await rm(PLUGIN_DIR, { recursive: true, force: true });
  await mkdir(PLUGIN_DIR, { recursive: true });

  const overlay = { chars: {} };
  const jobs = [];
  const missing = [];
  const addFile = (skin, record, key, url, rel) => {
    const target = path.join(PLUGIN_DIR, rel);
    jobs.push({ run: async () => { await copyAsset(url, target); record[key] = rel.replaceAll(path.sep, '/'); } });
  };

  for (const skin of selected) {
    const charId = ownerOf(skin);
    const skinId = skin.skinId;
    const folder = `${charId}/${safeFile(skinId)}`;
    const record = { name: skinName(skin, skinId), group: skinGroup(skin) };
    const char = overlay.chars[charId] || (overlay.chars[charId] = { skins: {} });
    char.skins[skinId] = record;

    if (skin.avatarId) addFile(skin, record, 'avatar', sourcePath('avatar', skin.avatarId), `${folder}/avatar.png`);
    if (skin.portraitId) addFile(skin, record, 'portrait', sourcePath('portrait', skin.portraitId), `${folder}/portrait.png`);
    if (includeIllust && skin.illustId) addFile(skin, record, 'illust', sourcePath('illust', skin.illustId), `${folder}/illust.png`);

    const stem = modelStem(skin);
    if (stem) {
      const modelFolder = `${folder}/spine`;
      const modelName = safeFile(stem);
      const modelRoot = `${MODEL_BASE}/${encodeURIComponent(charId)}/${encodeURIComponent(modelName)}`;
      record.spine = {};
      for (const face of ['front', 'back']) {
        const sourceFaces = face === 'front' ? ['Front', 'Spine'] : ['Back'];
        const pageName = `${face}.png`;
        const targetFace = {
          skel: `${modelFolder}/${pageName.replace('.png', '.skel')}`,
          atlas: `${modelFolder}/${pageName.replace('.png', '.atlas')}`,
          textures: [`${modelFolder}/${pageName}`],
        };
        record.spine[face] = targetFace;
        for (const [ext, rel] of [['skel', targetFace.skel], ['atlas', targetFace.atlas], ['png', targetFace.textures[0]]]) {
          jobs.push({
            run: async () => {
              const target = path.join(PLUGIN_DIR, rel);
              const urls = sourceFaces.flatMap((sourceFace) => [
                `${modelRoot}/${sourceFace}/${encodeURIComponent(modelName)}.${ext}`,
                `${MODEL_MIRROR_BASE}/${encodeURIComponent(charId)}/${encodeURIComponent(modelName)}/${sourceFace}/${encodeURIComponent(modelName)}.${ext}`,
              ]);
              if (ext === 'atlas') await copyFromCandidates(urls, target, (url, out) => copyAtlas(url, out, pageName));
              else await copyFromCandidates(urls, target, copyAsset);
            },
            model: skinId,
            face,
          });
        }
      }
    }
  }

  const failed = await downloadPool(jobs);
  for (const job of failed) missing.push(`${job.model || 'art'}: ${job.failed.message}`);
  for (const char of Object.values(overlay.chars)) {
    for (const [skinId, record] of Object.entries(char.skins)) {
      if (record.spine) {
        for (const face of ['front', 'back']) {
          if (failed.some((job) => job.model === skinId && job.face === face)) delete record.spine[face];
        }
        if (!record.spine.front) delete record.spine;
      }
      for (const key of ['avatar', 'portrait', 'illust']) {
        if (record[key] && !(await readFile(path.join(PLUGIN_DIR, record[key])).then(() => true, () => false))) delete record[key];
      }
      if (!record.avatar && !record.portrait && !record.illust && !record.spine) delete char.skins[skinId];
    }
  }

  await writeFile(path.join(PLUGIN_DIR, OVERLAY_FILE), `${JSON.stringify(overlay, null, 2)}\n`);
  const manifest = {
    manifest: 2,
    name: { zh: '官方干员时装', en: 'Official operator skins' },
    description: { zh: '从官方数据表和公开素材镜像生成的干员时装。', en: 'Operator outfits generated from the official skin table and public asset mirrors.' },
    version: '1.0.0',
    app: '>=0.4.0 <0.5.0',
    api: 1,
    class: 'cosmetic',
    scope: ['personal'],
    authors: ['Stronghold Protocol tooling', 'Kengxxiao/ArknightsGameData', 'fexli/ArknightsResource', 'yuanyan3060/ArknightsGameResource'],
    license: 'See upstream repositories',
    permissions: ['assets.override'],
    assets: OVERLAY_FILE,
  };
  await writeFile(path.join(PLUGIN_DIR, 'plugin.json'), `${JSON.stringify(manifest, null, 2)}\n`);
  await writeFile(path.join(PLUGIN_DIR, 'README.md'), '# 官方干员时装\n\n由 `node tools/fetch-skins.mjs` 生成。素材来自上游公开镜像，只应在本机使用。\n');

  log(`created ${PLUGIN_DIR}`);
  log(`skins ${selected.length}, files ${jobs.length - failed.length}, failed ${failed.length}`);
  if (missing.length) {
    await writeFile(path.join(PLUGIN_DIR, 'missing.txt'), `${missing.join('\n')}\n`);
    log(`missing details written to ${path.join(PLUGIN_DIR, 'missing.txt')}`);
  }
};

main().catch((error) => {
  process.stderr.write(`${error.stack || error}\n`);
  process.exitCode = 1;
});
