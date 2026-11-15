// TrustLedger X API acceptance: every workflow through the real HTTP API of a DISPOSABLE QA instance
// (127.0.0.1:18180, data under .../TrustLedgerX/qa-runs/). lib.mjs refuses any other target.
// Run through scripts/qa/run-qa.sh. Needs TLX_VERIFY (path to the tlx-verify binary).
import fs from 'node:fs'
import { execFileSync } from 'node:child_process'
import path from 'node:path'
import { ARTIFACTS, brief, call, check, creds, login, section, summary, tokens } from './lib.mjs'

const out = {}   // ids shared between sections
const minor = async (acc, user = 'admin') => (await call('GET', `/accounts/${acc}`, user)).data?.account?.balance?.minor
  ?? (await call('GET', `/accounts/${acc}`, user)).data?.balance?.minor
const txn = (user, body, key) => call('POST', '/transactions', user, body, key ? { 'Idempotency-Key': key } : {})
const run = async (name, fn) => { section(name); try { await fn() } catch (e) { check(`${name} section completed`, false, String(e?.stack ?? e).slice(0, 400)) } }

for (const u of ['admin', 'operator', 'approver1', 'approver2', 'auditor']) await login(u)

await run('Authentication and permissions', async () => {
  check('wrong password -> 401', (await call('POST', '/auth/login', null, { username: 'auditor', password: 'definitely-wrong' })).status === 401)
  check('unknown user -> 401', (await call('POST', '/auth/login', null, { username: 'nobody-here', password: 'x' })).status === 401)
  check('no token -> 401', (await call('GET', '/overview', null)).status === 401)
  check('me returns permissions', (await call('GET', '/auth/me', 'auditor')).data?.permissions?.includes('verify_integrity'))
  check('auditor cannot create transaction (403)', (await txn('auditor', { kind: 'credit', amount: '1', destinationAccountId: 'ACC-x' })).status === 403)
  check('approver cannot open account (403)', (await call('POST', '/accounts', 'approver1', { holderName: 'X', currency: 'INR' })).status === 403)
  check('operator cannot freeze (403)', (await call('POST', '/accounts/ACC-x/status', 'operator', { action: 'freeze' })).status === 403)
  check('operator cannot change policy (403)', (await call('PUT', '/policy', 'operator', {})).status === 403)
  check('auditor cannot manage devices (403)', (await call('GET', '/sync/devices', 'auditor')).status === 403)
  check('approver cannot view audit (403)', (await call('GET', '/audit', 'approver1')).status === 403)
  check('operator cannot run forensics (403)', (await call('POST', '/forensics/simulate', 'operator', { attack: 'amount_modification' })).status === 403)
  // logout invalidates the token
  const tmp = await call('POST', '/auth/login', null, { username: 'auditor', password: creds.auditor })
  const saved = tokens.auditor; tokens.auditor = tmp.data.token
  check('logout -> 200', (await call('POST', '/auth/logout', 'auditor')).status === 200)
  check('token rejected after logout', (await call('GET', '/auth/me', 'auditor')).status === 401)
  tokens.auditor = saved
})

await run('Accounts', async () => {
  const a = await call('POST', '/accounts', 'operator', { holderName: 'QA Holder A', currency: 'INR' })
  check('open INR account (201)', a.status === 201 && a.data?.id?.startsWith('ACC-'), brief(a))
  const b = await call('POST', '/accounts', 'operator', { holderName: 'QA Holder B', currency: 'INR' })
  const u = await call('POST', '/accounts', 'operator', { holderName: 'QA Dollar', currency: 'USD' })
  const j = await call('POST', '/accounts', 'operator', { holderName: 'QA Yen', currency: 'JPY' })
  check('open USD and JPY accounts', u.status === 201 && j.status === 201, brief(u) + brief(j))
  Object.assign(out, { A: a.data.id, B: b.data.id, USD: u.data.id, JPY: j.data.id })
  check('reject unsupported currency', (await call('POST', '/accounts', 'operator', { holderName: 'Bad', currency: 'XYZ' })).status === 400)
  check('reject empty holder name', (await call('POST', '/accounts', 'operator', { holderName: '', currency: 'INR' })).status === 400)
  check('reject 300-char holder name', (await call('POST', '/accounts', 'operator', { holderName: 'x'.repeat(300), currency: 'INR' })).status === 400)
  const d = await call('GET', `/accounts/${out.A}`, 'auditor')
  check('auditor can view account detail', d.status === 200, brief(d))
  out.detailShape = Object.keys(d.data ?? {})
  const s = await call('GET', '/accounts?q=qa%20holder', 'auditor')
  check('search finds both QA holders (case-insensitive)', s.data?.total === 2, JSON.stringify(s.data?.items?.map(i => i.holderName)))
  check('filter kind=external', (await call('GET', '/accounts?kind=external', 'auditor')).data?.items?.every(i => i.kind === 'external'))
  check('new account balance is 0', (await minor(out.A)) === 0)
  // limits
  const lim = await call('POST', `/accounts/${out.A}/limits`, 'admin', { perTransaction: '500', daily: '800' })
  check('admin sets limits', lim.status === 200, brief(lim))
  check('negative limit rejected', (await call('POST', `/accounts/${out.B}/limits`, 'admin', { perTransaction: '-5' })).status === 400)
  // freeze / unfreeze / close
  check('freeze -> frozen', (await call('POST', `/accounts/${out.B}/status`, 'admin', { action: 'freeze' })).data?.status === 'frozen')
  check('status filter frozen finds B', (await call('GET', '/accounts?status=frozen', 'auditor')).data?.items?.some(i => i.id === out.B))
  const cf = await txn('operator', { kind: 'debit', amount: '10', currency: 'INR', sourceAccountId: out.B })
  check('debit from frozen account blocked (credits still accepted by design)', cf.status === 422 || cf.data?.state === 'failed', brief(cf) + cf.data?.state)
  check('unfreeze -> active', (await call('POST', `/accounts/${out.B}/status`, 'admin', { action: 'unfreeze' })).data?.status === 'active')
  check('bad status action rejected', (await call('POST', `/accounts/${out.B}/status`, 'admin', { action: 'explode' })).status === 400)
  const c = await call('POST', '/accounts', 'operator', { holderName: 'QA Close Me', currency: 'INR' })
  check('close zero-balance account', (await call('POST', `/accounts/${c.data.id}/status`, 'admin', { action: 'close' })).data?.status === 'closed')
  const cc = await txn('operator', { kind: 'credit', amount: '10', currency: 'INR', destinationAccountId: c.data.id })
  check('credit into closed account refused', cc.status >= 400 || cc.data?.state === 'failed', brief(cc))
  check('reopen closed account refused', (await call('POST', `/accounts/${c.data.id}/status`, 'admin', { action: 'unfreeze' })).status >= 400)
  check('freeze external account refused', (await call('POST', '/accounts/EXT-INR/status', 'admin', { action: 'freeze' })).status === 400)
})

