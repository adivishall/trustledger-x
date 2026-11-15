import { useState } from 'react'
import { ChevronLeft, ChevronRight, Link2, ShieldAlert, ShieldCheck, Stamp } from 'lucide-react'
import { Badge, Button, Card, EmptyState, ErrorBanner, Hash, KV, Mono, Notice, PageHeader, Select, Skeleton, StatusPill, Table,
  Td, Th, cx } from '../components/ui.tsx'
import { tlx } from '../lib/client.ts'
import { formatDate, formatMinor, relativeTime, titleCase } from '../lib/format.ts'
import { useAction, useAsync } from '../lib/hooks.tsx'
import type { Finding, VerificationRun } from '../lib/types.ts'

export default function Integrity() {
  const [strategy, setStrategy] = useState('full')
  const [chainTo, setChainTo] = useState<number | undefined>()
  const runs = useAsync(() => tlx.runs(1), [])
  const chain = useAsync(() => tlx.chain(chainTo, 18), [chainTo])
  const witnesses = useAsync(() => tlx.witnesses(), [])
  const recon = useAsync(() => tlx.reconciliation(), [])
  const strategies = useAsync(() => tlx.strategies(), [])
  const [latest, setLatest] = useState<VerificationRun | null>(null)
  const { busy, run } = useAction()
  const current = latest ?? runs.data?.items[0] ?? null
  const flagged = new Set((current?.findings ?? []).map(f => f.seq))

  const refreshAll = () => { runs.reload(); chain.reload(); witnesses.reload(); recon.reload() }
  const verify = () => void run(() => tlx.verify(strategy), r => r.status === 'valid'
    ? `${titleCase(r.strategy)} verification passed (${r.eventsChecked} events).` : `${r.findings.length} finding(s) detected.`)
    .then(r => { if (r) { setLatest(r); refreshAll() } })

  return (
    <>
      <PageHeader title="Integrity center"
        description="Hash-chained events, witness-signed Merkle checkpoints and ledger reconciliation. Hashing makes changes detectable; detecting rollback or wholesale replacement additionally needs a witness the database host does not control."
        actions={<>
          <Select aria-label="Verification strategy" className="w-44" value={strategy} onChange={e => setStrategy(e.target.value)}>
            {(strategies.data ?? [{ name: 'full', description: '' }, { name: 'incremental', description: '' }]).filter(s => s.name !== 'evidence')
              .map(s => <option key={s.name} value={s.name}>{titleCase(s.name)} verification</option>)}
          </Select>
          <Button variant="primary" icon={<ShieldCheck className="h-4 w-4" />} busy={busy} onClick={verify}>Run verification</Button>
          <Button icon={<Stamp className="h-4 w-4" />} busy={busy}
            onClick={() => void run(() => tlx.checkpointNow(), r => `Checkpoint over ${r[0]?.treeSize} events co-signed by ${r.length} witness(es).`).then(refreshAll)}>Request checkpoint</Button>
        </>} />
      <ErrorBanner message={runs.error || chain.error || witnesses.error} onRetry={refreshAll} />
      {strategies.data && <p className="-mt-3 mb-5 text-xs text-slate-500">{strategies.data.find(s => s.name === strategy)?.description}</p>}

      <div className="grid grid-cols-1 gap-5 xl:grid-cols-3">
        <Card title="Latest verification" className="xl:col-span-2"
          actions={current && <StatusPill value={current.status} label={current.status === 'valid' ? 'Verified' : 'Violations found'} />}>
          {!current ? (runs.loading && !runs.error ? <Skeleton /> : <EmptyState icon={<ShieldCheck className="h-5 w-5" />} title="No verification yet">Run a full verification to establish a baseline.</EmptyState>) : (
            <>
              <KV items={[
                ['Strategy', titleCase(current.strategy)],
                ['Completed', `${formatDate(current.completedAtMs)} (${relativeTime(current.completedAtMs)})`],
                ['Events re-hashed', `${current.eventsChecked} (seq ${current.fromSeq}–${current.toSeq})`],
                ['Parallelism', `${current.threadsUsed} worker thread(s) · ${(current.durationMicros / 1000).toFixed(2)} ms`],
                ['Witness status', <StatusPill value={current.witnessStatus} />],
                ['Rollback suspected', current.rollbackSuspected ? <Badge tone="danger">Yes</Badge> : 'No'],
              ]} />
              <div className="mt-5"><Findings findings={current.findings} /></div>
            </>
          )}
        </Card>

        <Card title="Witnesses" subtitle="Co-signers of checkpoints. In this local setup the witness runs on the same Mac, so it shows the mechanism, not independent rollback protection.">
          {!witnesses.data ? (witnesses.error ? <p className="text-sm text-slate-500">Unavailable.</p> : <Skeleton />) : witnesses.data.map(w => (
            <div key={w.witnessId} className="mb-4 rounded-lg border border-slate-200 p-3 last:mb-0">
              <div className="flex items-center justify-between"><span className="font-medium">{w.witnessId}</span><StatusPill value={w.status} /></div>
              <p className="mt-1 text-xs text-slate-600">{w.detail}</p>
              <p className="mt-2 text-xs text-slate-500">Pinned key <Mono>{w.keyId}</Mono> · {w.history?.length ?? 0} checkpoint(s) signed</p>
            </div>
          ))}
          <Notice tone="neutral">A witness refuses to sign unless an RFC 9162 consistency proof shows the new tree extends the one it signed before.</Notice>
        </Card>
      </div>

      <Card className="mt-5" title="Hash chain" subtitle={chain.data ? `Head at sequence ${chain.data.headSeq}; checkpoint covers ${chain.data.latestCheckpoint?.treeSize ?? 0}` : undefined}
        actions={chain.data && <>
          <Button size="sm" icon={<ChevronLeft className="h-4 w-4" />} disabled={(chain.data.events[0]?.seq ?? 1) <= 1}
            onClick={() => setChainTo(Math.max(1, (chain.data!.events[0]?.seq ?? 1) - 1))}>Older</Button>
          <Button size="sm" disabled={chainTo === undefined} onClick={() => setChainTo(undefined)}>Latest<ChevronRight className="h-4 w-4" /></Button>
        </>}>
        {!chain.data ? (chain.error ? <p className="text-sm text-slate-500">Unavailable.</p> : <Skeleton />) : chain.data.events.length === 0 ? <EmptyState title="Chain is empty" /> : (
          <div className="overflow-x-auto pb-2">
            <ol className="flex min-w-max items-stretch gap-0">
              {chain.data.events.map((e, i) => {
                const witnessed = (chain.data!.latestCheckpoint?.treeSize ?? 0) >= e.seq
                return (
                  <li key={e.seq} className="flex items-center">
                    {i > 0 && <Link2 className="mx-1 h-4 w-4 shrink-0 text-slate-300" aria-hidden />}
                    <div className={cx('w-40 rounded-lg border p-2.5 text-xs', flagged.has(e.seq) ? 'border-rose-300 bg-rose-50' : witnessed ? 'border-emerald-200 bg-emerald-50/40' : 'border-slate-200 bg-white')}>
                      <div className="flex items-center justify-between"><span className="font-semibold text-slate-900">#{e.seq}</span>
                        {witnessed ? <span className="text-[10px] text-emerald-700">witnessed</span> : <span className="text-[10px] text-slate-400">pending</span>}</div>
                      <p className="mt-1 truncate text-slate-700" title={e.type}>{e.type}</p>
                      <p className="truncate font-mono text-[10px] text-slate-500" title={e.subjectId}>{e.subjectId}</p>
                      <p className="mt-1.5 font-mono text-[10px] text-slate-400" title={e.prevHash}>← {e.prevHash.slice(0, 8)}</p>
                      <p className="font-mono text-[10px] text-slate-700" title={e.hash}>⬤ {e.hash.slice(0, 8)}</p>
                    </div>
                  </li>
                )
              })}
            </ol>
          </div>
        )}
        {chain.data?.latestCheckpoint && (
          <div className="mt-3 grid grid-cols-1 gap-2 text-xs text-slate-600 sm:grid-cols-3">
            <span>Merkle root <Hash value={chain.data.latestCheckpoint.merkleRoot} /></span>
            <span>Signed by {chain.data.latestCheckpoint.witnessId} {chain.data.latestCheckpoint.signatureValid ? <Badge tone="success">signature valid</Badge> : <Badge tone="danger">invalid</Badge>}</span>
            <span>{formatDate(chain.data.latestCheckpoint.createdAt)}</span>
          </div>
        )}
      </Card>

      <div className="mt-5 grid grid-cols-1 gap-5 xl:grid-cols-3">
        <Card title="Reconciliation" subtitle="Financial invariants (separate from cryptographic integrity)"
          actions={<Button size="sm" onClick={recon.reload} busy={recon.loading}>Re-run</Button>}>
          <ErrorBanner message={recon.error} />
          {recon.data && <>
            <div className="mb-3"><StatusPill value={recon.data.status} /></div>
            <KV items={[['Accounts checked', recon.data.accountsChecked], ['Journal lines', recon.data.journalLines]]} />
            <ul className="mt-4 space-y-1 text-sm">
              {Object.entries(recon.data.currencyTotals).map(([c, v]) => (
                <li key={c} className="flex justify-between"><span className="text-slate-600">Σ balances {c}</span>
                  <span className={cx('tabular-nums', v === 0 ? 'text-emerald-700' : 'text-rose-700')}>{formatMinor(v, c)}</span></li>
              ))}
            </ul>
            {recon.data.findings.length > 0 && <div className="mt-4"><Findings findings={recon.data.findings} /></div>}
          </>}
        </Card>
        <Card title="Verification history" className="xl:col-span-2" padded={false}>
          {!runs.data ? <div className="p-5">{runs.error ? <p className="text-sm text-slate-500">Unavailable.</p> : <Skeleton />}</div> :
            <Table caption="Verification runs"><thead><tr><Th>Run</Th><Th>Strategy</Th><Th>Events</Th><Th>Time</Th><Th>Witness</Th><Th>Result</Th></tr></thead>
              <tbody>{runs.data.items.map(r => (
                <tr key={r.id} className="cursor-pointer hover:bg-slate-50" onClick={() => setLatest(r)}>
                  <Td><Mono>{r.id}</Mono><span className="block text-xs text-slate-500">{relativeTime(r.completedAtMs)} · {r.requestedBy}</span></Td>
                  <Td>{titleCase(r.strategy)}</Td><Td className="tabular-nums">{r.eventsChecked}</Td>
                  <Td className="tabular-nums text-xs">{(r.durationMicros / 1000).toFixed(1)} ms · {r.threadsUsed}×</Td>
                  <Td><StatusPill value={r.witnessStatus} /></Td><Td><StatusPill value={r.status} /></Td>
                </tr>))}</tbody></Table>}
        </Card>
      </div>
    </>
  )
}

