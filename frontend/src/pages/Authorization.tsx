import { useEffect, useState } from 'react'
import { CheckCircle2, Clock, ShieldCheck, UserPlus } from 'lucide-react'
import { Amount, Badge, Button, Card, EmptyState, ErrorBanner, Field, Hash, Input, Modal, Notice, PageHeader, Select, Skeleton,
  StatusPill, Table, Tabs, Td, Th, Textarea } from '../components/ui.tsx'
import { tlx } from '../lib/client.ts'
import { formatDate, formatDuration, titleCase } from '../lib/format.ts'
import { useAction, useAsync, useSession, type AsyncState } from '../lib/hooks.tsx'
import type { PendingApproval, Policy } from '../lib/types.ts'
import { useDirectory } from './Transactions.tsx'

export default function Authorization() {
  const { can } = useSession()
  const [tab, setTab] = useState<'queue' | 'history' | 'policy' | 'users'>('queue')
  const pending = useAsync(() => tlx.pendingApprovals(), [tab])
  const tabs: { id: typeof tab; label: string; count?: number }[] = [
    { id: 'queue', label: 'Pending queue', count: pending.data?.length },
    { id: 'history', label: 'Decision history' },
    { id: 'policy', label: 'Approval policy' },
  ]
  if (can('manage_users')) tabs.push({ id: 'users', label: 'Users & roles' })
  return (
    <>
      <PageHeader title="Authorization center"
        description="Maker–checker control: operators create, approvers sign, operators execute. Each signature covers the exact transaction digest, so editing a transaction voids earlier approvals." />
      <Tabs value={tab} onChange={setTab} items={tabs} />
      {tab === 'queue' && <Queue state={pending} />}
      {tab === 'history' && <History />}
      {tab === 'policy' && <PolicyEditor />}
      {tab === 'users' && <Users />}
    </>
  )
}

function Queue({ state }: { state: AsyncState<PendingApproval[]> }) {
  const name = useDirectory()
  const [decision, setDecision] = useState<{ t: PendingApproval; approve: boolean } | null>(null)
  const [reason, setReason] = useState('')
  const { busy, run } = useAction()
  if (!state.data) return state.error ? <ErrorBanner message={state.error} onRetry={state.reload} /> : <Card><Skeleton /></Card>
  if (!state.data.length) return <Card><EmptyState icon={<CheckCircle2 className="h-5 w-5" />} title="Nothing waiting for approval">Transactions above the policy thresholds will appear here.</EmptyState></Card>
  return (
    <>
      <div className="grid grid-cols-1 gap-4 xl:grid-cols-2">
        {state.data.map(t => (
          <Card key={t.id} title={<a href={`#/transactions/${t.id}`} className="hover:underline">{t.description}</a>}
            subtitle={`${t.id} · v${t.version} · by ${name(t.createdBy)} · waiting ${formatDuration(t.ageMs)}`}
            actions={<Amount value={t.amount} className="text-lg font-semibold text-slate-900" />}>
            <div className="mb-3 flex items-center gap-3">
              <div className="flex gap-1" aria-label={`${t.validApprovals} of ${t.requiredApprovals} approvals`}>
                {Array.from({ length: t.requiredApprovals }, (_, i) => (
                  <span key={i} className={`h-2 w-8 rounded-full ${i < t.validApprovals ? 'bg-emerald-500' : 'bg-slate-200'}`} />
                ))}
              </div>
              <span className="text-sm text-slate-600">{t.validApprovals} of {t.requiredApprovals} signatures</span>
            </div>
            {t.approvals.length > 0 && (
              <ul className="mb-3 space-y-1 text-sm">
                {t.approvals.map(a => (
                  <li key={a.id} className="flex items-center justify-between gap-2">
                    <span>{name(a.approverId)} <span className="text-slate-400">· v{a.version}</span></span>
                    <StatusPill value={a.status === 'valid' ? (a.decision === 'approve' ? 'approved' : 'rejected') : a.status}
                      label={a.status === 'stale_version' ? 'Superseded by amendment' : undefined} />
                  </li>
                ))}
              </ul>
            )}
            <p className="mb-3 text-xs text-slate-500">Digest <Hash value={t.digest} /></p>
            {t.canDecide ? (
              <div className="flex gap-2">
                <Button variant="success" onClick={() => { setReason(''); setDecision({ t, approve: true }) }}>Approve</Button>
                <Button variant="danger" onClick={() => { setReason(''); setDecision({ t, approve: false }) }}>Reject</Button>
              </div>
            ) : <p className="text-xs text-slate-500">{t.decidedByMe ? 'You have already signed this version.' : 'You created this or lack the approver role (separation of duties).'}</p>}
          </Card>
        ))}
      </div>
      {decision && (
        <Modal open onClose={() => setDecision(null)} title={decision.approve ? 'Sign approval' : 'Reject transaction'}
          footer={<><Button onClick={() => setDecision(null)}>Cancel</Button>
            <Button variant={decision.approve ? 'success' : 'danger'} busy={busy} disabled={!decision.approve && reason.trim().length < 3}
              onClick={() => void run(() => decision.approve ? tlx.approve(decision.t.id, reason) : tlx.reject(decision.t.id, reason),
                r => r.state === 'approved' ? 'Quorum reached — ready for execution.' : r.state === 'rejected' ? 'Rejected.' : 'Signature recorded.')
                .then(r => { if (r) { setDecision(null); state.reload() } })}>
              {decision.approve ? 'Sign with my key' : 'Reject'}</Button></>}>
          <div className="space-y-4">
            <Notice tone="info">Signing message binds transaction <b>{decision.t.id}</b>, version {decision.t.version}, digest {decision.t.digest.slice(0, 16)}…, your user id, decision, timestamps and the hash of your comment.</Notice>
            <Field label={decision.approve ? 'Comment (optional)' : 'Reason (required)'}><Textarea value={reason} onChange={e => setReason(e.target.value)} /></Field>
          </div>
        </Modal>
      )}
    </>
  )
}

