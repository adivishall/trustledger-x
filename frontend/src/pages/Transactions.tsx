import { useMemo, useState } from 'react'
import { ArrowLeft, Ban, FileCheck2, Gavel, Inbox, Play, Plus, RotateCcw, Undo2 } from 'lucide-react'
import { Amount, Badge, Button, Card, EmptyState, ErrorBanner, Field, Hash, Input, KV, Modal, Mono, Notice, PageHeader, Pager,
  Select, Skeleton, StatusPill, Table, Tabs, Td, Th, Textarea } from '../components/ui.tsx'
import { newIdempotencyKey, tlx } from '../lib/client.ts'
import { amountError, formatDate, relativeTime, titleCase } from '../lib/format.ts'
import { go, useAction, useAsync, useSession } from '../lib/hooks.tsx'
import type { Account, Transaction, TransactionDetail, UserInfo } from '../lib/types.ts'

export function useDirectory() {
  const { data } = useAsync(() => tlx.directory(), [])
  return useMemo(() => {
    const m = new Map<string, UserInfo>()
    data?.forEach(u => m.set(u.id, u))
    return (id: string) => m.get(id)?.displayName ?? (id.startsWith('device:') ? `Device ${id.slice(7)}` : id)
  }, [data])
}

export default function Transactions({ selectedId }: { selectedId?: string }) {
  if (selectedId) return <TransactionView id={selectedId} />
  return <TransactionList />
}

// ------------------------------------------------------------------- list
function TransactionList() {
  const { can } = useSession()
  const [filter, setFilter] = useState({ state: '', kind: '', search: '', account: '', from: '', to: '' })
  const [page, setPage] = useState(1)
  const [creating, setCreating] = useState(false)
  const list = useAsync(() => tlx.transactions({ ...filter, page, pageSize: 25 }), [JSON.stringify(filter), page])
  const name = useDirectory()
  const set = (k: keyof typeof filter) => (v: string) => { setFilter(f => ({ ...f, [k]: v })); setPage(1) }

  return (
    <>
      <PageHeader title="Transactions" description="Every financial event with its lifecycle state. Completed records are never edited — refunds and reversals are new, linked transactions."
        actions={can('create_transaction') && <Button variant="primary" icon={<Plus className="h-4 w-4" />} onClick={() => setCreating(true)}>New transaction</Button>} />
      <Card padded={false}>
        <div className="grid grid-cols-2 gap-3 border-b border-slate-100 p-4 sm:grid-cols-3 xl:grid-cols-6">
          <Input className="col-span-2 sm:col-span-1" aria-label="Search by transaction id" placeholder="Search transaction ID…" value={filter.search} onChange={e => set('search')(e.target.value)} />
          <Select aria-label="Filter by state" value={filter.state} onChange={e => set('state')(e.target.value)}>
            <option value="">All states</option>
            {['pending_approval', 'approved', 'scheduled', 'completed', 'failed', 'rejected', 'expired', 'cancelled', 'disputed', 'reversed'].map(s =>
              <option key={s} value={s}>{titleCase(s)}</option>)}
          </Select>
          <Select aria-label="Filter by type" value={filter.kind} onChange={e => set('kind')(e.target.value)}>
            <option value="">All types</option>
            {['credit', 'debit', 'transfer', 'refund', 'reversal'].map(k => <option key={k} value={k}>{titleCase(k)}</option>)}
          </Select>
          <Input className="col-span-2 sm:col-span-1" aria-label="Account id" placeholder="Account ID" value={filter.account} onChange={e => set('account')(e.target.value)} />
          <label className="col-span-2 flex items-center gap-2 text-xs font-medium text-slate-500 sm:col-span-1"><span className="w-9 shrink-0">From</span>
            <Input className="min-w-0 flex-1" aria-label="From date" type="date" value={filter.from} onChange={e => set('from')(e.target.value)} />
          </label>
          <label className="col-span-2 flex items-center gap-2 text-xs font-medium text-slate-500 sm:col-span-1"><span className="w-9 shrink-0">To</span>
            <Input className="min-w-0 flex-1" aria-label="To date" type="date" value={filter.to} onChange={e => set('to')(e.target.value)} />
          </label>
        </div>
        <ErrorBanner message={list.error} onRetry={list.reload} />
        {!list.data && list.loading ? <div className="p-5"><Skeleton rows={8} /></div> : list.data && (
          list.data.items.length === 0
            ? <EmptyState icon={<Inbox className="h-5 w-5" />} title="No transactions match">Adjust the filters or create a transaction.</EmptyState>
            : <>
              <Table caption="Transactions">
                <thead><tr><Th>Transaction</Th><Th className="hidden md:table-cell">Type</Th><Th className="hidden lg:table-cell">From → To</Th><Th className="text-right">Amount</Th><Th>State</Th><Th className="hidden md:table-cell">Created</Th></tr></thead>
                <tbody>
                  {list.data.items.map(t => (
                    <tr key={t.id} className="cursor-pointer hover:bg-slate-50" onClick={() => go(`/transactions/${t.id}`)}>
                      <Td>
                        <a href={`#/transactions/${t.id}`} className="font-mono text-xs font-medium text-teal-800 hover:underline" onClick={e => e.stopPropagation()}>{t.id}</a>
                        <p className="max-w-[260px] truncate text-xs text-slate-500">{t.memo || t.category}</p>
                        <p className="mt-1 text-xs text-slate-500 md:hidden">{titleCase(t.kind)} · {relativeTime(t.createdAt)}</p>
                      </Td>
                      <Td className="hidden md:table-cell"><Badge>{titleCase(t.kind)}</Badge>{t.originDevice && <Badge tone="info">offline</Badge>}</Td>
                      <Td className="hidden whitespace-nowrap font-mono text-xs lg:table-cell">{t.originalTransactionId
                        ? <span className="text-slate-600">{t.kind === 'refund' ? 'refunds' : 'reverses'}{' '}
                            <a href={`#/transactions/${t.originalTransactionId}`} className="text-teal-800 hover:underline" onClick={e => e.stopPropagation()}>{t.originalTransactionId}</a></span>
                        : <>{t.sourceAccountId || 'external'} → {t.destinationAccountId || 'external'}</>}</Td>
                      <Td className="text-right font-medium"><Amount value={t.amount} /></Td>
                      <Td><StatusPill value={t.state} /></Td>
                      <Td className="hidden text-xs text-slate-500 md:table-cell">{relativeTime(t.createdAt)}<span className="block">{name(t.createdBy)}</span></Td>
                    </tr>
                  ))}
                </tbody>
              </Table>
              <div className="flex items-center justify-between px-4 text-xs text-slate-500">
                <span className="py-3">{list.data.total} transaction(s)</span>
                <Pager page={list.data.page} totalPages={list.data.totalPages} onPage={setPage} />
              </div>
            </>
        )}
      </Card>
      <CreateTransactionModal open={creating} onClose={() => setCreating(false)} onCreated={t => { setCreating(false); go(`/transactions/${t.id}`) }} />
    </>
  )
}

