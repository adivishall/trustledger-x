import { useState } from 'react'
import { ArrowLeft, Download, FlaskConical, Radar, ShieldAlert } from 'lucide-react'
import { Badge, Button, Card, EmptyState, ErrorBanner, Input, KV, Mono, Notice, PageHeader, Select, Skeleton, StatusPill, Table,
  Td, Th } from '../components/ui.tsx'
import { tlx } from '../lib/client.ts'
import { downloadText, formatDate, relativeTime, titleCase } from '../lib/format.ts'
import { go, useAction, useAsync } from '../lib/hooks.tsx'
import { Findings } from './Integrity.tsx'

export default function Investigations({ selectedId }: { selectedId?: string }) {
  return selectedId ? <IncidentView id={selectedId} /> : <IncidentList />
}

function IncidentList() {
  const attacks = useAsync(() => tlx.attacks(), [])
  const [scope, setScope] = useState('')
  const [status, setStatus] = useState('')
  const incidents = useAsync(() => tlx.incidents(status, scope), [status, scope])
  const [attack, setAttack] = useState('hash_rewrite')
  const { busy, run } = useAction()
  const chosen = attacks.data?.find(a => a.id === attack)

  return (
    <>
      <PageHeader title="Investigation center"
        description="Forensic analysis of integrity incidents. Simulations run in a disposable sandbox (own database, keys and witness) seeded through the real engine — live records are never attacked."
        actions={<Button icon={<Radar className="h-4 w-4" />} busy={busy}
          onClick={() => void run(() => tlx.investigate(), r => r.clean ? 'Live ledger verified clean — no incident opened.' : 'Incident opened for the live ledger.')
            .then(r => { incidents.reload(); if (r?.incident) go(`/investigations/${r.incident.id}`) })}>Investigate live ledger</Button>} />

      <Card title="Tamper simulation" subtitle="Choose an attack, run it against a fresh sandbox, and inspect how it is detected.">
        <div className="grid grid-cols-1 gap-4 lg:grid-cols-[minmax(0,1fr)_auto] lg:items-end">
          <div>
            <label htmlFor="atk" className="text-xs font-medium text-slate-700">Attack scenario</label>
            <Select id="atk" className="mt-1.5" value={attack} onChange={e => setAttack(e.target.value)}>
              {attacks.data?.map(a => <option key={a.id} value={a.id}>{a.title}</option>)}
            </Select>
          </div>
          <Button variant="primary" icon={<FlaskConical className="h-4 w-4" />} busy={busy}
            onClick={() => void run(() => tlx.simulate(attack), r => `Simulation complete: evidence strength ${r.evidenceStrength}.`)
              .then(r => { if (r) go(`/investigations/${r.id}`) })}>Run in sandbox</Button>
        </div>
        {chosen && (
          <div className="mt-4 grid grid-cols-1 gap-3 text-sm sm:grid-cols-2">
            <div className="rounded-lg bg-slate-50 p-3"><p className="text-xs font-medium text-slate-500">What it does</p><p className="mt-1 text-slate-800">{chosen.description}</p></div>
            <div className="rounded-lg bg-slate-50 p-3"><p className="text-xs font-medium text-slate-500">Expected detection</p><p className="mt-1 text-slate-800">{chosen.expectedDetection}</p></div>
          </div>
        )}
      </Card>

      <Card className="mt-5" title="Incidents" padded={false}
        actions={<>
          <Select aria-label="Scope" className="w-36" value={scope} onChange={e => setScope(e.target.value)}>
            <option value="">All scopes</option><option value="live">Live ledger</option><option value="sandbox">Sandbox</option>
          </Select>
          <Select aria-label="Status" className="w-40" value={status} onChange={e => setStatus(e.target.value)}>
            <option value="">Any status</option><option value="open">Open</option><option value="closed">Closed</option>
          </Select>
        </>}>
        <ErrorBanner message={incidents.error} onRetry={incidents.reload} />
        {!incidents.data ? <div className="p-5"><Skeleton /></div> : incidents.data.items.length === 0
          ? <EmptyState icon={<ShieldAlert className="h-5 w-5" />} title="No incidents">Run a simulation or investigate the live ledger.</EmptyState>
          : <Table caption="Incidents"><thead><tr><Th>Incident</Th><Th>Scenario</Th><Th>Evidence</Th><Th>Rollback</Th><Th>Status</Th><Th>Detected</Th></tr></thead>
            <tbody>{incidents.data.items.map(i => (
              <tr key={i.id} className="cursor-pointer hover:bg-slate-50" onClick={() => go(`/investigations/${i.id}`)}>
                <Td><span className="font-medium text-slate-900">{i.title}</span><span className="block font-mono text-xs text-slate-500">{i.id}</span></Td>
                <Td><Badge tone={i.sandbox ? 'neutral' : 'danger'}>{i.sandbox ? 'sandbox' : 'live'}</Badge> <span className="text-xs text-slate-600">{titleCase(i.attackType)}</span></Td>
                <Td><StatusPill value={i.evidenceStrength} label={titleCase(i.evidenceStrength)} /></Td>
                <Td>{i.rollbackSuspected ? <Badge tone="danger">suspected</Badge> : <span className="text-xs text-slate-400">no</span>}</Td>
                <Td><StatusPill value={i.status} /></Td>
                <Td className="text-xs text-slate-500">{relativeTime(i.detectedAtMs)}</Td>
              </tr>))}</tbody></Table>}
      </Card>
    </>
  )
}

