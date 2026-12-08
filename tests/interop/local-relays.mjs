// Minimal local signaling servers for interoperability tests: a NIP-01 relay, an MQTT 3.1.1 broker and Trystero's ws-relay server,
// both over WebSocket. The Nostr relay verifies event ids and BIP-340 signatures so that a Wiistero
// peer cannot get away with malformed events.
import { WebSocketServer } from 'ws'
import { createServer } from 'node:http'
import { createServer as createTlsServer } from 'node:https'
import { readFileSync } from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'
import { createHash } from 'node:crypto'
import { schnorr } from '@noble/secp256k1'

const hex = u8 => Buffer.from(u8).toString('hex')
const unhex = h => Uint8Array.from(Buffer.from(h, 'hex'))

const tlsDir = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../fixtures/tls')

/** Interface the relays listen on. The hardware tests set WIISTERO_RELAY_HOST=0.0.0.0 so a console can reach them. */
const bindHost = process.env.WIISTERO_RELAY_HOST || '127.0.0.1'

/** Starts a relay; with `tls: true` it also listens on a wss:// port using the test certificate. */
export const startNostrRelay = async (port = 0, { tls = false } = {}) => {
  const http = createServer()
  const servers = [http]
  const wsServers = [new WebSocketServer({ server: http })]
  let httpsServer = null
  if (tls) {
    httpsServer = createTlsServer({ key: readFileSync(path.join(tlsDir, 'test-key.pem')), cert: readFileSync(path.join(tlsDir, 'test-cert.pem')) })
    servers.push(httpsServer)
    wsServers.push(new WebSocketServer({ server: httpsServer }))
  }
  const subs = new Map() // ws -> Map(subId -> filter)
  const stats = { events: 0, badEvents: 0 }

  const matches = (f, ev) =>
    (!f.kinds || f.kinds.includes(ev.kind)) &&
    (!f.since || ev.created_at >= f.since) &&
    (!f['#x'] || ev.tags.some(t => t[0] === 'x' && f['#x'].includes(t[1])))

  const onConnection = ws => {
    subs.set(ws, new Map())
    ws.on('message', async raw => {
      let msg
      try { msg = JSON.parse(raw.toString()) } catch { return }
      if (msg[0] === 'REQ') {
        subs.get(ws).set(msg[1], msg[2])
        if (process.env.DEBUG_RELAY) console.log('   [relay] REQ ' + JSON.stringify(msg[2]).slice(0, 160))
        ws.send(JSON.stringify(['EOSE', msg[1]]))
      } else if (msg[0] === 'CLOSE') {
        subs.get(ws).delete(msg[1])
      } else if (msg[0] === 'EVENT') {
        const ev = msg[1]
        const preimage = JSON.stringify([0, ev.pubkey, ev.created_at, ev.kind, ev.tags, ev.content])
        const id = createHash('sha256').update(preimage).digest('hex')
        let ok = id === ev.id
        if (ok) {
          try { ok = await schnorr.verifyAsync(unhex(ev.sig), unhex(ev.id), unhex(ev.pubkey)) } catch { ok = false }
        }
        if (!ok) {
          stats.badEvents++
          ws.send(JSON.stringify(['OK', ev.id, false, 'invalid: bad id or signature']))
          return
        }
        stats.events++
        if (process.env.DEBUG_RELAY) console.log('   [relay] EVENT kind=' + ev.kind + ' topic=' + ev.tags[0][1].slice(0, 8) + ' age=' + (Math.floor(Date.now() / 1000) - ev.created_at) + 's content=' + ev.content.slice(0, 100))
        ws.send(JSON.stringify(['OK', ev.id, true, '']))
        for (const [client, map] of subs)
          for (const [subId, filter] of map)
            if (matches(filter, ev) && client.readyState === 1) client.send(JSON.stringify(['EVENT', subId, ev]))
      }
    })
    ws.on('close', () => subs.delete(ws))
  }
  wsServers.forEach(w => w.on('connection', onConnection))
  // Real relays (nginx, Cloudflare, ...) send a Date header on the upgrade response; Wiistero learns the clock from it.
  wsServers.forEach(w => w.on('headers', headers => headers.push('Date: ' + new Date().toUTCString())))
  await new Promise(r => http.listen(port, bindHost, r))
  if (httpsServer) await new Promise(r => httpsServer.listen(0, bindHost, r))
  return {
    url: `ws://127.0.0.1:${http.address().port}`,
    port: http.address().port,
    tlsUrl: httpsServer ? `wss://localhost:${httpsServer.address().port}` : undefined,
    certPath: path.join(tlsDir, 'test-cert.pem'),
    stats,
    close: () => { for (const w of wsServers) { for (const c of w.clients) c.terminate(); w.close() } servers.forEach(s => s.close()) }
  }
}