// ----------------------------------------------------------------- create
function CreateTransactionModal({ open, onClose, onCreated }: { open: boolean; onClose: () => void; onCreated: (t: Transaction) => void }) {
  const accounts = useAsync(() => (open ? tlx.accounts(1, 'customer') : Promise.resolve(undefined)), [open])
  const [kind, setKind] = useState('transfer')
  const [form, setForm] = useState({ amount: '', source: '', destination: '', memo: '', category: '', scheduledFor: '' })
  const [touched, setTouched] = useState(false)
  // A stable idempotency key per form instance: double-clicks and retries cannot create duplicates.
  const [idemKey, setIdemKey] = useState(newIdempotencyKey)
  const { busy, run } = useAction()
  const customer = (accounts.data?.items ?? []).filter((a: Account) => a.kind === 'customer' && a.status !== 'closed')
  const src = customer.find(a => a.id === form.source)
  const dst = customer.find(a => a.id === form.destination)
  const currency = (kind === 'credit' ? dst?.currency : src?.currency) ?? 'INR'
  const errAmount = touched ? amountError(form.amount, currency) : null
  const needsSource = kind === 'debit' || kind === 'transfer'
  const needsDest = kind === 'credit' || kind === 'transfer'
  const valid = !amountError(form.amount, currency) && (!needsSource || form.source) && (!needsDest || form.destination)

  const submit = async () => {
    setTouched(true)
    if (!valid) return
    const body: Record<string, string> = { type: kind, amount: form.amount.trim(), currency, memo: form.memo, category: form.category }
    if (needsSource) body.sourceAccountId = form.source
    if (needsDest) body.destinationAccountId = form.destination
    if (form.scheduledFor) body.scheduledFor = new Date(form.scheduledFor).toISOString().replace(/\.\d{3}Z$/, 'Z')
    const t = await run(() => tlx.createTransaction(body, idemKey), r =>
      r.state === 'pending_approval' ? `Submitted — ${r.requiredApprovals} approval(s) required.` :
      r.state === 'failed' ? `Recorded as failed: ${r.failureReason}` : `Transaction ${titleCase(r.state)}.`)
    if (t) {
      setForm({ amount: '', source: '', destination: '', memo: '', category: '', scheduledFor: '' })
      setTouched(false)
      setIdemKey(newIdempotencyKey())
      onCreated(t)
    }
  }
  const acctOptions = customer.map(a => <option key={a.id} value={a.id}>{a.holderName} · {a.id} · {a.balance.display}</option>)

  return (
    <Modal open={open} onClose={onClose} title="New transaction"
      footer={<><Button onClick={onClose}>Cancel</Button><Button variant="primary" busy={busy} onClick={() => void submit()}>Submit</Button></>}>
      <div className="space-y-4">
        <Field label="Type">
          <div role="radiogroup" className="grid grid-cols-3 gap-2">
            {['credit', 'debit', 'transfer'].map(k => (
              <button key={k} role="radio" aria-checked={kind === k} onClick={() => setKind(k)}
                className={`rounded-md border px-3 py-2 text-sm ${kind === k ? 'border-teal-700 bg-teal-50 text-teal-900' : 'border-slate-300 text-slate-700 hover:bg-slate-50'}`}>
                {titleCase(k)}
              </button>
            ))}
          </div>
        </Field>
        {needsSource && <Field label="Source account" error={touched && !form.source ? 'Choose a source account.' : null}>
          <Select value={form.source} onChange={e => setForm(f => ({ ...f, source: e.target.value }))}><option value="">Select…</option>{acctOptions}</Select>
        </Field>}
        {needsDest && <Field label="Destination account" error={touched && !form.destination ? 'Choose a destination account.' : null}>
          <Select value={form.destination} onChange={e => setForm(f => ({ ...f, destination: e.target.value }))}><option value="">Select…</option>{acctOptions}</Select>
        </Field>}
        <Field label={`Amount (${currency})`} error={errAmount} hint="Exact decimal; large amounts are routed for multi-party approval by policy.">
          <Input inputMode="decimal" value={form.amount} onChange={e => setForm(f => ({ ...f, amount: e.target.value }))} placeholder="0.00" />
        </Field>
        <div className="grid grid-cols-2 gap-3">
          <Field label="Category"><Input value={form.category} onChange={e => setForm(f => ({ ...f, category: e.target.value }))} placeholder="general" /></Field>
          <Field label="Schedule (optional)"><Input type="datetime-local" value={form.scheduledFor} onChange={e => setForm(f => ({ ...f, scheduledFor: e.target.value }))} /></Field>
        </div>
        <Field label="Memo" hint="Encrypted at rest; evidence packages disclose only its hash.">
          <Textarea maxLength={280} value={form.memo} onChange={e => setForm(f => ({ ...f, memo: e.target.value }))} />
        </Field>
      </div>
    </Modal>
  )
}

