import { useState } from 'react'
import { DatabaseBackup, FileText, ScrollText, Upload } from 'lucide-react'
import { Badge, Button, Card, EmptyState, ErrorBanner, Field, Input, Notice, PageHeader, Pager, Select, Skeleton, Table, Td, Th,
  Textarea } from '../components/ui.tsx'
import { tlx } from '../lib/client.ts'
import { formatDate } from '../lib/format.ts'
import { useAction, useAsync, useSession } from '../lib/hooks.tsx'
import type { ImportResult } from '../lib/types.ts'
import { useDirectory } from './Transactions.tsx'

export default function AuditTrail() {
  const { can } = useSession()
  const [page, setPage] = useState(1)
  const [subject, setSubject] = useState('')
  const audit = useAsync(() => tlx.audit(page, subject.trim()), [page, subject])
  const name = useDirectory()
  const { busy, run } = useAction()
  return (
    <>
      <PageHeader title="Audit trail" description="Human-readable log written by the audit observer for every committed event. Each entry points at the tamper-evident chain record it mirrors."
        actions={<>
          <Button icon={<FileText className="h-4 w-4" />} busy={busy}
            onClick={() => void run(() => tlx.auditReport(), r => `Audit report written to ${r.path}`)}>Generate audit report</Button>
          {can('manage_users') && <Button icon={<DatabaseBackup className="h-4 w-4" />} busy={busy}
            onClick={() => void run(() => tlx.createBackup(), r => `Encrypted backup created (${(r.bytes / 1024).toFixed(0)} KB, chain head #${r.chainHeadSeq}).`)}>Encrypted backup</Button>}
        </>} />
      <Card padded={false}>
        <div className="border-b border-slate-100 p-4">
          <Input className="max-w-sm" placeholder="Filter by subject (transaction, account, device id)" value={subject} onChange={e => { setSubject(e.target.value); setPage(1) }} />
        </div>
        <ErrorBanner message={audit.error} onRetry={audit.reload} />
        {!audit.data ? <div className="p-5"><Skeleton rows={8} /></div> : audit.data.items.length === 0
          ? <EmptyState icon={<ScrollText className="h-5 w-5" />} title="No audit entries" />
          : <>
            <Table caption="Audit entries"><thead><tr><Th>When</Th><Th>Actor</Th><Th>Category</Th><Th>Message</Th><Th>Subject</Th><Th>Chain</Th></tr></thead>
              <tbody>{audit.data.items.map(a => (
                <tr key={a.id}>
                  <Td className="whitespace-nowrap text-xs text-slate-500">{formatDate(a.at)}</Td>
                  <Td className="text-sm">{name(a.actor)}</Td>
                  <Td><Badge>{a.category}</Badge></Td>
                  <Td className="max-w-lg text-sm">{a.message}</Td>
                  <Td>{a.subjectId.startsWith('TXN-') ? <a className="font-mono text-xs text-teal-800 hover:underline" href={`#/transactions/${a.subjectId}`}>{a.subjectId}</a> : <span className="font-mono text-xs">{a.subjectId}</span>}</Td>
                  <Td className="font-mono text-xs text-slate-500">#{a.chainSeq}</Td>
                </tr>))}</tbody></Table>
            <Pager page={audit.data.page} totalPages={audit.data.totalPages} onPage={setPage} />
          </>}
      </Card>
      {can('create_transaction') && <ImportCard />}
    </>
  )
}

function ImportCard() {
  const [csv, setCsv] = useState('type,amount,currency,source,destination,memo,idempotencyKey\n')
  const [mode, setMode] = useState('all_or_nothing')
  const [result, setResult] = useState<ImportResult | null>(null)
  const { busy, run } = useAction()
  return (
    <Card className="mt-5" title="Bulk import (CSV)" subtitle="Each row is parsed and validated individually; idempotency keys make re-imports safe.">
      <div className="grid grid-cols-1 gap-4 lg:grid-cols-[2fr_1fr]">
        <Field label="CSV content"><Textarea className="h-36 font-mono text-xs" value={csv} onChange={e => setCsv(e.target.value)} /></Field>
        <div className="space-y-3">
          <Field label="Mode"><Select value={mode} onChange={e => setMode(e.target.value)}>
            <option value="all_or_nothing">All or nothing</option><option value="best_effort">Best effort</option></Select></Field>
          <label className="inline-flex cursor-pointer items-center gap-1.5 rounded-md border border-slate-300 px-3 py-1.5 text-sm hover:bg-slate-50">
            <Upload className="h-4 w-4" /> Load .csv
            <input type="file" accept=".csv,text/csv" className="sr-only" onChange={e => { const f = e.target.files?.[0]; if (f) void f.text().then(setCsv) }} />
          </label>
          <Button variant="primary" busy={busy} onClick={() => void run(() => tlx.importCsv(csv, mode), r => `${r.imported} imported, ${r.rejected} rejected.`).then(r => r && setResult(r))}>Import</Button>
        </div>
      </div>
      {result && (
        <div className="mt-4">
          {!result.committed && result.rejected > 0 && <Notice tone="warning">Nothing was imported: all-or-nothing mode rejects the whole file when any row is invalid.</Notice>}
          <ul className="mt-3 space-y-1 text-sm">
            {result.results.map(r => (
              <li key={r.line} className={r.ok ? 'text-slate-700' : 'text-rose-700'}>Line {r.line}: {r.message} {r.transactionId && <span className="font-mono text-xs">{r.transactionId} ({r.state})</span>}</li>
            ))}
          </ul>
        </div>
      )}
    </Card>
  )
}
