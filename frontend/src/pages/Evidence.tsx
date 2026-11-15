import { useState } from 'react'
import { CheckCircle2, Download, FileUp, ShieldCheck, XCircle } from 'lucide-react'
import { Badge, Button, Card, EmptyState, Field, Input, Mono, Notice, PageHeader, Select, StatusPill, Textarea } from '../components/ui.tsx'
import { tlx } from '../lib/client.ts'
import { downloadText, titleCase } from '../lib/format.ts'
import { useAction, useAsync, useSession } from '../lib/hooks.tsx'
import type { EvidenceReport } from '../lib/types.ts'

export default function Evidence({ initialTxn }: { initialTxn?: string }) {
  const { can } = useSession()
  const [txnId, setTxnId] = useState(initialTxn ?? '')
  const [pkgText, setPkgText] = useState('')
  const [mode, setMode] = useState<'deployment' | 'none' | 'custom'>('deployment')
  const [witnessKey, setWitnessKey] = useState('')
  const [orgKey, setOrgKey] = useState('')
  const [report, setReport] = useState<EvidenceReport | null>(null)
  const anchors = useAsync(() => (can('export_evidence') ? tlx.anchors() : Promise.resolve(null)), [])
  const { busy, run } = useAction()

  const exportPkg = () => void run(() => tlx.evidence(txnId.trim()), 'Evidence package exported.').then(pkg => {
    if (!pkg) return
    const text = JSON.stringify(pkg)
    setPkgText(text)
    setReport(null)
    downloadText(`evidence-${txnId.trim()}.json`, text)
  })

  const verify = () => {
    let parsed: unknown
    try { parsed = JSON.parse(pkgText) } catch { parsed = pkgText }
    const keys = mode === 'custom'
    void run(() => tlx.verifyEvidence(parsed, mode === 'deployment' ? 'deployment' : 'none',
      keys && witnessKey ? [witnessKey.trim()] : [], keys && orgKey ? [orgKey.trim()] : []), r => `Result: ${r.status}`).then(r => r && setReport(r))
  }

  return (
    <>
      <PageHeader title="Evidence verification"
        description="Export a self-contained proof for one transaction and verify it without database access. The same check is available offline in the tlx-verify command-line tool." />
      <div className="grid grid-cols-1 gap-5 xl:grid-cols-2">
        <Card title="1 · Export a package" subtitle="Executed transactions only. Names and memos are excluded; only their hashes are committed.">
          {can('export_evidence') ? (
            <div className="flex flex-wrap items-end gap-3">
              <div className="min-w-[240px] flex-1"><Field label="Transaction ID"><Input value={txnId} onChange={e => setTxnId(e.target.value)} placeholder="TXN-…" /></Field></div>
              <Button variant="primary" icon={<Download className="h-4 w-4" />} busy={busy} disabled={!txnId.trim()} onClick={exportPkg}>Export & download</Button>
            </div>
          ) : <Notice>Your role cannot export evidence; you can still verify a package you received.</Notice>}
          <ul className="mt-5 space-y-1.5 text-sm text-slate-600">
            <li>• Canonical transaction + SHA-256 digest</li>
            <li>• Signed approvals (Ed25519) bound to that digest</li>
            <li>• Journal legs and the transaction's chain events</li>
            <li>• Merkle inclusion proofs to a witness-signed checkpoint</li>
            <li>• Manifest of section hashes signed by the organisation key</li>
          </ul>
        </Card>

        <Card title="2 · Verify independently" subtitle="Paste a package or load a file, choose which keys you trust, then verify.">
          <div className="space-y-4">
            <div className="flex items-center gap-3">
              <label className="inline-flex cursor-pointer items-center gap-1.5 rounded-md border border-slate-300 px-3 py-1.5 text-sm hover:bg-slate-50">
                <FileUp className="h-4 w-4" /> Load file
                <input type="file" accept="application/json,.json" className="sr-only"
                  onChange={e => { const f = e.target.files?.[0]; if (f) void f.text().then(t => { setPkgText(t); setReport(null) }) }} />
              </label>
              <span className="text-xs text-slate-500">{pkgText ? `${(pkgText.length / 1024).toFixed(1)} KB loaded` : 'No package loaded'}</span>
            </div>
            <Field label="Package JSON"><Textarea className="h-28 font-mono text-xs" value={pkgText} onChange={e => { setPkgText(e.target.value); setReport(null) }} /></Field>
            <Field label="Trust anchors" hint="Unpinned keys can only prove internal consistency, not who signed.">
              <Select value={mode} onChange={e => setMode(e.target.value as typeof mode)}>
                <option value="deployment">This deployment's witness + organisation keys</option>
                <option value="custom">Keys I paste (auditor-pinned)</option>
                <option value="none">No pinned keys</option>
              </Select>
            </Field>
            {mode === 'custom' && (
              <div className="grid grid-cols-1 gap-3">
                <Field label="Witness public key (hex)"><Input className="font-mono text-xs" value={witnessKey} onChange={e => setWitnessKey(e.target.value)} /></Field>
                <Field label="Organisation public key (hex)"><Input className="font-mono text-xs" value={orgKey} onChange={e => setOrgKey(e.target.value)} /></Field>
              </div>
            )}
            {mode === 'deployment' && anchors.data && (
              <p className="text-xs text-slate-500">Witness <Mono>{anchors.data.witnessKeys[0]?.slice(0, 16)}…</Mono> · Organisation <Mono>{anchors.data.organizationKeys[0]?.slice(0, 16)}…</Mono></p>
            )}
            <Button variant="primary" icon={<ShieldCheck className="h-4 w-4" />} busy={busy} disabled={!pkgText.trim()} onClick={verify}>Verify package</Button>
          </div>
        </Card>
      </div>

      <Card className="mt-5" title="Verification report"
        actions={report && <><StatusPill value={report.status} />
          <Button size="sm" onClick={() => downloadText(`verification-${report.transactionId || 'report'}.txt`, report.text, 'text/plain')}>Download text</Button>
          <Button size="sm" onClick={() => downloadText(`verification-${report.transactionId || 'report'}.json`, JSON.stringify(report, null, 2))}>JSON</Button></>}>
        {!report ? <EmptyState icon={<ShieldCheck className="h-5 w-5" />} title="No report yet">Verify a package to see each cryptographic check.</EmptyState> : (
          <>
            {report.status === 'VERIFIED_UNPINNED' && <div className="mb-4"><Notice tone="warning">All cryptographic checks passed, but the signing keys were not pinned — this proves internal consistency only.</Notice></div>}
            <p className="mb-4 text-sm text-slate-600">Transaction <Mono>{report.transactionId || '—'}</Mono> · checkpoint size {report.checkpointTreeSize}</p>
            <ul className="divide-y divide-slate-100 rounded-lg border border-slate-200">
              {report.checks.map(c => (
                <li key={c.name} className="flex items-start gap-3 px-4 py-3 text-sm">
                  {c.passed ? <CheckCircle2 className="mt-0.5 h-4 w-4 shrink-0 text-emerald-600" /> : <XCircle className="mt-0.5 h-4 w-4 shrink-0 text-rose-600" />}
                  <div className="min-w-0 flex-1"><p className="font-medium text-slate-900">{titleCase(c.name)}</p><p className="break-words text-slate-600">{c.detail}</p></div>
                  <span className="shrink-0"><Badge tone={c.passed ? 'success' : 'danger'}>{c.passed ? 'pass' : 'fail'}</Badge></span>
                </li>
              ))}
            </ul>
            {report.warnings.map(w => <p key={w} className="mt-3 text-sm text-amber-800">⚠ {w}</p>)}
          </>
        )}
      </Card>
    </>
  )
}