export function Findings({ findings }: { findings: Finding[] }) {
  const real = findings.filter(f => f.severity !== 'info')
  const info = findings.filter(f => f.severity === 'info')
  if (!findings.length) return <p className="flex items-center gap-2 text-sm text-emerald-800"><ShieldCheck className="h-4 w-4" />No findings: every check passed.</p>
  return (
    <div className="space-y-3">
      {real.map((f, i) => (
        <div key={i} className="rounded-lg border border-rose-200 bg-rose-50/50 p-3 text-sm">
          <div className="flex flex-wrap items-center gap-2">
            <ShieldAlert className="h-4 w-4 text-rose-600" />
            <span className="font-medium text-rose-900">{titleCase(f.category)}</span>
            <Badge tone={f.severity === 'critical' ? 'danger' : 'warning'}>{f.severity}</Badge>
            {f.seq > 0 && <span className="text-xs text-slate-500">seq #{f.seq}</span>}
            {f.subjectId && (f.subjectId.startsWith('TXN-')
              ? <a className="font-mono text-xs text-teal-800 hover:underline" href={`#/transactions/${f.subjectId}`}>{f.subjectId}</a>
              : <Mono>{f.subjectId}</Mono>)}
          </div>
          <p className="mt-1 text-slate-700">{f.detail}</p>
          {(f.expected || f.actual) && (
            <div className="mt-2 grid grid-cols-1 gap-1 text-xs sm:grid-cols-2">
              <span className="truncate text-slate-500">expected <span className="font-mono text-slate-700" title={f.expected}>{f.expected.slice(0, 40)}</span></span>
              <span className="truncate text-slate-500">actual <span className="font-mono text-rose-800" title={f.actual}>{f.actual.slice(0, 40)}</span></span>
            </div>
          )}
        </div>
      ))}
      {info.map((f, i) => <Notice key={`i${i}`} tone="info">{f.detail}</Notice>)}
    </div>
  )
}
