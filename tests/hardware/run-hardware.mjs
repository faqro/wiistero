// Hardware test orchestrator. Runs the same interoperability scenarios as CI (tests/interop/scenario.mjs: unmodified
// Trystero 0.27.0 on this PC) against a Wiistero peer running on a game console (or the desktop rehearsal agent).
//
//   cd tests/interop && npm install        # once
//   cd ../hardware && node run-hardware.mjs [--lan-ip 192.168.1.50] [--port 7777] [--quick] [--strategy nostr|mqtt]
//        [--only name] [--both-directions] [--public] [--timeout-scale 3] [--bench]
//        [--turn-url turn:host:3478 --turn-user u --turn-pass p]      adds a relay-only (TURN) scenario
//        [--manual [--seconds 900] [--web-port 8080] [--app a --room r --strategy nostr|mqtt]]   browser testing
//
// See docs/platform-development/testing.md.
import http from 'node:http'
import net from 'node:net'
import os from 'node:os'
import { readFileSync } from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

// The relays must be reachable from the console, not only from localhost.
process.env.WIISTERO_RELAY_HOST ??= '0.0.0.0'
const { args, until, sleep, debug } = await import('../interop/harness.mjs')
const { runScenario } = await import('../interop/scenario.mjs')
const { startNostrRelay, startMqttBroker } = await import('../interop/local-relays.mjs')

const here = path.dirname(fileURLToPath(import.meta.url))
const opt = (name, def) => (args.includes(name) ? args[args.indexOf(name) + 1] : def)
const benignWarnings = /ICE-TCP is disabled|Setting IP ToS failed/ // expected on the consoles: no ICE-TCP, no IP_TOS
const flag = name => args.includes(name)

const lanAddresses = () => Object.values(os.networkInterfaces()).flat()
  .filter(i => i && i.family === 'IPv4' && !i.internal).map(i => i.address)
const lanIp = opt('--lan-ip', lanAddresses()[0])
const ctlPort = Number(opt('--port', 7777))
const timeoutScale = Number(opt('--timeout-scale', 3))
if (!lanIp) { console.error('Could not detect this PC\'s LAN address; pass --lan-ip <address>.'); process.exit(2) }

class AgentLink {
  constructor() {
    this.sock = null
    this.idle = false
    this.session = null
    this.info = null
    this.bench = []
    this.pong = 0
    this.server = net.createServer(sock => this.attach(sock))
  }

  listen() {
    return new Promise((resolve, reject) => {
      this.server.once('error', reject)
      this.server.listen(ctlPort, '0.0.0.0', resolve)
    })
  }

  attach(sock) {
    this.sock?.destroy()
    this.sock = sock
    this.idle = true
    let buf = ''
    sock.on('data', d => {
      buf += d.toString()
      let i
      while ((i = buf.indexOf('\n')) >= 0) {
        const l = buf.slice(0, i).replace(/\r$/, '')
        buf = buf.slice(i + 1)
        this.onLine(l)
      }
    })
    sock.on('error', () => {})
    sock.on('close', () => {
      if (this.sock === sock) { this.sock = null; this.idle = false; console.log('   [agent] connection lost; waiting for it to reconnect') }
    })
  }

  onLine(l) {
    if (l.startsWith('AGENT ')) {
      this.info = l.slice(6)
      console.log(`   [agent] connected: ${this.info}`)
      const unix = /unix=(\d+)/.exec(l)
      if (unix) {
        const skew = Number(unix[1]) - Date.now() / 1000
        this.clockSkew = skew
        if (Math.abs(skew) > 30) {
          console.log(`   NOTE: the device clock is ${Math.round(skew)} s off (reads ${new Date(Number(unix[1]) * 1000).toISOString()} as UTC). ` +
            'A console that stores local time reports a clock that is off by hours, so this is normal. The library corrects it from the relay\'s HTTP Date header; ' +
            'public relays that omit that header need ClockConfig::offsetSeconds (run with --fix-clock to test that path).')
        } else {
          console.log(`   [agent] clock ok (skew ${skew.toFixed(1)} s)`)
        }
      }
      return
    }
    if (l === 'PONG') { this.pong++; return }
    if (l.startsWith('PROBE ')) { console.log('   [agent] ' + l.slice(6)); return }
    if (l.startsWith('BENCH ')) { this.bench.push(l); return }
    if (l.startsWith('SESSION_END')) { this.idle = true; this.session && (this.session.ended = true); return }
    if (debug) console.log('   [wiistero] ' + l)
    else if (/^LOG (WARN|ERROR)/.test(l)) {
      if (!benignWarnings.test(l) && (this.warnCount = (this.warnCount ?? 0) + 1) <= 40) console.log('   [wiistero] ' + l)
    } else if (!l.startsWith('LOG ') && args.includes('--show-lines')) console.log('   [wiistero] ' + l)
    this.session?.lines.push(l)
  }

