// Serves files and tables from the local WoW install to another program, using
// wow.export's own CASC and DB2 readers. Reads the install only: a file that is
// not on disk is an error, never a CDN download.
//
// Run:  node headless-serve.js <wow.export checkout> <wow-install> <product>
//
// Unlike the other scripts here it runs from where it is. One request per line
// on stdin, one tab-separated reply per line on stdout:
//   file <fileDataID> <out-path>    -> ok | err <reason>
//   table <Name> <out-path.csv>     -> ok <rows> | err <reason>
// The first line out is "ready <version>". Table definitions (WoWDBDefs, column
// names only) are downloaded by wow.export the first time and cached.
const path = require('path');
const fs = require('fs');
const os = require('os');

const [root, install, product] = process.argv.slice(2);
const MMAP_NODE = process.env.WOWEXPORT_MMAP_NODE || (root && path.join(root, 'src', 'mmap.node'));
if (!product || !fs.existsSync(MMAP_NODE)) {
	console.error(product ? `no mmap.node at ${MMAP_NODE}: set WOWEXPORT_MMAP_NODE`
		: 'usage: node headless-serve.js <wow.export checkout> <wow-install> <product>');
	process.exit(2);
}

// stdout carries the replies, so anything the app prints goes to stderr
const reply = line => process.stdout.write(line.replace(/[\r\n]+/g, ' ') + '\n');
console.log = console.info = console.error;

global.BUILD_RELEASE = true;
process.env.BUILD_RELEASE = 'true';
const DATA_PATH = path.join(os.tmpdir(), 'wowexport-headless');
fs.mkdirSync(DATA_PATH, { recursive: true });

const Module = require('module');
const load = Module._load;
Module._load = function (request, parent, isMain) {
	return load.call(this, request.endsWith('mmap.node') ? MMAP_NODE : request, parent, isMain);
};
global.nw = {
	__dirname: path.join(root, 'src'),
	App: { dataPath: DATA_PATH, manifest: { version: '0.0.0-headless' }, argv: [] },
	Shell: { openItem: () => {}, openExternal: () => {} },
	Window: { get: () => ({ on: () => {}, showDevTools: () => {} }) },
};

const app = name => require(path.join(root, 'src', 'js', name));
const core = app('core');
core.view = core.view || {};
Object.assign(core.view, {
	config: JSON.parse(fs.readFileSync(path.join(root, 'src', 'default_config.jsonc'), 'utf8').replace(/^\s*\/\/.*$/gm, '')),
	casc: null, selectedCDNRegion: { tag: 'us' }, cacheSize: 0, cascFileCount: 0,
});
core.view.$watch = () => () => {};
core.view.$set = (obj, key, val) => { obj[key] = val; };
core.progressLoadingScreen = core.setLoadProgress = async () => {};
core.createProgress = () => ({ step: async () => {} });
core.block = async fn => await fn();

async function open() {
	const casc = new (app('casc/casc-source-local'))(install);
	core.view.casc = casc;
	casc.locale = app('casc/locale-flags').flags.enUS;
	await casc.init();
	casc.build = casc.builds.find(b => b.Product === product);
	if (!casc.build)
		throw new Error(`${product} is not installed; have ${casc.builds.map(b => b.Product).join(', ')}`);
	casc.cache = new (app('casc/build-cache'))(casc.build.BuildKey);
	await casc.cache.init();
	await casc.loadConfigs();
	await casc.loadIndexes();
	await casc.loadEncoding();
	await casc.loadRoot();
	await casc.loadListfile(casc.build.BuildConfig);
	await app('casc/dbd-manifest').prepareManifest();
	return casc;
}

const quote = v => /[",\r\n]/.test(v) ? `"${v.replace(/"/g, '""')}"` : v;

async function writeTable(name, out) {
	const rows = await app('casc/db2')[name].getAllRows();
	let columns = null;
	const lines = [];
	for (const [id, row] of rows) {
		if (!columns) {
			// Arrays become Name_0, Name_1, ...
			columns = Object.keys(row).filter(k => k !== 'ID').flatMap(k =>
				Array.isArray(row[k]) ? row[k].map((_, i) => [k, i]) : [[k, -1]]);
			lines.push(['ID', ...columns.map(([k, i]) => i < 0 ? k : `${k}_${i}`)].join(','));
		}
		lines.push([id, ...columns.map(([k, i]) => quote(String(i < 0 ? row[k] : row[k][i])))].join(','));
	}
	if (!columns)
		throw new Error('table is empty');
	await fs.promises.writeFile(out, lines.join('\n') + '\n');
	return rows.size;
}

(async () => {
	const casc = await open();
	reply(`ready\t${casc.build.Version}`);
	for await (const line of require('readline').createInterface({ input: process.stdin })) {
		const [what, id, ...rest] = line.split(' '), out = rest.join(' ');
		try {
			if (what === 'file') {
				const data = await casc.getFile(Number(id), false, true, false);
				await data.writeToFile(out);
				reply('ok');
			} else if (what === 'table') {
				reply(`ok\t${await writeTable(id, out)}`);
			} else {
				reply(`err\tunknown request ${what}`);
			}
		} catch (e) {
			reply(`err\t${e && e.message || e}`);
		}
	}
	process.exit(0);
})().catch(e => { console.error(e); process.exit(1); });
