// After a restart: persistence + cloned-device (equivocation) detection, suspension, reinstatement.
// Run by scripts/qa/run-qa.sh after it restarts the DISPOSABLE QA server with
// TLX_ALLOW_DEVICE_ATTACK_SIMULATION=1 (never set on the real instance).
import fs from 'node:fs'
import path from 'node:path'
import { ARTIFACTS, BASE, brief, call, check, creds, loadChromium, login, section, summary } from './lib.mjs'
import { ledgerState } from './snapshot.mjs'
for (const u of ['admin', 'operator', 'approver1', 'auditor']) await login(u)
section('Restart persistence')
check('login works after restart (same credentials, keys unchanged)', true)
const before = JSON.parse(fs.readFileSync(path.join(ARTIFACTS, 'pre-restart.json'), 'utf8'))
const after = await ledgerState()
check('transaction count identical after restart', before.transactions === after.transactions, `${before.transactions} -> ${after.transactions}`)
check('chain head identical after restart', before.chainHead === after.chainHead, `${before.chainHead} -> ${after.chainHead}`)
check('every account status and balance identical after restart', JSON.stringify(before.accounts) === JSON.stringify(after.accounts))
check('approval records identical after restart', before.approvals === after.approvals)
const v = await call('POST', '/integrity/verify', 'auditor', { strategy: 'full' })
check('full verification valid after restart, witness consistent', v.data?.status === 'valid' && v.data?.witnessStatus === 'consistent', JSON.stringify(v.data).slice(0, 200))
check('reconciliation balanced after restart', (await call('GET', '/integrity/reconciliation', 'auditor')).data?.status === 'balanced')
check('health reports simulation enabled on this QA run only', (await call('GET', '/health')).data?.deviceAttackSimulation === true)

section('Cloned device: equivocation')
const accts = (await call('GET', '/accounts?kind=customer&pageSize=100', 'admin')).data.items.filter(a => a.currency === 'INR' && a.status === 'active').sort((a, b) => b.balance.minor - a.balance.minor)
const [A, B] = accts
const dev = (await call('POST', '/sync/devices', 'operator', { name: 'Cloned handset (QA)' })).data
await call('POST', `/sync/devices/${dev.id}/online`, 'operator', { online: false })
const e1 = await call('POST', `/sync/devices/${dev.id}/offline-transactions`, 'operator', { amount: '75', sourceAccountId: A.id, destinationAccountId: B.id })
check('genuine offline event #1 recorded', e1.status === 201, brief(e1))
check('operator cannot forge (run_forensics only)', (await call('POST', `/sync/devices/${dev.id}/equivocate`, 'operator', { deviceSeq: 1, amount: '9000', sourceAccountId: A.id, destinationAccountId: B.id })).status === 403)
const f = await call('POST', `/sync/devices/${dev.id}/equivocate`, 'auditor', { deviceSeq: 1, amount: '9000', sourceAccountId: A.id, destinationAccountId: B.id })
check('auditor signs a conflicting event for seq 1 (simulation)', f.status === 201, brief(f))
await call('POST', `/sync/devices/${dev.id}/online`, 'operator', { online: true })
const balA = (await call('GET', `/accounts/${A.id}`, 'admin')).data.balance.minor
const s = await call('POST', `/sync/devices/${dev.id}/sync`, 'operator', {})
check('sync completes and reports the conflict', s.status === 200, brief(s) + JSON.stringify(s.data).slice(0, 200))
const d = (await call('GET', '/sync/devices', 'operator')).data.find(x => x.id === dev.id)
check('device suspended after equivocation', d.status === 'suspended', d.status)
const c = (await call('GET', '/sync/conflicts?status=open', 'approver1')).data.items.find(x => x.deviceIds?.includes(dev.id))
check('equivocation conflict with both signed events as proof', c?.type === 'equivocation' && c.eventIds.length >= 2, JSON.stringify(c).slice(0, 200))
check('first-seen genuine event applied (75.00); forged 9,000.00 held, not applied', balA - (await call('GET', `/accounts/${A.id}`, 'admin')).data.balance.minor === 7500)
  const held = (await call('GET', `/sync/devices/${dev.id}`, 'admin')).data.serverEvents.find(e => e.status === 'equivocation')
  check('held event listed with amount and readable detail', held?.amountMinor === 900000 && /held as proof/.test(held?.detail), JSON.stringify(held))