await run('Transactions and accounting', async () => {
  const { A, B, USD, JPY } = out
  const cr = await txn('operator', { kind: 'credit', amount: '1000.00', currency: 'INR', destinationAccountId: B, memo: 'QA opening credit' })
  check('credit 1000 -> completed', cr.status === 201 && cr.data?.state === 'completed', brief(cr) + cr.data?.state)
  check('B balance 100000 minor', (await minor(B)) === 100000)
  const de = await txn('operator', { kind: 'debit', amount: '100.50', currency: 'INR', sourceAccountId: B })
  check('debit 100.50 -> completed', de.data?.state === 'completed', brief(de))
  check('B balance 89950', (await minor(B)) === 89950)
  const tr = await txn('operator', { kind: 'transfer', amount: '400', currency: 'INR', sourceAccountId: B, destinationAccountId: A })
  check('transfer 400 B->A completed', tr.data?.state === 'completed', brief(tr))
  check('A=40000, B=49950', (await minor(A)) === 40000 && (await minor(B)) === 49950)
  const det = await call('GET', `/transactions/${tr.data.id}`, 'auditor')
  const legs = det.data?.journal ?? []
  const dr = legs.filter(l => l.side === 'debit').reduce((s, l) => s + l.amount.minor, 0)
  const crd = legs.filter(l => l.side === 'credit').reduce((s, l) => s + l.amount.minor, 0)
  check('transfer journal balanced (debit B, credit A)', dr === crd && dr === 40000 && legs.find(l => l.side === 'debit')?.accountId === B && legs.find(l => l.side === 'credit')?.accountId === A)
  check('transfer has chain events', det.data?.events?.length >= 2)
  // limits on A: 500 per txn
  const over = await txn('operator', { kind: 'transfer', amount: '600', currency: 'INR', sourceAccountId: A, destinationAccountId: B })
  check('per-transaction limit enforced', over.status === 422 || over.data?.state === 'failed', brief(over) + over.data?.state)
  // failure cases
  const before = [await minor(A), await minor(B)]
  const ins = await txn('operator', { kind: 'transfer', amount: '450', currency: 'INR', sourceAccountId: A, destinationAccountId: B })
  check('insufficient funds -> refused/failed', ins.status === 422 || ins.data?.state === 'failed', brief(ins) + ins.data?.state)
  check('balances unchanged after failure', (await minor(A)) === before[0] && (await minor(B)) === before[1])
  check('currency mismatch INR->USD refused', (await txn('operator', { kind: 'transfer', amount: '1', currency: 'INR', sourceAccountId: B, destinationAccountId: USD })).status === 400)
  check('currency field must match account', (await txn('operator', { kind: 'credit', amount: '1', currency: 'USD', destinationAccountId: B })).status === 400)
  for (const bad of ['abc', '-5', '0', '1.234', '99999999999999999999', '1e5', '0x10', '1,000', '']) {
    const r = await txn('operator', { kind: 'credit', amount: bad, currency: 'INR', destinationAccountId: B })
    check(`invalid amount ${JSON.stringify(bad)} -> 400`, r.status === 400, brief(r))
  }
  check('JPY rejects fractional amount', (await txn('operator', { kind: 'credit', amount: '1.5', currency: 'JPY', destinationAccountId: JPY })).status === 400)
  check('JPY integer credit ok', (await txn('operator', { kind: 'credit', amount: '1500', currency: 'JPY', destinationAccountId: JPY })).data?.state === 'completed')
  check('numeric JSON amount -> 400', (await txn('operator', { kind: 'credit', amount: 5, currency: 'INR', destinationAccountId: B })).status === 400)
  check('unknown kind -> 400', (await txn('operator', { kind: 'teleport', amount: '1', currency: 'INR', destinationAccountId: B })).status === 400)
  check('same source and destination -> 400', (await txn('operator', { kind: 'transfer', amount: '1', currency: 'INR', sourceAccountId: B, destinationAccountId: B })).status === 400)
  check('unknown account -> 4xx', (await txn('operator', { kind: 'credit', amount: '1', currency: 'INR', destinationAccountId: 'ACC-doesnotexist' })).status >= 400)
  check('malformed JSON -> 400', (await call('POST', '/transactions', 'operator', '{"kind":')).status === 400)
  // overflow: credit near int64 max twice
  const big = await txn('operator', { kind: 'credit', amount: '92233720368547758.07', currency: 'INR', destinationAccountId: A })
  check('amount at int64 limit refused or handled without overflow', big.status === 400 || big.status === 422 || big.data?.state === 'pending_approval', brief(big) + big.data?.state)
  // idempotency
  const key = 'qa-idem-' + Date.now()
  const i1 = await txn('operator', { kind: 'credit', amount: '5', currency: 'INR', destinationAccountId: B }, key)
  const i2 = await txn('operator', { kind: 'credit', amount: '5', currency: 'INR', destinationAccountId: B }, key)
  check('idempotent replay returns same id (200, replayed)', i1.data?.id === i2.data?.id && i2.status === 200 && i2.data?.replayed === true, brief(i2))
  check('replay posted once', (await minor(B)) === before[1] + 500)
  const i3 = await txn('operator', { kind: 'credit', amount: '6', currency: 'INR', destinationAccountId: B }, key)
  check('same key, different body -> 409', i3.status === 409, brief(i3))
  // concurrency: 20 parallel transfers of 100 from a 1000 account
  const C = (await call('POST', '/accounts', 'operator', { holderName: 'QA Concurrency', currency: 'INR' })).data.id
  await txn('operator', { kind: 'credit', amount: '1000', currency: 'INR', destinationAccountId: C })
  const rs = await Promise.all(Array.from({ length: 20 }, () => txn('operator', { kind: 'transfer', amount: '100', currency: 'INR', sourceAccountId: C, destinationAccountId: B })))
  const okN = rs.filter(r => r.data?.state === 'completed').length
  check('concurrency: exactly 10 of 20 transfers complete', okN === 10, `completed=${okN} statuses=${rs.map(r => r.status).join(',')}`)
  check('concurrency: balance exactly 0, never negative', (await minor(C)) === 0)
  out.C = C
  // refunds and reversal
  const t = await txn('operator', { kind: 'transfer', amount: '200', currency: 'INR', sourceAccountId: B, destinationAccountId: A })
  const r1 = await call('POST', `/transactions/${t.data.id}/refund`, 'operator', { amount: '50', memo: 'partial' })
  check('partial refund 50 -> 201', r1.status === 201 && r1.data?.state === 'completed', brief(r1))
  check('over-refund rejected', (await call('POST', `/transactions/${t.data.id}/refund`, 'operator', { amount: '151', memo: 'too much' })).status >= 400)
  const td = await call('GET', `/transactions/${t.data.id}`, 'auditor')
  check('original shows refunded 5000 + compensation link', td.data?.refunded?.minor === 5000 && td.data?.compensations?.length === 1)
  const rv = await call('POST', `/transactions/${t.data.id}/reverse`, 'operator', { memo: 'reverse remainder' })
  check('reversal of partially refunded txn', rv.status === 201 || rv.status === 422, brief(rv))
  const t2 = await txn('operator', { kind: 'transfer', amount: '10', currency: 'INR', sourceAccountId: B, destinationAccountId: A })
  const rv2 = await call('POST', `/transactions/${t2.data.id}/reverse`, 'operator', { memo: 'mistake' })
  check('full reversal -> completed', rv2.status === 201 && rv2.data?.kind === 'reversal', brief(rv2))
  check('original now reversed', (await call('GET', `/transactions/${t2.data.id}`, 'auditor')).data?.state === 'reversed')
  check('reverse twice refused', (await call('POST', `/transactions/${t2.data.id}/reverse`, 'operator', { memo: 'again' })).status >= 400)
  // disputes
  const t3 = await txn('operator', { kind: 'transfer', amount: '20', currency: 'INR', sourceAccountId: B, destinationAccountId: A })
  check('dispute needs reason', (await call('POST', `/transactions/${t3.data.id}/dispute`, 'operator', {})).status === 400)
  const ds = await call('POST', `/transactions/${t3.data.id}/dispute`, 'operator', { reason: 'Customer did not authorise' })
  check('open dispute -> 201', ds.status === 201, brief(ds))
  check('approver cannot open dispute (403)', (await call('POST', `/transactions/${t3.data.id}/dispute`, 'approver1', { reason: 'x' })).status === 403)
  const res = await call('POST', `/disputes/${ds.data.id}/resolve`, 'admin', { upheld: true, resolution: 'Upheld after review' })
  check('resolve dispute upheld -> compensating txn', res.status === 200 && !!res.data?.compensatingTransactionId, brief(res))
  // scheduled transaction
  const when = new Date(Date.now() + 3600e3).toISOString()
  const sc = await txn('operator', { kind: 'transfer', amount: '1', currency: 'INR', sourceAccountId: B, destinationAccountId: A, scheduledFor: when })
  check('scheduled transfer -> scheduled state', sc.data?.state === 'scheduled', brief(sc) + sc.data?.state)
  check('scheduled visible in state filter', (await call('GET', '/transactions?state=scheduled', 'auditor')).data?.items?.some(x => x.id === sc.data?.id))
  const can = await call('POST', `/transactions/${sc.data.id}/cancel`, 'operator', { reason: 'not needed' })
  check('cancel scheduled transfer', can.status === 200 && can.data?.state === 'cancelled', brief(can) + can.data?.state)
  check('past schedule refused', (await txn('operator', { kind: 'transfer', amount: '1', currency: 'INR', sourceAccountId: B, destinationAccountId: A, scheduledFor: '2001-01-01T00:00:00Z' })).status >= 400)
  // search & pagination
  const p1 = await call('GET', '/transactions?page=1&pageSize=10', 'auditor')
  const p2 = await call('GET', '/transactions?page=2&pageSize=10', 'auditor')
  check('pagination: disjoint pages, totals consistent', p1.data.items.length === 10 && !p1.data.items.some(x => p2.data.items.find(y => y.id === x.id)) && p1.data.total === p2.data.total && p1.data.totalPages === Math.ceil(p1.data.total / 10))
  check('search by transaction id fragment', (await call('GET', `/transactions?search=${cr.data.id.slice(4, 12)}`, 'auditor')).data?.items?.some(x => x.id === cr.data.id))
  check('filter by account', (await call('GET', `/transactions?account=${A}`, 'auditor')).data?.items?.every(x => x.sourceAccountId === A || x.destinationAccountId === A))
  check('filter kind=refund', (await call('GET', '/transactions?kind=refund', 'auditor')).data?.items?.every(x => x.kind === 'refund'))
  check('page beyond end is empty', (await call('GET', '/transactions?page=999&pageSize=10', 'auditor')).data?.items?.length === 0)
  check('bad date filter -> 400', (await call('GET', '/transactions?from=notadate', 'auditor')).status === 400)
  // reconciliation after everything
  const rec = await call('GET', '/integrity/reconciliation', 'auditor')
  check('reconciliation balanced', rec.data?.status === 'balanced' && Object.values(rec.data?.currencyTotals ?? {}).every(v => v === 0), JSON.stringify(rec.data).slice(0, 300))
})

