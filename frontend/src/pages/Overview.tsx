import type { ReactNode } from 'react'
import { AlertTriangle, ArrowLeftRight, Clock, Landmark, RadioTower, ShieldAlert, ShieldCheck, Wallet } from 'lucide-react'
import { SegmentBar } from '../components/charts.tsx'
import { Badge, Button, Card, ErrorBanner, PageHeader, Skeleton, Stat, StatusPill } from '../components/ui.tsx'
import { tlx } from '../lib/client.ts'
import { formatMinor, relativeTime, titleCase } from '../lib/format.ts'
import { useAsync } from '../lib/hooks.tsx'
import { integrityCoverage } from '../lib/coverage.ts'

const stateColors: Record<string, string> = {
  completed: '#0f766e', pending_approval: '#d97706', approved: '#14b8a6', scheduled: '#0284c7', failed: '#e11d48',
  rejected: '#be123c', reversed: '#64748b', disputed: '#f59e0b', expired: '#94a3b8', cancelled: '#cbd5e1',
}

export default function Overview() {
  const { data: o, error, loading, reload } = useAsync(() => tlx.overview(), [])
  const s = o?.transactionsByState ?? {}
  const verification = o?.latestVerification
  const witnessIssue = o?.witnesses.find(w => w.status === 'rollback' || w.status === 'divergent')
  // Coverage of the latest verification and of the witnesses is computed from
  // persisted data, so the card never presents an old run as covering events
  // that were recorded after it.
  const { unverified, unwitnessed } = o ? integrityCoverage(o) : { unverified: 0, unwitnessed: 0 }
  const reserved = Object.entries(o?.reservedInEnvelopesMinor ?? {}).filter(([, v]) => v !== 0)

  return (
    <>
      <PageHeader title="Overview" description="Ledger health, workload and integrity at a glance. Figures are read live from the backend."
        actions={<Button onClick={reload} busy={loading}>Refresh</Button>} />
      <ErrorBanner message={error} onRetry={reload} />
      {!o && loading ? <Card><Skeleton rows={6} /></Card> : o && (
        <>
          {(witnessIssue || verification?.status === 'invalid') && (
            <div role="alert" className="mb-5 flex items-start gap-3 rounded-xl border border-rose-200 bg-rose-50 p-4 text-sm text-rose-900">
              <ShieldAlert className="mt-0.5 h-5 w-5 shrink-0" />
              <div>
                <p className="font-semibold">Integrity attention required</p>
                <p>{witnessIssue?.detail ?? `The latest ${verification?.strategy} verification reported ${verification?.findings.length} finding(s).`}</p>
                <a href="#/integrity" className="mt-1 inline-block font-medium underline">Open the Integrity Center</a>
              </div>
            </div>
          )}
          <div className="grid grid-cols-1 gap-4 sm:grid-cols-2 xl:grid-cols-4">
            <Stat label="Customer balances" icon={<Wallet className="h-4 w-4" />} tone="accent"
              value={Object.entries(o.aggregateBalanceMinor).length
                ? <span className="flex flex-col">{Object.entries(o.aggregateBalanceMinor).map(([c, v]) => <span key={c}>{formatMinor(v, c)}</span>)}</span>
                : '—'}
              hint={<>
                {o.customerAccounts ?? o.accounts} customer account{(o.customerAccounts ?? o.accounts) === 1 ? '' : 's'}
                {reserved.length > 0 && <span className="block">+ {reserved.map(([c, v]) => formatMinor(v, c)).join(', ')} reserved for offline devices</span>}
              </>} />
            <Stat label="Executed volume" icon={<ArrowLeftRight className="h-4 w-4" />}
              value={Object.entries(o.executedVolumeMinor).length
                ? <span className="flex flex-col">{Object.entries(o.executedVolumeMinor).map(([c, v]) => <span key={c}>{formatMinor(v, c)}</span>)}</span>
                : '—'}
              hint={`${o.transactions} transactions recorded`} />
            <Stat label="Awaiting approval" icon={<Clock className="h-4 w-4" />} tone={s.pending_approval ? 'warning' : undefined}
              value={s.pending_approval ?? 0} hint={<a className="text-teal-700 hover:underline" href="#/authorization">Open authorization queue</a>} />
            <Stat label="Failed / rejected" icon={<AlertTriangle className="h-4 w-4" />} tone={(s.failed ?? 0) + (s.rejected ?? 0) ? 'danger' : undefined}
              value={(s.failed ?? 0) + (s.rejected ?? 0)} hint={`${o.riskIndicators} risk indicator(s) raised`} />
          </div>

          <div className="mt-5 grid grid-cols-1 gap-5 xl:grid-cols-3">
            <Card title="Integrity status" subtitle="Latest verification and witness checkpoints" className="xl:col-span-1"
              actions={<a href="#/integrity" className="text-sm font-medium text-teal-700 hover:underline">Details</a>}>
              <div className="flex items-center gap-3">
                {verification?.status === 'valid'
                  ? <ShieldCheck className={`h-9 w-9 ${unverified ? 'text-amber-600' : 'text-emerald-600'}`} />
                  : <ShieldAlert className="h-9 w-9 text-amber-600" />}
                <div>
                  <p className="text-sm font-semibold text-slate-900">
                    {!verification ? 'Not yet verified'
                      : verification.status !== 'valid' ? 'Verification failed'
                      : unverified ? `Verified through event #${verification.toSeq}` : 'Ledger verified'}
                  </p>
                  <p className="text-xs text-slate-500">
                    {verification ? `${titleCase(verification.strategy)} run · ${verification.eventsChecked} events checked · ${relativeTime(verification.completedAtMs)}` : 'Run a verification from the Integrity Center.'}
                  </p>
                  {verification?.status === 'valid' && unverified > 0 && (
                    <p className="mt-0.5 text-xs text-amber-700">{unverified} newer event{unverified === 1 ? '' : 's'} not yet verified — <a href="#/integrity" className="underline">run a verification</a></p>
                  )}
                </div>
              </div>
              <ul className="mt-4 space-y-2 text-sm">
                {o.witnesses.map(w => (
                  <li key={w.witnessId} className="flex items-start justify-between gap-3">
                    <span className="text-slate-600">{w.witnessId}<span className="block text-xs text-slate-400">signed {w.witnessedTreeSize} of {w.liveTreeSize} events</span></span>
                    <StatusPill value={w.status} />
                  </li>
                ))}
                <li className="flex justify-between text-slate-600">Chain events <span className="tabular-nums text-slate-900">{o.chainEvents}</span></li>
                <li className="flex justify-between text-slate-600">Not yet witnessed <span className="tabular-nums text-slate-900">{unwitnessed}</span></li>
                <li className="flex justify-between text-slate-600">Reconciliation
                  {o.reconciliation ? <StatusPill value={o.reconciliation.status} /> : <span className="text-xs text-slate-400">pending first run</span>}
                </li>
              </ul>
            </Card>

            <Card title="Transaction lifecycle" subtitle="Current state of every recorded transaction" className="xl:col-span-2">
              <SegmentBar segments={Object.entries(s).map(([k, v]) => ({ key: k, value: v, color: stateColors[k] ?? '#94a3b8', label: titleCase(k) }))} />
              <div className="mt-6 grid grid-cols-2 gap-4 sm:grid-cols-4">
                <MiniStat icon={<Landmark className="h-4 w-4" />} label="Journal lines" value={o.journalLines} />
                <MiniStat icon={<ShieldAlert className="h-4 w-4" />} label="Open incidents" value={o.openIncidents} href="#/investigations" />
                <MiniStat icon={<RadioTower className="h-4 w-4" />} label="Devices" value={o.devices} href="#/sync" />
                <MiniStat icon={<AlertTriangle className="h-4 w-4" />} label="Open sync conflicts" value={o.openConflicts} href="#/sync" />
              </div>
              <p className="mt-5 text-xs text-slate-500">
                Since server start: {o.live.submittedSinceStart ?? 0} submitted, {o.live.completedSinceStart ?? 0} completed,
                {' '}{o.live.failedSinceStart ?? 0} failed, {o.live.approvalsSinceStart ?? 0} approval decisions (observer counters).
              </p>
            </Card>
          </div>

          <Card title="Recent activity" subtitle="From the audit trail; each entry references its hash-chain sequence number" className="mt-5" padded={false}>
            <ul className="divide-y divide-slate-100">
              {o.recentActivity.map((a, i) => (
                <li key={i} className="flex flex-wrap items-center gap-x-4 gap-y-1 px-5 py-3 text-sm">
                  <Badge tone="neutral">{a.category}</Badge>
                  <span className="min-w-0 flex-1 text-slate-800">
                    {a.subjectId.startsWith('TXN-') ? <a className="hover:text-teal-800 hover:underline" href={`#/transactions/${a.subjectId}`}>{a.message}</a> : a.message}
                  </span>
                  <span className="font-mono text-xs text-slate-400">#{a.chainSeq}</span>
                  <span className="w-24 text-right text-xs text-slate-500">{relativeTime(a.at)}</span>
                </li>
              ))}
              {!o.recentActivity.length && <li className="px-5 py-8 text-center text-sm text-slate-500">No activity yet.</li>}
            </ul>
          </Card>
          {o.schedulerError && <p className="mt-3 text-xs text-amber-700">Background scheduler reported: {o.schedulerError}</p>}
        </>
      )}
    </>
  )
}

function MiniStat({ icon, label, value, href }: { icon: ReactNode; label: string; value: number; href?: string }) {
  const body = (
    <div className="rounded-lg border border-slate-200 p-3">
      <div className="flex items-center gap-2 text-xs text-slate-500">{icon}{label}</div>
      <p className="mt-1 text-lg font-semibold tabular-nums text-slate-900">{value}</p>
    </div>
  )
  return href ? <a href={href} className="block hover:opacity-80">{body}</a> : body
}

