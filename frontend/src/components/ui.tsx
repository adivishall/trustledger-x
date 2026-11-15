// TrustLedger X design system primitives. One visual language for every
// screen: neutral surfaces, a single teal accent for primary actions, and
// semantic colours reserved for status (emerald = verified/complete,
// amber = waiting, rose = failed/violation, sky = informational).
import { cloneElement, isValidElement, useEffect, useId, useRef, useState, type ReactElement, type ButtonHTMLAttributes, type InputHTMLAttributes, type ReactNode,
  type SelectHTMLAttributes, type TextareaHTMLAttributes } from 'react'
import { Check, Copy, Loader2, X } from 'lucide-react'
import { formatMinor, shortHash, titleCase } from '../lib/format.ts'
import type { MoneyValue } from '../lib/types.ts'

export const cx = (...c: (string | false | null | undefined)[]) => c.filter(Boolean).join(' ')

// ------------------------------------------------------------------ Button
type Variant = 'primary' | 'secondary' | 'ghost' | 'danger' | 'success'
export function Button({ variant = 'secondary', size = 'md', busy, icon, children, className, ...rest }:
  ButtonHTMLAttributes<HTMLButtonElement> & { variant?: Variant; size?: 'sm' | 'md'; busy?: boolean; icon?: ReactNode }) {
  const styles: Record<Variant, string> = {
    primary: 'bg-teal-700 text-white hover:bg-teal-800 border-teal-700',
    secondary: 'bg-white text-slate-800 hover:bg-slate-50 border-slate-300',
    ghost: 'bg-transparent text-slate-700 hover:bg-slate-100 border-transparent',
    danger: 'bg-white text-rose-700 hover:bg-rose-50 border-rose-300',
    success: 'bg-emerald-700 text-white hover:bg-emerald-800 border-emerald-700',
  }
  return (
    <button {...rest} disabled={rest.disabled || busy}
      className={cx('inline-flex shrink-0 items-center justify-center gap-1.5 whitespace-nowrap rounded-md border font-medium transition-colors',
        'focus:outline-none focus-visible:ring-2 focus-visible:ring-teal-600 focus-visible:ring-offset-1',
        'disabled:cursor-not-allowed disabled:opacity-50', size === 'sm' ? 'h-8 px-2.5 text-xs' : 'h-9 px-3.5 text-sm',
        styles[variant], className)}>
      {busy ? <Loader2 className="h-4 w-4 animate-spin" aria-hidden /> : icon}
      {children}
    </button>
  )
}

// -------------------------------------------------------------------- Card
export function Card({ title, subtitle, actions, children, className, padded = true }:
  { title?: ReactNode; subtitle?: ReactNode; actions?: ReactNode; children: ReactNode; className?: string; padded?: boolean }) {
  return (
    <section className={cx('rounded-xl border border-slate-200 bg-white shadow-[0_1px_2px_rgba(16,24,40,0.04)]', className)}>
      {(title || actions) && (
        <header className="flex flex-wrap items-start justify-between gap-3 border-b border-slate-100 px-5 py-3.5">
          <div className="min-w-0">
            {title && <h2 className="text-[15px] font-semibold text-slate-900">{title}</h2>}
            {subtitle && <p className="mt-0.5 text-xs text-slate-500">{subtitle}</p>}
          </div>
          {actions && <div className="flex flex-wrap items-center gap-2">{actions}</div>}
        </header>
      )}
      <div className={padded ? 'p-5' : ''}>{children}</div>
    </section>
  )
}

export function PageHeader({ title, description, actions }: { title: string; description?: string; actions?: ReactNode }) {
  return (
    <div className="mb-6 flex flex-wrap items-end justify-between gap-4">
      <div>
        <h1 className="text-[22px] font-semibold tracking-tight text-slate-900">{title}</h1>
        {description && <p className="mt-1 max-w-3xl text-sm text-slate-600">{description}</p>}
      </div>
      {actions && <div className="flex flex-wrap items-center gap-2">{actions}</div>}
    </div>
  )
}

// ------------------------------------------------------------------- Badge
type Tone = 'neutral' | 'success' | 'warning' | 'danger' | 'info' | 'accent'
const toneStyles: Record<Tone, string> = {
  neutral: 'bg-slate-100 text-slate-700 ring-slate-200',
  success: 'bg-emerald-50 text-emerald-800 ring-emerald-200',
  warning: 'bg-amber-50 text-amber-800 ring-amber-200',
  danger: 'bg-rose-50 text-rose-800 ring-rose-200',
  info: 'bg-sky-50 text-sky-800 ring-sky-200',
  accent: 'bg-teal-50 text-teal-800 ring-teal-200',
}
export function Badge({ tone = 'neutral', children, dot }: { tone?: Tone; children: ReactNode; dot?: boolean }) {
  return (
    <span className={cx('inline-flex items-center gap-1.5 whitespace-nowrap rounded-full px-2 py-0.5 text-xs font-medium ring-1 ring-inset', toneStyles[tone])}>
      {dot && <span className="h-1.5 w-1.5 rounded-full bg-current" aria-hidden />}
      {children}
    </span>
  )
}

