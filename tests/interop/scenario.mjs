// The interoperability scenario shared by the desktop runner (run-interop.mjs, Wiistero peer as a local child
// process) and the hardware runner (tests/hardware/run-hardware.mjs, Wiistero peer on a console). Unmodified
// Trystero 0.27.0 (Node, Google libwebrtc via @roamhq/wrtc) is the other side.
import { RTCPeerConnection } from './rtc-shim.mjs'
import { joinRoom as joinNostr } from 'trystero'
import { joinRoom as joinMqtt } from '@trystero-p2p/mqtt'
import { joinRoom as joinWsRelay } from '@trystero-p2p/ws-relay'
import { joinRoom as joinSupabase } from '@trystero-p2p/supabase'
import { joinRoom as joinTorrent } from '@trystero-p2p/torrent'
import { joinRoom as joinFirebase } from '@trystero-p2p/firebase'
import { startNostrRelay, startMqttBroker, startWsRelay, startSupabaseRealtime, startTracker, startFirebaseEmulator } from './local-relays.mjs'
import { until, eq, randomId } from './harness.mjs'

/**
 * @param {string} name
 * @param {{strategy: 'nostr'|'mqtt'|'wsrelay'|'supabase'|'torrent'|'firebase', trickle: boolean, password?: string, isPublic?: boolean,
 *          turn?: {urls: string|string[], username?: string, credential?: string, relayOnly?: boolean}}} cfg
 * @param {{spawnWiistero: (opts: object) => any, timeoutScale?: number}} env
 *   spawnWiistero(opts) must return {lines, find, findAll, wait, kill}; `opts.relay` is the relay URL as seen by Node.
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
    : await ({ nostr: startNostrRelay, wsrelay: startWsRelay, supabase: startSupabaseRealtime, torrent: startTracker, firebase: startFirebaseEmulator }[strategy] ?? startMqttBroker)()
  // Supabase and Firebase take their endpoint from appId (the project / database URL), like Trystero's own configuration
  const urlAsAppId = strategy === 'supabase' || strategy === 'firebase'
  const appId = urlAsAppId ? relay.url : 'wiistero-interop-' + Math.random().toString(36).slice(2, 8)
  const roomId = 'room-' + Math.random().toString(36).slice(2, 8)
  const wiistero = env.spawnWiistero({ appId, roomId, strategy, relay: urlAsAppId ? undefined : relay.url, supabaseKey: relay.key, trickle, password, turn, timeout: env.sessionTimeout })
  let room
  try {
    const joinRoom = { nostr: joinNostr, wsrelay: joinWsRelay, supabase: joinSupabase, torrent: joinTorrent, firebase: joinFirebase }[strategy] ?? joinMqtt
    room = joinRoom({
      appId, password: password || undefined, trickleIce: trickle,
      ...(strategy === 'supabase' ? { relayConfig: { supabaseKey: relay.key, warnOnRelayFailure: false } }
        : strategy === 'firebase' ? { relayConfig: { warnOnRelayFailure: false } }
        : relay.url ? { relayConfig: { urls: [relay.url], warnOnRelayFailure: false } } : {}),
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
    await wiistero.wait(/^SELF /, T(15000), 'wiistero start')
    const [, wiiPeerId, wiiUserId] = wiistero.find(/^SELF /).split(' ')

    // ---- discovery + authenticated handshake
    await until(() => events.some(e => e[0] === 'join'), T(60000), 'JS peer join')
    await wiistero.wait(/^PEER_JOIN /, T(30000), 'wiistero peer join')
    const [, jsSeenByWiistero, jsUserByWiistero] = wiistero.find(/^PEER_JOIN /).split(' ')
    const jsJoin = events.find(e => e[0] === 'join')[1]
    const wiiOffered = wiiPeerId < self.peerId
    direction = wiiOffered ? 'wiistero' : 'trystero'
    console.log(`   direction: ${wiiOffered ? 'wiistero offered' : 'Trystero offered'}`)
    check('JS sees wiistero peerId derived from its key', jsJoin.peerId === wiiPeerId)
    check('JS sees wiistero userId', jsJoin.userId === wiiUserId, `${jsJoin.userId} vs ${wiiUserId}`)
    check('wiistero sees JS peerId / userId', jsSeenByWiistero === self.peerId && jsUserByWiistero === self.userId)
    await wiistero.wait(/^USER_JOIN /, T(15000), 'wiistero user join').catch(() => {}) // a slow device reports it a little later
    check('onUserJoin fired on both sides', events.some(e => e[0] === 'userjoin') && !!wiistero.find(/^USER_JOIN /))
    check('getPeers lists the wiistero peer', Object.keys(room.getPeers()).includes(wiiPeerId))
    check('no error events', jsErrors.length === 0 && !wiistero.find(/^ERROR_EVENT /), JSON.stringify(jsErrors))

    // ---- wiistero -> js
    await until(() => rec.greet.length > 0, T(10000), 'wiistero greeting')
    check('wiistero -> JS text (greet)', rec.greet[0][0] === 'hello-from-wiistero' && rec.greet[0][1].peerId === wiiPeerId)

    // ---- js -> wiistero -> js echo of every payload type, targeted + broadcast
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
      check(`JS -> wiistero -> JS echo: ${label}`, same && ctx.peerId === wiiPeerId && (!metadata || eq(ctx.metadata, metadata)))
    }
    const before = rec.echo.length
    await echo.send('broadcast')
    await until(() => rec.echo.length > before, T(10000), 'broadcast echo')
    check('JS broadcast reaches wiistero', rec.echo[before][0] === 'broadcast')

    // ---- bulk (chunked) transfers both ways
    const big = Uint8Array.from({ length: 300000 }, (_, i) => (i * 31 + 7) & 255)
    const bigSum = big.reduce((a, b) => a + b, 0)
    const g0 = rec.greet.length
    await blobIn.send(big, { target: wiiPeerId })
    await until(() => rec.greet.length > g0, T(30000), 'blob reply')
    check('JS -> wiistero 300 KB chunked transfer (checksum)', eq(rec.greet[g0][0], { len: big.length, sum: bigSum }), JSON.stringify(rec.greet[g0][0]))
    await cmd.send('blob', { target: wiiPeerId })
    await until(() => rec.blobOut.length > 0, T(30000), 'wiistero blob')
    const wb = rec.blobOut[0][0]
    check('wiistero -> JS 200 KB chunked transfer', wb.byteLength === 200000 && wb.every((v, i) => v === ((i * 13 + 5) & 255)))
    await wiistero.wait(/^SEND_DONE blob/, T(10000), 'wiistero send done')

    // ---- request / response + ping both directions
    const rpcRes = await rpc.request({ ask: 'hi' }, { target: wiiPeerId, timeoutMs: T(10000) })
    check('JS request -> wiistero response', eq(rpcRes, { echo: { ask: 'hi' }, from: 'wiistero' }), JSON.stringify(rpcRes))
    await cmd.send('request', { target: wiiPeerId })
    const rq = await wiistero.wait(/^REQUEST_(OK|FAIL)/, T(15000), 'wiistero request result')
    check('wiistero request -> JS response', rq.startsWith('REQUEST_OK') && rq.includes('"via":"trystero"'), rq)
    const rtt = await room.ping(wiiPeerId)
    check('JS ping(wiistero)', typeof rtt === 'number' && rtt >= 0)
    await cmd.send('ping', { target: wiiPeerId })
    const pg = await wiistero.wait(/^PING_(OK|FAIL)/, T(10000), 'wiistero ping')
    check('wiistero ping(JS)', pg.startsWith('PING_OK'), pg)

    // ---- disconnect detection both ways
    await cmd.send('leave', { target: wiiPeerId })
    await until(() => events.some(e => e[0] === 'leave'), T(15000), 'JS sees wiistero leave')
    check('JS detects wiistero leaving', events.find(e => e[0] === 'leave')[1].peerId === wiiPeerId)
    check('JS onUserLeave', events.some(e => e[0] === 'userleave'))
    await wiistero.wait(/^LEFT/, T(10000), 'wiistero left')
  } catch (err) {
    check('scenario completed: ' + err.message, false)
    // The peer's own view of what went wrong (errors/warnings it reported), most recent last.
    const peerProblems = wiistero.findAll(/^(LOG (WARN|ERROR)|ERROR_EVENT)/)
    const unique = [...new Set(peerProblems)].slice(-15)
    if (unique.length) console.log('   peer reported:\n' + unique.map(l => '     ' + l.replace(/rtc::impl::IceTransport::LogCallback@\d+: /, '')).join('\n'))
  } finally {
    try { await room?.leave() } catch {}
    wiistero.kill()
    relay.close()
  }
  const failed = results.filter(r => !r.ok)
  if (relay.stats.badEvents) { console.log(`   FAIL relay rejected ${relay.stats.badEvents} malformed Nostr events`); failed.push({}) }
  return { passed: failed.length === 0, direction }
}

export { randomId }