function History() {
  const name = useDirectory()
  const h = useAsync(() => tlx.approvalHistory(1), [])
  if (!h.data) return h.error ? <ErrorBanner message={h.error} onRetry={h.reload} /> : <Card><Skeleton /></Card>
  return (
    <Card padded={false}>
      {h.data.items.length === 0 ? <EmptyState icon={<Clock className="h-5 w-5" />} title="No decisions recorded yet" /> :
        <Table caption="Approval decisions"><thead><tr><Th>When</Th><Th>Transaction</Th><Th>Approver</Th><Th>Decision</Th><Th>Signature</Th></tr></thead>
          <tbody>{h.data.items.map(a => (
            <tr key={a.id}>
              <Td className="text-xs text-slate-500">{formatDate(a.signedAt)}</Td>
              <Td><a className="font-mono text-xs text-teal-800 hover:underline" href={`#/transactions/${a.transactionId}`}>{a.transactionId}</a> <span className="text-xs text-slate-400">v{a.version}</span></Td>
              <Td>{name(a.approverId)}</Td>
              <Td><StatusPill value={a.decision === 'approve' ? 'approved' : 'rejected'} label={titleCase(a.decision)} />{a.reason && <p className="text-xs text-slate-500">{a.reason}</p>}</Td>
              <Td>{a.signatureValid ? <Badge tone="success">valid</Badge> : <Badge tone="danger">invalid</Badge>} <span className="font-mono text-[11px] text-slate-400">key {a.publicKeyId}</span></Td>
            </tr>))}
          </tbody></Table>}
    </Card>
  )
}

