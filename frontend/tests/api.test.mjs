import assert from 'node:assert/strict'
import test from 'node:test'
import { api, getTransactions, getSummary, getIntegrityStatus, getAlerts, createTransaction, verifyIntegrity, errorMessage, formatMoney, lastVerification } from '../src/api.ts'

const respond = data => config => Promise.resolve({ data, status: 200, statusText: 'OK', headers: {}, config })

test('dashboard endpoints unwrap the backend envelope and retain field names', async () => {
  const payloads = {
    '/transactions?page=2&pageSize=20': { transactions: [{ txnId: 'T1', amountPaise: 1234 }], total: 21, page: 2, pageSize: 20 },
    '/transactions/summary': { totalCreditsPaise: 1234, balancePaise: 1234 },
    '/integrity/status': { report: null },
    '/alerts': { alerts: [{ id: 1, status: 'open', lastSeen: '2026-01-01T00:00:00Z' }] },
  }
  api.defaults.adapter = config => {
    assert.equal(config.method, 'get')
    assert.equal(config.baseURL, '/api')
    assert.ok(payloads[config.url])
    return respond({ ok: true, data: payloads[config.url] })(config)
  }
  assert.deepEqual(await getTransactions(2), payloads['/transactions?page=2&pageSize=20'])
  assert.deepEqual(await getSummary(), payloads['/transactions/summary'])
  assert.deepEqual(await getIntegrityStatus(), { report: null })
  assert.deepEqual(await getAlerts(), payloads['/alerts'])
})

test('creation sends decimal strings and leaves timestamp/integrity to the backend', async () => {
  const draft = { txnId: 'T1', amount: '12.34', type: 'credit', customerName: 'Ada', description: '' }
  api.defaults.adapter = config => {
    assert.equal(config.method, 'post')
    assert.equal(config.url, '/transactions')
    assert.deepEqual(JSON.parse(config.data), draft)
    return respond({ ok: true, data: { txnId: 'T1', amountPaise: 1234 } })(config)
  }
  assert.equal((await createTransaction(draft)).amountPaise, 1234)
})

test('verification returns the report inside data', async () => {
  api.defaults.adapter = config => {
    assert.equal(config.method, 'post')
    assert.equal(config.url, '/integrity/verify')
    return respond({ ok: true, data: { status: 'valid', recordsChecked: 2 } })(config)
  }
  assert.deepEqual(await verifyIntegrity(), { status: 'valid', recordsChecked: 2 })
})

test('API failures and HTML responses surface useful errors', async () => {
  api.defaults.adapter = respond({ ok: false, error: 'Transaction ID already exists.' })
  await assert.rejects(getSummary, /already exists/)
  api.defaults.adapter = respond('<html>not an API</html>')
  await assert.rejects(getSummary, /unexpected response/)
  assert.match(errorMessage({ isAxiosError: true }), /backend/)
  assert.equal(errorMessage({ isAxiosError: true, response: { data: { error: 'Amount is required.' } } }), 'Amount is required.')
})

test('money uses INR and converts integer paise exactly once', () => {
  assert.equal(formatMoney(1234), '₹12.34')
  assert.equal(formatMoney(0), '₹0.00')
  assert.equal(formatMoney(-1234), '-₹12.34')
})

test('last verification never marks new records as verified', () => {
  const row = { txnId: 'T1', seq: 1, integrity: 'unverified' }
  const report = { chainEndSeq: 1, findings: [] }
  assert.equal(lastVerification(row, null), 'unverified')
  assert.equal(lastVerification(row, report), 'valid')
  assert.equal(lastVerification({ ...row, seq: 2 }, report), 'unverified')
  assert.equal(lastVerification({ ...row, integrity: 'verification_failed' }, report), 'failed')
  assert.equal(lastVerification(row, { ...report, findings: [{ seq: 1, txnId: 'T1' }] }), 'failed')
})
