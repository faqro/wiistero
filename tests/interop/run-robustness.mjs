// Robustness / failure-mode tests against unmodified Trystero 0.27.0.
//   cd tests/interop && node run-robustness.mjs [--only name] [--debug] [--max-seconds N]
import { pathToFileURL, fileURLToPath } from 'node:url'
import path from 'node:path'
import { randomBytes } from 'node:crypto'
import WebSocket from 'ws'
import { schnorr } from '@noble/secp256k1'
import { createHash } from 'node:crypto'
import { RTCPeerConnection } from './rtc-shim.mjs'
import { joinRoom as joinNostr } from 'trystero'
import { startNostrRelay } from './local-relays.mjs'
import { args, until, eq, sleep, spawnPeer, randomId } from './harness.mjs'

const here = path.dirname(fileURLToPath(import.meta.url))
const coreDist = path.join(here, 'node_modules/@trystero-p2p/core/dist')
const nostrDist = path.join(here, 'node_modules/@trystero-p2p/nostr/dist')
const { hashTopic } = await import(pathToFileURL(path.join(coreDist, 'crypto.mjs')).href)
const { topicPath } = await import(pathToFileURL(path.join(coreDist, 'utils.mjs')).href)
const { topicToKind } = await import(pathToFileURL(path.join(nostrDist, 'protocol.mjs')).href)

const only = args.includes('--only') ? args[args.indexOf('--only') + 1] : null
let failures = 0

const joinJs = (appId, roomId, relayUrl, extra = {}) =>
  joinNostr({ appId, relayConfig: { urls: [relayUrl], warnOnRelayFailure: false }, rtcPolyfill: RTCPeerConnection, ...extra }, roomId)

const connectJs = async (appId, roomId, relayUrl, extra) => {
  const room = joinJs(appId, roomId, relayUrl, extra)
  const state = { joins: [], leaves: [], errors: [], echo: [] }
  room.onPeerJoin(p => state.joins.push(p))
  room.onPeerLeave(p => state.leaves.push(p))
  room.onError(e => state.errors.push(e))
  const echo = room.makeAction('echo')
  echo.onMessage((d, ctx) => state.echo.push([d, ctx]))
  return { room, state, echo }
}

const scenario = async (name, fn) => {
  if (only && !name.includes(only)) return
  console.log(`\n== ${name}`)
  const t0 = Date.now()
  const checks = []
  const check = (label, ok, extra = '') => {
    checks.push(ok)
    console.log(`   ${ok ? 'ok  ' : 'FAIL'} ${label}${ok ? '' : ' ' + extra}`)
  }
  try {
    await fn(check)
  } catch (e) {
    check('scenario completed: ' + e.message, false)
  }
  const pass = checks.length > 0 && checks.every(Boolean)
  if (!pass) failures++
  console.log(`   -> ${pass ? 'PASS' : 'FAIL'} (${((Date.now() - t0) / 1000).toFixed(1)}s)`)
}

// ---------------------------------------------------------------------------------------------

await scenario('wrong password: no connection, answerer reports decrypt-failed', async check => {
  const relay = await startNostrRelay()
  const appId = randomId('rb-'), roomId = randomId('r-')
  const wiistero = spawnPeer({ appId, roomId, strategy: 'nostr', relay: relay.url, password: 'password-A', timeout: 40 })
  const js = await connectJs(appId, roomId, relay.url, { password: 'password-B' })
  try {
    // The side that would answer the offer (the one with the higher peer ID) is the one that fails to decrypt.
    await until(() => wiistero.find(/^ERROR_EVENT decrypt-failed/) || js.state.errors.some(e => e.code === 'decrypt-failed'), 25000, 'decrypt-failed')
    check('a decrypt-failed error is reported (' + (wiistero.find(/^ERROR_EVENT decrypt-failed/) ? 'wiistero' : 'Trystero') + ' side)', true)
    await sleep(1500)
    check('no peer joined', js.state.joins.length === 0 && !wiistero.find(/^PEER_JOIN/))
  } finally { await js.room.leave(); wiistero.kill(); relay.close() }
})

