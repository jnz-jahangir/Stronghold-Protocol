process.env.SP_PLUGIN_SCRIPTS = 'off';
delete process.env.SP_BOT_STRATEGY;
delete process.env.SP_BOT_STRATEGY_SEATS;

try {
  const { startServer } = await import('./app/server/index.js');
  const server = await startServer({
    host: '127.0.0.1',
    port: 34083,
    quiet: true,
    studio: false,
    matchHost: { transport: 'worker' },
    assetIndex: { cacheFile: process.argv[2] },
  });
  process.stdout.write(`STRONGHOLD_READY ${server.port}\n`);
} catch (error) {
  console.error(error);
  process.exitCode = 1;
}
