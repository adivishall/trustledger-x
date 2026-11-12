// End-to-end user journeys through the real React build served by the QA instance (127.0.0.1:18180),
// one isolated browser context per role. Verifies UI result AND the API/database effect.
import fs from 'node:fs'
import path from 'node:path'
import { ARTIFACTS, BASE, loadChromium, call, check, creds, login, section, summary } from './lib.mjs'

const SHOTS = path.join(ARTIFACTS, 'journeys')
fs.mkdirSync(SHOTS, { recursive: true })
const chromium = await loadChromium()
if (!chromium) { console.log('BROWSER TESTS SKIPPED: set TLX_PLAYWRIGHT to an installed playwright/index.mjs'); process.exit(3) }
const browser = await chromium.launch()
const problems = []
const ctxs = {}

async function as(user, size = [1440, 900]) {
  if (ctxs[user]) return ctxs[user]
  const ctx = await browser.newContext({ viewport: { width: size[0], height: size[1] }, acceptDownloads: true })
  const page = await ctx.newPage()
  page.on('pageerror', e => problems.push(`${user} pageerror ${e.message}`))
  page.on('console', m => { if (m.type() === 'error') problems.push(`${user} console ${m.text().slice(0, 160)}`) })
  page.on('response', r => { if (r.status() >= 500) problems.push(`${user} HTTP ${r.status()} ${r.url()}`) })
  await page.goto(BASE + '/')
  await page.getByLabel(/username/i).fill(user)
  await page.getByLabel(/password/i).fill(creds[user])
  await page.getByRole('button', { name: /sign in/i }).click()
  await page.waitForSelector('nav[aria-label="Main"]')
  ctxs[user] = page
  return page
}
const go = async (page, hash) => { const url = `${BASE}/#/${hash}`; if (page.url() === url) await page.reload(); else await page.goto(url); await page.waitForLoadState('networkidle').catch(() => {}); await page.waitForTimeout(300) }
const toast = async (page, re) => { try { await page.locator('[aria-live="polite"]').getByText(re).first().waitFor({ timeout: 8000 }); return true } catch { return false } }
const dialog = page => page.getByRole('dialog')
const shot = (page, name) => page.screenshot({ path: `${SHOTS}/${name}.png`, fullPage: true })
const step = async (name, fn) => { try { await fn() } catch (e) { check(`${name} (completed without exception)`, false, String(e.message).split('\n')[0].slice(0, 300)); for (const [u, p] of Object.entries(ctxs)) await p.screenshot({ path: `${SHOTS}/FAIL-${name}-${u}.png` }).catch(() => {}) } }

await login('admin'); await login('auditor'); await login('operator')
const accts = (await call('GET', '/accounts?kind=customer&pageSize=100', 'admin')).data.items
const rich = accts.filter(a => a.currency === 'INR' && a.status === 'active').sort((a, b) => b.balance.minor - a.balance.minor)
const SRC = rich[0], DST = rich[1]
let txnId, rejId

section('Login and session')
await step('login', async () => {
  const p = await browser.newPage()
  await p.goto(BASE + '/')
  await p.getByLabel(/username/i).fill('auditor'); await p.getByLabel(/password/i).fill('wrong-password-123')
  await p.getByRole('button', { name: /sign in/i }).click()
  check('wrong password shows an error, stays on login', await p.locator('#login-error').waitFor({ timeout: 5000 }).then(() => true, () => false))
  await shot(p, 'login-error')
  await p.close()
  const op = await as('operator')
  check('operator signed in, sees own name', (await op.locator('aside').innerText()).includes('Operator'))
  await op.reload(); await op.waitForSelector('nav[aria-label="Main"]')
  check('session survives reload (sessionStorage)', true)
})