const encodeLen = n => {
  const out = []
  do { let d = n % 128; n = Math.floor(n / 128); if (n > 0) d |= 0x80; out.push(d) } while (n > 0)
  return Buffer.from(out)
}

export const startMqttBroker = async () => {
  const http = createServer()
  const wss = new WebSocketServer({ server: http, handleProtocols: protocols => (protocols.has('mqtt') ? 'mqtt' : false) })
  const clients = new Set()
  const stats = { publishes: 0, connects: 0 }
  wss.on('headers', headers => headers.push('Date: ' + new Date().toUTCString()))

  wss.on('connection', ws => {
    const c = { ws, topics: new Set(), buf: Buffer.alloc(0) }
    clients.add(c)
    const send = (header, body) => ws.send(Buffer.concat([Buffer.from([header]), encodeLen(body.length), body]))
    const handle = (header, body) => {
      const type = header >> 4
      if (process.env.DEBUG_RELAY) console.log(`   [mqtt] packet type=${type} header=0x${header.toString(16)} len=${body.length}`)
      if (type === 1) { // CONNECT
        stats.connects++
        const nameLen = body.readUInt16BE(0)
        const level = body[2 + nameLen]
        if (level !== 4) { send(0x20, Buffer.from([0, 1])); return }
        send(0x20, Buffer.from([0, 0]))
      } else if (type === 8) { // SUBSCRIBE
        const id = body.readUInt16BE(0)
        let pos = 2
        const codes = []
        while (pos < body.length) {
          const len = body.readUInt16BE(pos); pos += 2
          c.topics.add(body.subarray(pos, pos + len).toString()); pos += len
          pos += 1; codes.push(0)
        }
        send(0x90, Buffer.concat([Buffer.from([id >> 8, id & 255]), Buffer.from(codes)]))
      } else if (type === 10) { // UNSUBSCRIBE
        const id = body.readUInt16BE(0)
        let pos = 2
        while (pos < body.length) {
          const len = body.readUInt16BE(pos); pos += 2
          c.topics.delete(body.subarray(pos, pos + len).toString()); pos += len
        }
        send(0xb0, Buffer.from([id >> 8, id & 255]))
      } else if (type === 3) { // PUBLISH
        stats.publishes++
        const qos = (header >> 1) & 3
        const tl = body.readUInt16BE(0)
        const topic = body.subarray(2, 2 + tl).toString()
        let pos = 2 + tl
        if (qos > 0) { const id = body.readUInt16BE(pos); pos += 2; send(0x40, Buffer.from([id >> 8, id & 255])) }
        const payload = body.subarray(pos)
        const out = Buffer.concat([Buffer.from([tl >> 8, tl & 255]), Buffer.from(topic), payload])
        for (const other of clients)
          if (other.topics.has(topic) && other.ws.readyState === 1)
            other.ws.send(Buffer.concat([Buffer.from([0x30]), encodeLen(out.length), out]))
      } else if (type === 12) { // PINGREQ
        send(0xd0, Buffer.alloc(0))
      } else if (type === 14) { // DISCONNECT
        ws.close()
      }
    }
    ws.on('message', data => {
      c.buf = Buffer.concat([c.buf, Buffer.from(data)])
      for (;;) {
        if (c.buf.length < 2) return
        let pos = 1, mult = 1, len = 0, complete = false
        while (pos < c.buf.length && pos < 5) {
          const d = c.buf[pos++]
          len += (d & 0x7f) * mult; mult *= 128
          if (!(d & 0x80)) { complete = true; break }
        }
        if (!complete || c.buf.length < pos + len) return
        const header = c.buf[0]
        const body = c.buf.subarray(pos, pos + len)
        c.buf = c.buf.subarray(pos + len)
        handle(header, body)
      }
    })
    ws.on('close', (code, reason) => {
      clients.delete(c)
      if (process.env.DEBUG_RELAY) console.log(`   [mqtt] client closed code=${code} reason=${reason}`)
    })
    ws.on('error', e => { if (process.env.DEBUG_RELAY) console.log('   [mqtt] websocket error: ' + e.message) })
  })
  await new Promise(r => http.listen(0, bindHost, r))
  const port = http.address().port
  return { url: `ws://127.0.0.1:${port}/mqtt`, stats, close: () => { wss.close(); http.close() } }
}

