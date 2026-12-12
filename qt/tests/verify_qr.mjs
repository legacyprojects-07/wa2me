// Independent decode of a synthetic QR matrix produced by test_qr_cpp98.
import fs from 'node:fs';
import { createRequire } from 'node:module';
const root = process.env.QR_DECODER_DIR;
if (!root) throw new Error('QR_DECODER_DIR must point at a jsqr installation directory');
const jsQR = createRequire(`${root}/package.json`)('jsqr');
const [payload, sizeText, ...rows] = fs.readFileSync(process.argv[2], 'utf8').trim().split('\n');
const n = Number(sizeText), scale = 4, border = 4, width = (n + 2 * border) * scale;
const rgba = new Uint8ClampedArray(width * width * 4).fill(255);
for (let y = 0; y < n; y++) for (let x = 0; x < n; x++) if (rows[y][x] === '1')
  for (let dy = 0; dy < scale; dy++) for (let dx = 0; dx < scale; dx++) {
    const pos = (((y + border) * scale + dy) * width + (x + border) * scale + dx) * 4;
    rgba[pos] = rgba[pos+1] = rgba[pos+2] = 0;
  }
const decoded = jsQR(rgba, width, width);
if (!decoded || decoded.data !== payload) throw new Error('QR payload did not decode');
console.log('Independent QR decoder: PASS');
