// Shared helpers for the interoperability test runners.
import { spawn } from 'node:child_process'
import { existsSync } from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

const here = path.dirname(fileURLToPath(import.meta.url))
const exeName = process.platform === 'win32' ? 'wiistero_interop_peer.exe' : 'wiistero_interop_peer'
export const peerExe = process.env.WIISTERO_PEER || path.resolve(here, '../../build/tests/interop', exeName)

export const args = process.argv.slice(2)
export const debug = args.includes('--debug')
if (args.includes('--max-seconds')) {
  const t = setTimeout(() => { console.log('max-seconds reached'); process.exit(3) }, Number(args[args.indexOf('--max-seconds') + 1]) * 1000)
  t.unref?.()
}

export const sleep = ms => new Promise(r => setTimeout(r, ms))
export const until = async (cond, ms, label) => {
  const end = Date.now() + ms
  for (;;) {
    const v = cond()
    if (v) return v
    if (Date.now() > end) throw new Error('timeout waiting for ' + label)
    await sleep(25)
  }
}
export const eq = (a, b) => JSON.stringify(a) === JSON.stringify(b)

/** Starts the Wiistero test peer and exposes its stdout protocol lines. */
export const spawnPeer = (opts) => {
  if (!existsSync(peerExe)) { console.error('missing peer executable: ' + peerExe); process.exit(2) }
  const argv = ['--app', opts.appId, '--room', opts.roomId, '--strategy', opts.strategy,
    '--trickle', opts.trickle === false ? '0' : '1', '--timeout', String(opts.timeout ?? 120)]
  if (opts.relay) argv.push('--relay', opts.relay)
  if (opts.supabaseKey) argv.push('--supabase-key', opts.supabaseKey)
  if (opts.firebasePath) argv.push('--firebase-path', opts.firebasePath)
  if (opts.firebaseAuth) argv.push('--firebase-auth', opts.firebaseAuth)
  if (opts.password) argv.push('--password', opts.password)
  if (opts.stun) argv.push('--stun', opts.stun)
  if (opts.maxUsers) argv.push('--max-users', String(opts.maxUsers))
  if (opts.identityFile) argv.push('--identity-file', opts.identityFile)
  if (opts.caFile) argv.push('--ca-file', opts.caFile)
  if (opts.verifyTls === false) argv.push('--verify-tls', '0')
  if (debug) argv.push('--debug', '1')
  const child = spawn(peerExe, argv, { stdio: ['ignore', 'pipe', 'pipe'], env: { ...process.env, ...(opts.env ?? {}) } })
  const lines = []
  let buf = ''
  child.stdout.on('data', d => {
    buf += d.toString()
    let i
    while ((i = buf.indexOf('\n')) >= 0) {
      const l = buf.slice(0, i).replace(/\r$/, '')
      buf = buf.slice(i + 1)
      lines.push(l)
      if (debug) console.log('   [wiistero] ' + l)
    }
  })
  child.stderr.on('data', d => { if (debug) process.stderr.write('   [wiistero:err] ' + d) })
  const exited = new Promise(res => child.on('exit', code => res(code)))
  return {
    child, lines, exited,
    find: re => lines.find(l => re.test(l)),
    findAll: re => lines.filter(l => re.test(l)),
    wait: (re, ms, label) => until(() => lines.find(l => re.test(l)), ms, label ?? String(re)),
    kill: () => child.kill()
  }
}

export const randomId = prefix => prefix + Math.random().toString(36).slice(2, 8)
