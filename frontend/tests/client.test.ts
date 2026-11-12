// TrustLedger X frontend unit tests: exact money formatting, amount
// validation mirroring backend precision rules, and the API envelope client.
import assert from 'node:assert/strict'
import test from 'node:test'
import { amountError, formatMinor, groupIndian, shortHash } from '../src/lib/format.ts'
import { ApiError, request, setToken } from '../src/lib/client.ts'

test('money is formatted from integer minor units without float rounding', () => {
  assert.equal(formatMinor(12345678901, 'INR'), '₹12,34,56,789.01')
  assert.equal(formatMinor(-5, 'INR'), '−₹0.05')
  assert.equal(formatMinor(1500, 'JPY'), '¥1,500')
  assert.equal(formatMinor(1234, 'KWD'), 'KD 1.234')
  assert.equal(formatMinor(30, 'USD'), '$0.30')
  assert.equal(groupIndian('1000000'), '10,00,000')
})

test('amount validation follows ISO 4217 precision and refuses to round', () => {
  assert.equal(amountError('1250.50', 'INR'), null)
  assert.match(amountError('1.005', 'INR') ?? '', /at most 2/)
  assert.match(amountError('10.5', 'JPY') ?? '', /at most 0/)
  assert.equal(amountError('1.234', 'KWD'), null)
  assert.match(amountError('1e5', 'INR') ?? '', /plain number/)
  assert.match(amountError('0.00', 'INR') ?? '', /greater than zero/)
  assert.equal(shortHash('a'.repeat(64), 6), 'aaaaaa…aaaa')
})

function fakeFetch(status: number, body: unknown, seen: { headers?: Record<string, string>; url?: string } = {}) {
  return (async (url: string, init: RequestInit) => {
    seen.url = url
    seen.headers = init.headers as Record<string, string>
    return new Response(typeof body === 'string' ? body : JSON.stringify(body), { status })
  }) as unknown as typeof fetch
}

test('client unwraps {ok,data}, sends the bearer token and maps typed errors', async () => {
  const seen: { headers?: Record<string, string>; url?: string } = {}
  setToken('tok-123')
  const data = await request<{ x: number }>('GET', '/overview', undefined, {}, fakeFetch(200, { ok: true, data: { x: 7 } }, seen))
  assert.deepEqual(data, { x: 7 })
  assert.equal(seen.headers?.Authorization, 'Bearer tok-123')
  assert.equal(seen.url, '/api/v2/overview')
  await assert.rejects(request('POST', '/transactions', {}, {}, fakeFetch(422, { ok: false, code: 'insufficient_funds', error: 'Insufficient funds' })),
    (e: unknown) => e instanceof ApiError && e.status === 422 && e.code === 'insufficient_funds')
  await assert.rejects(request('GET', '/x', undefined, {}, (async () => { throw new TypeError('down') }) as unknown as typeof fetch),
    (e: unknown) => e instanceof ApiError && e.code === 'network')
  // Raw documents (evidence packages) and markdown pass through.
  assert.deepEqual(await request('GET', '/evidence/T', undefined, {}, fakeFetch(200, { schema: 'tlx-evidence/1' })), { schema: 'tlx-evidence/1' })
  assert.equal(await request('GET', '/report', undefined, {}, fakeFetch(200, '# Report')), '# Report')
  setToken(null)
})

test('a network failure explains how to start the local server (not a stale port)', async () => {
  const failing = (() => Promise.reject(new TypeError('fetch failed'))) as unknown as typeof fetch
  await assert.rejects(request('GET', '/health', undefined, {}, failing), (e: unknown) =>
    e instanceof ApiError && e.code === 'network' && /start-local-trustledger\.sh/.test(e.message) && !/8080/.test(e.message))
})