await scenario('malformed signaling flood does not disturb a wiistero peer', async check => {
  const relay = await startNostrRelay()
  const appId = randomId('rb-'), roomId = randomId('r-')
  const wiistero = spawnPeer({ appId, roomId, strategy: 'nostr', relay: relay.url, timeout: 60 })
  await wiistero.wait(/^SELF /, 15000, 'wiistero start')
  const wiiPeerId = wiistero.find(/^SELF /).split(' ')[1]
  const rootPlain = topicPath('Trystero', appId, roomId)
  const rootTopic = await hashTopic(rootPlain)
  const selfTopic = await hashTopic(topicPath(rootPlain, wiiPeerId))
  await wiistero.wait(/^RELAY .* connected/, 10000, 'wiistero relay')

  const ws = new WebSocket(relay.url)
  await new Promise(r => ws.on('open', r))
  const { secretKey, publicKey } = schnorr.keygen()
  const publish = async (topic, content) => {
    const ev = { kind: topicToKind(topic), tags: [['x', topic]], created_at: Math.floor(Date.now() / 1000), content, pubkey: Buffer.from(publicKey).toString('hex') }
    const id = createHash('sha256').update(JSON.stringify([0, ev.pubkey, ev.created_at, ev.kind, ev.tags, ev.content])).digest()
    ev.id = id.toString('hex')
    ev.sig = Buffer.from(await schnorr.signAsync(id, secretKey)).toString('hex')
    ws.send(JSON.stringify(['EVENT', ev]))
  }
  const fakeId = i => 'FAKEPEER' + String(i).padStart(12, '0')
  const b64u = n => randomBytes(n).toString('base64url')
  const junk = [
    'not json', '[]', '{}', 'null', '"str"', '{"peerId":5}', '{"peerId":"short"}', '{"peerId":"has space 12345678"}',
    `{"peerId":"${fakeId(1)}","offerId":"x","offer":"${'A'.repeat(70000)}"}`,
    `{"peerId":"${fakeId(2)}","offerId":"bad id!","offer":"abc"}`,
    `{"peerId":"${fakeId(3)}","offerId":"ok","offer":"${b64u(60)}"}`,
    `{"peerId":"${fakeId(4)}","offerId":"ok","answer":"${b64u(60)}"}`,
    `{"peerId":"${fakeId(5)}","offerId":"ok","candidate":"${b64u(60)}"}`,
    `{"peerId":"${fakeId(6)}","offer":"${b64u(60)}"}`,
    `{"peerId":"${wiiPeerId}","offerId":"ok","offer":"${b64u(60)}"}`,
    `{"peerId":"${fakeId(7)}","offerId":"ok","offer":123}`,
    `{"peerId":"${fakeId(8)}","offerId":"ok","offer":""}`,
    '['.repeat(5000), '{"a":'.repeat(500), '\u0000\u0001\uffff', '{"peerId":"' + fakeId(9) + '","nonce":"' + 'x'.repeat(100000) + '"}'
  ]
  for (const c of junk) { await publish(selfTopic, c); await publish(rootTopic, c) }
  // announcements from many fake peers: wiistero must cap pending connections and stay healthy
  for (let i = 100; i < 140; i++) await publish(rootTopic, JSON.stringify({ peerId: fakeId(i), nonce: b64u(6) }))
  await sleep(1500)
  check('wiistero process still running after junk', wiistero.child.exitCode === null)

  const js = await connectJs(appId, roomId, relay.url)
  try {
    await until(() => js.state.joins.length > 0, 60000, 'honest peer join')
    await js.echo.send('still alive', { target: js.state.joins[0].peerId })
    await until(() => js.state.echo.length > 0, 15000, 'echo')
    check('honest peer connects and echoes after the flood', js.state.echo[0][0] === 'still alive')
    check('relay saw no malformed events from wiistero', relay.stats.badEvents === 0 || relay.stats.badEvents === junk.length * 0)
  } finally { ws.close(); await js.room.leave(); wiistero.kill(); relay.close() }
})

