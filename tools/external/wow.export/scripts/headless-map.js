// Headless map exporter: writes the terrain tiles around a dungeon's or raid's
// bosses as OBJ, with every building and model placed on them, for the arena map
// renders (tools/arena-maps). It replaces wow.export's map window.
//
// Run:  node headless-map.js <install-dir> <product> <encounters.json> <out-dir>
//           [--radius 250]   how far from a boss a tile is still wanted, yards
//           [--list]         only print the buildings, largest first
//           [--ground 4096]  only the ground's pictures (tex_*.png), this many
//                            pixels along a tile of 533 yards
//
// encounters.json comes from tools/arena-maps/boss_positions.py. A map that is
// one world WMO without tiles is written as that WMO.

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

const TILE_SIZE = constants.GAME.TILE_SIZE;
const MAP_SIZE = constants.GAME.MAP_SIZE;
// ADTExporter's texture mode that blends the terrain layers without WebGL
const TERRAIN_BLEND = -2;

// Tile indexes within radius of any boss. WDTLoader's index is column first:
// the row (world -x) is the remainder and the column (world -y) the quotient.
function tilesNear(wdt, encounters, radius) {
	const near = [];
	(wdt.entries ?? []).forEach((entry, index) => {
		if (!entry.rootADT)
			return;
		const maxX = (32 - (index % MAP_SIZE)) * TILE_SIZE;
		const maxY = (32 - Math.floor(index / MAP_SIZE)) * TILE_SIZE;
		if (encounters.some(e => {
			const dx = e.world_x - Math.min(Math.max(e.world_x, maxX - TILE_SIZE), maxX);
			const dy = e.world_y - Math.min(Math.max(e.world_y, maxY - TILE_SIZE), maxY);
			return Math.hypot(dx, dy) <= radius;
		}))
			near.push(index);
	});
	return near;
}

async function listBuildings(casc, wdt, tiles) {
	const placed = new Map();
	for (const index of tiles) {
		const adt = new ADTLoader(await casc.getFile(wdt.entries[index].obj0ADT, false, true));
		adt.loadObj();
		for (const m of adt.worldModels ?? [])
			placed.set(m.uniqueId, m);
	}
	const rows = [];
	for (const m of placed.values()) {
		const wmo = new WMOLoader(await casc.getFile(m.mwidEntry, false, true), m.mwidEntry);
		await wmo.load();
		rows.push({ groups: wmo.groupCount, text: `${m.mwidEntry} groups=${wmo.groupCount} world=${(32 * TILE_SIZE - m.position[2]).toFixed(0)},${(32 * TILE_SIZE - m.position[0]).toFixed(0)} height=${m.position[1].toFixed(0)}` });
	}
	rows.sort((a, b) => b.groups - a.groups);
	rows.forEach(r => console.log(`  ${r.text}`));
}

async function main() {
	const args = process.argv.slice(2);
	const [installDir, product, encountersFile, outDir] = args;
	if (!installDir || !product || !encountersFile || !outDir) {
		console.error('usage: node headless-map.js <install-dir> <product> <encounters.json> <out-dir> [--radius <yards>] [--list]');
		process.exit(2);
	}
	const at = args.indexOf('--radius');
	const radius = at === -1 ? 250 : Number(args[at + 1]);
	const { map_id: mapID, encounters } = JSON.parse(await fsp.readFile(encountersFile, 'utf8'));

	const casc = await openCasc(installDir, product);
	const map = await require('./src/js/casc/db2').Map.getRow(mapID);
	if (!map)
		throw new Error(`no map ${mapID}`);
	const wdt = new WDTLoader(await casc.getFile(map.WdtFileDataID));
	wdt.load();
	await fsp.mkdir(outDir, { recursive: true });

	const tiles = tilesNear(wdt, encounters, radius);
	console.log(`map ${mapID}: ${tiles.length} of ${(wdt.entries ?? []).filter(e => e.rootADT).length} tiles within ${radius} yd of ${encounters.length} bosses`);
	if (args.includes('--list'))
		return listBuildings(casc, wdt, tiles);

	if (tiles.length === 0 && wdt.worldModelPlacement) {
		const p = wdt.worldModelPlacement;
		const fileDataID = wdt.worldModel ? listfile.getByFilename(wdt.worldModel) : p.id;
		const exporter = new WMOExporter(await casc.getFile(fileDataID), fileDataID);
		exporter.setDoodadSetMask({ 0: { checked: true }, [p.doodadSetIndex]: { checked: true } });
		await exporter.exportAsOBJ(path.join(outDir, `wmo_${fileDataID}.obj`), helper);
		console.log(`exported world WMO ${fileDataID}`);
		return;
	}

	const ground = args.indexOf('--ground');
	if (ground !== -1) {
		const { bakeGround } = require('./headless-ground');
		for (const index of tiles) {
			const started = Date.now(), name = `tex_${Math.floor(index / MAP_SIZE)}_${index % MAP_SIZE}.png`;
			await bakeGround(casc, wdt, wdt.entries[index], Number(args[ground + 1]), path.join(outDir, name));
			console.log(`  ${name} ${((Date.now() - started) / 1000).toFixed(0)} s`);
		}
		return;
	}

	// The exporter asks for the WDT by name, which a new map has none for yet
	const dir = String(mapID);
	const byName = casc.getFileByName.bind(casc);
	casc.getFileByName = (name, ...rest) =>
		name.endsWith(`${dir}.wdt`) ? casc.getFile(map.WdtFileDataID) : byName(name, ...rest);

	// Tiles share buildings, which are written once
	core.view.config.overwriteFiles = false;
	let failed = 0;
	for (const [i, index] of tiles.entries()) {
		const started = Date.now();
		try {
			await new ADTExporter(mapID, dir, index).export(outDir, TERRAIN_BLEND, undefined, helper);
			console.log(`  tile ${i + 1}/${tiles.length} (${Math.floor(index / MAP_SIZE)}_${index % MAP_SIZE}) ${((Date.now() - started) / 1000).toFixed(0)} s`);
		} catch (e) {
			failed++;
			console.log(`  tile ${index} failed: ${e.stack}`);
		}
	}
	ADTExporter.clearCache?.();
	console.log(`done: ${tiles.length - failed} tiles, ${failed} failed`);
	process.exitCode = failed ? 1 : 0;
}

main().catch(e => {
	console.error(e.stack || e);
	process.exit(1);
});
