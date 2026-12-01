// Release-style interoperability test: unmodified Trystero 0.27.0 (Node, Google libwebrtc via
// @roamhq/wrtc) against the Wiistero desktop peer, over local Nostr / MQTT relays.
//
//   cd tests/interop && npm install && node run-interop.mjs [--quick] [--strategy nostr|mqtt] [--only name]
//        [--both-directions] [--public] [--debug] [--max-seconds N]
import { RTCPeerConnection } from './rtc-shim.mjs'
import { joinRoom as joinNostr } from 'trystero'
import { joinRoom as joinMqtt } from '@trystero-p2p/mqtt'
import { startNostrRelay, startMqttBroker } from './local-relays.mjs'
import { args, until, eq, spawnPeer } from './harness.mjs'

const quick = args.includes('--quick')
const onlyStrategy = args.includes('--strategy') ? args[args.indexOf('--strategy') + 1] : null
const only = args.includes('--only') ? args[args.indexOf('--only') + 1] : null

const runScenario = async (name, { strategy, trickle, password, isPublic }) => {
  const results = []
  let direction = null
  const check = (label, ok, extra = '') => {
    results.push({ label, ok })
    console.log(`   ${ok ? 'ok  ' : 'FAIL'} ${label}${ok ? '' : ' ' + extra}`)
  }
  // `isPublic` uses each library's built-in default relay/broker lists (this also verifies that
  // Wiistero picks the same default relays as Trystero for a given appId).
  const relay = isPublic ? { url: undefined, stats: { badEvents: 0 }, close() {} }
    : await (strategy === 'nostr' ? startNostrRelay() : startMqttBroker())
  const appId = 'wiistero-interop-' + Math.random().toString(36).slice(2, 8)
  const roomId = 'room-' + Math.random().toString(36).slice(2, 8)
  const wii = spawnPeer({ appId, roomId, strategy, relay: relay.url, trickle, password })
  let room
  try {
    const joinRoom = strategy === 'nostr' ? joinNostr : joinMqtt
    room = joinRoom({
      appId, password: password || undefined, trickleIce: trickle,
      ...(relay.url ? { relayConfig: { urls: [relay.url], warnOnRelayFailure: false } } : {}),
      rtcPolyfill: RTCPeerConnection
    }, roomId)

    const jsErrors = []
    room.onError(e => jsErrors.push(e))
    const events = []
    room.onPeerJoin(p => events.push(['join', p]))
    room.onPeerLeave(p => events.push(['leave', p]))
    room.onUserJoin(u => events.push(['userjoin', u]))
    room.onUserLeave(u => events.push(['userleave', u]))

    const rec = { greet: [], blobOut: [], echo: [] }
    const echo = room.makeAction('echo')
    const greet = room.makeAction('greet')
    const blobIn = room.makeAction('blob-in')
    const blobOut = room.makeAction('blob-out')
    const cmd = room.makeAction('cmd')
    const rpc = room.makeAction('rpc', { kind: 'request' })
    const jsRpc = room.makeAction('js-rpc', { kind: 'request' })
    echo.onMessage((d, ctx) => rec.echo.push([d, ctx]))
    greet.onMessage((d, ctx) => rec.greet.push([d, ctx]))
    blobOut.onMessage((d, ctx) => rec.blobOut.push([d, ctx]))
    jsRpc.onRequest(async (d, ctx) => ({ got: d, via: 'trystero' }))

    const self = await room.getSelf()
    await wii.wait(/^SELF /, 15000, 'wii start')
    const [, wiiPeerId, wiiUserId] = wii.find(/^SELF /).split(' ')

    // ---- discovery + authenticated handshake
    await until(() => events.some(e => e[0] === 'join'), 60000, 'JS peer join')
    await wii.wait(/^PEER_JOIN /, 30000, 'wii peer join')
    const [, jsSeenByWii, jsUserByWii] = wii.find(/^PEER_JOIN /).split(' ')
    const jsJoin = events.find(e => e[0] === 'join')[1]
    const wiiOffered = wiiPeerId < self.peerId
    direction = wiiOffered ? 'wii' : 'trystero'
    console.log(`   direction: ${wiiOffered ? 'Wii offered' : 'Trystero offered'}`)
    check('JS sees Wii peerId derived from its key', jsJoin.peerId === wiiPeerId)
    check('JS sees Wii userId', jsJoin.userId === wiiUserId, `${jsJoin.userId} vs ${wiiUserId}`)
    check('Wii sees JS peerId / userId', jsSeenByWii === self.peerId && jsUserByWii === self.userId)
    check('onUserJoin fired on both sides', events.some(e => e[0] === 'userjoin') && !!wii.find(/^USER_JOIN /))
    check('getPeers lists the Wii peer', Object.keys(room.getPeers()).includes(wiiPeerId))
    check('no error events', jsErrors.length === 0 && !wii.find(/^ERROR_EVENT /), JSON.stringify(jsErrors))

    // ---- wii -> js
    await until(() => rec.greet.length > 0, 10000, 'wii greeting')
    check('Wii -> JS text (greet)', rec.greet[0][0] === 'hello-from-wii' && rec.greet[0][1].peerId === wiiPeerId)

    // ---- js -> wii -> js echo of every payload type, targeted + broadcast
    const text = 'héllo wörld 日本語 \u{1F600}'
    const json = { a: 1, b: [true, null, 'x'], c: { d: 2.5, e: 'é' } }
    const bin = Uint8Array.from({ length: 1000 }, (_, i) => (i * 7 + 3) & 255)
    const cases = [['text', text, undefined], ['json', json, undefined], ['binary', bin, undefined], ['text+metadata', 'meta', { k: 'v', n: [1, 2] }]]
    for (const [label, data, metadata] of cases) {
      const before = rec.echo.length
      await echo.send(data, { target: wiiPeerId, ...(metadata ? { metadata } : {}) })
      await until(() => rec.echo.length > before, 10000, 'echo ' + label)
      const [got, ctx] = rec.echo[before]
      const same = got instanceof Uint8Array ? Buffer.from(got).equals(Buffer.from(data)) : eq(got, data)
      check(`JS -> Wii -> JS echo: ${label}`, same && ctx.peerId === wiiPeerId && (!metadata || eq(ctx.metadata, metadata)))
    }
    const before = rec.echo.length
    await echo.send('broadcast')
    await until(() => rec.echo.length > before, 10000, 'broadcast echo')
    check('JS broadcast reaches Wii', rec.echo[before][0] === 'broadcast')

    // ---- bulk (chunked) transfers both ways
    const big = Uint8Array.from({ length: 300000 }, (_, i) => (i * 31 + 7) & 255)
    const bigSum = big.reduce((a, b) => a + b, 0)
    const g0 = rec.greet.length
    await blobIn.send(big, { target: wiiPeerId })
    await until(() => rec.greet.length > g0, 30000, 'blob reply')
    check('JS -> Wii 300 KB chunked transfer (checksum)', eq(rec.greet[g0][0], { len: big.length, sum: bigSum }), JSON.stringify(rec.greet[g0][0]))
    await cmd.send('blob', { target: wiiPeerId })
    await until(() => rec.blobOut.length > 0, 30000, 'wii blob')
    const wb = rec.blobOut[0][0]
    check('Wii -> JS 200 KB chunked transfer', wb.byteLength === 200000 && wb.every((v, i) => v === ((i * 13 + 5) & 255)))
    await wii.wait(/^SEND_DONE blob/, 10000, 'wii send done')

    // ---- request / response + ping both directions
    const rpcRes = await rpc.request({ ask: 'hi' }, { target: wiiPeerId, timeoutMs: 10000 })
    check('JS request -> Wii response', eq(rpcRes, { echo: { ask: 'hi' }, from: 'wii' }), JSON.stringify(rpcRes))
    await cmd.send('request', { target: wiiPeerId })
    const rq = await wii.wait(/^REQUEST_(OK|FAIL)/, 15000, 'wii request result')
    check('Wii request -> JS response', rq.startsWith('REQUEST_OK') && rq.includes('"via":"trystero"'), rq)
    const rtt = await room.ping(wiiPeerId)
    check('JS ping(Wii)', typeof rtt === 'number' && rtt >= 0)
    await cmd.send('ping', { target: wiiPeerId })
    const pg = await wii.wait(/^PING_(OK|FAIL)/, 10000, 'wii ping')
    check('Wii ping(JS)', pg.startsWith('PING_OK'), pg)

    // ---- disconnect detection both ways
    await cmd.send('leave', { target: wiiPeerId })
    await until(() => events.some(e => e[0] === 'leave'), 15000, 'JS sees Wii leave')
    check('JS detects Wii leaving', events.find(e => e[0] === 'leave')[1].peerId === wiiPeerId)
    check('JS onUserLeave', events.some(e => e[0] === 'userleave'))
    await wii.wait(/^LEFT/, 10000, 'wii left')
  } catch (err) {
    check('scenario completed: ' + err.message, false)
  } finally {
    try { await room?.leave() } catch {}
    wii.kill()
    relay.close()
  }
  const failed = results.filter(r => !r.ok)
  if (relay.stats.badEvents) { console.log(`   FAIL relay rejected ${relay.stats.badEvents} malformed Nostr events`); failed.push({}) }
  return { passed: failed.length === 0, direction }
}

