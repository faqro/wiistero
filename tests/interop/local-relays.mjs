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
