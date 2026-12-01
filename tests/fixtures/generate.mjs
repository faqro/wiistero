// Generates golden fixtures from the real Trystero 0.27.0 packages (pinned in tests/interop/package.json).
// Usage (from tests/interop): node ../fixtures/generate.mjs
import { writeFileSync, mkdirSync, readFileSync } from 'node:fs'
import { createRequire } from 'node:module'
import { fileURLToPath, pathToFileURL } from 'node:url'
import path from 'node:path'

const here = path.dirname(fileURLToPath(import.meta.url))
const coreDist = path.resolve(here, '../interop/node_modules/@trystero-p2p/core/dist')
const nostrDist = path.resolve(here, '../interop/node_modules/@trystero-p2p/nostr/dist')
const mqttDist = path.resolve(here, '../interop/node_modules/@trystero-p2p/mqtt/dist')
const imp = f => import(pathToFileURL(f).href)

const crypto_ = await imp(path.join(coreDist, 'crypto.mjs'))
const utils = await imp(path.join(coreDist, 'utils.mjs'))
const identity = await imp(path.join(coreDist, 'identity.mjs'))
const wire = await imp(path.join(coreDist, 'action-wire.mjs'))
const peerMod = await imp(path.join(coreDist, 'peer.mjs'))
const nostrProto = await imp(path.join(nostrDist, 'protocol.mjs'))
const nostrIdx = await imp(path.join(nostrDist, 'index.mjs'))
const mqttIdx = await imp(path.join(mqttDist, 'index.mjs'))
const core = JSON.parse(readFileSync(path.join(coreDist, '../package.json'), 'utf8'))
if (core.version !== '0.27.0') throw new Error('expected @trystero-p2p/core 0.27.0, got ' + core.version)

const hex = u8 => Buffer.from(u8).toString('hex')
const out = { source: { package: '@trystero-p2p/core', version: core.version } }

// --- topics
const topicCases = [
  ['my-game', 'room-1', 'abcdefghij0123456789'],
  ['glimmerdeep-roguelike-v1', 'gd-AB12', 'ZZZZZZZZZZZZZZZZZZZZ'],
  ['Ünï"cøde\\app', 'room "quoted" \u00e9\u4e2d\u6587\u{1F600}\n\t', 'q1w2e3r4t5y6u7i8o9p0']
]
out.topics = []
for (const [appId, roomId, peerId] of topicCases) {
  const rootPlain = utils.topicPath('Trystero', appId, roomId)
  out.topics.push({
    appId, roomId, peerId, rootPlain,
    root: await crypto_.hashTopic(rootPlain),
    peer: await crypto_.hashTopic(utils.topicPath(rootPlain, peerId))
  })
}

// --- signaling encryption (ciphertext made by JS; C++ must decrypt)
out.encryption = []
for (const [password, appId, roomId] of [['', 'my-game', 'room-1'], ['hunter2 \u00fc', 'my-game', 'room-2']]) {
  const key = crypto_.genKey(password, appId, roomId)
  for (const [type, peerId, offerId, plaintext] of [
    ['offer', 'abcdefghij0123456789', 'off_1-2.3', 'v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\na=fingerprint:sha-256 AA:BB\r\n'],
    ['candidate', 'abcdefghij0123456789', 'x', '{"candidate":"candidate:1 1 UDP 1 1.2.3.4 5 typ host","sdpMid":"0","sdpMLineIndex":0}']
  ]) {
    const aad = `${type}|${peerId}|${offerId}`
    out.encryption.push({ password, appId, roomId, type, peerId, offerId, aad, plaintext, ciphertext: await crypto_.encrypt(key, plaintext, aad) })
  }
}

// --- identity
const kp = await crypto.subtle.generateKey({ name: 'ECDSA', namedCurve: 'P-256' }, true, ['sign', 'verify'])
const jwk = await crypto.subtle.exportKey('jwk', kp.privateKey)
const rec = await identity.getVerifiedPubKeyRecord({ crv: 'P-256', kty: 'EC', x: jwk.x, y: jwk.y })
const userKey = await identity.importUserIdentity({ d: jwk.d, x: jwk.x, y: jwk.y })
const payload = new TextEncoder().encode('hello identity')
const sig = await crypto_.ecdsaSign(kp.privateKey, payload)
out.identity = {
  d: jwk.d, x: jwk.x, y: jwk.y,
  compactPub: rec.compactPub, peerId: rec.peerId, userId: rec.userId,
  exportedKey: identity.exportUserIdentity(userKey),
  payloadHex: hex(payload), signatureHex: hex(sig)
}

