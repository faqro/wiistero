// Rehearses the hardware test workflow without a console: starts the desktop build of the hardware agent and runs
// run-hardware.mjs against it over loopback. Used by CI; handy locally too.
//
//   node rehearse.mjs [extra run-hardware.mjs options]
import { spawn } from 'node:child_process'
import { existsSync } from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

const here = path.dirname(fileURLToPath(import.meta.url))
const exe = process.platform === 'win32' ? 'wiistero_hwtest_agent.exe' : 'wiistero_hwtest_agent'
const agentPath = process.env.WIISTERO_AGENT || path.resolve(here, '../../build/tests/hardware', exe)
if (!existsSync(agentPath)) { console.error('missing agent executable: ' + agentPath + ' (set WIISTERO_AGENT)'); process.exit(2) }

const port = process.env.WIISTERO_HW_PORT || '7777'
// The agent retries until the orchestrator listens, so the start order does not matter.
const agent = spawn(agentPath, ['--host', '127.0.0.1', '--port', port], { stdio: 'ignore' })
const orchestrator = spawn(process.execPath, [path.join(here, 'run-hardware.mjs'), '--lan-ip', '127.0.0.1', '--port', port,
  '--timeout-scale', '1', ...process.argv.slice(2)], { stdio: 'inherit' })
orchestrator.on('exit', code => { agent.kill(); process.exit(code ?? 1) })
