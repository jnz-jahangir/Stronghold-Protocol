import { mkdirSync, readFileSync, statSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { artPlan, formatSummary, isDevVersion, makeStage, plan } from '../../tools/package.mjs';
import { copyFiles, installBundledNode } from '../../scripts/make-windows-bundle.mjs';

const root = fileURLToPath(new URL('../..', import.meta.url));
const directory = path.resolve(process.argv[2]);
if (!process.argv.includes('--prepared')) await stageGame();
await installBundledNode(path.join(directory, 'node'));

async function stageGame() {
  const app = path.join(directory, 'app');
  const allowDirty = process.argv.includes('--allow-dirty');
  const content = artPlan(root, { jpVoice: true, optionalVoice: true, fx: true, heldThemes: [] });
  const required = ['data/local-assets.json', 'data/local-fx.json', 'public/fonts/fonts.css'];
  const available = new Set(content.files);
  const missing = [...content.missing, ...required.filter((file) => !available.has(file))];
  if (missing.length) throw new Error(`Incomplete game resources (${missing.length} missing):\n${missing.slice(0, 20).join('\n')}`);
  if (!content.files.some((file) => file.startsWith('public/assets/'))) throw new Error('No game assets found');

  const payload = plan(root, { lite: true, allowDirty });
  console.log(formatSummary(payload));
  if (payload.problems.length) throw new Error('Game package validation failed');
  if (!allowDirty && isDevVersion(payload.version)) throw new Error('Use -AllowDirty for a development version');

  mkdirSync(app);
  makeStage(root, payload, app, { install: true, env: process.env, log: console.log });
  const { files, bytes } = await copyFiles(content.files, app, root);
  if (files !== content.files.length) throw new Error(`Copied ${files} of ${content.files.length} game resources`);
  for (const file of content.files) {
    if (statSync(path.join(app, file)).size !== statSync(path.join(root, file)).size) {
      throw new Error(`Game resource was changed during packaging: ${file}`);
    }
  }
  const version = JSON.parse(readFileSync(path.join(app, 'package.json'), 'utf8')).version;
  console.log(`Staged ${files} game resources for ${version} (${(bytes / 1048576).toFixed(1)} MiB)`);
}