// ----------------------------------------------------------------- detail
function TransactionView({ id }: { id: string }) {
  const { can, user } = useSession()
  const d = useAsync(() => tlx.transaction(id), [id])
  const name = useDirectory()
  const [tab, setTab] = useState<'approvals' | 'ledger' | 'chain' | 'related'>('approvals')
  const [dialog, setDialog] = useState<null | 'refund' | 'reverse' | 'dispute' | 'amend' | 'cancel' | 'reject' | 'approve'>(null)
  const { busy, run } = useAction()

  if (!d.data && d.loading) return <Card><Skeleton rows={8} /></Card>
  if (d.error && !d.data) return <><BackLink /><ErrorBanner message={d.error} onRetry={d.reload} /></>
  const t = d.data as TransactionDetail
  const done = (msg: string) => () => { setDialog(null); d.reload(); return msg }
  const isCreator = t.createdBy === user?.id
  const remaining = t.amount.minor - t.refunded.minor
  const compensationInFlight = t.compensations.some(c => ['pending_approval', 'approved', 'scheduled', 'processing'].includes(c.state))
  const compensable = (t.state === 'completed' || t.state === 'disputed') && t.kind !== 'reversal' && t.kind !== 'refund' &&
    remaining > 0 && !compensationInFlight
  const myDecision = t.approvals.some(a => a.approverId === user?.id && a.version === t.version)

  return (
    <>
      <BackLink />
      <PageHeader title={t.description} description={`${t.id} · version ${t.version} · created ${formatDate(t.createdAt)} by ${name(t.createdBy)}`}
        actions={<>
          {t.state === 'pending_approval' && can('approve_transaction') && !isCreator && !myDecision && <>
            <Button variant="success" onClick={() => setDialog('approve')}>Approve</Button>
            <Button variant="danger" onClick={() => setDialog('reject')}>Reject</Button>
          </>}
          {t.state === 'approved' && can('execute_transaction') && <Button variant="primary" icon={<Play className="h-4 w-4" />} busy={busy}
            onClick={() => void run(() => tlx.execute(t.id), r => r.state === 'completed' ? 'Executed and posted to the ledger.' : `Execution failed: ${r.failureReason}`).then(() => d.reload())}>Execute</Button>}
          {t.state === 'pending_approval' && isCreator && <Button onClick={() => setDialog('amend')}>Amend</Button>}
          {['draft', 'pending_approval', 'approved', 'scheduled'].includes(t.state) && (isCreator || user?.roles.includes('admin')) &&
            <Button variant="ghost" icon={<Ban className="h-4 w-4" />} onClick={() => setDialog('cancel')}>Cancel</Button>}
          {/* Same rules as the server: refunds only up to the unrefunded remainder, a full reversal only
              while nothing was refunded, and nothing more once a compensation is in progress. */}
          {compensable && can('create_transaction') && <>
            {remaining > 0 && <Button icon={<Undo2 className="h-4 w-4" />} onClick={() => setDialog('refund')}>Refund</Button>}
            {t.refunded.minor === 0 && <Button icon={<RotateCcw className="h-4 w-4" />} onClick={() => setDialog('reverse')}>Reverse</Button>}
          </>}
          {t.state === 'completed' && remaining > 0 && !compensationInFlight && can('manage_disputes') && <Button icon={<Gavel className="h-4 w-4" />} onClick={() => setDialog('dispute')}>Dispute</Button>}
          {t.executedAt && can('export_evidence') && <Button icon={<FileCheck2 className="h-4 w-4" />} onClick={() => go(`/evidence/${t.id}`)}>Evidence</Button>}
        </>} />

      <div className="grid grid-cols-1 gap-5 xl:grid-cols-3">
        <Card title="Summary" className="xl:col-span-1">
          <div className="mb-4 flex items-center justify-between">
            <Amount value={t.amount} className="text-2xl font-semibold text-slate-900" />
            <StatusPill value={t.state} />
          </div>
          <KV items={[
            ['Type', titleCase(t.kind)],
            ['Category', t.category],
            ['Source', t.sourceAccountId ? <a className="font-mono text-xs text-teal-800 hover:underline" href={`#/accounts/${t.sourceAccountId}`}>{t.sourceAccountId}</a> : 'External'],
            ['Destination', t.destinationAccountId ? <a className="font-mono text-xs text-teal-800 hover:underline" href={`#/accounts/${t.destinationAccountId}`}>{t.destinationAccountId}</a> : t.originalTransactionId ? 'Mirror of original' : 'External'],
            ['Approvals', `${t.validApprovals} valid of ${t.requiredApprovals} required`],
            ['Executed', formatDate(t.executedAt)],
            ['Scheduled for', formatDate(t.scheduledFor)],
            ['Refunded', <Amount value={t.refunded} />],
            ['Origin', t.originDevice ? `Offline device ${t.originDevice}` : 'Online'],
            ['Digest (approvals sign this)', <Hash value={t.digest} label="digest" />],
          ]} />
          {t.originalTransactionId && <p className="mt-4 text-sm">Compensates <a className="font-mono text-teal-800 hover:underline" href={`#/transactions/${t.originalTransactionId}`}>{t.originalTransactionId}</a></p>}
          {t.memo && <div className="mt-4 rounded-md bg-slate-50 p-3 text-sm text-slate-700"><p className="text-xs text-slate-500">Memo</p>{t.memo}</div>}
          {t.failureReason && <Notice tone={t.state === 'failed' || t.state === 'rejected' ? 'danger' : 'neutral'}><span className="font-medium">Reason:</span> {t.failureReason}</Notice>}
          {t.nextStates.length > 0 && <p className="mt-4 text-xs text-slate-500">Allowed next states: {t.nextStates.map(titleCase).join(', ')}</p>}
        </Card>

        <Card className="xl:col-span-2" padded={false}>
          <div className="px-5 pt-3">
            <Tabs value={tab} onChange={setTab} items={[
              { id: 'approvals', label: 'Approvals', count: t.approvals.length },
              { id: 'ledger', label: 'Journal', count: t.journal.length },
              { id: 'chain', label: 'Hash chain', count: t.events.length },
              { id: 'related', label: 'Related', count: t.compensations.length + t.disputes.length },
            ]} />
          </div>
          {tab === 'approvals' && (
            t.approvals.length === 0 ? <EmptyState title={t.requiredApprovals ? 'No decisions yet' : 'No approval required'}>
              {t.requiredApprovals ? `Policy requires ${t.requiredApprovals} distinct approver signature(s) on digest ${t.digest.slice(0, 12)}…` : 'This amount is below every approval threshold.'}
            </EmptyState> :
            <Table caption="Approval decisions"><thead><tr><Th>Approver</Th><Th>Decision</Th><Th>Version</Th><Th>Signature</Th><Th>Status</Th><Th>Signed</Th></tr></thead>
              <tbody>{t.approvals.map(a => (
                <tr key={a.id}>
                  <Td>{name(a.approverId)}<span className="block font-mono text-[11px] text-slate-400">key {a.publicKeyId}</span></Td>
                  <Td><StatusPill value={a.decision === 'approve' ? 'approved' : 'rejected'} label={titleCase(a.decision)} />{a.reason && <p className="mt-1 text-xs text-slate-500">{a.reason}</p>}</Td>
                  <Td>v{a.version}</Td>
                  <Td>{a.signatureValid ? <Badge tone="success">Ed25519 valid</Badge> : <Badge tone="danger">Invalid</Badge>}<div className="mt-1"><Hash value={a.signature} n={6} label="signature" /></div></Td>
                  <Td><StatusPill value={a.status} label={a.status === 'stale_version' ? 'Superseded' : undefined} /></Td>
                  <Td className="text-xs text-slate-500">{formatDate(a.signedAt)}<span className="block">expires {relativeTime(a.expiresAt)}</span></Td>
                </tr>))}
              </tbody></Table>
          )}
          {tab === 'ledger' && (t.journal.length === 0 ? <EmptyState title="Not posted">Journal lines appear only when the transaction executes.</EmptyState> :
            <Table caption="Double-entry journal lines"><thead><tr><Th>Account</Th><Th>Side</Th><Th className="text-right">Amount</Th><Th>Journal</Th></tr></thead>
              <tbody>{t.journal.map(l => (
                <tr key={l.lineId}><Td className="font-mono text-xs">{l.accountId}</Td><Td><Badge tone={l.side === 'credit' ? 'success' : 'neutral'}>{titleCase(l.side)}</Badge></Td>
                  <Td className="text-right"><Amount value={l.amount} /></Td><Td><Mono>{l.journalId}</Mono></Td></tr>))}
                <tr><Td colSpan={4} className="text-xs text-slate-500">Debits and credits are equal: the entry is balanced.</Td></tr>
              </tbody></Table>)}
          {tab === 'chain' && (
            <ol className="space-y-3 p-5">
              {t.events.map(e => (
                <li key={e.seq} className="rounded-lg border border-slate-200 p-3">
                  <div className="flex flex-wrap items-center justify-between gap-2">
                    <span className="text-sm font-medium text-slate-900">#{e.seq} · {e.type}</span>
                    <span className="text-xs text-slate-500">{formatDate(e.createdAt)}</span>
                  </div>
                  <div className="mt-2 grid grid-cols-1 gap-1 text-xs sm:grid-cols-2">
                    <span className="text-slate-500">prev <Hash value={e.prevHash} /></span>
                    <span className="text-slate-500">hash <Hash value={e.hash} /></span>
                  </div>
                </li>))}
            </ol>
          )}
          {tab === 'related' && (
            <div className="space-y-4 p-5">
              {t.compensations.length === 0 && t.disputes.length === 0 && <p className="text-sm text-slate-500">No refunds, reversals or disputes.</p>}
              {t.compensations.map(c => (
                <a key={c.id} href={`#/transactions/${c.id}`} className="flex items-center justify-between rounded-lg border border-slate-200 p-3 hover:bg-slate-50">
                  <span className="text-sm">{titleCase(c.kind)} <span className="font-mono text-xs text-slate-500">{c.id}</span></span>
                  <span className="flex items-center gap-3"><Amount value={c.amount} /><StatusPill value={c.state} /></span>
                </a>))}
              {t.disputes.map(ds => <DisputeCard key={ds.id} dispute={ds} onChange={d.reload} />)}
            </div>
          )}
        </Card>
      </div>

      <ActionDialogs kind={dialog} txn={t} onClose={() => setDialog(null)} onDone={done} />
    </>
  )
}