const stateTone: Record<string, Tone> = {
  completed: 'success', valid: 'success', balanced: 'success', consistent: 'success', VERIFIED: 'success', applied_final: 'success',
  resolved: 'success', online: 'success', closed: 'neutral', active: 'success', upheld: 'info', resolved_applied: 'success',
  approved: 'accent', scheduled: 'info', processing: 'info', applied_provisional: 'info', VERIFIED_UNPINNED: 'warning',
  pending_approval: 'warning', pending_validation: 'warning', draft: 'neutral', open: 'warning', offline: 'neutral',
  pending_provisional: 'warning', pending_final: 'accent', interrupted: 'warning', duplicate: 'neutral', frozen: 'warning',
  no_witness_checkpoint: 'warning', no_checkpoint: 'warning', stale_version: 'neutral', expired: 'neutral', cancelled: 'neutral',
  failed: 'danger', rejected: 'danger', invalid: 'danger', reversed: 'neutral', disputed: 'warning', discrepancies: 'danger',
  rollback: 'danger', divergent: 'danger', FAILED: 'danger', conflict: 'danger', equivocation: 'danger', suspended: 'danger',
  resolved_rejected: 'neutral', resolved_failed: 'danger', strong: 'danger', moderate: 'warning', weak: 'info',
}
export function StatusPill({ value, label }: { value: string; label?: string }) {
  return <Badge tone={stateTone[value] ?? 'neutral'} dot>{label ?? titleCase(value)}</Badge>
}

// ------------------------------------------------------------------- Money
export function Amount({ value, minor, currency, className, signed }:
  { value?: MoneyValue; minor?: number; currency?: string; className?: string; signed?: 'credit' | 'debit' }) {
  const m = value?.minor ?? minor ?? 0
  const c = value?.currency ?? currency ?? 'INR'
  return (
    <span className={cx('tabular-nums', signed === 'credit' && 'text-emerald-700', signed === 'debit' && 'text-slate-900', className)}>
      {signed === 'credit' ? '+' : signed === 'debit' ? '−' : ''}{formatMinor(signed ? Math.abs(m) : m, c)}
    </span>
  )
}

// -------------------------------------------------------------------- Hash
export function Hash({ value, n = 8, label }: { value: string; n?: number; label?: string }) {
  const [copied, setCopied] = useState(false)
  if (!value) return <span className="text-slate-400">—</span>
  return (
    <span className="inline-flex items-center gap-1 font-mono text-xs text-slate-700">
      <span title={value}>{shortHash(value, n)}</span>
      <button type="button" aria-label={`Copy ${label ?? 'value'}`} className="rounded p-0.5 text-slate-400 hover:bg-slate-100 hover:text-slate-700"
        onClick={() => { void navigator.clipboard?.writeText(value); setCopied(true); setTimeout(() => setCopied(false), 1200) }}>
        {copied ? <Check className="h-3 w-3" /> : <Copy className="h-3 w-3" />}
      </button>
    </span>
  )
}

// ------------------------------------------------------------------- Stats
export function Stat({ label, value, hint, tone, icon }: { label: string; value: ReactNode; hint?: ReactNode; tone?: Tone; icon?: ReactNode }) {
  return (
    <div className="rounded-xl border border-slate-200 bg-white p-4">
      <div className="flex items-center justify-between">
        <p className="text-xs font-medium uppercase tracking-wide text-slate-500">{label}</p>
        {icon && <span className={cx('rounded-md p-1.5', tone ? toneStyles[tone] : 'bg-slate-100 text-slate-600')}>{icon}</span>}
      </div>
      <p className="mt-2 text-2xl font-semibold tabular-nums tracking-tight text-slate-900">{value}</p>
      {hint && <p className="mt-1 text-xs text-slate-500">{hint}</p>}
    </div>
  )
}