  send(line) { this.sock?.write(line + '\n') }
  waitConnected(ms) { return until(() => this.sock, ms, 'the wiistero agent to connect') }
  waitIdle(ms) { return until(() => this.sock && this.idle, ms, 'the wiistero agent to become idle') }

  /** Peer-like handle with the same surface as harness.spawnPeer(). */
  startSession(params) {
    const peer = { lines: [], ended: false }
    peer.find = re => peer.lines.find(l => re.test(l))
    peer.findAll = re => peer.lines.filter(l => re.test(l))
    peer.wait = (re, ms, label) => until(() => peer.find(re), ms, label ?? String(re))
    const started = (async () => {
      await this.waitIdle(120000)
      this.idle = false
      this.session = peer
      this.send('SESSION ' + Object.entries(params).filter(([, v]) => v !== undefined && v !== '')
        .map(([k, v]) => `${k}=${encodeURIComponent(v)}`).join(' '))
    })()
    peer.kill = () => { started.then(() => { if (this.session === peer && !peer.ended) this.send('ABORT') }) }
    return peer
  }
}

const toWiiUrl = u => u && u.replace('127.0.0.1', lanIp).replace('localhost', lanIp)

const link = new AgentLink()
try { await link.listen() } catch (e) { console.error(`Cannot listen on port ${ctlPort}: ${e.message}`); process.exit(2) }

console.log(`Wiistero hardware test orchestrator
  This PC (LAN)   : ${lanIp}${lanAddresses().length > 1 ? `   (other addresses: ${lanAddresses().filter(a => a !== lanIp).join(', ')}; use --lan-ip to change)` : ''}
  Control port    : ${ctlPort}   <- put  host=${lanIp}  port=${ctlPort}  in sd:/wiistero/hwtest.ini on the console
  Waiting for the wiistero agent to connect (start boot.dol on the console)...`)
await link.waitConnected(Number(opt('--connect-timeout', 900)) * 1000).catch(e => { console.error('\n' + e.message); process.exit(2) })
await sleep(300)

const spawnWiistero = opts => link.startSession({
  app: opts.appId, room: opts.roomId, strategy: opts.strategy, relay: toWiiUrl(opts.relay),
  trickle: opts.trickle === false ? '0' : '1', password: opts.password, timeout: opts.timeout ?? 300,
  'turn-url': opts.turn?.urls, 'turn-user': opts.turn?.username, 'turn-pass': opts.turn?.credential,
  'relay-only': opts.turn?.relayOnly ? '1' : undefined, 'update-ms': opts.updateMs, debug: debug ? '1' : undefined,
  // --fix-clock: pin the correction the orchestrator measured instead of letting the library learn it from the relay
  'clock-offset': flag('--fix-clock') && link.clockSkew ? String(-Math.round(link.clockSkew)) : undefined,
  'rtc-verbose': flag('--rtc-verbose') ? '1' : undefined
})

const shutdown = code => { link.send('QUIT'); setTimeout(() => process.exit(code), 300) }

// ------------------------------------------------------------------------------------------ bench
if (flag('--bench')) {
  console.log('\n== crypto / memory benchmark on the console (the PBKDF2 line takes the longest)')
  link.send('BENCH')
  await until(() => link.bench.length >= 2, 600000, 'benchmark results').catch(() => {})
  link.bench.forEach(l => console.log('   ' + l))
  shutdown(0)
  await sleep(1000)
}