/** Starts Trystero's own ws-relay server (the reference implementation from @trystero-p2p/ws-relay). */
export const startWsRelay = async () => {
  const { createWsRelayServer } = await import('@trystero-p2p/ws-relay/server')
  const server = createWsRelayServer({ port: 0, host: bindHost })
  await server.ready
  const { port } = server.address()
  return { url: `ws://127.0.0.1:${port}`, stats: { badEvents: 0 }, close: () => server.close() }
}

/**
 * A Supabase Realtime-compatible server (Phoenix channels, broadcast only): accepts both serializers (vsn 1.0.0 objects, which
 * Wiistero speaks, and vsn 2.0.0 arrays, which supabase-js speaks) and fans broadcasts out to the other members of the channel,
 * like the real server with `broadcast.self = false`. It insists on the same rules the real one enforces: the `apikey`, a joined
 * channel before any broadcast, and a `config.broadcast` block in the join.
 */
export const startSupabaseRealtime = async ({ key = 'test-anon-key' } = {}) => {
  const http = createServer((req, res) => { res.writeHead(404); res.end() })
  const wss = new WebSocketServer({ server: http })
  const channels = new Map() // channel topic -> Set(client)
  const stats = { joins: 0, broadcasts: 0, badEvents: 0, versions: new Set() }
  wss.on('connection', (ws, req) => {
    const url = new URL(req.url, 'http://x')
    const vsn = url.searchParams.get('vsn') || '1.0.0'
    stats.versions.add(vsn)
    const bad = (why, m) => { stats.badEvents++; if (process.env.DEBUG_RELAY) console.log('   [supabase] rejected: ' + why + ' ' + JSON.stringify(m)) }
    if (!url.pathname.endsWith('/realtime/v1/websocket') || url.searchParams.get('apikey') !== key) { bad(new Error().stack.split("\n")[1].trim(), typeof m === "undefined" ? null : m); ws.close(4001, 'unauthorized'); return }
    const v2 = vsn.startsWith('2')
    const c = { ws, joined: new Set() }
    const enc = (joinRef, ref, topic, event, payload) => v2
      ? JSON.stringify([joinRef ?? null, ref ?? null, topic, event, payload])
      : JSON.stringify({ topic, event, payload, ref: ref ?? null, join_ref: joinRef ?? null })
    const dec = text => {
      const m = JSON.parse(text)
      return Array.isArray(m) ? { joinRef: m[0], ref: m[1], topic: m[2], event: m[3], payload: m[4] } : { joinRef: m.join_ref, ref: m.ref, topic: m.topic, event: m.event, payload: m.payload }
    }
    // supabase-js (vsn 2.0.0) pushes user broadcasts as binary frames: kind 3, six length bytes, then header strings and the payload
    const decBinary = buf => {
      if (buf[0] !== 3) return null
      const [joinRefLen, refLen, topicLen, eventLen, metaLen, encoding] = [buf[1], buf[2], buf[3], buf[4], buf[5], buf[6]]
      let o = 7
      const take = n => { const s = buf.subarray(o, o + n).toString(); o += n; return s }
      const joinRef = take(joinRefLen), ref = take(refLen), topic = take(topicLen), event = take(eventLen)
      o += metaLen
      const body = buf.subarray(o)
      return { joinRef, ref, topic, event: 'broadcast', payload: { type: 'broadcast', event, payload: encoding === 1 ? JSON.parse(body.toString()) : body } }
    }
    ws.on('message', (data, isBinary) => {
      if (process.env.DEBUG_RELAY) console.log('   [supabase] <- v' + vsn + ' ' + data.toString().slice(0, 300))
      let m
      try { m = isBinary ? decBinary(Buffer.from(data)) : dec(data.toString()) } catch { bad("undecodable frame", data.toString().slice(0, 200)); return }
      if (!m) { bad("unknown binary frame", null); return }
      if (m.event === 'heartbeat') { ws.send(enc(null, m.ref, 'phoenix', 'phx_reply', { status: 'ok', response: {} })); return }
      if (!/^realtime:room:[A-Za-z0-9_-]+:messages$/.test(m.topic)) { bad(new Error().stack.split("\n")[1].trim(), typeof m === "undefined" ? null : m); return }
      if (m.event === 'phx_join') {
        const ok = m.payload?.config?.broadcast && m.ref != null
        if (!ok) { bad(new Error().stack.split("\n")[1].trim(), typeof m === "undefined" ? null : m); ws.send(enc(m.joinRef, m.ref, m.topic, 'phx_reply', { status: 'error', response: { reason: 'bad join' } })); return }
        stats.joins++
        if (!channels.has(m.topic)) channels.set(m.topic, new Set())
        channels.get(m.topic).add(c); c.joined.add(m.topic)
        ws.send(enc(m.joinRef, m.ref, m.topic, 'phx_reply', { status: 'ok', response: { postgres_changes: [] } }))
      } else if (m.event === 'phx_leave') {
        channels.get(m.topic)?.delete(c); c.joined.delete(m.topic)
        ws.send(enc(m.joinRef, m.ref, m.topic, 'phx_reply', { status: 'ok', response: {} }))
      } else if (m.event === 'broadcast') {
        if (!c.joined.has(m.topic) || m.payload?.type !== 'broadcast' || typeof m.payload?.event !== 'string') { bad(new Error().stack.split("\n")[1].trim(), typeof m === "undefined" ? null : m); return }
        stats.broadcasts++
        for (const other of channels.get(m.topic) ?? [])
          if (other !== c && other.ws.readyState === 1) other.ws.send(other.enc(null, null, m.topic, 'broadcast', m.payload))
      } else { bad(new Error().stack.split("\n")[1].trim(), typeof m === "undefined" ? null : m) }
    })
    c.enc = enc
    ws.on('close', () => { for (const t of c.joined) channels.get(t)?.delete(c) })
    ws.on('error', () => {})
  })
  await new Promise(r => http.listen(0, bindHost, r))
  const port = http.address().port
  return { url: `http://127.0.0.1:${port}`, key, stats, close: () => { for (const ws of wss.clients) ws.terminate(); wss.close(); http.close() } }
}

