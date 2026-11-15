import { useEffect, useState } from 'react'
import { ArrowLeft, CheckCircle2, Plus, Search, Snowflake, Wallet, XCircle } from 'lucide-react'
import { Amount, Badge, Button, Card, EmptyState, ErrorBanner, Field, Input, KV, Modal, Notice, PageHeader, Pager, Select,
  Skeleton, StatusPill, Table, Td, Th } from '../components/ui.tsx'
import { tlx } from '../lib/client.ts'
import { formatDate, relativeTime, titleCase } from '../lib/format.ts'
import { go, useAction, useAsync, useSession } from '../lib/hooks.tsx'

export default function Accounts({ selectedId }: { selectedId?: string }) {
  return selectedId ? <AccountView id={selectedId} /> : <AccountList />
}

function AccountList() {
  const { can } = useSession()
  const [kind, setKind] = useState('customer')
  const [status, setStatus] = useState('')
  const [text, setText] = useState('')
  const [q, setQ] = useState('')
  const [page, setPage] = useState(1)
  const [open, setOpen] = useState(false)
  // Debounced search: names are decrypted server-side, so avoid a request per keystroke.
  useEffect(() => { const t = setTimeout(() => { setQ(text.trim()); setPage(1) }, 300); return () => clearTimeout(t) }, [text])
  const list = useAsync(() => tlx.accounts(page, kind, status, q), [page, kind, status, q])
  const filtered = !!(q || status)
  return (
    <>
      <PageHeader title="Accounts" description="Balances are only ever changed by balanced double-entry journals. External accounts represent money entering or leaving the system, so every currency sums to zero."
        actions={can('open_account') && <Button variant="primary" icon={<Plus className="h-4 w-4" />} onClick={() => setOpen(true)}>Open account</Button>} />
      <Card padded={false}>
        <div className="flex flex-wrap gap-3 border-b border-slate-100 p-4">
          <div className="relative w-full max-w-xs">
            <Search className="pointer-events-none absolute left-2.5 top-2.5 h-4 w-4 text-slate-400" aria-hidden />
            <Input aria-label="Search accounts by holder or ID" placeholder="Search holder or account ID…" className="pl-8"
              value={text} onChange={e => setText(e.target.value)} maxLength={100} />
          </div>
          <Select aria-label="Account kind" className="max-w-[13rem]" value={kind} onChange={e => { setKind(e.target.value); setPage(1) }}>
            <option value="customer">Customer accounts</option>
            <option value="internal">Internal and envelope holds</option>
            <option value="external">External (system)</option>
            <option value="">All kinds</option>
          </Select>
          <Select aria-label="Account status" className="max-w-[10rem]" value={status} onChange={e => { setStatus(e.target.value); setPage(1) }}>
            <option value="">Any status</option>
            <option value="active">Active</option>
            <option value="frozen">Frozen</option>
            <option value="closed">Closed</option>
          </Select>
        </div>
        <ErrorBanner message={list.error} onRetry={list.reload} />
        {!list.data ? <div className="p-5"><Skeleton rows={6} /></div> : list.data.items.length === 0
          ? (filtered
            ? <EmptyState icon={<Search className="h-5 w-5" />} title="No matching accounts">Try a different name, ID or status.</EmptyState>
            : <EmptyState icon={<Wallet className="h-5 w-5" />} title="No accounts yet">Open an account to start recording transactions.</EmptyState>)
          : <>
            <Table caption="Accounts">
              <thead><tr><Th>Account</Th><Th>Kind</Th><Th>Status</Th><Th>Limits</Th><Th className="text-right">Balance</Th></tr></thead>
              <tbody>
                {list.data.items.map(a => (
                  <tr key={a.id} className="cursor-pointer hover:bg-slate-50" onClick={() => go(`/accounts/${a.id}`)}>
                    <Td><a href={`#/accounts/${a.id}`} onClick={e => e.stopPropagation()} className="font-medium text-slate-900 hover:text-teal-800 hover:underline">{a.holderName}</a><span className="block font-mono text-xs text-slate-500">{a.id}</span></Td>
                    <Td><Badge>{titleCase(a.kind)}</Badge></Td>
                    <Td><StatusPill value={a.status} /></Td>
                    <Td className="text-xs text-slate-500">{a.perTransactionLimit ? `${a.perTransactionLimit.display}/txn` : '—'}{a.dailyDebitLimit ? ` · ${a.dailyDebitLimit.display}/day` : ''}</Td>
                    <Td className="text-right font-medium"><Amount value={a.balance} /></Td>
                  </tr>
                ))}
              </tbody>
            </Table>
            <Pager page={list.data.page} totalPages={list.data.totalPages} onPage={setPage} />
          </>}
      </Card>
      <OpenAccountModal open={open} onClose={() => setOpen(false)} onDone={id => { setOpen(false); go(`/accounts/${id}`) }} />
    </>
  )
}

