// Lightweight SVG charts (no charting dependency). Each chart has an
// accessible text alternative and axis labels; values come straight from
// the API (integer minor units converted only for display).
import type { ReactNode } from 'react'

export function BarChart({ data, height = 180, format = (v: number) => String(v), label }:
  { data: { key: string; value: number; secondary?: number; label?: string }[]; height?: number; format?: (v: number) => string; label: string }) {
  if (!data.length) return <p className="py-10 text-center text-sm text-slate-500">No data for this period.</p>
  const max = Math.max(1, ...data.map(d => d.value + (d.secondary ?? 0)))
  const w = 640
  const pad = { l: 8, r: 8, t: 10, b: 28 }
  const bw = (w - pad.l - pad.r) / data.length
  const ih = height - pad.t - pad.b
  return (
    <figure>
      <svg viewBox={`0 0 ${w} ${height}`} className="h-auto w-full" role="img" aria-label={label}>
        {[0.25, 0.5, 0.75, 1].map(f => (
          <line key={f} x1={pad.l} x2={w - pad.r} y1={pad.t + ih * (1 - f)} y2={pad.t + ih * (1 - f)} stroke="#eef0f3" />
        ))}
        {data.map((d, i) => {
          const h1 = (d.value / max) * ih
          const h2 = ((d.secondary ?? 0) / max) * ih
          const x = pad.l + i * bw + bw * 0.18
          const bwInner = bw * 0.64
          return (
            <g key={d.key}>
              <title>{`${d.label ?? d.key}: ${format(d.value)}${d.secondary ? `, failed ${d.secondary}` : ''}`}</title>
              <rect x={x} y={pad.t + ih - h1} width={bwInner} height={Math.max(h1, d.value ? 1 : 0)} rx={2} fill="#0f766e" />
              {h2 > 0 && <rect x={x} y={pad.t + ih - h1 - h2} width={bwInner} height={h2} rx={2} fill="#e11d48" opacity={0.75} />}
              {(data.length <= 14 || i % Math.ceil(data.length / 10) === 0) && (
                <text x={x + bwInner / 2} y={height - 8} textAnchor="middle" fontSize="10" fill="#64748b">{d.label ?? d.key}</text>
              )}
            </g>
          )
        })}
      </svg>
      <figcaption className="sr-only">{label}: {data.map(d => `${d.label ?? d.key} ${format(d.value)}`).join(', ')}</figcaption>
    </figure>
  )
}

export function HBar({ items, format = (v: number) => String(v), tone = 'teal' }:
  { items: { label: ReactNode; value: number; key: string }[]; format?: (v: number) => string; tone?: 'teal' | 'rose' | 'slate' }) {
  const max = Math.max(1, ...items.map(i => i.value))
  const fill = { teal: 'bg-teal-600', rose: 'bg-rose-500', slate: 'bg-slate-500' }[tone]
  if (!items.length) return <p className="py-6 text-center text-sm text-slate-500">Nothing to show yet.</p>
  return (
    <ul className="space-y-2.5">
      {items.map(i => (
        <li key={i.key}>
          <div className="mb-1 flex items-center justify-between gap-3 text-sm">
            <span className="min-w-0 truncate text-slate-700">{i.label}</span>
            <span className="tabular-nums text-slate-900">{format(i.value)}</span>
          </div>
          <div className="h-1.5 rounded-full bg-slate-100"><div className={`h-1.5 rounded-full ${fill}`} style={{ width: `${(i.value / max) * 100}%` }} /></div>
        </li>
      ))}
    </ul>
  )
}

export function SegmentBar({ segments }: { segments: { key: string; value: number; color: string; label: string }[] }) {
  const total = segments.reduce((s, x) => s + x.value, 0)
  if (!total) return <div className="h-2 rounded-full bg-slate-100" />
  return (
    <div>
      <div className="flex h-2 overflow-hidden rounded-full bg-slate-100" role="img"
        aria-label={segments.map(s => `${s.label} ${s.value}`).join(', ')}>
        {segments.filter(s => s.value).map(s => <div key={s.key} style={{ width: `${(s.value / total) * 100}%`, background: s.color }} />)}
      </div>
      <ul className="mt-3 flex flex-wrap gap-x-4 gap-y-1.5 text-xs text-slate-600">
        {segments.filter(s => s.value).map(s => (
          <li key={s.key} className="flex items-center gap-1.5">
            <span className="h-2 w-2 rounded-sm" style={{ background: s.color }} />{s.label} <span className="tabular-nums text-slate-900">{s.value}</span>
          </li>
        ))}
      </ul>
    </div>
  )
}
