import { useState, type ReactNode } from 'react'
import { ArrowLeft, CloudOff, Plus, RadioTower, RefreshCw, ShieldAlert, Wifi, WifiOff } from 'lucide-react'
import { Amount, Badge, Button, Card, EmptyState, ErrorBanner, Field, Hash, Input, KV, Modal, Notice, PageHeader, Select,
  Skeleton, StatusPill, Table, Tabs, Td, Th, Textarea } from '../components/ui.tsx'
import { tlx } from '../lib/client.ts'
import { formatDate, relativeTime, titleCase } from '../lib/format.ts'
import { go, useAction, useAsync, useSession, type AsyncState } from '../lib/hooks.tsx'
import type { Conflict } from '../lib/types.ts'

export default function SyncCenter({ selectedId }: { selectedId?: string }) {
  return selectedId ? <DeviceView id={selectedId} /> : <Overview />
}

function Overview() {
  const { can } = useSession()
  // Approvers resolve conflicts but do not manage devices: they see only the conflicts tab.
  const manages = can('manage_devices')
  const devices = useAsync(() => manages ? tlx.devices() : Promise.resolve([]), [manages])
  const conflicts = useAsync(() => tlx.conflicts(''), [])
  const [name, setName] = useState('')
  const [tab, setTab] = useState<'devices' | 'conflicts'>(manages ? 'devices' : 'conflicts')
  const { busy, run } = useAction()
  const open = conflicts.data?.items.filter(c => c.status === 'open') ?? []
  return (
    <>
      <PageHeader title="Synchronization center"
        description="Field devices keep their own signed, hash-linked logs while offline. On reconnection the server merges them, issues signed finality receipts, and holds genuine conflicts for a human decision."
        actions={manages && <div className="flex gap-2">
          <Input aria-label="New device name" placeholder="Device name" value={name} onChange={e => setName(e.target.value)} className="w-52" />
          <Button variant="primary" icon={<Plus className="h-4 w-4" />} busy={busy} disabled={!name.trim()}
            onClick={() => void run(() => tlx.provisionDevice(name.trim()), d => `Device ${d.id} registered with its own Ed25519 key.`).then(() => { setName(''); devices.reload() })}>Register device</Button>
        </div>} />
      <Notice tone="neutral">Devices are simulated in-process (each with its own SQLite file and key) so the protocol can be demonstrated on one machine; the server-side merge logic is the same a physical device would use.</Notice>
      <div className="mt-5"><Tabs value={tab} onChange={setTab} items={[
        ...(manages ? [{ id: 'devices' as const, label: 'Devices', count: devices.data?.length }] : []),
        { id: 'conflicts' as const, label: 'Conflicts', count: open.length }]} /></div>
      <ErrorBanner message={devices.error || conflicts.error} onRetry={() => { devices.reload(); conflicts.reload() }} />
      {tab === 'devices' && (!devices.data ? (devices.error ? null : <Card><Skeleton /></Card>) : devices.data.length === 0
        ? <Card><EmptyState icon={<RadioTower className="h-5 w-5" />} title="No devices registered">Register a device to record offline transactions.</EmptyState></Card>
        : <div className="grid grid-cols-1 gap-4 md:grid-cols-2 xl:grid-cols-3">
          {devices.data.map(d => (
            <button key={d.id} onClick={() => go(`/sync/${d.id}`)} className="rounded-xl border border-slate-200 bg-white p-4 text-left hover:border-teal-300 hover:shadow-sm">
              <div className="flex items-center justify-between">
                <span className="flex items-center gap-2 font-medium text-slate-900">{d.status === 'online' ? <Wifi className="h-4 w-4 text-emerald-600" /> : d.status === 'suspended' ? <ShieldAlert className="h-4 w-4 text-rose-600" /> : <WifiOff className="h-4 w-4 text-slate-400" />}{d.name}</span>
                <StatusPill value={d.status} />
              </div>
              <p className="mt-1 font-mono text-xs text-slate-500">{d.id}</p>
              <div className="mt-3 grid grid-cols-3 gap-2 text-center text-xs">
                <div className="rounded-md bg-slate-50 p-2"><p className="text-slate-500">Local log</p><p className="text-base font-semibold tabular-nums">{d.localHeadSeq ?? 0}</p></div>
                <div className="rounded-md bg-slate-50 p-2"><p className="text-slate-500">Unsynced</p><p className={`text-base font-semibold tabular-nums ${d.unsynced ? 'text-amber-700' : ''}`}>{d.unsynced ?? 0}</p></div>
                <div className="rounded-md bg-slate-50 p-2"><p className="text-slate-500">Merged</p><p className="text-base font-semibold tabular-nums">{d.lastAppliedSeq}</p></div>
              </div>
              <p className="mt-3 text-xs text-slate-500">Last sync {d.lastSyncAtMs ? relativeTime(d.lastSyncAtMs) : 'never'}</p>
            </button>
          ))}
        </div>)}
      {tab === 'conflicts' && <ConflictList state={conflicts} onChange={() => { conflicts.reload(); devices.reload() }} />}
    </>
  )
}