function BackLink() {
  return <a href="#/transactions" className="mb-3 inline-flex items-center gap-1 text-sm text-slate-600 hover:text-slate-900"><ArrowLeft className="h-4 w-4" />All transactions</a>
}

const settlementText: Record<string, { tone: 'warning' | 'success' | 'danger' | 'neutral'; label: string; detail: string }> = {
  awaiting_decision: { tone: 'warning', label: 'Awaiting decision', detail: 'Uphold to compensate the customer with a new reversal or refund, or reject to keep the original.' },
  closed_original_stands: { tone: 'neutral', label: 'Rejected — original stands', detail: 'The dispute was rejected; the original transaction is unchanged.' },
  awaiting_compensation: { tone: 'warning', label: 'Upheld — compensation pending', detail: 'The compensating transaction has not executed yet (it may need multi-party approval). No money has moved; the original stays disputed until it does.' },
  settled: { tone: 'success', label: 'Upheld — settled', detail: 'The compensating transaction executed and the money was returned.' },
  compensation_unsuccessful: { tone: 'danger', label: 'Upheld — compensation did not execute', detail: 'The compensating transaction was rejected, expired, cancelled or failed, so no money moved. Decide again: compensate anew or reject the dispute.' },
}

function DisputeCard({ dispute, onChange }: { dispute: TransactionDetail['disputes'][number]; onChange: () => void }) {
  const { can } = useSession()
  const [note, setNote] = useState('')
  const { busy, run } = useAction()
  const settlement = dispute.settlement ?? (dispute.status === 'open' ? 'awaiting_decision' : dispute.status === 'rejected' ? 'closed_original_stands' : 'settled')
  const info = settlementText[settlement]
  const canDecide = can('manage_disputes') && (settlement === 'awaiting_decision' || settlement === 'compensation_unsuccessful')
  const noteOk = note.trim().length >= 5
  const decide = (upheld: boolean) => void run(() => tlx.resolveDispute(dispute.id, upheld, note.trim()), r =>
    !upheld ? 'Dispute rejected; the original stands.'
      : r.settlement === 'settled' ? 'Dispute upheld and settled: compensation executed.'
        : 'Dispute upheld. The compensating transaction is waiting for approval.')
    .then(r => { if (r) { setNote(''); onChange() } })
  return (
    <div className="rounded-lg border border-amber-200 bg-amber-50/50 p-4 text-sm">
      <div className="flex flex-wrap items-center justify-between gap-2">
        <span className="font-medium">Dispute {dispute.id}</span>
        <Badge tone={info.tone} dot>{info.label}</Badge>
      </div>
      <p className="mt-1 text-slate-700">{dispute.reason}</p>
      <p className="mt-2 text-xs text-slate-600">{info.detail}</p>
      {dispute.resolution && <p className="mt-2 text-slate-600">Decision note: {dispute.resolution}</p>}
      {dispute.compensatingTransactionId && (
        <p className="mt-1 text-xs text-slate-600">Compensation{' '}
          <a className="font-mono text-teal-800 hover:underline" href={`#/transactions/${dispute.compensatingTransactionId}`}>{dispute.compensatingTransactionId}</a>
          {dispute.compensationState && <> · <StatusPill value={dispute.compensationState} /></>}
        </p>
      )}
      {canDecide && (
        <div className="mt-3 flex flex-wrap items-center gap-2">
          <Input className="max-w-sm" aria-label="Decision note" placeholder="Decision note (at least 5 characters)" value={note} onChange={e => setNote(e.target.value)} />
          <Button size="sm" busy={busy} disabled={!noteOk} onClick={() => decide(true)}>{settlement === 'compensation_unsuccessful' ? 'Compensate again' : 'Uphold'}</Button>
          <Button size="sm" busy={busy} disabled={!noteOk} onClick={() => decide(false)}>Reject dispute</Button>
        </div>
      )}
    </div>
  )
}

