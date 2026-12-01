// Sanity check: two Trystero 0.27.0 peers (separate processes) through the local relay with the
// node-datachannel polyfill. Validates the test environment itself.
import { spawn } from 'node:child_process'
import { fileURLToPath } from 'node:url'
import { startNostrRelay } from './local-relays.mjs'

if (process.argv[2] === 'child') {
  const { RTCPeerConnection } = await import('./rtc-shim.mjs')
  const { joinRoom } = await import('trystero')
  const room = joinRoom({ appId: 'selftest', relayConfig: { urls: [process.argv[3]] }, rtcPolyfill: RTCPeerConnection }, 'r')
  room.onPeerJoin(p => { console.log('JOINED', p.peerId); setTimeout(() => process.exit(0), 500) })
  room.onError(e => console.log('ERR', e.code, e.message))
  setTimeout(() => { console.log('TIMEOUT'); process.exit(1) }, 25000)
} else {
  const relay = await startNostrRelay()
  const run = () => new Promise(res => {
    const c = spawn(process.execPath, [fileURLToPath(import.meta.url), 'child', relay.url], { stdio: 'inherit' })
    c.on('exit', res)
  })
  const codes = await Promise.all([run(), run()])
  console.log('exit codes', codes)
  relay.close()
  process.exit(codes.every(c => c === 0) ? 0 : 1)
}