// ------------------------------------------------------------------- Forms
// A labelled form control. When the child is a single element (Input, Select,
// Textarea, …) it receives a generated id, so the <label> is programmatically
// associated, plus aria-describedby/aria-invalid for the hint or error text.
export function Field({ label, hint, error, children, htmlFor }: { label: string; hint?: string; error?: string | null; children: ReactNode; htmlFor?: string }) {
  const generated = useId()
  const single = isValidElement(children) ? (children as ReactElement<Record<string, unknown>>) : null
  const controlId = htmlFor ?? (single?.props.id as string | undefined) ?? (single ? generated : undefined)
  const noteId = `${generated}-note`
  const note = error ?? hint
  const control = single && !htmlFor
    ? cloneElement(single, {
        id: controlId,
        ...(note ? { 'aria-describedby': noteId } : {}),
        ...(error ? { 'aria-invalid': true } : {}),
      })
    : children
  return (
    <div className="flex flex-col gap-1.5">
      <label htmlFor={controlId} className="text-xs font-medium text-slate-700">{label}</label>
      {control}
      {error ? <p id={noteId} className="text-xs text-rose-700">{error}</p> : hint ? <p id={noteId} className="text-xs text-slate-500">{hint}</p> : null}
    </div>
  )
}

const inputBase = 'h-9 rounded-md border border-slate-300 bg-white px-3 text-sm text-slate-900 placeholder:text-slate-400 focus:border-teal-600 focus:outline-none focus:ring-2 focus:ring-teal-600/20 disabled:bg-slate-50'
// Full width by default; an explicit w-* class from the caller wins.
const width = (cls?: string) => (cls && /(^|\s)(w-|max-w-)/.test(cls) ? '' : 'w-full')
export function Input(props: InputHTMLAttributes<HTMLInputElement>) {
  return <input {...props} className={cx(inputBase, width(props.className), props.className)} />
}
export function Select({ children, ...props }: SelectHTMLAttributes<HTMLSelectElement>) {
  return <select {...props} className={cx(inputBase, width(props.className), 'pr-8', props.className)}>{children}</select>
}
export function Textarea(props: TextareaHTMLAttributes<HTMLTextAreaElement>) {
  return <textarea {...props} className={cx(inputBase, 'w-full h-auto min-h-[80px] py-2', props.className)} />
}

export function useFieldId() {
  return useId()
}

// ------------------------------------------------------------------ States
export function Spinner({ label = 'Loading' }: { label?: string }) {
  return (
    <div role="status" className="flex items-center gap-2 py-8 text-sm text-slate-500 justify-center">
      <Loader2 className="h-4 w-4 animate-spin" aria-hidden /> {label}…
    </div>
  )
}

export function Skeleton({ rows = 4 }: { rows?: number }) {
  return (
    <div className="animate-pulse space-y-3" aria-hidden>
      {Array.from({ length: rows }, (_, i) => <div key={i} className="h-4 rounded bg-slate-100" style={{ width: `${90 - i * 9}%` }} />)}
    </div>
  )
}

export function EmptyState({ icon, title, children, action }: { icon?: ReactNode; title: string; children?: ReactNode; action?: ReactNode }) {
  return (
    <div className="flex flex-col items-center justify-center px-6 py-10 text-center">
      {icon && <div className="mb-3 rounded-full bg-slate-100 p-3 text-slate-500">{icon}</div>}
      <p className="text-sm font-medium text-slate-900">{title}</p>
      {children && <div className="mt-1 max-w-md text-sm text-slate-500">{children}</div>}
      {action && <div className="mt-4">{action}</div>}
    </div>
  )
}

export function ErrorBanner({ message, onRetry }: { message: string; onRetry?: () => void }) {
  if (!message) return null
  return (
    <div role="alert" className="mb-4 flex flex-wrap items-center justify-between gap-3 rounded-lg border border-rose-200 bg-rose-50 px-4 py-3 text-sm text-rose-900">
      <span>{message}</span>
      {onRetry && <Button size="sm" variant="danger" onClick={onRetry}>Retry</Button>}
    </div>
  )
}

export function Notice({ tone = 'info', children }: { tone?: Tone; children: ReactNode }) {
  return <div className={cx('rounded-lg px-4 py-3 text-sm ring-1 ring-inset', toneStyles[tone])}>{children}</div>
}

// ------------------------------------------------------------------- Table
export function Table({ children, caption }: { children: ReactNode; caption?: string }) {
  return (
    <div className="overflow-x-auto">
      <table className="w-full min-w-[640px] border-collapse text-sm">
        {caption && <caption className="sr-only">{caption}</caption>}
        {children}
      </table>
    </div>
  )
}
export function Th({ children, className }: { children?: ReactNode; className?: string }) {
  return <th scope="col" className={cx('border-b border-slate-200 bg-slate-50/70 px-4 py-2.5 text-left text-xs font-medium uppercase tracking-wide text-slate-500', className)}>{children}</th>
}
export function Td({ children, className, colSpan }: { children?: ReactNode; className?: string; colSpan?: number }) {
  return <td colSpan={colSpan} className={cx('border-b border-slate-100 px-4 py-2.5 align-middle text-slate-700', className)}>{children}</td>
}