section('Maker: create a high-value transfer through the form')
await step('create', async () => {
  const op = await as('operator')
  await go(op, 'transactions')
  const btn = op.getByRole('button', { name: 'New transaction' })
  await btn.click()
  const d = dialog(op)
  await d.getByRole('button', { name: 'Submit' }).click()
  check('empty form shows field errors', await d.getByText('Choose a source account.').isVisible())
  await d.press('Escape').catch(() => {})
  await op.keyboard.press('Escape')
  await op.waitForTimeout(200)
  check('Escape closes the dialog', !(await dialog(op).isVisible().catch(() => false)))
  check('focus returns to the opener', await btn.evaluate(b => b === document.activeElement))
  await btn.click()
  await d.getByRole('radio', { name: 'Transfer' }).click()
  await d.getByLabel('Source account').selectOption(SRC.id)
  await d.getByLabel('Destination account').selectOption(DST.id)
  await d.getByLabel(/^Amount/).fill('12.345')
  await d.getByRole('button', { name: 'Submit' }).click()
  check('3-decimal INR amount rejected in form', await d.getByText(/at most 2 decimal/).isVisible())
  await d.getByLabel(/^Amount/).fill('60000')
  await d.getByLabel('Memo').fill('UI journey: supplier advance')
  await shot(op, 'new-transaction-form')
  await d.getByRole('button', { name: 'Submit' }).click()
  await op.waitForURL(/#\/transactions\/TXN-/)
  txnId = op.url().split('/').pop()
  check('lands on detail page, Pending Approval', await toast(op, /approval\(s\) required|Pending Approval/))
  const api = (await call('GET', `/transactions/${txnId}`, 'auditor')).data
  check('API: state pending_approval, 2 approvals required, memo stored', api.state === 'pending_approval' && api.requiredApprovals === 2 && api.memo === 'UI journey: supplier advance')
  check('operator sees no Approve button (separation of duties)', !(await op.getByRole('button', { name: 'Approve' }).isVisible()))
  await shot(op, 'txn-pending')
})

section('Checker 1 approves from the Authorization center')
await step('approve1', async () => {
  const ap = await as('approver1')
  await go(ap, 'authorization')
  const card = ap.getByText(txnId, { exact: false }).first().locator('xpath=ancestor::section[1]')
  await card.getByRole('button', { name: 'Approve' }).click()
  await dialog(ap).getByRole('button', { name: 'Sign with my key' }).click()
  check('toast: signature recorded', await toast(ap, /Signature recorded/))
  const api = (await call('GET', `/transactions/${txnId}`, 'auditor')).data
  check('API: 1 valid Ed25519 approval bound to v1 digest', api.validApprovals === 1 && api.approvals[0].signatureValid && api.approvals[0].digest === api.digest)
  await ap.waitForTimeout(300)
  check('card now says already signed', await ap.getByText('You have already signed this version.').first().isVisible())
  await shot(ap, 'authorization-after-sign')
})

section('Checker 2 approves from the transaction page; maker executes')
await step('approve2+execute', async () => {
  const ap2 = await as('approver2')
  await go(ap2, `transactions/${txnId}`)
  await ap2.getByRole('button', { name: 'Approve' }).click()
  await dialog(ap2).getByRole('button', { name: 'Sign approval' }).click()
  check('quorum reached', await toast(ap2, /Approval signed/))
  check('approver has no Execute button', !(await ap2.getByRole('button', { name: 'Execute' }).isVisible()))
  const op = await as('operator')
  await go(op, `transactions/${txnId}`)
  const before = (await call('GET', `/accounts/${SRC.id}`, 'admin')).data.balance.minor
  await op.getByRole('button', { name: 'Execute' }).click()
  check('toast: executed and posted', await toast(op, /Executed and posted/))
  const after = (await call('GET', `/accounts/${SRC.id}`, 'admin')).data.balance.minor
  check('API: source debited exactly 60,000.00', before - after === 6000000)
  await op.getByRole('tab', { name: /Journal/ }).click()
  await op.waitForTimeout(300)
  await shot(op, 'txn-completed-ledger')
  const page = await op.locator('main').innerText()
  check('ledger tab shows debit and credit legs', /debit/i.test(page) && /credit/i.test(page))
})

section('Refund through the UI')
await step('refund', async () => {
  const op = await as('operator')
  await op.getByRole('button', { name: 'Refund' }).click()
  const d = dialog(op)
  await d.getByLabel(/^Amount/).fill('2500')
  await d.getByLabel('Memo').fill('Partial return of advance')
  await d.getByRole('button', { name: 'Submit refund' }).click()
  check('toast: refund submitted', await toast(op, /Refund submitted/))
  const api = (await call('GET', `/transactions/${txnId}`, 'auditor')).data
  check('API: refunded 2,500.00 and linked compensation', api.refunded.minor === 250000 && api.compensations.length === 1)
})

section('Dispute: upheld, compensation pending approval, then settled')
await step('dispute', async () => {
  const op = await as('operator')
  await go(op, `transactions/${txnId}`)
  await op.getByRole('button', { name: 'Dispute' }).click()
  const d = dialog(op)
  check('Open dispute disabled without a reason', await d.getByRole('button', { name: 'Open dispute' }).isDisabled())
  await d.getByLabel(/What is disputed/).fill('Supplier did not deliver the goods')
  await d.getByRole('button', { name: 'Open dispute' }).click()
  check('toast: dispute opened', await toast(op, /Dispute opened/))
  await go(op, `transactions/${txnId}`)
  await op.getByRole('tab', { name: /Related/ }).click()
  await op.getByLabel('Decision note').fill('Supplier confirmed non-delivery')
  await op.getByRole('button', { name: 'Uphold' }).click()
  check('toast: upheld, compensation waiting for approval', await toast(op, /waiting for approval/))
  await op.waitForTimeout(400)
  check('card says compensation pending, not settled', await op.getByText('Upheld — compensation pending').isVisible())
  const disp = (await call('GET', `/transactions/${txnId}`, 'auditor')).data.disputes[0]
  check('API: original still disputed, refund of remainder pending approval', disp.settlement === 'awaiting_compensation' &&
    (await call('GET', `/transactions/${txnId}`, 'auditor')).data.state === 'disputed' && disp.compensationState === 'pending_approval')
  const comp = disp.compensatingTransactionId
  await login('approver1'); await login('approver2')
  await call('POST', `/transactions/${comp}/approve`, 'approver1', { reason: 'Delivery note missing' })
  await call('POST', `/transactions/${comp}/approve`, 'approver2', { reason: 'Agreed' })
  await go(op, `transactions/${comp}`)
  await op.getByRole('button', { name: 'Execute' }).click()
  check('compensation executed', await toast(op, /Executed and posted/))
  await go(op, `transactions/${txnId}`)
  await op.getByRole('tab', { name: /Related/ }).click()
  check('card now says settled', await op.getByText('Upheld — settled').isVisible())
  const after = (await call('GET', `/transactions/${txnId}`, 'auditor')).data
  check('API: original back to completed and fully refunded', after.state === 'completed' && after.refunded.minor === after.amount.minor)
  check('fully refunded: no Refund/Reverse/Dispute buttons offered', !(await op.getByRole('button', { name: 'Refund' }).isVisible()) &&
    !(await op.getByRole('button', { name: 'Reverse' }).isVisible()) && !(await op.getByRole('button', { name: 'Dispute' }).isVisible()))
  await shot(op, 'dispute-settled')
})

section('Rejection requires a reason')
await step('reject', async () => {
  const op = await as('operator')
  const r = await call('POST', '/transactions', 'operator', { kind: 'transfer', amount: '55000', currency: 'INR', sourceAccountId: SRC.id, destinationAccountId: DST.id })
  rejId = r.data.id
  const ap = await as('approver1')
  await go(ap, `transactions/${rejId}`)
  await ap.getByRole('button', { name: 'Reject' }).click()
  const btn = dialog(ap).getByRole('button', { name: 'Reject' })
  check('Reject disabled without a reason', await btn.isDisabled())
  await dialog(ap).getByLabel(/reason/i).fill('No purchase order attached')
  await btn.click()
  check('toast: rejected', await toast(ap, /Rejected\./))
  check('API: state rejected', (await call('GET', `/transactions/${rejId}`, 'auditor')).data.state === 'rejected')
})

section('Evidence export, download and independent verification')
await step('evidence', async () => {
  const au = await as('auditor')
  await go(au, `evidence/${txnId}`)
  const [dl] = await Promise.all([au.waitForEvent('download', { timeout: 8000 }), au.getByRole('button', { name: /Export & download/ }).click()])
  const file = `${SHOTS}/${dl.suggestedFilename()}`
  await dl.saveAs(file)
  const pkg = JSON.parse(fs.readFileSync(file, 'utf8'))
  check('downloaded package is the transaction evidence', pkg.transaction?.id === txnId && pkg.approvals?.length === 2)
  const ta = au.getByLabel('Package JSON')
  if (!(await ta.inputValue())) await ta.fill(JSON.stringify(pkg))
  await au.getByRole('button', { name: /Verify package/ }).click()
  check('report shows VERIFIED', await toast(au, /Result: VERIFIED$/))
  await shot(au, 'evidence-verified')
  const tampered = JSON.stringify(pkg).replace(`"amountMinor":${pkg.transaction.amountMinor}`, `"amountMinor":${pkg.transaction.amountMinor + 1}`)
  await ta.fill(tampered)
  await au.getByRole('button', { name: /Verify package/ }).click()
  await au.waitForTimeout(800)
  const txt = await au.locator('main').innerText()
  check('tampered package reported as failed', /FAIL|INVALID|TAMPER/i.test(txt) && !/\bVERIFIED\b(?!_)/.test(txt.split('Verification report')[1] ?? ''))
  await shot(au, 'evidence-tampered')
})

section('Integrity center')
await step('integrity', async () => {
  const au = await as('auditor')
  await go(au, 'integrity')
  const runsBefore = (await call('GET', '/integrity/runs', 'auditor')).data.total
  await au.getByRole('button', { name: 'Run verification' }).click()
  check('toast: full verification passed', await toast(au, /verification passed/))
  await au.waitForTimeout(500)
  check('API: a new verification run recorded, valid', (await call('GET', '/integrity/runs', 'auditor')).data.total === runsBefore + 1 &&
    (await call('GET', '/integrity/runs?pageSize=1', 'auditor')).data.items[0].status === 'valid')
  await au.getByRole('button', { name: 'Request checkpoint' }).click()
  check('checkpoint toast', await toast(au, /co-signed by 1 witness/))
  await shot(au, 'integrity')
})

section('Forensic investigation (sandbox) and live investigation')
await step('forensics', async () => {
  const au = await as('auditor')
  await go(au, 'investigations')
  const head = (await call('GET', '/integrity/chain?limit=1', 'auditor')).data.headSeq
  await au.getByLabel('Attack scenario').selectOption('record_deletion')
  await au.getByRole('button', { name: 'Run in sandbox' }).click()
  await au.waitForURL(/#\/investigations\/INC-/, { timeout: 15000 })
  await au.getByText('Hash evidence').waitFor()
  const txt = await au.locator('main').innerText()
  check('incident page: assessment, timeline, affected records, hashes', ['Assessment', 'Investigation timeline', 'Affected records', 'Hash evidence'].every(t => txt.includes(t)))
  check('findings name sequence_gap and witness divergence', /sequence.gap/i.test(txt) && /witness/i.test(txt))
  await shot(au, 'incident-record-deletion')
  const [dl] = await Promise.all([au.waitForEvent('download', { timeout: 8000 }), au.getByRole('button', { name: 'Forensic report' }).click()])
  check('forensic report downloads as markdown', dl.suggestedFilename().endsWith('.md'))
  await go(au, 'investigations')
  await au.getByRole('button', { name: 'Investigate live ledger' }).click()
  check('live investigation reports clean', await toast(au, /verified clean/))
  const head2 = (await call('GET', '/integrity/chain?limit=1', 'auditor')).data.headSeq
  check('live ledger unchanged by sandbox attack (only audit events added)', head2 >= head && (await call('POST', '/integrity/verify', 'auditor', { strategy: 'full' })).data.status === 'valid')
})

section('Accounts: open, freeze, unfreeze (admin)')
await step('accounts', async () => {
  const ad = await as('admin')
  await go(ad, 'accounts')
  await ad.getByRole('button', { name: 'Open account' }).click()
  await dialog(ad).getByLabel('Account holder').fill('UI Journey Holder')
  await dialog(ad).getByRole('button', { name: 'Open', exact: true }).click()
  check('account opened toast', await toast(ad, /Account ACC-\w+ opened/))
  await go(ad, 'accounts')
  await ad.getByLabel('Search accounts by holder or ID').fill('journey')
  await ad.waitForTimeout(700)
  check('search finds new account', await ad.getByText('UI Journey Holder').first().isVisible())
  await ad.getByText('UI Journey Holder').first().click()
  await ad.waitForURL(/#\/accounts\/ACC-/)
  const id = ad.url().split('/').pop()
  await ad.getByRole('button', { name: 'Freeze' }).click()
  await dialog(ad).getByRole('button', { name: 'Freeze account' }).click()
  check('freeze toast', await toast(ad, /Account frozen/))
  check('API: account frozen', (await call('GET', `/accounts/${id}`, 'admin')).data.status === 'frozen')
  await ad.getByRole('button', { name: 'Unfreeze' }).click()
  check('API: account active again', await (async () => { await ad.waitForTimeout(500); return (await call('GET', `/accounts/${id}`, 'admin')).data.status === 'active' })())
  await shot(ad, 'account-detail')
})

section('Sync center: device, envelope, offline spend, sync')
await step('sync', async () => {
  const op = await as('operator')
  await go(op, 'sync')
  await op.getByLabel('New device name').fill('UI journey handset')
  await op.getByRole('button', { name: /Register device/ }).click()
  check('device registered', await toast(op, /registered with its own Ed25519 key/))
  await op.getByText('UI journey handset').first().click()
  await op.waitForURL(/#\/sync\/DEV-/)
  const dev = op.url().split('/').pop()
  await op.getByLabel('Envelope account').selectOption(SRC.id)
  await op.getByLabel('Envelope amount').fill('500')
  await op.getByRole('button', { name: 'Issue envelope' }).click()
  check('envelope issued', await toast(op, /Envelope issued and signed/))
  await op.getByRole('button', { name: 'Disconnect' }).click()
  await op.waitForTimeout(500)
  await op.getByLabel('From account').selectOption(SRC.id)
  await op.getByLabel('To account').selectOption(DST.id)
  await op.getByLabel(/Amount \(INR\)/).fill('120')
  await op.getByRole('button', { name: 'Record on device' }).click()
  check('offline spend recorded (envelope-covered, locally final)', await toast(op, /covered by a spending envelope/))
  await op.getByRole('button', { name: 'Reconnect' }).click()
  await op.waitForTimeout(500)
  await op.getByRole('button', { name: 'Sync now' }).click()
  check('sync toast: 1 applied', await toast(op, /Merged: 1 applied/))
  const d = (await call('GET', `/sync/devices/${dev}`, 'admin')).data
  check('API: device has 1 merged event, signed session receipt', d.serverEvents.length >= 1 && d.sessions.items.length >= 1)
  await shot(op, 'sync-device')
})

section('Mobile navigation (390 x 844)')
await step('mobile', async () => {
  const ctx = await browser.newContext({ viewport: { width: 390, height: 844 } })
  const m = await ctx.newPage()
  await m.goto(BASE + '/')
  await m.getByLabel(/username/i).fill('approver2'); await m.getByLabel(/password/i).fill(creds.approver2)
  await m.getByRole('button', { name: /sign in/i }).click()
  await m.getByRole('button', { name: 'Open menu' }).click()
  await m.locator('nav[aria-label="Main"]').getByRole('link', { name: 'Authorization' }).click()
  await m.waitForURL(/authorization/)
  await m.waitForTimeout(400)
  const navHidden = await m.evaluate(() => document.querySelector('aside').getBoundingClientRect().right <= 0)
  check('menu closes after navigating', navHidden)
  check('no horizontal scroll', await m.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth))
  await m.screenshot({ path: `${SHOTS}/mobile-authorization.png` })
  await go(m, `transactions/${txnId}`)
  await m.screenshot({ path: `${SHOTS}/mobile-txn-detail.png`, fullPage: true })
  check('detail page fits mobile width', await m.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth))
  await ctx.close()
})

section('Sign out')
await step('logout', async () => {
  const au = await as('auditor')
  await au.getByRole('button', { name: 'Sign out' }).click()
  await au.getByLabel(/username/i).waitFor()
  check('signed out to login page', true)
})

await browser.close()
check('no runtime errors / 5xx during journeys', problems.length === 0, problems.slice(0, 8).join(' | '))
summary()
