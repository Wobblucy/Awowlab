// Dump whole DB2 tables from a local install as JSON, with their column names.
//
//   node headless-tables.js "<wow-install>" <wow|wowt|wowxptr> <out-dir> Table [Table ...]
//
// For tables the text exports do not carry (tools/model-extractor/mplus_trash_npcs.py
// reads Criteria, CriteriaTree, Scenario and ScenarioStep). Run it from the root of
// the patched wow.export checkout, with WOWEXPORT_MMAP_NODE set as for the others.
const path = require('path');
const fsp = require('fs/promises');
const os = require('os');

global.BUILD_RELEASE = true;
process.env.BUILD_RELEASE = 'true';

const DATA_PATH = path.join(os.tmpdir(), 'wowexport-headless');
require('fs').mkdirSync(DATA_PATH, { recursive: true });

// constants.INSTALL_PATH resolves to the runtime exe dir when run headless, so
// the native mmap addon cannot be found; point it at the installed one.
// The installed app keeps mmap.node beside wow.export.exe.
const MMAP_NODE = process.env.WOWEXPORT_MMAP_NODE;
if (!MMAP_NODE) {
	console.error('Set WOWEXPORT_MMAP_NODE to the mmap.node in your wow.export install.');
	process.exit(1);
}
const Module = require('module');
const _origLoad = Module._load;
Module._load = function (request, parent, isMain) {
	if (request.endsWith('mmap.node') || request === MMAP_NODE)
		return _origLoad.call(this, MMAP_NODE, parent, isMain);
	return _origLoad.call(this, request, parent, isMain);
};

// NW.js globals the app modules touch at load time.
global.nw = {
	__dirname: path.join(__dirname, 'src'),
	App: {
		dataPath: DATA_PATH,
		manifest: { version: '0.0.0-headless' },
		argv: [],
	},
	Shell: { openItem: () => {}, openExternal: () => {} },
	Window: { get: () => ({ on: () => {}, showDevTools: () => {} }) },
};

// Use the shipped defaults rather than a hand-written subset: the CASC and DB2
// layers read a number of URLs from config (listfile, DBD manifest and its
// fallback), and a missing one fails quietly rather than loudly.
const default_config = JSON.parse(
	require('fs').readFileSync(path.join(__dirname, 'src', 'default_config.jsonc'), 'utf8')
		.replace(/^\s*\/\/.*$/gm, '')
);

const core = require('./src/js/core');
core.view = core.view || {};
Object.assign(core.view, {
	config: Object.assign({}, default_config, {
		overwriteFiles: true,
		removePathSpaces: true,
		pathFormat: 'win32',
		modelsExportTextures: true,
		modelsExportUV2: true,
		exportWMOMeta: true,
		mapsIncludeWMO: true,
		mapsIncludeM2: true,
		mapsIncludeWMOSets: true,
		mapsIncludeLiquid: true,
		mapsIncludeFoliage: false,
		mapsIncludeGameObjects: false,
		mapsIncludeHoles: true,
		exportMapFormat: 'OBJ',
		enableSharedTextures: false,
		enableSharedChildren: false,
	}),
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

const constants = require('./src/js/constants');
const CASCLocal = require('./src/js/casc/casc-source-local');

const WDTLoader = require('./src/js/3D/loaders/WDTLoader');
const ADTLoader = require('./src/js/3D/loaders/ADTLoader');
const WMOLoader = require('./src/js/3D/loaders/WMOLoader');
const WMOExporter = require('./src/js/3D/exporters/WMOExporter');
const ADTExporter = require('./src/js/3D/exporters/ADTExporter');
const listfile = require('./src/js/casc/listfile');

const helper = {
	isCancelled: () => false,
	setCurrentTaskName: () => {},
	setCurrentTaskMax: () => {},
	setCurrentTaskValue: () => {},
	clearCurrentTask: () => {},
};

async function openCasc(installDir, product) {
	const casc = new CASCLocal(installDir);
	core.view.casc = casc;
	casc.locale = require('./src/js/casc/locale-flags').flags.enUS;
	await casc.init();

	const idx = casc.builds.findIndex(b => b.Product === product);
	if (idx === -1)
		throw new Error(`product ${product} not found; have ${casc.builds.map(b => b.Product).join(', ')}`);

	casc.build = casc.builds[idx];
	const BuildCache = require('./src/js/casc/build-cache');
	casc.cache = new BuildCache(casc.build.BuildKey);
	await casc.cache.init();
	await casc.loadConfigs();
	await casc.loadIndexes();
	await casc.loadEncoding();
	await casc.loadRoot();
	await casc.loadListfile(casc.build.BuildConfig);
	await require('./src/js/casc/dbd-manifest').prepareManifest();
	return casc;
}


async function main() {
	const [inst, product, out, ...tables] = process.argv.slice(2);
	await openCasc(inst, product);
	const db2 = require('./src/js/casc/db2');
	for (const t of tables) {
		try {
			const rows = [...(await db2[t].getAllRows()).entries()].map(([id, r]) => ({ ...r, ID: id }));
			await fsp.writeFile(path.join(out, t + '.json'), JSON.stringify(rows, (k, v) => typeof v === 'bigint' ? Number(v) : v));
			console.log(t, rows.length, JSON.stringify(rows[Math.floor(rows.length / 2)], (k, v) => typeof v === 'bigint' ? Number(v) : v)?.slice(0, 400));
		} catch (e) { console.log(t, 'FAILED', e.message); }
	}
}
main().catch(e => { console.error(e.stack); process.exit(1); });