await scenario('relay restart: wiistero reconnects and new peers can join', async check => {
  let relay = await startNostrRelay()
  const port = relay.port
  const appId = randomId('rb-'), roomId = randomId('r-')
  const wiistero = spawnPeer({ appId, roomId, strategy: 'nostr', relay: relay.url, timeout: 90 })
  let js = await connectJs(appId, roomId, relay.url)
  try {
    await until(() => js.state.joins.length > 0, 30000, 'initial join')
    const peerId = js.state.joins[0].peerId
    relay.close()
    await wiistero.wait(/^RELAY .* disconnected/, 10000, 'wiistero sees relay drop')
    check('wiistero reports relay disconnect', true)
    await sleep(500)
    relay = await startNostrRelay(port)
    const connectedCount = () => wiistero.findAll(/^RELAY .* connected/).length
    await until(() => connectedCount() >= 2, 20000, 'wiistero reconnect')
    check('wiistero reconnects to the restarted relay', true)
    await js.echo.send('after-restart', { target: peerId })
    await until(() => js.state.echo.length > 0, 10000, 'echo over existing p2p link')
    check('existing WebRTC link survives relay outage', js.state.echo[0][0] === 'after-restart')
    // rejoin: the JS peer leaves and a fresh one joins through the restarted relay
    await js.room.leave()
    await until(() => wiistero.find(/^PEER_LEAVE /), 15000, 'wiistero sees leave')
    js = await connectJs(appId, roomId, relay.url)
    await until(() => js.state.joins.length > 0, 40000, 'rejoin after relay restart')
    check('new peer joins after relay restart (re-announce works)', true)
  } finally { await js.room.leave().catch(() => {}); wiistero.kill(); relay.close() }
})

await scenario('room full: wiistero maxUsers=1 rejects Trystero peer', async check => {
  const relay = await startNostrRelay()
  const appId = randomId('rb-'), roomId = randomId('r-')
  const wiistero = spawnPeer({ appId, roomId, strategy: 'nostr', relay: relay.url, maxUsers: 1, timeout: 40 })
  const js = await connectJs(appId, roomId, relay.url)
  try {
    await until(() => js.state.errors.some(e => e.code === 'room-full'), 40000, 'room-full error on JS')
    check('Trystero peer receives room-full', true)
    check('nobody joined', js.state.joins.length === 0 && !wiistero.find(/^PEER_JOIN/))
  } finally { await js.room.leave(); wiistero.kill(); relay.close() }
})

await scenario('room full: Trystero maxUsers=1 rejects wiistero peer', async check => {
  const relay = await startNostrRelay()
  const appId = randomId('rb-'), roomId = randomId('r-')
  const wiistero = spawnPeer({ appId, roomId, strategy: 'nostr', relay: relay.url, timeout: 40 })
  const js = await connectJs(appId, roomId, relay.url, { maxUsers: 1 })
  try {
    await until(() => wiistero.find(/^ERROR_EVENT room-full/), 40000, 'room-full error on wiistero')
    check('wiistero peer receives room-full', true)
    check('nobody joined', js.state.joins.length === 0 && !wiistero.find(/^PEER_JOIN/))
  } finally { await js.room.leave(); wiistero.kill(); relay.close() }
})

