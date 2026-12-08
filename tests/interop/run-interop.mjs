// Release-style interoperability test: unmodified Trystero 0.27.0 (Node, Google libwebrtc via
// @roamhq/wrtc) against the Wiistero desktop peer, over local Nostr / MQTT / ws-relay / Supabase Realtime / WebTorrent tracker servers and the Firebase emulator. The scenario itself is in
// scenario.mjs (shared with the hardware runner, tests/hardware/run-hardware.mjs).
//
//   cd tests/interop && npm install && node run-interop.mjs [--quick] [--strategy nostr|mqtt|wsrelay|supabase|torrent|firebase] [--only name]
//        [--both-directions] [--public] [--debug] [--max-seconds N]
import { args, spawnPeer } from './harness.mjs'
import { runScenario } from './scenario.mjs'
import { spawnSync } from 'node:child_process'
import { connect } from 'node:net'

const quick = args.includes('--quick')
const onlyStrategy = args.includes('--strategy') ? args[args.indexOf('--strategy') + 1] : null
const only = args.includes('--only') ? args[args.indexOf('--only') + 1] : null

// The Firebase emulator needs Java and firebase-tools: skip it in a full run when neither it nor a running emulator is available
const emulatorAddress = (process.env.WIISTERO_FIREBASE_EMULATOR || '127.0.0.1:9000').split(':')
const emulatorRunning = await new Promise(res => { const s = connect(Number(emulatorAddress[1]), emulatorAddress[0]); s.on('connect', () => { s.destroy(); res(true) }); s.on('error', () => res(false)) })
const firebaseAvailable = emulatorRunning || spawnSync('firebase', ['--version'], { shell: true, stdio: 'ignore' }).status === 0

const scenarios = []
for (const strategy of ['nostr', 'mqtt', 'wsrelay', 'supabase', 'torrent', 'firebase']) {
  if (onlyStrategy && onlyStrategy !== strategy) continue
  if (strategy === 'firebase' && !onlyStrategy && !firebaseAvailable) { console.log('(skipping firebase: no emulator running and firebase-tools not installed)'); continue }
  // Torrent advertises complete offers, so it has no trickle mode
  if (strategy !== 'torrent') scenarios.push([`${strategy} trickle`, { strategy, trickle: true, password: '' }])
  scenarios.push([`${strategy} non-trickle`, { strategy, trickle: false, password: '' }])
  if (!quick) scenarios.push([`${strategy} password room`, { strategy, trickle: strategy !== 'torrent', password: 'correct horse battery' }])
  // ws-relay, Supabase and Firebase are self-hosted / project-specific: there are no public defaults to test
  if (args.includes('--public') && !['wsrelay', 'supabase', 'firebase'].includes(strategy)) scenarios.push([`${strategy} PUBLIC relays (defaults)`, { strategy, trickle: false, password: '', isPublic: true }])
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
    const r = await runScenario(name, cfg, { spawnWiistero: spawnPeer })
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
