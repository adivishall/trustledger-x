// TrustLedger X QA harness — shared helpers.
//
// SAFETY: every QA program imports this module first. It refuses to run unless
//   * the target is exactly http://127.0.0.1:18180 (never the real instance on 18080), and
//   * QA_DATA_DIR resolves (symlinks followed) to a directory under
//     ~/Library/Application Support/TrustLedgerX/qa-runs/ — never production-demo,
//     a restore-test copy, local-backups or anything else.
// Credentials are read from the QA run's own demo-credentials.txt and are never printed.
import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'

export const BASE = process.env.QA_BASE ?? 'http://127.0.0.1:18180'

export function assertSafeTarget(base, dataDir) {
  if (base !== 'http://127.0.0.1:18180') throw new Error(`REFUSING: QA must target http://127.0.0.1:18180, not ${base}`)
  if (!dataDir) throw new Error('REFUSING: QA_DATA_DIR is not set')
  const root = path.join(os.homedir(), 'Library', 'Application Support', 'TrustLedgerX')
  const qaRoot = fs.realpathSync(path.join(root, 'qa-runs'))
  const real = fs.realpathSync(dataDir)
  for (const part of real.split(path.sep)) {
    if (part === 'production-demo' || part.startsWith('restore-test') || part === 'local-backups') {
      throw new Error(`REFUSING: ${real} is a protected data directory`)
    }
  }
  if (!real.startsWith(qaRoot + path.sep)) throw new Error(`REFUSING: ${real} is not under ${qaRoot}`)
  return real
}

export const DATA_DIR = assertSafeTarget(BASE, process.env.QA_DATA_DIR)
export const ARTIFACTS = process.env.QA_ARTIFACTS ?? path.join(os.tmpdir(), 'tlx-qa-artifacts')
fs.mkdirSync(ARTIFACTS, { recursive: true })

export const creds = Object.fromEntries(fs.readFileSync(path.join(DATA_DIR, 'demo-credentials.txt'), 'utf8').split('\n')
  .filter(l => l && !l.startsWith('#')).map(l => l.trim().split(/\s+/)))

export const tokens = {}
export async function call(method, route, user, body, headers = {}) {
  const h = { Accept: 'application/json', ...headers }
  if (body !== undefined) h['Content-Type'] = 'application/json'
  if (user && tokens[user]) h.Authorization = `Bearer ${tokens[user]}`
  const r = await fetch(BASE + '/api/v2' + route, { method, headers: h, body: body === undefined ? undefined : (typeof body === 'string' ? body : JSON.stringify(body)) })
  const text = await r.text()
  let json = null
  try { json = JSON.parse(text) } catch { json = text }
  return { status: r.status, body: json, data: json?.data, error: json?.error, code: json?.code, headers: r.headers }
}
export async function login(user) {
  const r = await call('POST', '/auth/login', null, { username: user, password: creds[user] })
  if (r.status !== 200) throw new Error(`login ${user} failed: ${r.status} ${r.error}`)
  tokens[user] = r.data.token
  return r.data
}

let pass = 0, fail = 0
export const failures = []
export function check(name, cond, detail = '') {
  if (cond) { pass++; console.log(`  PASS ${name}`) }
  else { fail++; failures.push(`${name} ${detail}`); console.log(`  FAIL ${name} ${detail}`) }
  return !!cond
}
export function section(t) { console.log(`\n== ${t}`) }
export function summary() {
  console.log(`\nRESULT: ${pass} passed, ${fail} failed`)
  if (fail) { console.log(failures.map(f => ' - ' + f).join('\n')); process.exitCode = 1 }
}
export const brief = r => `[${r.status} ${r.code ?? ''} ${typeof r.error === 'string' ? r.error.slice(0, 160) : ''}]`

// Browser automation is optional: point TLX_PLAYWRIGHT at an installed
// playwright/index.mjs (nothing is downloaded by this harness).
export async function loadChromium() {
  const mod = process.env.TLX_PLAYWRIGHT
  if (!mod || !fs.existsSync(mod)) return null
  return (await import(mod)).chromium
}