// --- relay selection (Nostr shuffles the default list by appId hash)
out.relaySelection = ['my-game', 'glimmerdeep-roguelike-v1', 'glimmerdeep-phonepad-v1', 'Ünï'].map(appId => ({
  appId,
  hash32: utils.strToNum(appId),
  relays: utils.shuffle(nostrIdx.defaultRelayUrls, utils.strToNum(appId)).slice(0, 5)
}))
out.defaults = { nostr: nostrIdx.defaultRelayUrls, mqtt: mqttIdx.defaultRelayUrls, ice: peerMod.defaultIceServers }

// --- nostr protocol
out.nostr = {
  kinds: ['topicA', 'abc', 'x'.repeat(40), 'Zm9v'].map(t => ({ topic: t, kind: nostrProto.topicToKind(t) })),
  idPreimage: JSON.stringify([0, '0'.repeat(64), 1700000000, 25000, [['x', 'topic']], '{"peerId":"abc","nonce":"q\\"x"}'])
}
{
  // BIP-340 signatures from @noble/secp256k1, verified by the C++ implementation.
  const { schnorr } = await imp(path.resolve(here, '../interop/node_modules/@noble/secp256k1/index.js'))
  const { secretKey, publicKey } = schnorr.keygen()
  const msg = new Uint8Array(await crypto.subtle.digest('SHA-256', new TextEncoder().encode('nostr event id')))
  const s = await schnorr.signAsync(msg, secretKey)
  out.nostr.schnorr = { pub: hex(publicKey), msg: hex(msg), sig: hex(s) }
}

// --- action frames (v3). Capture what the real wire manager emits.
const frames = []
const mkWire = (maxBulk, onFrame) => {
  const transport = {
    isOpen: true, bufferedAmount: 0, maxBulkFrameBytes: maxBulk,
    sendFrame: bytes => onFrame(new Uint8Array(bytes)),
    waitForDrain: () => true, close() {}
  }
  const mgr = wire.createActionWireManager({
    resolveTransport: () => transport,
    getPeerIds: () => ['peer'],
    canReceiveFromPeer: () => true,
    onPeerError: (id, e) => { throw e }
  })
  return mgr
}
out.frames = []
const record = async (name, maxBulk, data, metadata, accept = false) => {
  const captured = []
  let mgr
  mgr = mkWire(maxBulk, f => {
    captured.push(hex(f))
    if (accept && (f[1] & 15) === 1) {
      const id = new DataView(f.buffer, f.byteOffset).getUint32(36)
      const ack = new Uint8Array(6); ack[0] = 3; ack[1] = 3; new DataView(ack.buffer).setUint32(2, id)
      queueMicrotask(() => mgr.handleData('peer', ack.buffer))
    }
  })
  const action = mgr.makeWireAction('chat')
  await action.send(data, 'peer', metadata)
  if (accept) await new Promise(r => setTimeout(r, 50))
  const kind = typeof data === 'string' ? 'text' : (data instanceof Uint8Array ? 'binary' : 'json')
  out.frames.push({
    name, type: 'chat', kind, maxBulk,
    data: kind === 'text' ? data : kind === 'json' ? data : hex(data),
    metadata: metadata ?? null, frames: captured
  })
}
await record('inline-text', 16384, 'hello wii')
await record('inline-json-meta', 16384, { a: 1, b: [true, null, 'x'], s: '\u00e9' }, { m: 'meta' })
await record('inline-binary', 16384, new Uint8Array([0, 1, 2, 250, 251, 252]))
await record('inline-empty-text', 16384, '')
const big = new Uint8Array(40000).map((_, i) => (i * 31 + 7) & 255)
await record('bulk-16k-chunks', 16384, big, undefined, true)
await record('bulk-64k-chunks', 65536, big, { tag: 'big' }, true)

mkdirSync(path.join(here, 'generated'), { recursive: true })
writeFileSync(path.join(here, 'generated', 'trystero-0.27.0.json'), JSON.stringify(out, null, 1))
console.log('wrote fixtures:', Object.keys(out).join(', '))
