import assert from 'node:assert/strict'
import { test } from 'node:test'
import { fillDays, lastUtcDays } from '../src/lib/series.ts'

test('lastUtcDays returns N consecutive UTC days ending today', () => {
  const now = new Date('2026-11-09T01:30:00+05:30')   // still 8 Nov in UTC
  assert.deepEqual(lastUtcDays(3, now), ['2026-11-06', '2026-11-07', '2026-11-08'])
})

test('fillDays keeps real points and fills quiet days with the empty value', () => {
  const now = new Date('2026-11-08T12:00:00Z')
  const out = fillDays([{ day: '2026-11-07', n: 4 }, { day: '2026-10-01', n: 9 }], 3, day => ({ day, n: 0 }), now)
  assert.deepEqual(out, [{ day: '2026-11-06', n: 0 }, { day: '2026-11-07', n: 4 }, { day: '2026-11-08', n: 0 }])
})