function ConflictList({ state, onChange }: { state: AsyncState<{ items: Conflict[] }>; onChange: () => void }) {
  const [active, setActive] = useState<Conflict | null>(null)
  const { can } = useSession()
  const { busy, run } = useAction()
  // Deciding conflicts and reinstating a suspended device need resolve_conflicts
  // (approver, admin); operators who run the devices can only see them.
  const decides = can('resolve_conflicts')
  if (!state.data) return state.error ? null : <Card><Skeleton /></Card>
  if (!state.data.items.length) return <Card><EmptyState title="No conflicts">Conflicting offline histories will appear here for an explicit decision.</EmptyState></Card>
  return (
    <>
      <Card padded={false}>
        <Table caption="Synchronization conflicts"><thead><tr><Th>Conflict</Th><Th>Type</Th><Th>Description</Th><Th>Status</Th><Th /></tr></thead>
          <tbody>{state.data.items.map(c => (
            <tr key={c.id}>
              <Td><span className="font-mono text-xs">{c.id}</span><span className="block text-xs text-slate-500">{relativeTime(c.createdAtMs)}</span></Td>
              <Td><Badge tone="danger">{titleCase(c.type)}</Badge></Td>
              <Td className="max-w-xl text-sm">{c.description}{c.resolution && <p className="mt-1 text-xs text-slate-500">Resolution: {c.resolution}</p>}</Td>
              <Td><StatusPill value={c.status} /></Td>
              <Td className="whitespace-nowrap">
                {c.status === 'open' && (decides
                  ? <Button size="sm" onClick={() => setActive(c)}>Resolve</Button>
                  : <span className="text-xs text-slate-500">Awaiting an approver</span>)}
                {c.status === 'resolved' && c.type === 'equivocation' && decides && c.deviceIds.map(dev => (
                  <Button key={dev} size="sm" busy={busy}
                    onClick={() => void run(() => tlx.reinstate(dev), r => `Device ${r.id} reinstated (offline). It can sync again.`).then(r => { if (r) onChange() })}>
                    Reinstate {dev}</Button>))}
              </Td>
            </tr>))}</tbody></Table>
      </Card>
      {active && <ResolveConflict conflict={active} onClose={() => setActive(null)} onDone={() => { setActive(null); onChange() }} />}
    </>
  )
}

