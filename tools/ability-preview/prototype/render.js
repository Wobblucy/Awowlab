// Renders the viewer headlessly: node render.js SCENE_DIR OUT_DIR --plan SPELL [--fps 24] [--ms 8000] [--at 500,3000] [--jobs 3] [--only fdid,fdid]
// SCENE_DIR is build_preview.py's output. Needs Playwright with Chromium, or an installed browser: --chrome PATH.
'use strict';
const { chromium } = require('playwright'), fs = require('fs'), path = require('path');
const [work, out, ...rest] = process.argv.slice(2), opt = { fps: 24, ms: 8000, jobs: 3, width: 1280, height: 720 };
for (let i = 0; i < rest.length; i += 2) opt[rest[i].slice(2)] = rest[i + 1];
const list = s => s && String(s).split(',').map(Number);
const frames = list(opt.at) || Array.from({ length: Math.round(opt.ms / 1000 * opt.fps) }, (_, i) => i * 1000 / opt.fps);
const mime = { '.png': 'image/png', '.json': 'application/json' };
(async () => {
  fs.mkdirSync(out, { recursive: true });
  const browser = await chromium.launch({ executablePath: opt.chrome, args: ['--use-gl=angle', '--use-angle=swiftshader', '--enable-unsafe-swiftshader'] });
  const jobs = Math.min(+opt.jobs, frames.length);
  await Promise.all(Array.from({ length: jobs }, async (_, j) => {
    const page = await browser.newPage(); page.on('pageerror', e => { throw e; });
    await page.route('http://viewer.test/**', r => {
      const p = new URL(r.request().url()).pathname;
      if (p === '/') return r.fulfill({ contentType: 'text/html', body: '<canvas></canvas><script src="viewer.js"></script>' });
      const file = p === '/viewer.js' ? path.join(__dirname, 'viewer.js') : path.join(work, path.normalize(p.replace(/^\/scene\//, '/')));
      return r.fulfill({ contentType: mime[path.extname(file)] || 'application/octet-stream', body: fs.readFileSync(file) });
    });
    await page.goto('http://viewer.test/');
    await page.evaluate(o => init(o), { width: +opt.width, height: +opt.height, plan: opt.plan, only: list(opt.only), eye: list(opt.eye), at: list(opt.look) });
    // Interleaving would repeat the whole simulation per job either way; it balances heavy frames.
    for (let i = j; i < frames.length; i += jobs) {
      const [info, url] = await page.evaluate(ms => { const r = renderAt(ms); return [r, document.querySelector('canvas').toDataURL('image/png')]; }, frames[i]);
      if (info.err) throw Error(`GL error ${info.err} at ${frames[i]}`);
      if (opt.at) console.log(frames[i], JSON.stringify(info));
      fs.writeFileSync(path.join(out, String(i).padStart(4, '0') + '.png'), Buffer.from(url.split(',')[1], 'base64'));
    }
  }));
  await browser.close();
})().catch(e => { console.error(e); process.exit(1); });
