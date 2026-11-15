// The ORIGINAL TETL dashboard features (single-account logger on /api),
// preserved for backward compatibility and rebuilt with the new design system.
// It uses the unchanged legacy client in src/api.ts.
import { useCallback, useEffect, useState, type FormEvent } from 'react'
import { BookLock } from 'lucide-react'
import {
  createTransaction, errorMessage, formatMoney, getAlerts, getIntegrityStatus, getSummary, getTransactions, lastVerification,
  verifyIntegrity, type IntegrityReport, type Summary, type TamperingAlert, type TransactionPage,
} from '../api.ts'
import { tlx } from '../lib/client.ts'
import { Button, Card, ErrorBanner, Field, Input, Notice, PageHeader, Pager, Select, StatusPill, Table, Td, Th } from '../components/ui.tsx'

export default function LegacyLog() {
  const [page, setPage] = useState<TransactionPage | null>(null)
  const [summary, setSummary] = useState<Summary | null>(null)
  const [report, setReport] = useState<IntegrityReport | null>(null)
  const [alerts, setAlerts] = useState<TamperingAlert[]>([])
  const [error, setError] = useState('')
  const [notice, setNotice] = useState('')
  const [busy, setBusy] = useState(false)

  const load = useCallback(async (p = 1) => {
    setError('')
    // Ask the platform first: when the v1 logger is not running, its endpoints
    // would only answer 503, so do not call them at all.
    const health = await tlx.health().catch(() => null)
    if (health && health.legacyLogger === false) {
      setError('Legacy TETL logger is not configured.')
      return
    }
    const results = await Promise.allSettled([
      getTransactions(p).then(setPage), getSummary().then(setSummary),
      getIntegrityStatus().then(d => setReport(d.report)), getAlerts().then(d => setAlerts(d.alerts)),
    ])
    const errs = results.flatMap(r => (r.status === 'rejected' ? [errorMessage(r.reason)] : []))
    setError([...new Set(errs)].join(' '))
  }, [])
  useEffect(() => { void load() }, [load])

  const add = async (e: FormEvent<HTMLFormElement>) => {
    e.preventDefault()
    const form = e.currentTarget
    const data = new FormData(form)
    setBusy(true)
    setNotice('')
    try {
      const t = await createTransaction({
        txnId: String(data.get('txnId') ?? '').trim(), type: String(data.get('type')), amount: String(data.get('amount')),
        customerName: String(data.get('customerName') ?? '').trim(), description: String(data.get('description') ?? ''),
      })
      form.reset()
      setNotice(`Transaction ${t.txnId} added. Run verification to check its integrity.`)
      await load(1)
    } catch (err) {
      setError(errorMessage(err))
    } finally {
      setBusy(false)
    }
  }

  // In the persistent local setup the original logger is deliberately not
  // configured (it needs its own key file). Explain that instead of showing an
  // error above controls that cannot work.
  if (/not configured/i.test(error)) {
    return (
      <>
        <PageHeader title="TETL logger (v1)" description="The original Tamper-Evident Transaction Logger, kept for backward compatibility on /api." />
        <Card>
          <div className="flex items-start gap-3 text-sm text-slate-700">
            <BookLock className="mt-0.5 h-5 w-5 shrink-0 text-slate-400" aria-hidden />
            <div className="space-y-2">
              <p className="font-medium text-slate-900">The original TETL logger is not enabled on this server.</p>
              <p>TrustLedger X (everything else in this application) does not depend on it. The v1 logger keeps its own single-account
                hash chain and needs its own encryption key, so the local start script leaves it switched off.</p>
              <p className="text-slate-500">To explore it, run a separate development instance with <code className="rounded bg-slate-100 px-1">TETL_ENCRYPTION_KEY_FILE</code> set
                (see the README, “Running”). Its regression suite runs with <code className="rounded bg-slate-100 px-1">./backend/build/tetl-tests</code>.</p>
            </div>
          </div>
        </Card>
      </>
    )
  }

  return (
    <>
      <PageHeader title="TETL logger (v1)" description="The original Tamper-Evident Transaction Logger, still served unchanged on /api. Its single hash chain and HMAC checkpoint file are kept for backward compatibility."
        actions={<Button busy={busy} onClick={() => { setBusy(true); void verifyIntegrity().then(r => { setReport(r); setNotice(`Verification completed: ${r.status}.`) }).catch(e => setError(errorMessage(e))).finally(() => { setBusy(false); void load(page?.page ?? 1) }) }}>Run verification</Button>} />
      <ErrorBanner message={error} onRetry={() => void load(page?.page ?? 1)} />
      {notice && <div className="mb-4"><Notice tone="info">{notice}</Notice></div>}
      <div className="grid grid-cols-1 gap-5 lg:grid-cols-3">
        <Card title="Summary">
          {summary ? <dl className="grid grid-cols-2 gap-3 text-sm">
            <div><dt className="text-slate-500">Credits</dt><dd className="font-semibold">{formatMoney(summary.totalCreditsPaise)}</dd></div>
            <div><dt className="text-slate-500">Debits</dt><dd className="font-semibold">{formatMoney(summary.totalDebitsPaise)}</dd></div>
            <div><dt className="text-slate-500">Net flow</dt><dd className="font-semibold">{formatMoney(summary.netFlowPaise)}</dd></div>
            <div><dt className="text-slate-500">Balance</dt><dd className="font-semibold">{formatMoney(summary.balancePaise)}</dd></div>
          </dl> : <p className="text-sm text-slate-500">{error ? 'Unavailable.' : 'Loading…'}</p>}
        </Card>
        <Card title="Integrity">
          {report ? <div className="space-y-1 text-sm">
            <StatusPill value={report.status} />
            <p>Records checked: {report.recordsChecked} · broken links: {report.brokenLinks}</p>
            <p className="text-xs text-slate-500">{new Date(report.completedAt).toLocaleString()}</p>
            {alerts.filter(a => a.status === 'open').map(a => <p key={a.id} className="text-rose-700">{a.message}</p>)}
          </div> : <p className="text-sm text-slate-500">No verification yet.</p>}
        </Card>
        <Card title="Add transaction">
          <form onSubmit={add} className="space-y-3">
            <Field label="Transaction ID (optional)"><Input name="txnId" /></Field>
            <div className="grid grid-cols-2 gap-3">
              <Field label="Type"><Select name="type" defaultValue="credit"><option value="credit">Credit</option><option value="debit">Debit</option></Select></Field>
              <Field label="Amount (₹)"><Input name="amount" required inputMode="decimal" /></Field>
            </div>
            <Field label="Customer name"><Input name="customerName" required /></Field>
            <Field label="Description"><Input name="description" /></Field>
            <Button type="submit" variant="primary" busy={busy}>Add</Button>
          </form>
        </Card>
      </div>
      <Card className="mt-5" title="Transactions" padded={false}>
        {!page?.transactions.length ? <div className="flex items-center gap-2 p-6 text-sm text-slate-500"><BookLock className="h-4 w-4" />No legacy transactions.</div> : <>
          <Table caption="Legacy transactions"><thead><tr><Th>ID</Th><Th>Customer</Th><Th>Type</Th><Th className="text-right">Amount</Th><Th>Last verification</Th></tr></thead>
            <tbody>{page.transactions.map(t => (
              <tr key={t.seq}><Td className="font-mono text-xs">{t.txnId}</Td><Td>{t.customerName}</Td><Td>{t.type}</Td>
                <Td className="text-right">{formatMoney(t.amountPaise)}</Td><Td><StatusPill value={lastVerification(t, report)} /></Td></tr>))}</tbody></Table>
          <Pager page={page.page} totalPages={Math.ceil(page.total / page.pageSize)} onPage={p => void load(p)} />
        </>}
      </Card>
    </>
  )
}
