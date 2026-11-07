import { useState, type ReactNode } from 'react'
import { Activity, ArrowLeftRight, BarChart3, Bell, BookLock, FileCheck2, Fingerprint, LayoutDashboard, LogOut, Menu,
  RadioTower, ScrollText, ShieldCheck, Stamp, Wallet, X } from 'lucide-react'
import { useAsync, useSession } from '../lib/hooks.tsx'
import { tlx } from '../lib/client.ts'
import { relativeTime } from '../lib/format.ts'
import { cx } from './ui.tsx'

// permission: a single permission, or a list meaning "any of these".
interface NavItem { id: string; label: string; icon: ReactNode; permission?: string | string[] }
const groups: { title: string; items: NavItem[] }[] = [
  { title: 'Operations', items: [
    { id: 'overview', label: 'Overview', icon: <LayoutDashboard className="h-4 w-4" /> },
    { id: 'transactions', label: 'Transactions', icon: <ArrowLeftRight className="h-4 w-4" />, permission: 'view_transactions' },
    { id: 'accounts', label: 'Accounts', icon: <Wallet className="h-4 w-4" />, permission: 'view_transactions' },
    { id: 'authorization', label: 'Authorization', icon: <Stamp className="h-4 w-4" />, permission: 'view_transactions' },
  ] },
  { title: 'Assurance', items: [
    { id: 'integrity', label: 'Integrity', icon: <ShieldCheck className="h-4 w-4" />, permission: 'verify_integrity' },
    { id: 'investigations', label: 'Investigations', icon: <Fingerprint className="h-4 w-4" />, permission: 'run_forensics' },
    { id: 'evidence', label: 'Evidence', icon: <FileCheck2 className="h-4 w-4" /> },
  ] },
  { title: 'Network', items: [
    { id: 'sync', label: 'Sync center', icon: <RadioTower className="h-4 w-4" />, permission: ['manage_devices', 'resolve_conflicts'] },
  ] },
  { title: 'Insight', items: [
    { id: 'analytics', label: 'Analytics', icon: <BarChart3 className="h-4 w-4" />, permission: 'view_analytics' },
    { id: 'audit', label: 'Audit trail', icon: <ScrollText className="h-4 w-4" />, permission: 'view_audit' },
    { id: 'legacy', label: 'TETL logger (v1)', icon: <BookLock className="h-4 w-4" /> },
  ] },
]

export function Layout({ active, children }: { active: string; children: ReactNode }) {
  const { user, logout, can } = useSession()
  const [open, setOpen] = useState(false)
  const [bellOpen, setBellOpen] = useState(false)
  const notes = useAsync(() => tlx.notifications(), [active])

  const nav = (
    <nav aria-label="Main" className="flex-1 space-y-6 overflow-y-auto px-3 py-4">
      {groups.map(g => {
        const items = g.items.filter(i => !i.permission || (Array.isArray(i.permission) ? i.permission.some(can) : can(i.permission)))
        if (!items.length) return null
        return (
          <div key={g.title}>
            <p className="px-3 pb-2 text-[11px] font-semibold uppercase tracking-wider text-slate-500">{g.title}</p>
            <ul className="space-y-0.5">
              {items.map(i => (
                <li key={i.id}>
                  <a href={`#/${i.id}`} onClick={() => setOpen(false)} aria-current={active === i.id ? 'page' : undefined}
                    className={cx('flex items-center gap-2.5 rounded-md px-3 py-2 text-sm transition-colors',
                      active === i.id ? 'bg-white/10 font-medium text-white' : 'text-slate-300 hover:bg-white/5 hover:text-white')}>
                    {i.icon}{i.label}
                  </a>
                </li>
              ))}
            </ul>
          </div>
        )
      })}
    </nav>
  )

  return (
    <div className="min-h-screen bg-[#f5f6f8] lg:pl-60">
      <a href="#main" className="sr-only focus:not-sr-only focus:fixed focus:left-2 focus:top-2 focus:z-50 focus:rounded focus:bg-white focus:px-3 focus:py-2">Skip to content</a>
      <aside className={cx('fixed inset-y-0 left-0 z-40 flex w-60 flex-col bg-[#0b1324] transition-transform lg:translate-x-0',
        open ? 'translate-x-0' : '-translate-x-full')}>
        <div className="flex h-14 items-center gap-2.5 border-b border-white/10 px-5">
          <div className="grid h-7 w-7 place-items-center rounded-md bg-teal-600 text-white"><Activity className="h-4 w-4" /></div>
          <div>
            <p className="text-sm font-semibold text-white">TrustLedger X</p>
            <p className="text-[10px] uppercase tracking-wider text-slate-400">Provenance platform</p>
          </div>
          <button className="ml-auto text-slate-400 lg:hidden" aria-label="Close menu" onClick={() => setOpen(false)}><X className="h-5 w-5" /></button>
        </div>
        {nav}
        <div className="border-t border-white/10 p-4 text-xs text-slate-400">
          <p className="truncate font-medium text-slate-200">{user?.displayName}</p>
          <p className="truncate">{user?.roles.join(', ')} · key {user?.signingKeyId.slice(0, 8)}</p>
        </div>
      </aside>
      {open && <div className="fixed inset-0 z-30 bg-slate-900/40 lg:hidden" onClick={() => setOpen(false)} />}

      <header className="sticky top-0 z-20 flex h-14 items-center gap-3 border-b border-slate-200 bg-white/90 px-4 backdrop-blur sm:px-6">
        <button className="rounded p-1.5 text-slate-600 hover:bg-slate-100 lg:hidden" aria-label="Open menu" onClick={() => setOpen(true)}><Menu className="h-5 w-5" /></button>
        <div className="ml-auto flex items-center gap-2">
          <div className="relative">
            <button className="relative rounded-md p-2 text-slate-600 hover:bg-slate-100" aria-label="Notifications" aria-expanded={bellOpen}
              onClick={() => setBellOpen(o => !o)}>
              <Bell className="h-4 w-4" />
              {!!notes.data?.length && <span className="absolute right-1 top-1 h-2 w-2 rounded-full bg-rose-500" />}
            </button>
            {bellOpen && (
              <div className="absolute right-0 mt-2 w-80 rounded-xl border border-slate-200 bg-white shadow-lg">
                <p className="border-b border-slate-100 px-4 py-2.5 text-xs font-semibold uppercase tracking-wide text-slate-500">For your role</p>
                <ul className="max-h-80 overflow-y-auto">
                  {!notes.data?.length && <li className="px-4 py-6 text-center text-sm text-slate-500">No notifications.</li>}
                  {notes.data?.map(n => (
                    <li key={n.id} className="border-b border-slate-50 px-4 py-2.5 text-sm">
                      <a href={n.subjectId.startsWith('TXN-') ? `#/transactions/${n.subjectId}` : '#/overview'} className="text-slate-800 hover:text-teal-800"
                        onClick={() => setBellOpen(false)}>{n.message}</a>
                      <p className="mt-0.5 text-xs text-slate-500">{relativeTime(n.createdAtMs)}</p>
                    </li>
                  ))}
                </ul>
              </div>
            )}
          </div>
          <span className="hidden text-sm text-slate-600 sm:inline">{user?.username}</span>
          <button onClick={() => void logout()} className="inline-flex items-center gap-1.5 rounded-md px-2.5 py-1.5 text-sm text-slate-600 hover:bg-slate-100">
            <LogOut className="h-4 w-4" /> Sign out
          </button>
        </div>
      </header>
      <main id="main" className="mx-auto max-w-[1400px] px-4 py-6 sm:px-6 lg:px-8">{children}</main>
    </div>
  )
}
