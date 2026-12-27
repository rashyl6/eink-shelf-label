// The page's own code: picture data against the Python sender's, signed messages against the Python sender. usage: node web_test.mjs
import fs from 'node:fs'; import {execFileSync} from 'node:child_process'; import vm from 'node:vm';
const root = new URL('..', import.meta.url).pathname;
const js = fs.readFileSync(root + 'web/index.html', 'utf8').match(/<script>([\s\S]*)<\/script>/)[1];
const x = vm.runInNewContext(js + ';({reduce,planes,Label,cat,le,unhex})', {crypto, TextEncoder, setTimeout, clearTimeout, console});
const py = c => execFileSync('python3', ['-c', `import sys;sys.path.insert(0,'${root}sender');import esl_send as S,hashlib,struct\n${c}`], {maxBuffer: 1e8});
const rgba = py(`from PIL import Image;sys.stdout.buffer.write(Image.open('${root}../4-first-picture/panel/picture.png').convert('RGBA').tobytes())`);
const want = fs.readFileSync(root + '../4-first-picture/panel/planes.bin');
if (Buffer.compare(Buffer.from(x.planes(x.reduce(rgba, false))), want)) throw Error('picture data differ');
console.log('ok   picture data as in 4-first-picture');
const key = 'ab'.repeat(32), nonce = Uint8Array.from({length: 16}, (_, i) => i);
const l = new x.Label(null, x.unhex(key)); l.nonce = nonce;
const a = Buffer.from(await l.signed(x.cat(x.le(0x10, 1), x.le(1, 1), x.le(21120, 4)))).toString('hex');
const b = py(`l=S.Label(type('L',(),{'queue':None}),bytes.fromhex('${key}'));l.nonce=bytes(range(16));print(l.signed(struct.pack('<BBI',0x10,1,21120)).hex())`).toString().trim();
if (a !== b) throw Error(a + ' ' + b);
console.log('ok   signed message as from the Python sender');
