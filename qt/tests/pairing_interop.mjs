// Generate Baileys pairing fixture, or verify the C++ signed reply.
import fs from 'node:fs';
import { createHmac, randomBytes } from 'node:crypto';
import { pathToFileURL } from 'node:url';
const dir = process.env.BAILEYS_DIR;
if (!dir) throw new Error('BAILEYS_DIR is required');
const load = p => import(pathToFileURL(`${dir}/${p}`).href);
const { proto } = await load('WAProto/index.js');
const { Curve } = await load('lib/Utils/crypto.js');
const { configureSuccessfulPairing } = await load('lib/Utils/validate-connection.js');
const [,, mode, file, output] = process.argv;
if (mode === 'generate') {
  const identity = Curve.generateKeyPair(), primary = Curve.generateKeyPair(), secret = randomBytes(32);
  const details = proto.ADVDeviceIdentity.encode({rawId: 3, timestamp: 1234, keyIndex: 7}).finish();
  const message = Buffer.concat([Buffer.from([6,0]), details, identity.public]);
  const account = proto.ADVSignedDeviceIdentity.encode({details, accountSignatureKey: primary.public,
    accountSignature: Curve.sign(primary.private, message)}).finish();
  const hmac = createHmac('sha256', secret).update(account).digest();
  const envelope = proto.ADVSignedDeviceIdentityHMAC.encode({details: account, hmac}).finish();
  const iq = {tag:'iq', attrs:{type:'set', id:'test-1'}, content:[{tag:'pair-success', attrs:{}, content:[
    {tag:'device-identity', attrs:{}, content:Buffer.from(envelope)},
    {tag:'device', attrs:{jid:'12345:1@s.whatsapp.net'}}]}]};
  const ref = configureSuccessfulPairing(iq, {advSecretKey:secret.toString('base64'), signedIdentityKey:identity});
  if (ref.reply.content[0].content[0].attrs['key-index'] !== '7') throw new Error('Baileys rejected fixture');
  fs.writeFileSync(file, [identity.private, identity.public, secret, envelope].map(x => Buffer.from(x).toString('hex')).join('\n'));
} else if (mode === 'verify') {
  const [privHex,pubHex,secretHex,envHex] = fs.readFileSync(file,'utf8').trim().split('\n');
  const [accountHex, replyHex] = fs.readFileSync(output,'utf8').trim().split('\n');
  const stored = proto.ADVSignedDeviceIdentity.decode(Buffer.from(accountHex,'hex'));
  const reply = proto.ADVSignedDeviceIdentity.decode(Buffer.from(replyHex,'hex'));
  const envelope = proto.ADVSignedDeviceIdentityHMAC.decode(Buffer.from(envHex,'hex'));
  const orig = proto.ADVSignedDeviceIdentity.decode(envelope.details);
  const equal = (a,b) => Buffer.from(a).equals(Buffer.from(b));
  if (!equal(stored.details, orig.details) || !equal(stored.accountSignatureKey, orig.accountSignatureKey) ||
      !equal(stored.accountSignature, orig.accountSignature) || !equal(reply.deviceSignature, stored.deviceSignature) ||
      (reply.accountSignatureKey && reply.accountSignatureKey.length)) throw new Error('signed identity differs');
  const msg = Buffer.concat([Buffer.from([6,1]), stored.details, Buffer.from(pubHex,'hex'), stored.accountSignatureKey]);
  if (!Curve.verify(Buffer.from(pubHex,'hex'), msg, stored.deviceSignature)) throw new Error('C++ signature not accepted by Baileys');
  console.log('Baileys pairing fixture and C++ device signature: PASS');
} else throw new Error('unknown mode');
