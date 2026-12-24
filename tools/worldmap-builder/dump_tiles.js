// Copies raw world map tiles (.blp) out of a local WoW install using
// wow.export's CASC layer. extract_season_tiles.sh runs this for the tiles
// rustydemon could not read: the two readers disagree about which files a
// partly downloaded install holds, and between them they usually have them all.
//
// Run:  node dump_tiles.js <wowexport-checkout> <install-dir> <product> <listfile.csv> <out-dir> [--no-cdn]
//
// <listfile.csv> holds "fileDataID;path" lines, as list_required_files.py
// --listfile writes them. Each file is written to <out-dir> under the last part
// of its path.
//
// Prints one JSON line per tile that failed, then a final {"done": ...} line.
//
// Run it with node, not bun: bun 1.3 fails to load wow.export's CASC modules.

const path = require('path');
const fs = require('fs');
const os = require('os');
const Module = require('module');

const args = process.argv.slice(2);
const allowCdn = !args.includes('--no-cdn');
const [wowexportDir, installDir, product, listPath, outDir] = args.filter(a => !a.startsWith('--'));
if (!wowexportDir || !installDir || !product || !listPath || !outDir) {
	console.error('usage: node dump_tiles.js <wowexport-checkout> <install-dir> <product> <listfile.csv> <out-dir> [--no-cdn]');
	process.exit(2);
}

const SRC = path.join(path.resolve(wowexportDir), 'src');

global.BUILD_RELEASE = true;
process.env.BUILD_RELEASE = 'true';

const DATA_PATH = path.join(os.tmpdir(), 'wowexport-headless');
fs.mkdirSync(DATA_PATH, { recursive: true });

// wow.export loads its native mmap addon from beside the running executable,
// which here is node. Point it at a real copy instead.
const MMAP_NODE = process.env.WOWEXPORT_MMAP_NODE || path.join(SRC, 'mmap.node');
if (!fs.existsSync(MMAP_NODE)) {
	console.error(`mmap.node not found at ${MMAP_NODE}`);
	console.error('Set WOWEXPORT_MMAP_NODE to the mmap.node in your wow.export install.');
	process.exit(1);
}
const _origLoad = Module._load;
Module._load = function (request, parent, isMain) {
	if (request.endsWith('mmap.node'))
		return _origLoad.call(this, MMAP_NODE, parent, isMain);
	return _origLoad.call(this, request, parent, isMain);
};

// NW.js globals the app modules touch at load time.
global.nw = {
	__dirname: SRC,
	App: {
		dataPath: DATA_PATH,
		manifest: { version: '0.0.0-headless' },
		argv: [],
	},
	Shell: { openItem: () => {}, openExternal: () => {} },
	Window: { get: () => ({ on: () => {}, showDevTools: () => {} }) },
};

const default_config = JSON.parse(
	fs.readFileSync(path.join(SRC, 'default_config.jsonc'), 'utf8').replace(/^\s*\/\/.*$/gm, '')
);

const core = require(path.join(SRC, 'js', 'core'));
core.view = core.view || {};
Object.assign(core.view, {
	config: Object.assign({}, default_config),
	casc: null,
	selectedCDNRegion: { tag: 'us' },
	cacheSize: 0,
	cascFileCount: 0,
});
core.view.$watch = () => () => {};
core.view.$set = (obj, key, val) => { obj[key] = val; };
core.progressLoadingScreen = async () => {};
core.setLoadProgress = async () => {};
core.createProgress = () => ({ step: async () => {} });
core.block = async (fn) => await fn();

const CASCLocal = require(path.join(SRC, 'js', 'casc', 'casc-source-local'));
const BuildCache = require(path.join(SRC, 'js', 'casc', 'build-cache'));
const locale = require(path.join(SRC, 'js', 'casc', 'locale-flags'));

function readTileList(file) {
	const tiles = [];
	for (const line of fs.readFileSync(file, 'utf8').split(/\r?\n/)) {
		const match = /^(\d+);(?:.*[\\/])?([^\\/]+\.blp)$/i.exec(line.trim());
		if (match)
			tiles.push({ fdid: Number(match[1]), name: match[2] });
	}
	return tiles;
}

async function main() {
	const tiles = readTileList(listPath);
	if (tiles.length === 0) {
		console.error(`no .blp entries in ${listPath}`);
		process.exit(1);
	}

	const casc = new CASCLocal(installDir);
	core.view.casc = casc;
	casc.locale = locale.flags.enUS;
	await casc.init();

	const build = casc.builds.find(b => b.Product === product);
	if (!build) {
		console.error(`product ${product} not found. Available:`, casc.builds.map(b => b.Product));
		process.exit(1);
	}

	casc.build = build;
	casc.cache = new BuildCache(build.BuildKey);
	await casc.cache.init();
	await casc.loadConfigs();
	await casc.loadIndexes();
	await casc.loadEncoding();
	await casc.loadRoot();

	fs.mkdirSync(outDir, { recursive: true });

	let written = 0, fromCdn = 0;
	for (const { fdid, name } of tiles) {
		try {
			if (!casc.rootEntries.has(fdid))
				throw new Error('not in this build');

			let reader;
			try {
				reader = await casc.getFile(fdid, false, true, false);
				reader.processAllBlocks();
			} catch (e) {
				if (!allowCdn)
					throw e;
				reader = await casc.getFile(fdid, false, true, true);
				reader.processAllBlocks();
				fromCdn++;
			}
			fs.writeFileSync(path.join(outDir, name), reader.raw);
			written++;
		} catch (e) {
			console.log(JSON.stringify({ tile: name, fdid, status: 'failed', error: e.message }));
		}
	}

	console.log(JSON.stringify({ done: true, version: build.Version, listed: tiles.length, written, from_cdn: fromCdn }));
}

main().catch(e => {
	console.error(e.stack || e);
	process.exit(1);
});
