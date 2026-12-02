// The interoperability scenario shared by the desktop runner (run-interop.mjs, Wiistero peer as a local child
// process) and the hardware runner (tests/hardware/run-hardware.mjs, Wiistero peer on a console). Unmodified
// Trystero 0.27.0 (Node, Google libwebrtc via @roamhq/wrtc) is the other side.
import { RTCPeerConnection } from './rtc-shim.mjs'
import { joinRoom as joinNostr } from 'trystero'
import { joinRoom as joinMqtt } from '@trystero-p2p/mqtt'
import { startNostrRelay, startMqttBroker } from './local-relays.mjs'
import { until, eq, randomId } from './harness.mjs'

/**
 * @param {string} name
 * @param {{strategy: 'nostr'|'mqtt', trickle: boolean, password?: string, isPublic?: boolean,
 *          turn?: {urls: string|string[], username?: string, credential?: string, relayOnly?: boolean}}} cfg
 * @param {{spawnWii: (opts: object) => any, timeoutScale?: number}} env
 *   spawnWii(opts) must return {lines, find, findAll, wait, kill}; `opts.relay` is the relay URL as seen by Node.
 */
export const runScenario = async (name, { strategy, trickle, password, isPublic, turn }, env) => {
  const T = ms => ms * (env.timeoutScale ?? 1)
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
  const wii = env.spawnWii({ appId, roomId, strategy, relay: relay.url, trickle, password, turn, timeout: env.sessionTimeout })
  let room
  try {
    const joinRoom = strategy === 'nostr' ? joinNostr : joinMqtt
    room = joinRoom({
      appId, password: password || undefined, trickleIce: trickle,
      ...(relay.url ? { relayConfig: { urls: [relay.url], warnOnRelayFailure: false } } : {}),
      ...(turn ? {
        turnConfig: [{ urls: turn.urls, username: turn.username, credential: turn.credential }],
        ...(turn.relayOnly ? { rtcConfig: { iceTransportPolicy: 'relay' } } : {})
      } : {}),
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
    await wii.wait(/^SELF /, T(15000), 'wii start')
    const [, wiiPeerId, wiiUserId] = wii.find(/^SELF /).split(' ')

    // ---- discovery + authenticated handshake
    await until(() => events.some(e => e[0] === 'join'), T(60000), 'JS peer join')
    await wii.wait(/^PEER_JOIN /, T(30000), 'wii peer join')
    const [, jsSeenByWii, jsUserByWii] = wii.find(/^PEER_JOIN /).split(' ')
    const jsJoin = events.find(e => e[0] === 'join')[1]
    const wiiOffered = wiiPeerId < self.peerId
    direction = wiiOffered ? 'wii' : 'trystero'
    console.log(`   direction: ${wiiOffered ? 'Wii offered' : 'Trystero offered'}`)
    check('JS sees Wii peerId derived from its key', jsJoin.peerId === wiiPeerId)
    check('JS sees Wii userId', jsJoin.userId === wiiUserId, `${jsJoin.userId} vs ${wiiUserId}`)
    check('Wii sees JS peerId / userId', jsSeenByWii === self.peerId && jsUserByWii === self.userId)
    await wii.wait(/^USER_JOIN /, T(15000), 'wii user join').catch(() => {}) // a slow device reports it a little later
    check('onUserJoin fired on both sides', events.some(e => e[0] === 'userjoin') && !!wii.find(/^USER_JOIN /))
    check('getPeers lists the Wii peer', Object.keys(room.getPeers()).includes(wiiPeerId))
    check('no error events', jsErrors.length === 0 && !wii.find(/^ERROR_EVENT /), JSON.stringify(jsErrors))

    // ---- wii -> js
    await until(() => rec.greet.length > 0, T(10000), 'wii greeting')
    check('Wii -> JS text (greet)', rec.greet[0][0] === 'hello-from-wii' && rec.greet[0][1].peerId === wiiPeerId)

    // ---- js -> wii -> js echo of every payload type, targeted + broadcast
    const text = 'héllo wörld 日本語 \u{1F600}'
    const json = { a: 1, b: [true, null, 'x'], c: { d: 2.5, e: 'é' } }
    const bin = Uint8Array.from({ length: 1000 }, (_, i) => (i * 7 + 3) & 255)
    const cases = [['text', text, undefined], ['json', json, undefined], ['binary', bin, undefined], ['text+metadata', 'meta', { k: 'v', n: [1, 2] }]]
    for (const [label, data, metadata] of cases) {
      const before = rec.echo.length
      await echo.send(data, { target: wiiPeerId, ...(metadata ? { metadata } : {}) })
      await until(() => rec.echo.length > before, T(10000), 'echo ' + label)
      const [got, ctx] = rec.echo[before]
      const same = got instanceof Uint8Array ? Buffer.from(got).equals(Buffer.from(data)) : eq(got, data)
      check(`JS -> Wii -> JS echo: ${label}`, same && ctx.peerId === wiiPeerId && (!metadata || eq(ctx.metadata, metadata)))
    }
    const before = rec.echo.length
    await echo.send('broadcast')
    await until(() => rec.echo.length > before, T(10000), 'broadcast echo')
    check('JS broadcast reaches Wii', rec.echo[before][0] === 'broadcast')

    // ---- bulk (chunked) transfers both ways
    const big = Uint8Array.from({ length: 300000 }, (_, i) => (i * 31 + 7) & 255)
    const bigSum = big.reduce((a, b) => a + b, 0)
    const g0 = rec.greet.length
    await blobIn.send(big, { target: wiiPeerId })
    await until(() => rec.greet.length > g0, T(30000), 'blob reply')
    check('JS -> Wii 300 KB chunked transfer (checksum)', eq(rec.greet[g0][0], { len: big.length, sum: bigSum }), JSON.stringify(rec.greet[g0][0]))
    await cmd.send('blob', { target: wiiPeerId })
    await until(() => rec.blobOut.length > 0, T(30000), 'wii blob')
    const wb = rec.blobOut[0][0]
    check('Wii -> JS 200 KB chunked transfer', wb.byteLength === 200000 && wb.every((v, i) => v === ((i * 13 + 5) & 255)))
    await wii.wait(/^SEND_DONE blob/, T(10000), 'wii send done')

    // ---- request / response + ping both directions
    const rpcRes = await rpc.request({ ask: 'hi' }, { target: wiiPeerId, timeoutMs: T(10000) })
    check('JS request -> Wii response', eq(rpcRes, { echo: { ask: 'hi' }, from: 'wii' }), JSON.stringify(rpcRes))
    await cmd.send('request', { target: wiiPeerId })
    const rq = await wii.wait(/^REQUEST_(OK|FAIL)/, T(15000), 'wii request result')
    check('Wii request -> JS response', rq.startsWith('REQUEST_OK') && rq.includes('"via":"trystero"'), rq)
    const rtt = await room.ping(wiiPeerId)
    check('JS ping(Wii)', typeof rtt === 'number' && rtt >= 0)
    await cmd.send('ping', { target: wiiPeerId })
    const pg = await wii.wait(/^PING_(OK|FAIL)/, T(10000), 'wii ping')
    check('Wii ping(JS)', pg.startsWith('PING_OK'), pg)

    // ---- disconnect detection both ways
    await cmd.send('leave', { target: wiiPeerId })
    await until(() => events.some(e => e[0] === 'leave'), T(15000), 'JS sees Wii leave')
    check('JS detects Wii leaving', events.find(e => e[0] === 'leave')[1].peerId === wiiPeerId)
    check('JS onUserLeave', events.some(e => e[0] === 'userleave'))
    await wii.wait(/^LEFT/, T(10000), 'wii left')
  } catch (err) {
    check('scenario completed: ' + err.message, false)
    // The peer's own view of what went wrong (errors/warnings it reported), most recent last.
    const peerProblems = wii.findAll(/^(LOG (WARN|ERROR)|ERROR_EVENT)/)
    const unique = [...new Set(peerProblems)].slice(-15)
    if (unique.length) console.log('   peer reported:\n' + unique.map(l => '     ' + l.replace(/rtc::impl::IceTransport::LogCallback@\d+: /, '')).join('\n'))
  } finally {
    try { await room?.leave() } catch {}
    wii.kill()
    relay.close()
  }
  const failed = results.filter(r => !r.ok)
  if (relay.stats.badEvents) { console.log(`   FAIL relay rejected ${relay.stats.badEvents} malformed Nostr events`); failed.push({}) }
  return { passed: failed.length === 0, direction }
}

export { randomId }
