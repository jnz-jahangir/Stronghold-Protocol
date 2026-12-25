import { writeFile } from 'node:fs/promises';
import { resolve } from 'node:path';

const [readyPath, portValue] = process.argv.slice(2);
const port = Number(portValue);

try {
  process.env.SP_PLUGIN_SCRIPTS = 'off';
  delete process.env.SP_BOT_STRATEGY;
  delete process.env.SP_BOT_STRATEGY_SEATS;
  process.chdir(resolve(import.meta.dirname, 'Stronghold-Protocol'));
  const { startServer } = await import('./Stronghold-Protocol/server/index.js');
  const server = await startServer({
    host: '127.0.0.1',
    port,
    studio: false,
    matchHost: { transport: 'worker' },
    assetIndex: { cacheFile: null }
  });
  await writeFile(readyPath, String(server.port));
} catch (error) {
  console.error(error);
  process.exitCode = 1;
}