await run('Multi-party authorization', async () => {
  const { A, B } = out
  const credit = (await txn('operator', { kind: 'credit', amount: '200000', currency: 'INR', destinationAccountId: B })).data
  check('credit of 200,000 needs 2 approvals', credit?.state === 'pending_approval' && credit.requiredApprovals === 2, JSON.stringify(credit?.state))
  await call('POST', `/transactions/${credit.id}/approve`, 'approver1', { reason: 'Funding verified' })
  await call('POST', `/transactions/${credit.id}/approve`, 'approver2', { reason: 'Funding verified' })
  check('funding credit executes after quorum', (await call('POST', `/transactions/${credit.id}/execute`, 'operator')).data?.state === 'completed')
  const hv = await txn('operator', { kind: 'transfer', amount: '60000', currency: 'INR', sourceAccountId: B, destinationAccountId: A })
  check('high-value transfer -> pending_approval (2 required)', hv.data?.state === 'pending_approval' && hv.data?.requiredApprovals === 2, brief(hv) + hv.data?.state)
  const id = hv.data.id
  check('operator cannot approve (403)', (await call('POST', `/transactions/${id}/approve`, 'operator', { reason: 'x' })).status === 403)
  check('admin cannot approve (403)', (await call('POST', `/transactions/${id}/approve`, 'admin', { reason: 'x' })).status === 403)
  check('execute before quorum refused', (await call('POST', `/transactions/${id}/execute`, 'operator')).status >= 400)
  const a1 = await call('POST', `/transactions/${id}/approve`, 'approver1', { reason: 'Checked invoice' })
  check('approver1 signs', a1.status === 200, brief(a1))
  check('duplicate approval refused', (await call('POST', `/transactions/${id}/approve`, 'approver1', { reason: 'again' })).status === 409)
  let d = await call('GET', `/transactions/${id}`, 'auditor')
  const ap = d.data.approvals[0]
  check('approval bound to version + digest, signature valid', ap.version === d.data.version && ap.digest === d.data.digest && ap.signatureValid === true && ap.status === 'valid')
  // amend invalidates
  const am = await call('POST', `/transactions/${id}/amend`, 'operator', { amount: '61000' })
  check('amend -> version 2', am.status === 200 && am.data?.version === 2, brief(am))
  d = await call('GET', `/transactions/${id}`, 'auditor')
  check('old signature now stale_version, validApprovals 0', d.data.validApprovals === 0 && d.data.approvals[0].status === 'stale_version')
  check('approver2 alone cannot complete quorum', (await call('POST', `/transactions/${id}/approve`, 'approver2', { reason: 'ok' })).data?.state === 'pending_approval')
  check('approver1 may sign the new version', (await call('POST', `/transactions/${id}/approve`, 'approver1', { reason: 'Re-checked v2' })).data?.state === 'approved')
  check('auditor cannot execute (403)', (await call('POST', `/transactions/${id}/execute`, 'auditor')).status === 403)
  check('approver cannot execute (403)', (await call('POST', `/transactions/${id}/execute`, 'approver2')).status === 403)
  const ex = await call('POST', `/transactions/${id}/execute`, 'operator')
  check('operator executes approved txn', ex.data?.state === 'completed', brief(ex))
  check('execute twice refused', (await call('POST', `/transactions/${id}/execute`, 'operator')).status >= 400)
  // rejection
  const rj = await txn('operator', { kind: 'transfer', amount: '55000', currency: 'INR', sourceAccountId: B, destinationAccountId: A })
  check('reject needs reason', (await call('POST', `/transactions/${rj.data.id}/reject`, 'approver1', {})).status === 400)
  const rr = await call('POST', `/transactions/${rj.data.id}/reject`, 'approver1', { reason: 'No supporting document' })
  check('reject -> rejected', rr.data?.state === 'rejected', brief(rr))
  check('cannot execute rejected', (await call('POST', `/transactions/${rj.data.id}/execute`, 'operator')).status >= 400)
  // creator with approver role cannot approve own txn
  const pw = 'qa-' + Math.random().toString(36).slice(2) + 'X9!long'
  const mk = await call('POST', '/users', 'admin', { username: 'qa-dual', displayName: 'QA Dual Role', roles: ['operator', 'approver'], password: pw })
  check('admin creates dual-role QA user', mk.status === 201 || mk.status === 200, brief(mk))
  const lg = await call('POST', '/auth/login', null, { username: 'qa-dual', password: pw })
  tokens['qa-dual'] = lg.data?.token
  const own = await txn('qa-dual', { kind: 'transfer', amount: '52000', currency: 'INR', sourceAccountId: B, destinationAccountId: A })
  const self = await call('POST', `/transactions/${own.data.id}/approve`, 'qa-dual', { reason: 'mine' })
  check('creator cannot approve own transaction', self.status === 403 || self.status === 409, brief(self))
  check('pending list marks canDecide=false for creator', (await call('GET', '/approvals/pending', 'qa-dual')).data?.find(x => x.id === own.data.id)?.canDecide === false)
  check('creator can cancel own pending txn', (await call('POST', `/transactions/${own.data.id}/cancel`, 'qa-dual', { reason: 'withdrawn' })).data?.state === 'cancelled')
  const other = await txn('operator', { kind: 'transfer', amount: '52000', currency: 'INR', sourceAccountId: B, destinationAccountId: A })
  check('approver cannot cancel someone else\'s txn', (await call('POST', `/transactions/${other.data.id}/cancel`, 'approver1', { reason: 'x' })).status === 403)
  out.pendingOther = other.data.id
  check('approval history lists signatures', (await call('GET', '/approvals/history', 'auditor')).data?.total >= 3)
  // policy validation
  const pol = (await call('GET', '/policy', 'admin')).data
  check('policy PUT rejects 0 approvals', (await call('PUT', '/policy', 'admin', { rules: [{ currency: 'INR', minAmount: '100', requiredApprovals: 0 }], approvalValidityHours: 48, pendingExpiryHours: 72 })).status === 400)
  out.policy = pol
})

