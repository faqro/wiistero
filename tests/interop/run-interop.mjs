// Release-style interoperability test: unmodified Trystero 0.27.0 (Node, Google libwebrtc via
// @roamhq/wrtc) against the Wiistero desktop peer, over local Nostr / MQTT relays. The scenario itself is in
// scenario.mjs (shared with the hardware runner, tests/hardware/run-hardware.mjs).
//
//   cd tests/interop && npm install && node run-interop.mjs [--quick] [--strategy nostr|mqtt] [--only name]
//        [--both-directions] [--public] [--debug] [--max-seconds N]
import { args, spawnPeer } from './harness.mjs'
import { runScenario } from './scenario.mjs'

const quick = args.includes('--quick')
const onlyStrategy = args.includes('--strategy') ? args[args.indexOf('--strategy') + 1] : null
const only = args.includes('--only') ? args[args.indexOf('--only') + 1] : null

const scenarios = []
for (const strategy of ['nostr', 'mqtt', 'wsrelay']) {
  if (onlyStrategy && onlyStrategy !== strategy) continue
  scenarios.push([`${strategy} trickle`, { strategy, trickle: true, password: '' }])
  scenarios.push([`${strategy} non-trickle`, { strategy, trickle: false, password: '' }])
  if (!quick) scenarios.push([`${strategy} password room`, { strategy, trickle: true, password: 'correct horse battery' }])
  // ws-relay has no public relays: it is always self-hosted
  if (args.includes('--public') && strategy !== 'wsrelay') scenarios.push([`${strategy} PUBLIC relays (defaults)`, { strategy, trickle: false, password: '', isPublic: true }])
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