function IncidentView({ id }: { id: string }) {
  const inc = useAsync(() => tlx.incident(id), [id])
  const [note, setNote] = useState('')
  const { busy, run } = useAction()
  if (!inc.data) return inc.error ? <ErrorBanner message={inc.error} onRetry={inc.reload} /> : <Card><Skeleton rows={8} /></Card>
  const i = inc.data
  return (
    <>
      <a href="#/investigations" className="mb-3 inline-flex items-center gap-1 text-sm text-slate-600 hover:text-slate-900"><ArrowLeft className="h-4 w-4" />All incidents</a>
      <PageHeader title={i.title} description={`${i.id} · ${i.sandbox ? 'isolated sandbox simulation' : 'live ledger'} · detected ${formatDate(i.detectedAtMs)}`}
        actions={<Button icon={<Download className="h-4 w-4" />} busy={busy}
          onClick={() => void run(() => tlx.incidentReport(i.id)).then(md => md && downloadText(`forensic-report-${i.id}.md`, md, 'text/markdown'))}>Forensic report</Button>} />
      <div className="grid grid-cols-1 gap-5 xl:grid-cols-3">
        <Card title="Assessment" className="xl:col-span-1">
          <div className="mb-4 flex flex-wrap gap-2"><StatusPill value={i.status} /><StatusPill value={i.integrityStatus} />
            <Badge tone={i.evidenceStrength === 'strong' ? 'danger' : i.evidenceStrength === 'moderate' ? 'warning' : 'info'}>Evidence: {i.evidenceStrength}</Badge></div>
          <p className="text-sm text-slate-800">{i.summary}</p>
          <p className="mt-3 text-sm text-slate-600">{i.evidenceRationale}</p>
          <div className="mt-5"><KV items={[
            ['Scenario', titleCase(i.attackType)],
            ['Witness status', <StatusPill value={i.witnessStatus} />],
            ['Witnessed tree size', i.checkpointTreeSize],
            ['Rollback / history replacement', i.rollbackSuspected ? 'Suspected' : 'Not indicated'],
          ]} /></div>
          <div className="mt-5"><Notice tone="neutral">This incident states what changed and how it was detected. It does not identify who made the change.</Notice></div>
          {i.status !== 'closed' ? (
            <div className="mt-5 space-y-2">
              <Input placeholder="Closing note" value={note} onChange={e => setNote(e.target.value)} />
              <Button busy={busy} disabled={note.trim().length < 5}
                onClick={() => void run(() => tlx.closeIncident(i.id, note), 'Incident closed.').then(inc.reload)}>Close incident</Button>
            </div>
          ) : <p className="mt-5 text-sm text-slate-600">Closed by {i.closedBy}: {i.closingNote}</p>}
        </Card>
        <Card title="Investigation timeline" className="xl:col-span-2">
          <ol className="relative ml-2 border-l border-slate-200">
            {i.timeline.map((t, k) => (
              <li key={k} className="mb-5 ml-5 last:mb-0">
                <span className="absolute -left-[5px] mt-1.5 h-2.5 w-2.5 rounded-full border-2 border-white bg-teal-600" />
                <p className="text-xs text-slate-500">{formatDate(t.atMs)}</p>
                <p className="text-sm font-medium text-slate-900">{t.label}</p>
                <p className="text-sm text-slate-600">{t.detail}</p>
              </li>
            ))}
          </ol>
        </Card>
      </div>
      <div className="mt-5 grid grid-cols-1 gap-5 xl:grid-cols-3">
        <Card title="Affected records">
          {i.affectedTransactions.length === 0 ? <p className="text-sm text-slate-500">No individual transaction could be attributed from the findings (e.g. chain-level tampering).</p> :
            <ul className="space-y-1">{i.affectedTransactions.map(t => <li key={t}><Mono>{t}</Mono></li>)}</ul>}
          <p className="mt-4 text-xs font-medium uppercase tracking-wide text-slate-500">Account impact</p>
          {i.accountImpact.length === 0 ? <p className="mt-1 text-sm text-slate-500">No balance discrepancy detected.</p> :
            <ul className="mt-1 space-y-1 text-sm text-slate-700">{i.accountImpact.map((a, k) => <li key={k}>{a}</li>)}</ul>}
        </Card>
        <Card title={`Findings (${i.findings.length})`} className="xl:col-span-2"><Findings findings={i.findings} /></Card>
      </div>
      <Card className="mt-5" title="Reproduction"><p className="text-sm text-slate-700">{i.reproduction}</p></Card>
      {i.findings.length > 0 && (
        <Card className="mt-5" title="Hash evidence" padded={false}>
          <Table caption="Expected versus actual values"><thead><tr><Th>Category</Th><Th>Seq</Th><Th>Expected</Th><Th>Actual</Th></tr></thead>
            <tbody>{i.findings.filter(f => f.expected || f.actual).map((f, k) => (
              <tr key={k}><Td>{titleCase(f.category)}</Td><Td>{f.seq || '—'}</Td>
                <Td className="max-w-[320px] truncate font-mono text-xs" >{f.expected}</Td><Td className="max-w-[320px] truncate font-mono text-xs text-rose-700">{f.actual}</Td></tr>))}
            </tbody></Table>
        </Card>
      )}
    </>
  )
}