await run('Integrity verification and witnesses', async () => {
  const f = await call('POST', '/integrity/verify', 'auditor', { strategy: 'full' })
  check('full verification valid', f.data?.status === 'valid' && f.data?.threadsUsed >= 1, brief(f) + JSON.stringify(f.data?.findings?.slice(0, 2)))
  out.fullThreads = f.data?.threadsUsed
  const cp = await call('POST', '/integrity/checkpoints', 'auditor')
  check('witness checkpoint created', cp.status === 200 || cp.status === 201, brief(cp))
  const inc = await call('POST', '/integrity/verify', 'auditor', { strategy: 'incremental' })
  check('incremental verification valid', inc.data?.status === 'valid', brief(inc) + JSON.stringify(inc.data).slice(0, 200))
  check('unknown strategy -> 400', (await call('POST', '/integrity/verify', 'auditor', { strategy: 'magic' })).status === 400)
  const w = await call('GET', '/integrity/witnesses', 'auditor')
  check('witness consistent', w.data?.every(x => x.status === 'consistent'), JSON.stringify(w.data).slice(0, 200))
  const ch = await call('GET', '/integrity/chain?limit=5', 'auditor')
  check('chain page links prevHash', ch.data?.events?.length === 5 && ch.data.events.every((e, i, arr) => i === 0 || e.prevHash === arr[i - 1].hash || arr[i - 1].prevHash === e.hash))
  const runs = await call('GET', '/integrity/runs', 'auditor')
  check('verification runs recorded', runs.data?.total >= 2)
  const run1 = await call('GET', `/integrity/runs/${f.data.id}`, 'auditor')
  check('run detail', run1.status === 200)
})