const scenarios = []
for (const strategy of ['nostr', 'mqtt']) {
  if (onlyStrategy && onlyStrategy !== strategy) continue
  scenarios.push([`${strategy} trickle`, { strategy, trickle: true, password: '' }])
  scenarios.push([`${strategy} non-trickle (glimmerdeep config)`, { strategy, trickle: false, password: '' }])
  if (!quick) scenarios.push([`${strategy} password room`, { strategy, trickle: true, password: 'correct horse battery' }])
  if (args.includes('--public')) scenarios.push([`${strategy} PUBLIC relays (defaults)`, { strategy, trickle: false, password: '', isPublic: true }])
}
let ok = true
const bothDirections = args.includes('--both-directions')
for (const [name, cfg] of scenarios) {
  if (only && !name.includes(only)) continue
  console.log(`\n== ${name}`)
  const t0 = Date.now()
  // Peer IDs are random, so the offerer is too (the lower ID offers); with --both-directions keep
  // running until both roles have been exercised and passed.
  const seen = new Set()
  let passed = true
  for (let attempt = 0; attempt < (bothDirections ? 12 : 1); attempt++) {
    const r = await runScenario(name, cfg)
    passed &&= r.passed
    if (r.direction) seen.add(r.direction)
    if (!r.passed || !bothDirections || seen.size === 2) break
  }
  if (bothDirections && seen.size < 2 && passed) { console.log(`   FAIL could not exercise both offer directions (saw: ${[...seen]})`); passed = false }
  console.log(`   -> ${passed ? 'PASS' : 'FAIL'} (${((Date.now() - t0) / 1000).toFixed(1)}s)`)
  ok &&= passed
}
console.log(ok ? '\nALL INTEROP SCENARIOS PASSED' : '\nSOME INTEROP SCENARIOS FAILED')
process.exit(ok ? 0 : 1)

