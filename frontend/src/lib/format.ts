// Display helpers. Amounts arrive as integer minor units; formatting uses the
// backend's currency precision so no float arithmetic touches balances.

const minorDigits: Record<string, number> = { INR: 2, USD: 2, EUR: 2, GBP: 2, JPY: 0, KWD: 3 }

export function digitsFor(currency: string): number {
  return minorDigits[currency] ?? 2
}

// Integer-exact formatting: splits minor units with string arithmetic.
export function formatMinor(minor: number, currency: string): string {
  const digits = digitsFor(currency)
  const negative = minor < 0
  const abs = String(Math.abs(Math.trunc(minor))).padStart(digits + 1, '0')
  const whole = digits ? abs.slice(0, -digits) : abs
  const frac = digits ? abs.slice(-digits) : ''
  const grouped = currency === 'INR' ? groupIndian(whole) : whole.replace(/\B(?=(\d{3})+(?!\d))/g, ',')
  return `${negative ? '−' : ''}${symbol(currency)}${grouped}${frac ? '.' + frac : ''}`
}

// Indian digit grouping: 12,34,56,789
export function groupIndian(whole: string): string {
  if (whole.length <= 3) return whole
  const last3 = whole.slice(-3)
  const rest = whole.slice(0, -3).replace(/\B(?=(\d{2})+(?!\d))/g, ',')
  return `${rest},${last3}`
}

export function symbol(currency: string): string {
  return ({ INR: '₹', USD: '$', EUR: '€', GBP: '£', JPY: '¥', KWD: 'KD ' } as Record<string, string>)[currency] ?? currency + ' '
}

// Validates user-typed amounts with the same precision rules as the backend
// (the backend re-validates; this only gives immediate feedback).
export function amountError(text: string, currency: string): string | null {
  const t = text.trim()
  if (!t) return 'Amount is required.'
  if (!/^\d+(\.\d+)?$/.test(t)) return 'Use a plain number such as 1250.50.'
  const frac = t.includes('.') ? t.split('.')[1].length : 0
  const digits = digitsFor(currency)
  if (frac > digits) return `${currency} allows at most ${digits} decimal place${digits === 1 ? '' : 's'}.`
  if (/^0+(\.0+)?$/.test(t)) return 'Amount must be greater than zero.'
  return null
}

export function shortHash(h: string, n = 10): string {
  if (!h) return '—'
  return h.length <= n * 2 ? h : `${h.slice(0, n)}…${h.slice(-4)}`
}

export function formatDate(iso: string | number | null | undefined): string {
  if (iso === null || iso === undefined || iso === '' || iso === 0) return '—'
  const d = new Date(iso)
  if (Number.isNaN(d.getTime())) return '—'
  return d.toLocaleString('en-IN', { day: '2-digit', month: 'short', year: 'numeric', hour: '2-digit', minute: '2-digit' })
}

export function relativeTime(iso: string | number | null | undefined, now = Date.now()): string {
  if (!iso) return '—'
  const t = new Date(iso).getTime()
  if (Number.isNaN(t)) return '—'
  const s = Math.round((now - t) / 1000)
  if (Math.abs(s) < 45) return 'just now'
  const units: [number, string][] = [[60, 'min'], [3600, 'h'], [86400, 'd']]
  if (s < 0) return 'in ' + formatDuration(-s * 1000)
  for (let i = units.length - 1; i >= 0; i--) {
    if (s >= units[i][0]) return `${Math.floor(s / units[i][0])} ${units[i][1]} ago`
  }
  return `${s}s ago`
}

export function formatDuration(ms: number): string {
  if (!ms || ms < 0) return '0s'
  if (ms < 1000) return '<1s'
  const s = Math.floor(ms / 1000)
  if (s < 60) return `${s}s`
  const m = Math.floor(s / 60)
  if (m < 60) return `${m}m ${s % 60}s`
  const h = Math.floor(m / 60)
  if (h < 48) return `${h}h ${m % 60}m`
  return `${Math.floor(h / 24)}d ${h % 24}h`
}

export function titleCase(s: string): string {
  return s.replace(/[_.]/g, ' ').replace(/\b\w/g, c => c.toUpperCase())
}

export function downloadText(filename: string, text: string, type = 'application/json') {
  const blob = new Blob([text], { type })
  const url = URL.createObjectURL(blob)
  const a = document.createElement('a')
  a.href = url
  a.download = filename
  document.body.appendChild(a)
  a.click()
  a.remove()
  setTimeout(() => URL.revokeObjectURL(url), 1000)
}