export function Pager({ page, totalPages, onPage }: { page: number; totalPages: number; onPage: (p: number) => void }) {
  if (totalPages <= 1) return null
  return (
    <nav aria-label="Pagination" className="flex items-center justify-end gap-2 border-t border-slate-100 px-4 py-3 text-sm text-slate-600">
      <Button size="sm" disabled={page <= 1} onClick={() => onPage(page - 1)}>Previous</Button>
      <span>Page {page} of {totalPages}</span>
      <Button size="sm" disabled={page >= totalPages} onClick={() => onPage(page + 1)}>Next</Button>
    </nav>
  )
}

// -------------------------------------------------------------------- Tabs
export function Tabs<T extends string>({ value, onChange, items }: { value: T; onChange: (v: T) => void; items: { id: T; label: string; count?: number }[] }) {
  return (
    <div role="tablist" className="mb-4 flex gap-1 overflow-x-auto border-b border-slate-200">
      {items.map(i => (
        <button key={i.id} role="tab" aria-selected={value === i.id} onClick={() => onChange(i.id)}
          className={cx('-mb-px whitespace-nowrap border-b-2 px-3 py-2 text-sm font-medium transition-colors',
            value === i.id ? 'border-teal-700 text-teal-800' : 'border-transparent text-slate-500 hover:text-slate-800')}>
          {i.label}{i.count !== undefined && <span className="ml-1.5 rounded-full bg-slate-100 px-1.5 text-xs text-slate-600">{i.count}</span>}
        </button>
      ))}
    </div>
  )
}

// ------------------------------------------------------------------- Modal
export function Modal({ open, onClose, title, children, footer, wide }:
  { open: boolean; onClose: () => void; title: string; children: ReactNode; footer?: ReactNode; wide?: boolean }) {
  const ref = useRef<HTMLDivElement>(null)
  // Callers usually pass an inline onClose; keep the latest one in a ref so the
  // effect below runs only when the dialog opens or closes. (Depending on
  // onClose re-ran it on every render and pulled focus back to the first field
  // after each keystroke.)
  const closeRef = useRef(onClose)
  closeRef.current = onClose
  useEffect(() => {
    if (!open) return
    const opener = document.activeElement as HTMLElement | null   // focus returns here when the dialog closes
    const onKey = (e: KeyboardEvent) => { if (e.key === 'Escape') closeRef.current() }
    document.addEventListener('keydown', onKey)
    ref.current?.querySelector<HTMLElement>('input,select,textarea,button:not([aria-label="Close"])')?.focus()
    return () => { document.removeEventListener('keydown', onKey); opener?.focus?.() }
  }, [open])
  if (!open) return null
  return (
    <div className="fixed inset-0 z-50 flex items-start justify-center overflow-y-auto bg-slate-900/40 p-4 pt-[8vh]" onMouseDown={onClose}>
      <div ref={ref} role="dialog" aria-modal="true" aria-label={title} onMouseDown={e => e.stopPropagation()}
        className={cx('w-full rounded-xl bg-white shadow-xl', wide ? 'max-w-3xl' : 'max-w-lg')}>
        <div className="flex items-center justify-between border-b border-slate-100 px-5 py-3.5">
          <h2 className="text-[15px] font-semibold text-slate-900">{title}</h2>
          <button aria-label="Close" onClick={onClose} className="rounded p-1 text-slate-400 hover:bg-slate-100 hover:text-slate-700"><X className="h-4 w-4" /></button>
        </div>
        <div className="max-h-[70vh] overflow-y-auto px-5 py-4">{children}</div>
        {footer && <div className="flex justify-end gap-2 border-t border-slate-100 px-5 py-3">{footer}</div>}
      </div>
    </div>
  )
}

// Definition list for detail panels.
export function KV({ items }: { items: [string, ReactNode][] }) {
  return (
    <dl className="grid grid-cols-1 gap-x-6 gap-y-3 sm:grid-cols-2">
      {items.map(([k, v]) => (
        <div key={k} className="min-w-0">
          <dt className="text-xs text-slate-500">{k}</dt>
          <dd className="mt-0.5 break-words text-sm text-slate-900">{v}</dd>
        </div>
      ))}
    </dl>
  )
}

export function Mono({ children }: { children: ReactNode }) {
  return <code className="rounded bg-slate-100 px-1.5 py-0.5 font-mono text-xs text-slate-700">{children}</code>
}