function OpenAccountModal({ open, onClose, onDone }: { open: boolean; onClose: () => void; onDone: (id: string) => void }) {
  const [name, setName] = useState('')
  const [currency, setCurrency] = useState('INR')
  const { busy, run } = useAction()
  return (
    <Modal open={open} onClose={onClose} title="Open account"
      footer={<><Button onClick={onClose}>Cancel</Button><Button variant="primary" busy={busy} disabled={!name.trim()}
        onClick={() => void run(() => tlx.openAccount(name.trim(), currency), a => `Account ${a.id} opened.`).then(a => a && onDone(a.id))}>Open</Button></>}>
      <div className="space-y-4">
        <Field label="Account holder" hint="Stored encrypted (AES-256-GCM); the hash chain records only its SHA-256.">
          <Input value={name} onChange={e => setName(e.target.value)} maxLength={200} />
        </Field>
        <Field label="Currency" hint="Precision follows ISO 4217 (JPY has no decimals, KWD has three).">
          <Select value={currency} onChange={e => setCurrency(e.target.value)}>
            {['INR', 'USD', 'EUR', 'GBP', 'JPY', 'KWD'].map(c => <option key={c}>{c}</option>)}
          </Select>
        </Field>
      </div>
    </Modal>
  )
}

function AccountView({ id }: { id: string }) {
  const { can } = useSession()
  const [page, setPage] = useState(1)
  const d = useAsync(() => tlx.account(id, page), [id, page])
  const [limits, setLimits] = useState<{ per: string; daily: string } | null>(null)
  const [confirm, setConfirm] = useState<'freeze' | 'close' | null>(null)
  const { busy, run } = useAction()
  if (!d.data) return d.error ? <ErrorBanner message={d.error} onRetry={d.reload} /> : <Card><Skeleton rows={8} /></Card>
  const a = d.data
  const action = (act: 'freeze' | 'unfreeze' | 'close') => void run(() => tlx.accountStatus(a.id, act), { freeze: 'Account frozen — debits are blocked.', unfreeze: 'Account unfrozen — debits allowed again.', close: 'Account closed.' }[act])
    .then(r => { setConfirm(null); if (r) d.reload() })
  const isHold = a.kind === 'internal' && a.id.startsWith('HLD-')
  return (
    <>
      <a href="#/accounts" className="mb-3 inline-flex items-center gap-1 text-sm text-slate-600 hover:text-slate-900"><ArrowLeft className="h-4 w-4" />All accounts</a>
      <PageHeader title={a.holderName} description={`${a.id} · ${titleCase(a.kind)} account · opened ${formatDate(a.createdAt)}`}
        actions={can('manage_accounts') && a.kind === 'customer' && <>
          {a.status === 'active' && <Button icon={<Snowflake className="h-4 w-4" />} busy={busy} onClick={() => setConfirm('freeze')}>Freeze</Button>}
          {a.status === 'frozen' && <Button busy={busy} onClick={() => action('unfreeze')}>Unfreeze</Button>}
          <Button onClick={() => setLimits({ per: a.perTransactionLimit?.decimal ?? '', daily: a.dailyDebitLimit?.decimal ?? '' })}>Limits</Button>
          {a.status !== 'closed' && <Button variant="danger" busy={busy} onClick={() => setConfirm('close')}>Close</Button>}
        </>} />
      {isHold && <div className="mb-5"><Notice tone="info">Envelope hold account: it holds funds reserved for an offline device. Only envelope funding,
        envelope-covered offline spends and envelope release move money here; it cannot be used, frozen or closed directly.</Notice></div>}
      {a.kind === 'external' && <div className="mb-5"><Notice tone="info">External system account: money entering or leaving the ledger in {a.currency}. Its balance is the
        negative of everything held inside, so each currency sums to zero.</Notice></div>}
      <div className="grid grid-cols-1 gap-5 lg:grid-cols-3">
        <Card title="Balance">
          <Amount value={a.balance} className="text-3xl font-semibold text-slate-900" />
          <div className="mt-4 flex items-center gap-2 text-sm">
            {a.reconciled ? <><CheckCircle2 className="h-4 w-4 text-emerald-600" /><span className="text-emerald-800">Reconciled with journal</span></>
              : <><XCircle className="h-4 w-4 text-rose-600" /><span className="text-rose-800">Mismatch: journal implies <Amount value={a.journalBalance} /></span></>}
          </div>
          <div className="mt-5"><KV items={[
            ['Status', <StatusPill value={a.status} />],
            ['Currency', a.currency],
            ['Per-transaction limit', a.perTransactionLimit?.display ?? 'None'],
            ['Daily debit limit', a.dailyDebitLimit?.display ?? 'None'],
          ]} /></div>
          {a.status === 'frozen' && <div className="mt-4"><Notice tone="warning">Frozen: incoming credits are accepted, debits are blocked.</Notice></div>}
        </Card>
        <Card title="Journal lines" subtitle="Every movement, newest first" className="lg:col-span-2" padded={false}>
          {a.lines.items.length === 0 ? <EmptyState title="No movements yet" /> : <>
            <Table caption="Journal lines"><thead><tr><Th>When</Th><Th>Transaction</Th><Th>Side</Th><Th className="text-right">Amount</Th></tr></thead>
              <tbody>{a.lines.items.map(l => (
                <tr key={l.lineId}><Td className="text-xs text-slate-500">{relativeTime(l.createdAt)}</Td>
                  <Td><a className="font-mono text-xs text-teal-800 hover:underline" href={`#/transactions/${l.transactionId}`}>{l.transactionId}</a></Td>
                  <Td><Badge tone={l.side === 'credit' ? 'success' : 'neutral'}>{titleCase(l.side)}</Badge></Td>
                  <Td className="text-right"><Amount value={l.amount} signed={l.side} /></Td></tr>))}
              </tbody></Table>
            <Pager page={a.lines.page} totalPages={a.lines.totalPages} onPage={setPage} />
          </>}
        </Card>
      </div>
      <Modal open={!!confirm} onClose={() => setConfirm(null)} title={confirm === 'close' ? 'Close this account?' : 'Freeze this account?'}
        footer={<><Button onClick={() => setConfirm(null)}>Cancel</Button>
          <Button variant={confirm === 'close' ? 'danger' : 'primary'} busy={busy} onClick={() => confirm && action(confirm)}>
            {confirm === 'close' ? 'Close account' : 'Freeze account'}</Button></>}>
        {confirm === 'close'
          ? <p className="text-sm text-slate-700">Closing <strong>{a.holderName}</strong> ({a.id}) is permanent: a closed account can never be reopened or receive funds.
            Only accounts with a zero balance can be closed. The action is recorded in the hash chain.</p>
          : <p className="text-sm text-slate-700">While <strong>{a.holderName}</strong> is frozen, debits and outgoing transfers fail; incoming credits are still accepted.
            You can unfreeze it at any time. The action is recorded in the hash chain.</p>}
      </Modal>
      {limits && (
        <Modal open onClose={() => setLimits(null)} title="Transaction limits"
          footer={<><Button onClick={() => setLimits(null)}>Cancel</Button><Button variant="primary" busy={busy}
            onClick={() => void run(() => tlx.accountLimits(a.id, limits.per, limits.daily), 'Limits updated.').then(r => { if (r) { setLimits(null); d.reload() } })}>Save</Button></>}>
          <div className="space-y-4">
            <Field label={`Per transaction (${a.currency})`} hint="Leave empty for no limit."><Input value={limits.per} onChange={e => setLimits({ ...limits, per: e.target.value })} /></Field>
            <Field label={`Daily debit total (${a.currency})`} hint="Counts executed debits and transfers since 00:00 UTC."><Input value={limits.daily} onChange={e => setLimits({ ...limits, daily: e.target.value })} /></Field>
          </div>
        </Modal>
      )}
    </>
  )
}
