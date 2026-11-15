// Overview integrity coverage: never report a stale verification as current,
// and count unwitnessed events from persisted witness tree sizes.
import assert from 'node:assert/strict'
import test from 'node:test'
import { integrityCoverage } from '../src/lib/coverage.ts'

const run = (toSeq: number, status: 'valid' | 'invalid' = 'valid') => ({ toSeq, status }) as never
const witness = (signed: number) => ({ witnessedTreeSize: signed }) as never

test('a verification older than the chain head is not "fully verified"', () => {
  const c = integrityCoverage({ chainEvents: 249, latestVerification: run(187), witnesses: [witness(235)] })
  assert.equal(c.unverified, 62)
  assert.equal(c.unwitnessed, 14)
  assert.equal(c.fullyVerified, false)
})

test('a valid run covering the head is fully verified', () => {
  const c = integrityCoverage({ chainEvents: 83, latestVerification: run(83), witnesses: [witness(83)] })
  assert.deepEqual(c, { unverified: 0, unwitnessed: 0, fullyVerified: true })
})

test('an invalid run is never fully verified, and no run means everything is unverified', () => {
  assert.equal(integrityCoverage({ chainEvents: 10, latestVerification: run(10, 'invalid'), witnesses: [] }).fullyVerified, false)
  const none = integrityCoverage({ chainEvents: 10, latestVerification: null as never, witnesses: [] })
  assert.equal(none.unverified, 10)
  assert.equal(none.unwitnessed, 10)
})

test('the least advanced witness determines unwitnessed events', () => {
  assert.equal(integrityCoverage({ chainEvents: 50, latestVerification: run(50), witnesses: [witness(50), witness(41)] }).unwitnessed, 9)
})