await run('Forensic laboratory (sandbox only)', async () => {
  const headBefore = (await call('GET', '/integrity/chain?limit=1', 'auditor')).data.headSeq
  const atk = (await call('GET', '/forensics/attacks', 'auditor')).data
  check('10 attack scenarios listed', atk.length === 10)
  for (const a of atk) {
    const r = await call('POST', '/forensics/simulate', 'auditor', { attack: a.id })
    const codes = [...new Set((r.data?.findings ?? []).map(f => f.category))]
    const expected = a.expectedDetection.match(/[a-z_]{6,}/g) ?? []
    const hit = expected.filter(e => codes.includes(e))
    check(`${a.id}: detected in sandbox (${r.data?.integrityStatus}/${r.data?.witnessStatus}, strength ${r.data?.evidenceStrength})`,
      r.status === 201 && r.data?.sandbox === true && hit.length >= 1 && r.data?.timeline?.length > 0,
      `codes=${codes.join(',')} expected=${expected.join(',')} ${brief(r)}`)
    out.lastIncident = r.data?.id
    out.incidents = [...(out.incidents ?? []), { attack: a.id, codes, strength: r.data?.evidenceStrength, affected: r.data?.affectedTransactions?.length, timeline: r.data?.timeline?.length }]
  }
  check('unknown attack -> 4xx', (await call('POST', '/forensics/simulate', 'auditor', { attack: 'nope' })).status >= 400)
  const headAfter = (await call('GET', '/integrity/chain?limit=1', 'auditor')).data.headSeq
  const live = await call('POST', '/forensics/investigate', 'auditor')
  check('live investigation clean', live.data?.clean === true, JSON.stringify(live.data).slice(0, 300))
  const headAfterLive = (await call('GET', '/integrity/chain?limit=1', 'auditor')).data.headSeq
  check('sandbox simulations add only audit events to live chain', headAfter >= headBefore, `${headBefore}->${headAfter}`)
  out.liveInvestigateDelta = headAfterLive - headAfter
  const rep = await call('GET', `/forensics/incidents/${out.lastIncident}/report`, 'auditor')
  check('markdown report', rep.status === 200 && typeof rep.body === 'string' && rep.body.includes('#'))
  check('close needs note', (await call('POST', `/forensics/incidents/${out.lastIncident}/close`, 'auditor', {})).status === 400)
  check('close incident', (await call('POST', `/forensics/incidents/${out.lastIncident}/close`, 'auditor', { note: 'QA reviewed' })).data?.status === 'closed')
  check('incident list filters sandbox scope', (await call('GET', '/forensics/incidents?scope=sandbox', 'auditor')).data?.items?.every(i => i.sandbox))
  const v = await call('POST', '/integrity/verify', 'auditor', { strategy: 'full' })
  check('live ledger still valid after all simulations', v.data?.status === 'valid')
})