/** A WebTorrent tracker (the reference implementation, `bittorrent-tracker`) with only its WebSocket endpoint enabled. */
export const startTracker = async () => {
  const { Server } = await import('bittorrent-tracker')
  const server = new Server({ udp: false, http: false, ws: true, stats: false })
  await new Promise(r => server.listen(0, bindHost, r))
  const { port } = server.http.address()
  return { url: `ws://127.0.0.1:${port}`, stats: { badEvents: 0 }, close: () => server.close() }
}

/**
 * The Firebase Realtime Database emulator (firebase-tools, needs Java). Uses an emulator that is already running at
 * WIISTERO_FIREBASE_EMULATOR (host:port), or starts one from tests/interop/firebase-emulator/ and stops it on close.
 * The database URL carries the namespace the way the emulator expects it (`?ns=`), and works for the JS SDK and for REST alike.
 */
export const startFirebaseEmulator = async () => {
  const { connect } = await import('node:net')
  const { spawn } = await import('node:child_process')
  const reachable = (host, port) => new Promise(res => { const s = connect(port, host); s.on('connect', () => { s.destroy(); res(true) }); s.on('error', () => res(false)) })
  let [host, port] = (process.env.WIISTERO_FIREBASE_EMULATOR || '127.0.0.1:9000').split(':')
  port = Number(port)
  let child = null
  if (!(await reachable(host, port))) {
    child = spawn('firebase', ['emulators:start', '--only', 'database', '--project', 'demo-wiistero'],
      { cwd: path.resolve(path.dirname(fileURLToPath(import.meta.url)), 'firebase-emulator'), shell: true, stdio: 'ignore', windowsHide: true })
    const end = Date.now() + 120000
    while (!(await reachable(host, port))) {
      if (Date.now() > end) { child.kill(); throw new Error('Firebase emulator did not start (needs firebase-tools and Java)') }
      await new Promise(r => setTimeout(r, 500))
    }
  }
  return { url: `http://${host}:${port}?ns=demo-wiistero`, stats: { badEvents: 0 }, close: () => { if (child) process.platform === 'win32' ? spawn('taskkill', ['/pid', String(child.pid), '/t', '/f'], { stdio: 'ignore' }) : child.kill() } }
}