function ActionDialogs({ kind, txn, onClose, onDone }:
  { kind: string | null; txn: TransactionDetail; onClose: () => void; onDone: (m: string) => () => string }) {
  const [text, setText] = useState('')
  const [amount, setAmount] = useState('')
  const { busy, run } = useAction()
  const remaining = txn.amount.minor - txn.refunded.minor
  const meta: Record<string, { title: string; label: string; needsAmount?: boolean; needsText?: boolean; cta: string; action: () => Promise<unknown>; ok: string }> = {
    approve: { title: 'Approve transaction', label: 'Comment (optional)', cta: 'Sign approval', ok: 'Approval signed.', action: () => tlx.approve(txn.id, text) },
    reject: { title: 'Reject transaction', label: 'Rejection reason (required)', needsText: true, cta: 'Reject', ok: 'Rejected.', action: () => tlx.reject(txn.id, text) },
    amend: { title: 'Amend amount', label: 'Memo (optional)', needsAmount: true, cta: 'Save new version', ok: 'Amended — earlier approvals no longer count.', action: () => tlx.amend(txn.id, amount, text || undefined) },
    cancel: { title: 'Cancel transaction', label: 'Reason', cta: 'Cancel transaction', ok: 'Cancelled.', action: () => tlx.cancel(txn.id, text) },
    refund: { title: 'Refund', label: 'Memo', needsAmount: true, cta: 'Submit refund', ok: 'Refund submitted.', action: () => tlx.refund(txn.id, amount, text) },
    reverse: { title: 'Full reversal', label: 'Memo', cta: 'Submit reversal', ok: 'Reversal submitted.', action: () => tlx.reverse(txn.id, text) },
    dispute: { title: 'Open dispute', label: 'What is disputed? (required)', needsText: true, cta: 'Open dispute', ok: 'Dispute opened.', action: () => tlx.dispute(txn.id, text) },
  }
  const m = kind ? meta[kind] : null
  if (!m) return null
  return (
    <Modal open onClose={() => { setText(''); setAmount(''); onClose() }} title={m.title}
      footer={<><Button onClick={onClose}>Back</Button><Button variant={kind === 'reject' || kind === 'cancel' ? 'danger' : 'primary'} busy={busy}
        disabled={(m.needsText && text.trim().length < 3) || (m.needsAmount && !!amountError(amount, txn.amount.currency))}
        onClick={() => void run(m.action, () => onDone(m.ok)()).then(r => { if (r !== undefined) { setText(''); setAmount('') } })}>{m.cta}</Button></>}>
      <div className="space-y-4">
        {kind === 'approve' && <Notice tone="info">Your server-side Ed25519 key signs digest <Mono>{txn.digest.slice(0, 16)}…</Mono> of version {txn.version}. If the transaction is later amended, this signature stops counting.</Notice>}
        {kind === 'reverse' && <Notice tone="warning">A reversal is a NEW transaction mirroring every leg of {txn.id} for the full amount. The original record is not modified.</Notice>}
        {kind === 'refund' && <Notice tone="info">Refundable remainder: <Amount minor={remaining} currency={txn.amount.currency} /></Notice>}
        {m.needsAmount && <Field label={`Amount (${txn.amount.currency})`} error={amount ? amountError(amount, txn.amount.currency) : null}>
          <Input inputMode="decimal" value={amount} onChange={e => setAmount(e.target.value)} /></Field>}
        <Field label={m.label}><Textarea value={text} onChange={e => setText(e.target.value)} /></Field>
      </div>
    </Modal>
  )
}