function PolicyEditor() {
  const { can } = useSession()
  const p = useAsync(() => tlx.policy(), [])
  const [draft, setDraft] = useState<Policy | null>(null)
  const { busy, run } = useAction()
  useEffect(() => { if (p.data) setDraft(p.data) }, [p.data])
  if (!draft) return p.error ? <ErrorBanner message={p.error} /> : <Card><Skeleton /></Card>
  const editable = can('manage_policy')
  const save = () => void run(() => tlx.updatePolicy({
    rules: draft.rules.map(r => ({ currency: r.currency, minAmount: r.minAmount.decimal, requiredApprovals: r.requiredApprovals })),
    approvalValidityHours: draft.approvalValidityHours, pendingExpiryHours: draft.pendingExpiryHours,
  }), 'Policy saved and recorded in the hash chain.').then(p.reload)
  return (
    <Card title="Thresholds" subtitle="Amounts at or above a threshold need that many distinct approver signatures (the highest matching rule wins)."
      actions={editable && <><Button onClick={() => setDraft({ ...draft, rules: [...draft.rules, { currency: 'INR', minAmount: { minor: 0, currency: 'INR', decimal: '100000.00', display: '' }, requiredApprovals: 2 }] })}>Add rule</Button>
        <Button variant="primary" busy={busy} onClick={save}>Save policy</Button></>}>
      {!editable && <div className="mb-4"><Notice>Read-only: only administrators can change the policy.</Notice></div>}
      <Table caption="Approval rules"><thead><tr><Th>Currency</Th><Th>Minimum amount</Th><Th>Required approvals</Th><Th /></tr></thead>
        <tbody>{draft.rules.map((r, i) => (
          <tr key={i}>
            <Td><Select disabled={!editable} value={r.currency} aria-label="Currency"
              onChange={e => setDraft({ ...draft, rules: draft.rules.map((x, j) => j === i ? { ...x, currency: e.target.value } : x) })}>
              {['INR', 'USD', 'EUR', 'GBP', 'JPY', 'KWD'].map(c => <option key={c}>{c}</option>)}</Select></Td>
            <Td><Input disabled={!editable} value={r.minAmount.decimal} aria-label="Minimum amount"
              onChange={e => setDraft({ ...draft, rules: draft.rules.map((x, j) => j === i ? { ...x, minAmount: { ...x.minAmount, decimal: e.target.value } } : x) })} /></Td>
            <Td><Input disabled={!editable} type="number" min={1} max={5} value={r.requiredApprovals} aria-label="Required approvals"
              onChange={e => setDraft({ ...draft, rules: draft.rules.map((x, j) => j === i ? { ...x, requiredApprovals: Number(e.target.value) } : x) })} /></Td>
            <Td>{editable && <Button size="sm" variant="ghost" onClick={() => setDraft({ ...draft, rules: draft.rules.filter((_, j) => j !== i) })}>Remove</Button>}</Td>
          </tr>))}
        </tbody></Table>
      <div className="mt-5 grid max-w-xl grid-cols-2 gap-4">
        <Field label="Approval validity (hours)" hint="Signatures older than this cannot authorise execution.">
          <Input disabled={!editable} type="number" value={draft.approvalValidityHours} onChange={e => setDraft({ ...draft, approvalValidityHours: Number(e.target.value) })} /></Field>
        <Field label="Pending expiry (hours)" hint="Unapproved transactions expire after this.">
          <Input disabled={!editable} type="number" value={draft.pendingExpiryHours} onChange={e => setDraft({ ...draft, pendingExpiryHours: Number(e.target.value) })} /></Field>
      </div>
    </Card>
  )
}

function Users() {
  const users = useAsync(() => tlx.directory(), [])
  const [form, setForm] = useState<{ username: string; displayName: string; role: string; password: string } | null>(null)
  const { busy, run } = useAction()
  return (
    <Card title="Users" subtitle="Each user has an Ed25519 signing key sealed under their password." padded={false}
      actions={<Button icon={<UserPlus className="h-4 w-4" />} onClick={() => setForm({ username: '', displayName: '', role: 'operator', password: '' })}>Add user</Button>}>
      {!users.data ? <div className="p-5"><Skeleton /></div> :
        <Table caption="Users"><thead><tr><Th>User</Th><Th>Roles</Th><Th>Signing key</Th><Th>Status</Th><Th /></tr></thead>
          <tbody>{users.data.map(u => (
            <tr key={u.id}>
              <Td><span className="font-medium">{u.displayName}</span><span className="block text-xs text-slate-500">{u.username}</span></Td>
              <Td>{u.roles.map(r => <Badge key={r} tone="accent">{r}</Badge>)}</Td>
              <Td><span className="font-mono text-xs text-slate-500"><ShieldCheck className="mr-1 inline h-3 w-3" />{u.signingKeyId}</span></Td>
              <Td><StatusPill value={u.active ? 'active' : 'suspended'} label={u.active ? 'Active' : 'Disabled'} /></Td>
              <Td><Button size="sm" busy={busy} onClick={() => void run(() => tlx.setUserActive(u.id, !u.active), u.active ? 'User disabled.' : 'User enabled.').then(users.reload)}>{u.active ? 'Disable' : 'Enable'}</Button></Td>
            </tr>))}</tbody></Table>}
      {form && (
        <Modal open onClose={() => setForm(null)} title="Add user"
          footer={<><Button onClick={() => setForm(null)}>Cancel</Button><Button variant="primary" busy={busy}
            onClick={() => void run(() => tlx.createUser({ username: form.username, displayName: form.displayName, roles: [form.role], password: form.password }), 'User created.')
              .then(r => { if (r) { setForm(null); users.reload() } })}>Create</Button></>}>
          <div className="space-y-4">
            <Field label="Username"><Input value={form.username} onChange={e => setForm({ ...form, username: e.target.value })} /></Field>
            <Field label="Display name"><Input value={form.displayName} onChange={e => setForm({ ...form, displayName: e.target.value })} /></Field>
            <Field label="Role"><Select value={form.role} onChange={e => setForm({ ...form, role: e.target.value })}>
              {['operator', 'approver', 'auditor', 'admin'].map(r => <option key={r}>{r}</option>)}</Select></Field>
            <Field label="Initial password" hint="At least 10 characters. Share it out-of-band."><Input type="password" value={form.password} onChange={e => setForm({ ...form, password: e.target.value })} /></Field>
          </div>
        </Modal>
      )}
    </Card>
  )
}