check('suspended device cannot sync', (await call('POST', `/sync/devices/${dev.id}/sync`, 'operator', {})).status >= 400)
check('notification raised for admins', (await call('GET', '/notifications', 'admin')).data.some(n => /signed two different events/.test(n.message)))
// Browser: an operator sees the conflict but cannot decide it.
const chromium = await loadChromium()
let browser = null
async function pageAs(user) {
  const ctx = await browser.newContext({ viewport: { width: 1440, height: 900 } })
  const page = await ctx.newPage()
  await page.goto(BASE + '/')
  await page.getByLabel(/username/i).fill(user)
  await page.getByLabel(/password/i).fill(creds[user])
  await page.getByRole('button', { name: /sign in/i }).click()
  await page.waitForSelector('nav[aria-label="Main"]')
  await page.goto(`${BASE}/#/sync`)
  await page.getByRole('tab', { name: /Conflicts/ }).click()
  await page.waitForTimeout(400)
  return page
}
if (chromium) {
  browser = await chromium.launch()
  const opPage = await pageAs('operator')
  const row = opPage.locator('tr').filter({ hasText: c.id })
  check('UI: operator sees the conflict as "Awaiting an approver", no Resolve button',
    await row.getByText('Awaiting an approver').isVisible() && !(await row.getByRole('button', { name: 'Resolve' }).isVisible()))
} else console.log('  (browser checks skipped: TLX_PLAYWRIGHT not set)')
const decisions = Object.fromEntries(c.eventIds.map((id, i) => [id, i === 0 ? 'accept' : 'reject']))
check('operator cannot resolve (403)', (await call('POST', `/sync/conflicts/${c.id}/resolve`, 'operator', { decisions, note: 'x' })).status === 403)
const r = await call('POST', `/sync/conflicts/${c.id}/resolve`, 'approver1', { decisions, note: 'Genuine 75.00 spend accepted; forged 9,000.00 rejected' })
check('approver resolves: accept genuine, reject forged', r.status === 200, brief(r))
const balA2 = (await call('GET', `/accounts/${A.id}`, 'admin')).data.balance.minor
check('resolution posts nothing further: total effect is the genuine 75.00 only', balA - balA2 === 7500, `delta=${balA - balA2}`)
check('operator cannot reinstate (403)', (await call('POST', `/sync/devices/${dev.id}/reinstate`, 'operator')).status === 403)
if (browser) {
  const apPage = await pageAs('approver1')
  await apPage.getByRole('button', { name: `Reinstate ${dev.id}` }).click()
  await apPage.locator('[aria-live="polite"]').getByText(/reinstated/).first().waitFor({ timeout: 8000 })
  await apPage.screenshot({ path: path.join(ARTIFACTS, 'approver-reinstates-device.png'), fullPage: true })
  await browser.close()
} else {
  const ri = await call('POST', `/sync/devices/${dev.id}/reinstate`, 'approver1')
  check('approver reinstates the device via API', ri.status === 200, brief(ri))
}
const devAfter = (await call('GET', '/sync/devices', 'operator')).data.find(x => x.id === dev.id)
check('approver reinstated the device (now offline, may sync again)', devAfter.status === 'offline', devAfter.status)
check('ledger balanced and chain valid after conflict resolution', (await call('GET', '/integrity/reconciliation', 'auditor')).data.status === 'balanced' &&
  (await call('POST', '/integrity/verify', 'auditor', { strategy: 'full' })).data.status === 'valid')
summary()