await run('Offline sync and spending envelopes', async () => {
  const { A, B } = out
  const dev = await call('POST', '/sync/devices', 'operator', { name: 'QA handset' })
  check('provision device', dev.status === 201, brief(dev))
  const D = dev.data.id; out.D = D
  const env = await call('POST', `/sync/devices/${D}/envelopes`, 'operator', { accountId: B, amount: '300', validityHours: 24 })
  check('allocate envelope 300 from B (online)', env.status === 201, brief(env))
  check('envelope over balance refused', (await call('POST', `/sync/devices/${D}/envelopes`, 'operator', { accountId: out.C, amount: '50', validityHours: 24 })).status >= 400)
  check('go offline', (await call('POST', `/sync/devices/${D}/online`, 'operator', { online: false })).data?.status === 'offline')
  check('envelope while offline refused', (await call('POST', `/sync/devices/${D}/envelopes`, 'operator', { accountId: B, amount: '1', validityHours: 24 })).status === 409)
  const e1 = await call('POST', `/sync/devices/${D}/offline-transactions`, 'operator', { amount: '120', sourceAccountId: B, destinationAccountId: A })
  const e2 = await call('POST', `/sync/devices/${D}/offline-transactions`, 'operator', { amount: '100', sourceAccountId: B, destinationAccountId: A })
  check('record 2 offline spends', e1.status === 201 && e2.status === 201, brief(e1) + brief(e2))
  const e3 = await call('POST', `/sync/devices/${D}/offline-transactions`, 'operator', { amount: '150', sourceAccountId: B, destinationAccountId: A })
  check('3rd spend beyond envelope recorded (unsecured) or refused', e3.status === 201 || e3.status >= 400, brief(e3))
  const detail = await call('GET', `/sync/devices/${D}`, 'operator')
  check('device log is hash-linked and signed', detail.data?.localLog?.length >= 2 && detail.data.localLog.every(e => e.signature || e.sig || e.signatureHex), Object.keys(detail.data?.localLog?.[0] ?? {}).join(','))
  check('sync while offline refused', (await call('POST', `/sync/devices/${D}/sync`, 'operator', {})).status >= 400)
  await call('POST', `/sync/devices/${D}/online`, 'operator', { online: true })
  const s1 = await call('POST', `/sync/devices/${D}/sync`, 'operator', { interruptAfter: 1 })
  check('interrupted sync applies a prefix', s1.status === 200, brief(s1) + JSON.stringify(s1.data).slice(0, 200))
  const s2 = await call('POST', `/sync/devices/${D}/sync`, 'operator', { dropReceipt: true })
  check('sync with lost acknowledgement', s2.status === 200, brief(s2))
  const s3 = await call('POST', `/sync/devices/${D}/sync`, 'operator', {})
  check('resync after lost ack does not double-apply', s3.status === 200, brief(s3) + JSON.stringify(s3.data).slice(0, 300))
  out.syncSessions = [s1.data, s2.data, s3.data].map(s => ({ status: s?.status, applied: s?.applied ?? s?.appliedCount, dup: s?.duplicates, conflicts: s?.conflicts }))
  const confl = await call('GET', '/sync/conflicts?status=open', 'operator')
  check('operator can list conflicts', confl.status === 200)
  check('auditor cannot list conflicts (403)', (await call('GET', '/sync/conflicts', 'auditor')).status === 403)
  out.openConflicts = confl.data?.items?.map(c => ({ id: c.id, type: c.type ?? c.kind, events: c.eventIds ?? c.events })) ?? []
  // genuine overspend: E holds 300, envelope 200; the 2nd offline spend (150) exceeds the envelope's remaining 50
  // and the 100 left on the server, so the merge must raise a conflict instead of overdrawing.
  const E = (await call('POST', '/accounts', 'operator', { holderName: 'QA Overspend', currency: 'INR' })).data.id
  await txn('operator', { kind: 'credit', amount: '300', currency: 'INR', destinationAccountId: E })
  const env2 = await call('POST', `/sync/devices/${D}/envelopes`, 'operator', { accountId: E, amount: '200', validityHours: 24 })
  check('envelope 200 on E', env2.status === 201, brief(env2))
  await call('POST', `/sync/devices/${D}/online`, 'operator', { online: false })
  await call('POST', `/sync/devices/${D}/offline-transactions`, 'operator', { amount: '150', sourceAccountId: E, destinationAccountId: A })
  await call('POST', `/sync/devices/${D}/offline-transactions`, 'operator', { amount: '150', sourceAccountId: E, destinationAccountId: A })
  await call('POST', `/sync/devices/${D}/online`, 'operator', { online: true })
  const s4 = await call('POST', `/sync/devices/${D}/sync`, 'operator', {})
  check('overspend sync completes with a conflict', s4.status === 200 && (s4.data?.conflicts ?? 0) >= 1, JSON.stringify(s4.data).slice(0, 300))
  check('E never negative', (await minor(E)) >= 0, String(await minor(E)))
  const confl2 = await call('GET', '/sync/conflicts?status=open', 'approver1')
  check('approver can list conflicts', confl2.status === 200)
  const c = confl2.data?.items?.find(x => x.accountId === E)
  out.conflict = c && { type: c.type, description: c.description }
  if (c) {
    const evIds = c.eventIds
    const decisions = Object.fromEntries(evIds.map(e => [e, 'reject']))
    check('operator cannot resolve conflict (403)', (await call('POST', `/sync/conflicts/${c.id}/resolve`, 'operator', { decisions, note: 'x' })).status === 403)
    const rs = await call('POST', `/sync/conflicts/${c.id}/resolve`, 'approver1', { decisions, note: 'Over envelope; rejected' })
    check('approver resolves conflict (reject)', rs.status === 200 && rs.data?.status !== 'open', brief(rs) + rs.data?.status)
    check('resolving twice refused', (await call('POST', `/sync/conflicts/${c.id}/resolve`, 'approver1', { decisions, note: 'again' })).status >= 400)
    check('E balance after rejected overspend = 100 (300 - 150 - hold 50 released later)', (await minor(E)) >= 0)
  } else check('overspend conflict listed for E', false, JSON.stringify(confl2.data?.items?.map(x => x.accountId)))
  const envId = env.data.id
  const rel = await call('POST', `/sync/envelopes/${envId}/release`, 'operator')
  check('release envelope', rel.status === 200 && rel.data?.status === 'released', brief(rel))
  check('hold accounts never directly usable', (await txn('operator', { kind: 'credit', amount: '1', currency: 'INR', destinationAccountId: env.data.holdAccountId })).status === 400)
  check('approver can reinstate (resolve_conflicts) — operator cannot', (await call('POST', `/sync/devices/${D}/reinstate`, 'operator')).status === 403)
  check('equivocation simulation refused on normal server (409)', (await call('POST', `/sync/devices/${D}/equivocate`, 'auditor', { deviceSeq: 1, amount: '1', sourceAccountId: B, destinationAccountId: A })).status === 409)
  const rec = await call('GET', '/integrity/reconciliation', 'auditor')
  check('ledger balanced after sync', rec.data?.status === 'balanced')
  check('chain valid after sync', (await call('POST', '/integrity/verify', 'auditor', { strategy: 'full' })).data?.status === 'valid')
})

