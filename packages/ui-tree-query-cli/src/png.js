'use strict';

const zlib = require('zlib');

/**
 * Decodes an 8- or 16-bit RGB/RGBA PNG (what both platforms' screenshots produce) into 8-bit RGBA.
 * Returns { width, height, rgba: Buffer } or throws on anything else.
 */
function decodePng(png) {
  if (!Buffer.isBuffer(png) || png.length < 33 || png.toString('latin1', 1, 4) !== 'PNG') throw new Error('not a PNG');
  const width = png.readUInt32BE(16);
  const height = png.readUInt32BE(20);
  const bps = png[24] / 8;
  const channels = png[25] === 6 ? 4 : png[25] === 2 ? 3 : 0;
  if ((bps !== 1 && bps !== 2) || !channels || png[28] !== 0) throw new Error(`unsupported PNG (bit depth ${png[24]}, colour type ${png[25]}, interlace ${png[28]})`);
  if (!width || !height || width * height > 64e6) throw new Error('PNG too large');
  const idat = [];
  for (let i = 8; i + 8 <= png.length;) {
    const len = png.readUInt32BE(i);
    if (png.toString('latin1', i + 4, i + 8) === 'IDAT') idat.push(png.subarray(i + 8, i + 8 + len));
    i += 12 + len;
  }
  const raw = zlib.inflateSync(Buffer.concat(idat));
  const bpp = channels * bps;
  const stride = width * bpp;
  if (raw.length < height * (stride + 1)) throw new Error('truncated PNG');
  const prev = Buffer.alloc(stride);
  const row = Buffer.alloc(stride);
  const rgba = Buffer.alloc(width * height * 4);
  for (let y = 0; y < height; y++) {
    const off = y * (stride + 1);
    const filter = raw[off];
    for (let x = 0; x < stride; x++) {
      const a = x >= bpp ? row[x - bpp] : 0;
      const b = prev[x];
      const c = x >= bpp ? prev[x - bpp] : 0;
      let v = raw[off + 1 + x];
      if (filter === 1) v += a;
      else if (filter === 2) v += b;
      else if (filter === 3) v += (a + b) >> 1;
      else if (filter === 4) {
        const pa = Math.abs(b - c), pb = Math.abs(a - c), pc = Math.abs(a + b - 2 * c);
        v += pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
      }
      row[x] = v & 0xff;
    }
    for (let x = 0; x < width; x++) {
      const s = x * bpp;
      const d = (y * width + x) * 4;
      // 16-bit samples: the high byte is the 8-bit value.
      rgba[d] = row[s];
      rgba[d + 1] = row[s + bps];
      rgba[d + 2] = row[s + 2 * bps];
      rgba[d + 3] = channels === 4 ? row[s + 3 * bps] : 255;
    }
    row.copy(prev);
  }
  return { width, height, rgba };
}

/** #RRGGBBAA of the pixel at (x, y), clamped to the image. */
function pixelAt(img, x, y) {
  const px = Math.min(img.width - 1, Math.max(0, Math.floor(x)));
  const py = Math.min(img.height - 1, Math.max(0, Math.floor(y)));
  const i = (py * img.width + px) * 4;
  return '#' + [0, 1, 2, 3].map((k) => img.rgba[i + k].toString(16).padStart(2, '0')).join('').toUpperCase();
}

/** Share of pixels that are not near-black; a blank frame is close to 0. */
function inkShare(img) {
  let ink = 0;
  for (let i = 0; i < img.rgba.length; i += 4) if (img.rgba[i] > 16 || img.rgba[i + 1] > 16 || img.rgba[i + 2] > 16) ink++;
  return ink / (img.width * img.height);
}

module.exports = { decodePng, pixelAt, inkShare };
