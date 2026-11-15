import { useState } from 'react'
import { Info, TrendingUp } from 'lucide-react'
import { BarChart, HBar } from '../components/charts.tsx'
import { Badge, Card, EmptyState, ErrorBanner, Notice, PageHeader, Select, Skeleton, Stat, Table, Td, Th } from '../components/ui.tsx'
import { tlx } from '../lib/client.ts'
import { formatDuration, formatMinor, relativeTime, titleCase } from '../lib/format.ts'
import { useAsync } from '../lib/hooks.tsx'
import { fillDays } from '../lib/series.ts'
import type { DailyPoint } from '../lib/types.ts'

export default function Analytics() {
  const [days, setDays] = useState(30)
  const [currency, setCurrency] = useState('INR')
  const summary = useAsync(() => tlx.analyticsSummary(), [])
  const daily = useAsync(() => tlx.daily(days), [days])
  const anomalies = useAsync(() => tlx.anomalies(), [])
  const s = summary.data
  const filled = daily.data ? fillDays<DailyPoint>(daily.data, days, day => ({ day, completed: 0, failed: 0, volumeMinor: {} })) : []
  const series = filled.map(p => ({ key: p.day, label: p.day.slice(5), value: (p.volumeMinor[currency] ?? 0), secondary: 0 }))
  const counts = filled.map(p => ({ key: p.day, label: p.day.slice(5), value: p.completed, secondary: p.failed }))
  const top = (s?.topAccounts ?? []).filter(a => (a.currency ?? 'INR') === currency)

  return (
    <>
      <PageHeader title="Analytics" description="Volume, workflow and risk indicators computed from the ledger. Risk indicators are explainable rules, not fraud verdicts."
        actions={<>
          <Select aria-label="Period" className="w-40" value={days} onChange={e => setDays(Number(e.target.value))}>
            <option value={7}>Last 7 days</option><option value={30}>Last 30 days</option><option value={90}>Last 90 days</option>
          </Select>
          <Select aria-label="Currency" className="w-28" value={currency} onChange={e => setCurrency(e.target.value)}>
            {['INR', 'USD', 'EUR', 'GBP', 'JPY', 'KWD'].map(c => <option key={c}>{c}</option>)}
          </Select>
        </>} />
      <ErrorBanner message={summary.error || daily.error} onRetry={() => { summary.reload(); daily.reload() }} />
      {s && (
        <div className="mb-5 grid grid-cols-1 gap-4 sm:grid-cols-2 xl:grid-cols-4">
          <Stat label="Approval decisions" value={s.approvalDelays.decided} hint={`${s.approvalDelays.pending} still pending`} />
          <Stat label="Median approval time" value={formatDuration(s.approvalDelays.p50Ms)} hint={`p90 ${formatDuration(s.approvalDelays.p90Ms)} · max ${formatDuration(s.approvalDelays.maxMs)}`} />
          <Stat label="Oldest pending" value={formatDuration(s.approvalDelays.oldestPendingMs)} tone={s.approvalDelays.oldestPendingMs > 86_400_000 ? 'warning' : undefined} />
          <Stat label="Risk indicators" value={anomalies.data?.length ?? '—'} hint="Rule-based, advisory only — not fraud findings" />
        </div>
      )}
      <div className="grid grid-cols-1 gap-5 xl:grid-cols-2">
        <Card title={`Executed volume (${currency})`} subtitle={`Per day (UTC), last ${days} days, by execution date`}>
          {!daily.data ? <Skeleton /> : <BarChart data={series} label={`Executed volume per day in ${currency}`} format={v => formatMinor(v, currency)} />}
        </Card>
        <Card title="Completed vs failed" subtitle={`Per day (UTC), all currencies · Teal: completed · Rose: failed`}>
          {!daily.data ? <Skeleton /> : <BarChart data={counts} label="Completed and failed transactions per day" />}
        </Card>
        <Card title="Transactions by type">{s ? <HBar items={Object.entries(s.byKind).map(([k, v]) => ({ key: k, label: titleCase(k), value: v }))} /> : <Skeleton />}</Card>
        <Card title="Failure & rejection reasons">{s ? <HBar tone="rose" items={Object.entries(s.failureReasons).map(([k, v]) => ({ key: k, label: k, value: v }))} /> : <Skeleton />}</Card>
        <Card title={`Most active accounts (${currency})`} subtitle="Total journal movement (debits + credits) since the ledger started">
          {s ? <HBar tone="slate" items={top.map(a => ({ key: a.accountId, label: <a href={`#/accounts/${a.accountId}`} className="font-mono text-xs hover:underline">{a.accountId}</a>, value: a.volumeMinor }))}
            format={v => formatMinor(v, currency)} /> : <Skeleton />}
        </Card>
        <Card title="Lifecycle states">{s ? <HBar items={Object.entries(s.byState).map(([k, v]) => ({ key: k, label: titleCase(k), value: v }))} /> : <Skeleton />}</Card>
      </div>

      <Card className="mt-5" title="Risk indicators" subtitle="Each flag names the rule and the numbers that triggered it" padded={false}>
        <div className="p-4"><Notice tone="neutral"><Info className="mr-1 inline h-4 w-4" />Unusual is not the same as fraudulent. These indicators never block transactions; they point an analyst at records worth a second look.</Notice></div>
        {!anomalies.data ? <div className="p-5"><Skeleton /></div> : anomalies.data.length === 0
          ? <EmptyState icon={<TrendingUp className="h-5 w-5" />} title="No indicators raised" />
          : <Table caption="Risk indicators"><thead><tr><Th>Rule</Th><Th>Severity</Th><Th>Transaction</Th><Th>Explanation</Th><Th>When</Th></tr></thead>
            <tbody>{anomalies.data.map((f, i) => (
              <tr key={i}>
                <Td className="whitespace-nowrap font-medium">{titleCase(f.rule)}</Td>
                <Td><Badge tone={f.severity === 'high' ? 'danger' : f.severity === 'medium' ? 'warning' : 'info'}>{f.severity}</Badge></Td>
                <Td className="whitespace-nowrap"><a className="font-mono text-xs text-teal-800 hover:underline" href={`#/transactions/${f.transactionId}`}>{f.transactionId}</a><span className="block font-mono text-[11px] text-slate-400">{f.accountId}</span></Td>
                <Td className="max-w-xl text-sm text-slate-700">{f.explanation}</Td>
                <Td className="whitespace-nowrap text-xs text-slate-500">{relativeTime(f.at)}</Td>
              </tr>))}</tbody></Table>}
      </Card>
    </>
  )
}