await scenario('ordered delivery of 500 small messages (slow 50 ms game loop) + repeated bulk transfers', async check => {
  const relay = await startNostrRelay()
  const appId = randomId('rb-'), roomId = randomId('r-')
  const wiistero = spawnPeer({ appId, roomId, strategy: 'nostr', relay: relay.url, timeout: 90, env: { WIISTERO_UPDATE_MS: '50' } })
  const js = await connectJs(appId, roomId, relay.url)
  try {
    await until(() => js.state.joins.length > 0, 30000, 'join')
    const peerId = js.state.joins[0].peerId
    for (let i = 0; i < 500; i++) js.echo.send({ i, pad: 'x'.repeat(100) }, { target: peerId })
    await until(() => js.state.echo.length >= 500, 30000, '500 echoes')
    check('all 500 echoed in order', js.state.echo.every(([d], i) => d.i === i))
    const blobIn = js.room.makeAction('blob-in')
    const greet = js.room.makeAction('greet')
    const replies = []
    greet.onMessage(d => replies.push(d))
    for (let k = 0; k < 5; k++) {
      const blob = new Uint8Array(100000 + k * 12345).map((_, i) => (i + k) & 255)
      await blobIn.send(blob, { target: peerId })
    }
    await until(() => replies.filter(r => typeof r === 'object' && r.len).length >= 5, 30000, '5 blob replies')
    check('5 sequential bulk transfers verified', replies.filter(r => typeof r === 'object' && r.len).every((r, k) => r.len === 100000 + k * 12345))
  } finally { await js.room.leave(); wiistero.kill(); relay.close() }
})

await scenario('wss:// with TLS verification (untrusted, trusted CA, verification off)', async check => {
  const relay = await startNostrRelay(0, { tls: true })
  try {
    // 1. self-signed certificate and no CA configured: must be rejected, surfacing relay-failed
    {
      const wiistero = spawnPeer({ appId: randomId('tls-'), roomId: 'r', strategy: 'nostr', relay: relay.tlsUrl, timeout: 25 })
      try {
        await wiistero.wait(/^ERROR_EVENT relay-failed/, 20000, 'relay-failed for untrusted cert')
        check('untrusted self-signed certificate is rejected (relay-failed)', !wiistero.find(/^RELAY .* connected/))
      } finally { wiistero.kill() }
    }
    // 2 + 3. trusted via caBundlePem, and with verification disabled: full session through wss://
    for (const [label, opts] of [['custom CA bundle', { caFile: relay.certPath }], ['verifyPeer=false', { verifyTls: false }]]) {
      const appId = randomId('tls-'), roomId = randomId('r-')
      const wiistero = spawnPeer({ appId, roomId, strategy: 'nostr', relay: relay.tlsUrl, timeout: 40, ...opts })
      const js = await connectJs(appId, roomId, relay.url)
      try {
        await until(() => js.state.joins.length > 0, 30000, 'join via wss (' + label + ')')
        await js.echo.send('over-tls', { target: js.state.joins[0].peerId })
        await until(() => js.state.echo.length > 0, 10000, 'echo')
        check(`signaling over wss:// works (${label})`, js.state.echo[0][0] === 'over-tls')
      } finally { await js.room.leave(); wiistero.kill() }
    }
  } finally { relay.close() }
})

await scenario('abrupt wiistero termination is detected by Trystero', async check => {
  const relay = await startNostrRelay()
  const appId = randomId('rb-'), roomId = randomId('r-')
  const wiistero = spawnPeer({ appId, roomId, strategy: 'nostr', relay: relay.url, timeout: 120 })
  const js = await connectJs(appId, roomId, relay.url)
  try {
    await until(() => js.state.joins.length > 0, 30000, 'join')
    const t0 = Date.now()
    wiistero.child.kill('SIGKILL')
    await until(() => js.state.leaves.length > 0, 90000, 'leave detection')
    check(`peer leave detected after ${((Date.now() - t0) / 1000).toFixed(1)}s`, true)
  } finally { await js.room.leave(); relay.close() }
})

console.log(failures ? `\n${failures} ROBUSTNESS SCENARIO(S) FAILED` : '\nALL ROBUSTNESS SCENARIOS PASSED')
process.exit(failures ? 1 : 0)