function ResolveConflict({ conflict, onClose, onDone }: { conflict: Conflict; onClose: () => void; onDone: () => void }) {
  const { can } = useSession()
  const [note, setNote] = useState('')
  const [decisions, setDecisions] = useState<Record<string, 'accept' | 'reject'>>({})
  const { busy, run } = useAction()
  const held = conflict.type === 'equivocation' ? [] : conflict.eventIds.slice(0, 1)
  return (
    <Modal open wide onClose={onClose} title={`Resolve ${titleCase(conflict.type)} conflict`}
      footer={<><Button onClick={onClose}>Cancel</Button><Button variant="primary" busy={busy} disabled={!can('resolve_conflicts') || note.trim().length < 5}
        onClick={() => void run(() => tlx.resolveConflict(conflict.id, decisions, note), 'Decision recorded in the hash chain.').then(r => r && onDone())}>Record decision</Button></>}>
      <div className="space-y-4">
        <p className="text-sm text-slate-700">{conflict.description}</p>
        {conflict.type === 'equivocation'
          ? <Notice tone="danger">The evidence contains two valid device signatures over different events with the same sequence number. Acknowledge the incident here; the device stays suspended until an administrator reinstates it.</Notice>
          : held.map(eventId => (
            <div key={eventId} className="rounded-lg border border-slate-200 p-3">
              <p className="text-sm">Held offline event <span className="font-mono text-xs">{eventId}</span></p>
              {conflict.eventIds.length > 1 && <p className="mt-1 text-xs text-slate-500">Concurrent with already-merged: {conflict.eventIds.slice(1).join(', ')}</p>}
              <div className="mt-2 flex gap-2">
                {(['accept', 'reject'] as const).map(choice => (
                  <Button key={choice} size="sm" variant={decisions[eventId] === choice ? (choice === 'accept' ? 'success' : 'danger') : 'secondary'}
                    onClick={() => setDecisions(d => ({ ...d, [eventId]: choice }))}>{titleCase(choice)}</Button>
                ))}
              </div>
              <p className="mt-2 text-xs text-slate-500">Accept submits it as a normal transaction (it can still fail or need approval). Reject records it as declined.</p>
            </div>
          ))}
        <Field label="Decision note (recorded)"><Textarea value={note} onChange={e => setNote(e.target.value)} /></Field>
      </div>
    </Modal>
  )
}

// Device pages need manage_devices (operators, admins). Approvers reach this
// centre only for conflicts, so explain instead of letting the request fail.
function DeviceView({ id }: { id: string }) {
  const { can } = useSession()
  if (!can('manage_devices')) {
    return (
      <Card>
        <EmptyState icon={<RadioTower className="h-5 w-5" />} title="Device details are for operators and admins">
          Your role decides synchronization conflicts and can reinstate a suspended device from the{' '}
          <a className="font-medium text-teal-800 hover:underline" href="#/sync">Conflicts tab</a>.
        </EmptyState>
      </Card>
    )
  }
  return <DeviceDetail id={id} />
}