// ------------------------------------------------------------------------------------------ manual
if (flag('--manual')) {
  const strategy = opt('--strategy', 'nostr')
  const app = opt('--app', 'wiistero-hwtest')
  const room = opt('--room', 'hwtest')
  const seconds = Number(opt('--seconds', 900))
  const relay = flag('--public') ? undefined : await (strategy === 'nostr' ? startNostrRelay() : startMqttBroker())
  const relayForBrowser = relay ? relay.url.replace('127.0.0.1', lanIp) : ''
  const page = readFileSync(path.join(here, 'browser.html'), 'utf8')
  const web = http.createServer((req, res) => { res.setHeader('content-type', 'text/html; charset=utf-8'); res.end(page) })
  await new Promise(r => web.listen(Number(opt('--web-port', 8080)), '0.0.0.0', r))
  const q = new URLSearchParams({ app, room, strategy, relay: relayForBrowser })
  if (opt('--turn-url')) { q.set('turnUrl', opt('--turn-url')); q.set('turnUser', opt('--turn-user', '')); q.set('turnPass', opt('--turn-pass', '')) }
  const wiistero = spawnWiistero({
    appId: app, roomId: room, strategy, relay: relay?.url, trickle: false, timeout: seconds,
    turn: opt('--turn-url') ? { urls: opt('--turn-url'), username: opt('--turn-user'), credential: opt('--turn-pass'), relayOnly: flag('--relay-only') } : undefined
  })
  console.log(`\n== manual mode: the Wiistero peer joined app "${app}", room "${room}" (${strategy}, ${relay ? 'relay ' + relayForBrowser : 'public relays'})
   Open a browser on any machine in your LAN:  http://${lanIp}:${opt('--web-port', 8080)}/?${q}
   (the page loads unmodified Trystero 0.27.0 from esm.sh). Wiistero events are printed below; Ctrl-C to stop.\n`)
  let printed = 0
  const timer = setInterval(() => { while (printed < wiistero.lines.length) console.log('   [wiistero] ' + wiistero.lines[printed++]) }, 200)
  await Promise.race([sleep(seconds * 1000), new Promise(r => process.once('SIGINT', r))])
  clearInterval(timer)
  wiistero.kill()
  await sleep(500)
  shutdown(0)
  await sleep(1000)
}

// ------------------------------------------------------------------------------------------ scenarios
const quick = flag('--quick')
const onlyStrategy = opt('--strategy', null)
const only = opt('--only', null)
const scenarios = []
for (const strategy of ['nostr', 'mqtt']) {
  if (onlyStrategy && onlyStrategy !== strategy) continue
  scenarios.push([`${strategy} trickle`, { strategy, trickle: true, password: '' }])
  scenarios.push([`${strategy} non-trickle`, { strategy, trickle: false, password: '' }])
  if (!quick) scenarios.push([`${strategy} password room`, { strategy, trickle: true, password: 'correct horse battery' }])
  if (flag('--public')) scenarios.push([`${strategy} PUBLIC relays (defaults, wss:// with certificate verification)`, { strategy, trickle: false, password: '', isPublic: true }])
}
if (opt('--turn-url')) {
  const turn = { urls: opt('--turn-url'), username: opt('--turn-user'), credential: opt('--turn-pass'), relayOnly: true }
  scenarios.push(['nostr TURN-assisted (iceTransportPolicy=relay on both sides)', { strategy: 'nostr', trickle: false, password: '', turn }])
}

let ok = true
const bothDirections = flag('--both-directions')
const results = []
for (const [name, cfg] of scenarios) {
  if (only && !name.includes(only)) continue
  console.log(`\n== ${name}`)
  const t0 = Date.now()
  const seen = new Set()
  let passed = true
  for (let attempt = 0; attempt < (bothDirections ? 12 : 1); attempt++) {
    const r = await runScenario(name, cfg, { spawnWiistero, timeoutScale, sessionTimeout: Math.round(300 * timeoutScale / 3) })
    passed &&= r.passed
    if (r.direction) seen.add(r.direction)
    if (!r.passed || !bothDirections || seen.size === 2) break
  }
  if (bothDirections && seen.size < 2 && passed) { console.log(`   FAIL could not exercise both offer directions (saw: ${[...seen]})`); passed = false }
  console.log(`   -> ${passed ? 'PASS' : 'FAIL'} (${((Date.now() - t0) / 1000).toFixed(1)}s)`)
  results.push([name, passed])
  ok &&= passed
}
console.log('\n== summary')
for (const [name, passed] of results) console.log(`   ${passed ? 'PASS' : 'FAIL'}  ${name}`)
console.log(ok ? '\nALL HARDWARE SCENARIOS PASSED' : '\nSOME HARDWARE SCENARIOS FAILED')
shutdown(ok ? 0 : 1)