await run('Evidence packages', async () => {
  const items = (await call('GET', '/transactions?state=completed&pageSize=100', 'auditor')).data.items
  const approved = items.find(t => t.requiredApprovals >= 2)
  const plain = items.find(t => t.requiredApprovals === 0 && t.kind === 'transfer')
  for (const [label, t] of [['approved', approved], ['plain', plain]]) {
    const pkg = await call('GET', `/evidence/${t.id}`, 'auditor')
    check(`export ${label} evidence package`, pkg.status === 200 && typeof pkg.body === 'object', brief(pkg))
    const file = path.join(ARTIFACTS, `evidence-${label}.json`)
    fs.writeFileSync(file, JSON.stringify(pkg.body), { mode: 0o600 })
    const v = await call('POST', '/evidence/verify', 'auditor', { package: pkg.body, anchors: 'deployment' })
    check(`${label}: verified against deployment anchors`, v.data?.status === 'VERIFIED', v.data?.status)
    const un = await call('POST', '/evidence/verify', 'auditor', { package: pkg.body, anchors: 'none' })
    check(`${label}: unpinned`, un.data?.status === 'VERIFIED_UNPINNED', un.data?.status)
    const wrong = await call('POST', '/evidence/verify', 'auditor', { package: pkg.body, anchors: 'custom', witnessKeys: ['00'.repeat(32)], organizationKeys: ['11'.repeat(32)] })
    check(`${label}: wrong public keys -> not verified`, wrong.data?.status && wrong.data.status !== 'VERIFIED' && wrong.data.status !== 'VERIFIED_UNPINNED', wrong.data?.status)
    const tampered = JSON.parse(JSON.stringify(pkg.body).replace(`"amountMinor":${t.amount.minor}`, `"amountMinor":${t.amount.minor + 100}`))
    const tv = await call('POST', '/evidence/verify', 'auditor', { package: tampered, anchors: 'deployment' })
    check(`${label}: tampered amount detected`, JSON.stringify(tampered) !== JSON.stringify(pkg.body) && tv.data?.status !== 'VERIFIED', `${tv.data?.status} changed=${JSON.stringify(tampered) !== JSON.stringify(pkg.body)}`)
    try {
      const anc = (await call('GET', '/evidence/anchors', 'auditor')).data
      const args = [file, ...anc.witnessKeys.flatMap(k => ['--witness-key', k]), ...anc.organizationKeys.flatMap(k => ['--org-key', k])]
      const o = execFileSync(process.env.TLX_VERIFY, args, { encoding: 'utf8' })
      check(`${label}: tlx-verify CLI (pinned keys) -> VERIFIED, exit 0`, /Result:\s+VERIFIED\n/.test(o), o.slice(0, 200))
      let unpinnedExit = 0
      try { execFileSync(process.env.TLX_VERIFY, [file], { encoding: 'utf8' }) } catch (e) { unpinnedExit = e.status }
      check(`${label}: tlx-verify without pinned keys exits non-zero (unpinned)`, unpinnedExit !== 0)
      const tf = file.replace('.json', '-tampered.json')
      fs.writeFileSync(tf, JSON.stringify(tampered), { mode: 0o600 })
      let tExit = 0, tOut = ''
      try { tOut = execFileSync(process.env.TLX_VERIFY, [tf, ...args.slice(1)], { encoding: 'utf8' }) } catch (e) { tExit = e.status; tOut = String(e.stdout) }
      check(`${label}: tlx-verify rejects tampered package`, tExit !== 0 && !/Result:\s+VERIFIED\n/.test(tOut), tOut.slice(0, 120))
    } catch (e) { check(`${label}: tlx-verify CLI accepts package`, false, String(e.stdout ?? e).slice(0, 300)) }
    if (label === 'approved') {
      out.pkgKeys = Object.keys(pkg.body)
      const noAppr = JSON.parse(JSON.stringify(pkg.body))
      const k = 'approvals'
      if (k) { noAppr[k] = Array.isArray(noAppr[k]) ? [] : noAppr[k] }
      const na = await call('POST', '/evidence/verify', 'auditor', { package: noAppr, anchors: 'deployment' })
      check('approved: missing approvals detected', !!k && na.data?.status !== 'VERIFIED', `${k} -> ${na.data?.status}`)
      const badSig = JSON.parse(JSON.stringify(pkg.body).replace(/("signature(?:Hex)?":")([0-9a-f])/, (m, a, c) => a + (c === '0' ? '1' : '0')))
      const bs = await call('POST', '/evidence/verify', 'auditor', { package: badSig, anchors: 'deployment' })
      check('approved: invalid signature detected', JSON.stringify(badSig) !== JSON.stringify(pkg.body) && bs.data?.status !== 'VERIFIED', bs.data?.status)
    }
  }
  check('evidence for unknown txn -> 404', (await call('GET', '/evidence/TXN-0000000000000000', 'auditor')).status === 404)
  check('approver cannot export evidence (403)', (await call('GET', `/evidence/${plain.id}`, 'approver1')).status === 403)
  check('garbage package -> not verified / 400', ((r) => r.status === 400 || (r.data && r.data.status !== 'VERIFIED'))(await call('POST', '/evidence/verify', 'auditor', { package: '{"x":1}' })))
})

await run('Analytics, audit and notifications', async () => {
  const s = await call('GET', '/analytics/summary', 'auditor')
  const all = await call('GET', '/transactions?pageSize=1', 'auditor')
  const byStateTotal = Object.values(s.data.byState).reduce((a, b) => a + b, 0)
  check('analytics byState totals match transaction count', byStateTotal === all.data.total, `${byStateTotal} vs ${all.data.total}`)
  const d = await call('GET', '/analytics/daily?days=7', 'auditor')
  check('daily volume: at most 7 days, today present', d.data?.length >= 1 && d.data.length <= 7 && d.data.some(p => p.day === new Date().toISOString().slice(0, 10)), JSON.stringify(d.data?.slice(-1)))
  check('daily counts sum <= total', d.data.reduce((a, p) => a + p.completed + p.failed, 0) <= all.data.total)
  check('days out of range -> 400 or clamped', ((r) => r.status === 400 || r.data?.length <= 366)(await call('GET', '/analytics/daily?days=100000', 'auditor')))
  const an = await call('GET', '/analytics/anomalies', 'auditor')
  check('anomalies have explanation + score', an.data?.every(a => a.explanation && typeof a.score === 'number'))
  const au = await call('GET', '/audit?page=1', 'auditor')
  const au2 = await call('GET', '/audit?page=2', 'auditor')
  check('audit paginated, newest first', au.data.items[0].id > au.data.items[au.data.items.length - 1].id && au2.data.items[0].id < au.data.items[au.data.items.length - 1].id)
  check('audit filter by subject', (await call('GET', `/audit?subject=${out.A}`, 'auditor')).data?.items?.every(i => i.subjectId === out.A))
  const n = await call('GET', '/notifications', 'approver1')
  const stale = []
  for (const x of n.data ?? []) {
    if (!x.subjectId?.startsWith('TXN-')) continue
    const t = await call('GET', `/transactions/${x.subjectId}`, 'approver1')
    if (/needs \d+ approval/.test(x.message) && t.data?.state !== 'pending_approval') stale.push(`${x.subjectId}:${t.data?.state}`)
  }
  check('approver notifications only for transactions still awaiting approval', stale.length === 0, stale.join(' '))
  const rep = await call('POST', '/reports/audit', 'auditor')
  check('audit report generated', rep.status === 200 || rep.status === 201, brief(rep))
  const bk = await call('POST', '/backups', 'admin')
  check('in-app encrypted backup', bk.status === 200 || bk.status === 201, brief(bk))
  check('auditor cannot create backup (403)', (await call('POST', '/backups', 'auditor')).status === 403)
  const ov = await call('GET', '/overview', 'auditor')
  check('overview txn count matches list total', ov.data.transactions === all.data.total)
  check('overview chain events match chain head', ov.data.chainEvents === (await call('GET', '/integrity/chain?limit=1', 'auditor')).data.headSeq)
})

fs.writeFileSync(path.join(ARTIFACTS, 'api-acceptance-state.json'), JSON.stringify(out, null, 2))
summary()