function DeviceDetail({ id }: { id: string }) {
  const d = useAsync(() => tlx.device(id), [id])
  const accounts = useAsync(() => tlx.accounts(1, 'customer'), [])
  const [tab, setTab] = useState<'local' | 'server' | 'sessions'>('local')
  const [spend, setSpend] = useState({ amount: '', source: '', destination: '' })
  const [envelope, setEnvelope] = useState({ account: '', amount: '' })
  const [syncOpts, setSyncOpts] = useState({ interrupt: '', drop: false })
  const [forge, setForge] = useState(false)
  const { can } = useSession()
  const health = useAsync(() => tlx.health(), [])
  const canForge = can('run_forensics') && !!health.data?.deviceAttackSimulation
  const decides = can('resolve_conflicts')
  const { busy, run } = useAction()
  if (!d.data) return d.error ? <ErrorBanner message={d.error} onRetry={d.reload} /> : <Card><Skeleton rows={8} /></Card>
  const dev = d.data
  const accts = accounts.data?.items ?? []
  const options = accts.map(a => <option key={a.id} value={a.id}>{a.holderName} · {a.balance.display}</option>)
  const unsynced = dev.localLog.filter(e => !e.outcome.startsWith('applied') && e.outcome !== 'duplicate' && !['conflict', 'rejected', 'equivocation', 'pending_approval'].includes(e.outcome)).length

  return (
    <>
      <a href="#/sync" className="mb-3 inline-flex items-center gap-1 text-sm text-slate-600 hover:text-slate-900"><ArrowLeft className="h-4 w-4" />All devices</a>
      <PageHeader title={dev.name} description={`${dev.id} · registered ${formatDate(dev.registeredAtMs)} · last synced ${dev.lastSyncAtMs ? relativeTime(dev.lastSyncAtMs) : 'never'}`}
        actions={<>
          {dev.status === 'suspended'
            ? (decides && <Button busy={busy} onClick={() => void run(() => tlx.reinstate(dev.id), 'Device reinstated (offline).').then(d.reload)}>Reinstate</Button>)
            : <Button icon={dev.status === 'online' ? <CloudOff className="h-4 w-4" /> : <Wifi className="h-4 w-4" />} busy={busy}
              onClick={() => void run(() => tlx.setOnline(dev.id, dev.status !== 'online'), r => `Device is now ${r.status}.`).then(d.reload)}>
              {dev.status === 'online' ? 'Disconnect' : 'Reconnect'}</Button>}
          {canForge && <Button variant="ghost" onClick={() => setForge(true)}>Simulate cloned device…</Button>}
        </>} />
      {dev.status === 'suspended' && <div className="mb-5"><Notice tone="danger">Suspended: this device signed two different events with the same sequence number. An approver or admin decides the conflict and reinstates the device (Sync center → Conflicts).</Notice></div>}

      <div className="grid grid-cols-1 gap-5 xl:grid-cols-3">
        <Card title="Device state">
          <div className="mb-4"><StatusPill value={dev.status} /></div>
          <KV items={[
            ['Public key', <Hash value={dev.publicKey} />],
            ['Merged up to seq', dev.lastAppliedSeq],
            ['Last merged hash', <Hash value={dev.lastAppliedHash} />],
            ['Known server seq', dev.baseServerSeq],
          ]} />
        </Card>

        <Card title="Record offline transaction" subtitle="Signed into the device's own log; nothing reaches the server until sync.">
          <div className="space-y-3">
            <Field label="From account"><Select value={spend.source} onChange={e => setSpend(s => ({ ...s, source: e.target.value }))}><option value="">Select…</option>{options}</Select></Field>
            <Field label="To account"><Select value={spend.destination} onChange={e => setSpend(s => ({ ...s, destination: e.target.value }))}><option value="">Select…</option>{options}</Select></Field>
            <Field label="Amount (INR)"><Input inputMode="decimal" value={spend.amount} onChange={e => setSpend(s => ({ ...s, amount: e.target.value }))} /></Field>
            <Button variant="primary" busy={busy} disabled={dev.status === 'suspended' || !spend.amount || !spend.source || !spend.destination}
              onClick={() => void run(() => tlx.recordOffline(dev.id, { kind: 'transfer', amount: spend.amount, sourceAccountId: spend.source, destinationAccountId: spend.destination }),
                r => r.outcome === 'pending_final' ? 'Recorded — covered by a spending envelope (locally final).' : 'Recorded — provisional until merged.')
                .then(() => { setSpend(s => ({ ...s, amount: '' })); d.reload() })}>Record on device</Button>
          </div>
        </Card>

        <Card title="Synchronize" subtitle={`${unsynced} event(s) waiting on the device`}>
          <div className="space-y-3">
            <Field label="Interrupt after N events (fault injection)" hint="Leave empty for a normal sync. Resuming later never applies an event twice.">
              <Input type="number" min={0} value={syncOpts.interrupt} onChange={e => setSyncOpts(o => ({ ...o, interrupt: e.target.value }))} /></Field>
            <label className="flex items-center gap-2 text-sm text-slate-700">
              <input type="checkbox" checked={syncOpts.drop} onChange={e => setSyncOpts(o => ({ ...o, drop: e.target.checked }))} />
              Lose the acknowledgement on the way back
            </label>
            <Button variant="primary" icon={<RefreshCw className="h-4 w-4" />} busy={busy} disabled={dev.status !== 'online'}
              onClick={() => void run(() => tlx.sync(dev.id, { interruptAfter: syncOpts.interrupt === '' ? undefined : Number(syncOpts.interrupt), dropReceipt: syncOpts.drop }),
                s => s.status === 'interrupted' ? 'Sync interrupted (simulated). Run it again to resume.' :
                  `Merged: ${s.applied} applied, ${s.duplicates} duplicate, ${s.conflicts} conflict, ${s.rejected} rejected.`).then(d.reload)}>Sync now</Button>
            {dev.status !== 'online' && <p className="text-xs text-slate-500">Reconnect the device to synchronize.</p>}
          </div>
        </Card>
      </div>

      <Card className="mt-5" title="Spending envelopes" subtitle="Funds moved to a per-device hold account before going offline, so spends within the envelope are final on the device."
        actions={<div className="flex flex-wrap gap-2">
          <Select aria-label="Envelope account" className="w-56" value={envelope.account} onChange={e => setEnvelope(v => ({ ...v, account: e.target.value }))}><option value="">Account…</option>{options}</Select>
          <Input aria-label="Envelope amount" className="w-28" placeholder="Amount" value={envelope.amount} onChange={e => setEnvelope(v => ({ ...v, amount: e.target.value }))} />
          <Button busy={busy} disabled={dev.status !== 'online' || !envelope.account || !envelope.amount}
            onClick={() => void run(() => tlx.allocateEnvelope(dev.id, envelope.account, envelope.amount, 24), 'Envelope issued and signed.').then(() => { setEnvelope({ account: '', amount: '' }); d.reload() })}>Issue envelope</Button>
        </div>} padded={false}>
        {dev.envelopes.length === 0 ? <EmptyState title="No envelopes">Issue one while the device is online.</EmptyState> :
          <Table caption="Envelopes"><thead><tr><Th>Envelope</Th><Th>Account</Th><Th className="text-right">Amount</Th><Th className="text-right">Settled</Th><Th className="text-right">Device remaining</Th><Th>Status</Th><Th /></tr></thead>
            <tbody>{dev.envelopes.map(e => (
              <tr key={e.id}>
                <Td><span className="font-mono text-xs">{e.id}</span><span className="block text-xs text-slate-500">expires {relativeTime(e.expiresAtMs)}</span></Td>
                <Td className="font-mono text-xs">{e.accountId}<span className="block text-slate-400">hold {e.holdAccountId}</span></Td>
                <Td className="text-right"><Amount minor={e.amountMinor} currency={e.currency} /></Td>
                <Td className="text-right"><Amount minor={e.settledMinor} currency={e.currency} /></Td>
                <Td className="text-right"><Amount minor={e.deviceRemainingMinor ?? 0} currency={e.currency} /></Td>
                <Td><StatusPill value={e.status} /></Td>
                <Td>{e.status === 'active' && <Button size="sm" busy={busy} onClick={() => void run(() => tlx.releaseEnvelope(e.id), 'Unused funds returned to the account.').then(d.reload)}>Release</Button>}</Td>
              </tr>))}</tbody></Table>}
      </Card>

      <Card className="mt-5" padded={false}>
        <div className="px-5 pt-3"><Tabs value={tab} onChange={setTab} items={[
          { id: 'local', label: 'Device log', count: dev.localLog.length },
          { id: 'server', label: 'Server merge results', count: dev.serverEvents.length },
          { id: 'sessions', label: 'Sync sessions', count: dev.sessions.total },
        ]} /></div>
        {tab === 'local' && (dev.localLog.length === 0 ? <EmptyState title="Empty device log" /> :
          <Table caption="Device log"><thead><tr><Th>Seq</Th><Th>Event</Th><Th>Spend</Th><Th>Covered</Th><Th>Hash link</Th><Th>Outcome</Th></tr></thead>
            <tbody>{dev.localLog.map(e => (
              <tr key={e.eventId + e.hash}>
                <Td className="tabular-nums">{e.deviceSeq}</Td>
                <Td><span className="font-mono text-xs">{e.eventId}</span><span className="block text-xs text-slate-500">{relativeTime(e.recordedAt)} · seen server #{e.payload.baseServerSeq}</span></Td>
                <Td><Amount minor={e.payload.amountMinor} currency={e.payload.currency} /><span className="block font-mono text-[11px] text-slate-500">{e.payload.source} → {e.payload.destination}</span></Td>
                <Td>{e.payload.envelopeId ? <Badge tone="accent">envelope</Badge> : <Badge>provisional</Badge>}</Td>
                <Td className="text-xs"><Hash value={e.prevHash} n={6} /> → <Hash value={e.hash} n={6} /></Td>
                <Td><StatusPill value={e.outcome || 'pending'} /></Td>
              </tr>))}</tbody></Table>)}
        {tab === 'server' && (dev.serverEvents.length === 0 ? <EmptyState title="Nothing merged yet" /> :
          <Table caption="Server merge results"><thead><tr><Th>Seq</Th><Th>Event</Th><Th>Outcome</Th><Th>Detail</Th><Th>Ledger transaction</Th></tr></thead>
            <tbody>{dev.serverEvents.map(e => (
              <tr key={e.eventId}>
                <Td>{e.deviceSeq}</Td><Td className="font-mono text-xs">{e.eventId}</Td><Td><StatusPill value={e.status} /></Td>
                <Td className="max-w-md text-xs text-slate-600">{e.detail}</Td>
                <Td>{e.txnId && e.txnId.startsWith('TXN-') ? <a className="font-mono text-xs text-teal-800 hover:underline" href={`#/transactions/${e.txnId}`}>{e.txnId}</a> : <span className="text-xs text-slate-400">{e.txnId || '—'}</span>}</Td>
              </tr>))}</tbody></Table>)}
        {tab === 'sessions' && (dev.sessions.items.length === 0 ? <EmptyState title="No sync sessions yet" /> :
          <Table caption="Sync sessions"><thead><tr><Th>Session</Th><Th>Status</Th><Th>Received</Th><Th>Applied</Th><Th>Duplicates</Th><Th>Conflicts</Th><Th>Receipt</Th></tr></thead>
            <tbody>{dev.sessions.items.map(s => (
              <tr key={s.id}>
                <Td><span className="font-mono text-xs">{s.id}</span><span className="block text-xs text-slate-500">{relativeTime(s.startedAtMs)}</span></Td>
                <Td><StatusPill value={s.status} /></Td><Td>{s.received}</Td><Td>{s.applied}</Td><Td>{s.duplicates}</Td><Td>{s.conflicts}</Td>
                <Td>{s.receiptSignature ? <Hash value={s.receiptSignature} n={6} label="receipt signature" /> : <span className="text-xs text-slate-400">none (interrupted)</span>}</Td>
              </tr>))}</tbody></Table>)}
      </Card>

      {forge && <ForgeModal deviceId={dev.id} options={options} onClose={() => setForge(false)} onDone={() => { setForge(false); d.reload() }} />}
    </>
  )
}

