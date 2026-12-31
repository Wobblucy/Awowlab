// The ground of a map tile as one picture, mixed the way the game does it: each
// texture at its own scale, the layers weighed by their heights, and the shading
// painted on the corners of the ground. The rules are those of wow.export's
// adt.fragment.shader, which needs a graphics card window that isn't there here.
// Used by headless-map.js.

const BLPFile = require('./src/js/casc/blp');
const PNGWriter = require('./src/js/png-writer');
const ADTLoader = require('./src/js/3D/loaders/ADTLoader');

const CHUNKS = 16;
const REPEATS = 8;               // of a texture along a chunk, at scale 1
const ALPHA = 64;                // points of a layer's mask along a chunk

// A texture at the size where one of its pixels is about one of the picture's
function readTexture(blp, pixelsPerRepeat) {
	let level = 0;
	while (level + 1 < blp.mapCount && (blp.width >> level) > pixelsPerRepeat)
		level++;
	const pixels = blp.toUInt8Array(level, 0b1111);
	return { pixels, width: blp.scaledWidth, height: blp.scaledHeight };
}

function sample(tex, u, v, out) {
	const x = u * tex.width - 0.5, y = v * tex.height - 0.5;
	const x0 = Math.floor(x), y0 = Math.floor(y), fx = x - x0, fy = y - y0;
	const w = tex.width, h = tex.height, wrap = (n, size) => ((n % size) + size) % size;
	const ax = wrap(x0, w), bx = wrap(x0 + 1, w), ay = wrap(y0, h) * w, by = wrap(y0 + 1, h) * w;
	const p = tex.pixels, a = (ay + ax) * 4, b = (ay + bx) * 4, c = (by + ax) * 4, d = (by + bx) * 4;
	const wa = (1 - fx) * (1 - fy), wb = fx * (1 - fy), wc = (1 - fx) * fy, wd = fx * fy;
	for (let i = 0; i < 4; i++)
		out[i] = p[a + i] * wa + p[b + i] * wb + p[c + i] * wc + p[d + i] * wd;
}

function sampleMask(mask, u, v) {
	const x = Math.min(Math.max(u * ALPHA - 0.5, 0), ALPHA - 1), y = Math.min(Math.max(v * ALPHA - 0.5, 0), ALPHA - 1);
	const x0 = Math.floor(x), y0 = Math.floor(y), x1 = Math.min(x0 + 1, ALPHA - 1), y1 = Math.min(y0 + 1, ALPHA - 1);
	const fx = x - x0, fy = y - y0;
	return ((mask[y0 * ALPHA + x0] * (1 - fx) + mask[y0 * ALPHA + x1] * fx) * (1 - fy) + (mask[y1 * ALPHA + x0] * (1 - fx) + mask[y1 * ALPHA + x1] * fx) * fy) / 255;
}

// The shading at a point of a chunk, from its 9 by 9 outer corners. The file
// holds blue first, and 127 leaves a colour as it is.
function shadingAt(shading, u, v, out) {
	const x = Math.min(u * 8, 7.999), y = Math.min(v * 8, 7.999), x0 = Math.floor(x), y0 = Math.floor(y), fx = x - x0, fy = y - y0;
	const a = shading[y0 * 17 + x0], b = shading[y0 * 17 + x0 + 1], c = shading[(y0 + 1) * 17 + x0], d = shading[(y0 + 1) * 17 + x0 + 1];
	const mix = key => ((a[key] * (1 - fx) + b[key] * fx) * (1 - fy) + (c[key] * (1 - fx) + d[key] * fx) * fy) / 127.5;
	out[0] = mix('b');
	out[1] = mix('g');
	out[2] = mix('r');
}

async function bakeGround(casc, wdt, entry, size, file) {
	const root = new ADTLoader(await casc.getFile(entry.rootADT));
	root.loadRoot();
	const adt = new ADTLoader(await casc.getFile(entry.tex0ADT));
	adt.loadTex(wdt);

	const diffuse = adt.diffuseTextureFileDataIDs ?? [], heights = adt.heightTextureFileDataIDs ?? [];
	const chunkSize = size / CHUNKS;
	const materials = [];
	const files = new Map();
	const read = async (id, scale) => {
		if (!id)
			return null;
		if (!files.has(id))
			files.set(id, new BLPFile(await casc.getFile(id)));
		return readTexture(files.get(id), chunkSize / REPEATS * scale);
	};
	for (let i = 0; i < diffuse.length; i++) {
		const params = adt.texParams?.[i];
		const scale = params ? 2 ** ((params.flags & 0xF0) >> 4) : 1;
		const used = params && (params.height !== 0 || params.offset !== 1);
		materials.push({
			scale,
			height: used ? params.height : 0,
			offset: used ? params.offset : 1,
			look: await read(diffuse[i], scale),
			relief: await read(heights[i] || diffuse[i], scale),
		});
	}

	const png = new PNGWriter(size, size);
	const out = png.getPixelData();
	const texel = [0, 0, 0, 0], shade = [1, 1, 1], colours = Array.from({ length: 8 }, () => [0, 0, 0]);
	const share = new Float64Array(8);
	for (let row = 0; row < CHUNKS; row++) {
		for (let column = 0; column < CHUNKS; column++) {
			const chunk = adt.texChunks[row * CHUNKS + column];
			const layers = (chunk?.layers ?? []).slice(0, 8);
			const shading = root.chunks[row * CHUNKS + column]?.vertexShading;
			for (let py = 0; py < chunkSize; py++) {
				const v = (py + 0.5) / chunkSize;
				let to = ((row * chunkSize + py) * size + column * chunkSize) * 4;
				for (let px = 0; px < chunkSize; px++, to += 4) {
					const u = (px + 0.5) / chunkSize;
					let others = 0;
					for (let i = 1; i < layers.length; i++) {
						share[i] = chunk.alphaLayers?.[i] ? sampleMask(chunk.alphaLayers[i], u, v) : 0;
						others += share[i];
					}
					share[0] = 1 - Math.min(others, 1);
					let most = 0;
					for (let i = 0; i < layers.length; i++) {
						const material = materials[layers[i].textureId];
						if (share[i] <= 0 || !material?.look) {
							share[i] = 0;
							continue;
						}
						// Across chunks, for a texture larger than one
						const s = (column + u) * REPEATS / material.scale, t = (row + v) * REPEATS / material.scale;
						if (material.height !== 0) {
							sample(material.relief, s, t, texel);
							share[i] *= texel[3] / 255 * material.height + material.offset;
						} else {
							share[i] *= material.offset;
						}
						sample(material.look, s, t, texel);
						colours[i][0] = texel[0];
						colours[i][1] = texel[1];
						colours[i][2] = texel[2];
						most = Math.max(most, share[i]);
					}
					let sum = 0;
					for (let i = 0; i < layers.length; i++) {
						share[i] *= 1 - Math.min(Math.max(most - share[i], 0), 1);
						sum += share[i];
					}
					if (shading)
						shadingAt(shading, u, v, shade);
					else
						shade.fill(1);
					for (let c = 0; c < 3; c++) {
						let value = 0;
						for (let i = 0; i < layers.length; i++)
							value += colours[i][c] * share[i];
						out[to + c] = sum > 0 ? Math.min(255, value / sum * shade[c]) : 0;
					}
					out[to + 3] = 255;
				}
			}
		}
	}
	await png.write(file);
}

module.exports = { bakeGround };
