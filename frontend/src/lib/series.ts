// Daily series helpers. The API returns only the days that had activity;
// charts show every calendar day (UTC, the server's day boundary) in the
// selected period, with zero for quiet days, so bar widths and gaps are honest.

export function lastUtcDays(days: number, now: Date = new Date()): string[] {
  const out: string[] = []
  const end = Date.UTC(now.getUTCFullYear(), now.getUTCMonth(), now.getUTCDate())
  for (let i = days - 1; i >= 0; i--) out.push(new Date(end - i * 86_400_000).toISOString().slice(0, 10))
  return out
}

export function fillDays<T extends { day: string }>(points: readonly T[], days: number, empty: (day: string) => T, now?: Date): T[] {
  const byDay = new Map(points.map(p => [p.day, p]))
  return lastUtcDays(days, now).map(d => byDay.get(d) ?? empty(d))
}