function ForgeModal({ deviceId, options, onClose, onDone }: { deviceId: string; options: ReactNode; onClose: () => void; onDone: () => void }) {
  const [f, setF] = useState({ seq: '1', amount: '', source: '', destination: '' })
  const { busy, run } = useAction()
  return (
    <Modal open onClose={onClose} title="Simulate a cloned / compromised device"
      footer={<><Button onClick={onClose}>Cancel</Button><Button variant="danger" busy={busy} disabled={!f.amount || !f.source || !f.destination}
        onClick={() => void run(() => tlx.equivocate(deviceId, Number(f.seq), f.amount, f.source, f.destination), 'Conflicting event signed. Sync to see equivocation detection.').then(r => r && onDone())}>Sign conflicting event</Button></>}>
      <div className="space-y-3">
        <Notice tone="warning">Creates a second, validly signed event that reuses an existing sequence number — what a cloned device would produce. The server should detect it, refuse it, and suspend the device. This writes to this server's device log, so it is only enabled on disposable demo instances (TLX_ALLOW_DEVICE_ATTACK_SIMULATION=1).</Notice>
        <Field label="Reuse sequence number"><Input type="number" min={1} value={f.seq} onChange={e => setF({ ...f, seq: e.target.value })} /></Field>
        <Field label="From"><Select value={f.source} onChange={e => setF({ ...f, source: e.target.value })}><option value="">Select…</option>{options}</Select></Field>
        <Field label="To"><Select value={f.destination} onChange={e => setF({ ...f, destination: e.target.value })}><option value="">Select…</option>{options}</Select></Field>
        <Field label="Amount"><Input value={f.amount} onChange={e => setF({ ...f, amount: e.target.value })} /></Field>
      </div>
    </Modal>
  )
}
