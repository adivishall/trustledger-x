import axios from 'axios'

export interface Transaction {
  seq: number
  txnId: string
  customerName: string
  amountPaise: number
  type: 'credit' | 'debit'
  description: string
  createdAt: string
  integrity: 'unverified' | 'verification_failed'
}

export interface TransactionPage {
  transactions: Transaction[]
  total: number
  page: number
  pageSize: number
}

export interface Summary {
  totalCreditsPaise: number
  totalDebitsPaise: number
  netFlowPaise: number
  balancePaise: number
  totalRecords: number
}

export interface IntegrityReport {
  status: 'valid' | 'invalid'
  completedAt: string
  recordsChecked: number
  validRecords: number
  failedRecords: number
  malformedRecords: number
  brokenLinks: number
  chainEndSeq: number
  findings: { seq: number; txnId: string; category: string; detail: string }[]
}

export interface TamperingAlert {
  id: number
  message: string
  lastSeen: string
  status: 'open' | 'resolved'
}

export interface NewTransaction {
  txnId: string
  type: string
  amount: string
  customerName: string
  description: string
}

type ApiResponse<T> = { ok: true; data: T } | { ok: false; error: string }

export const api = axios.create({
  baseURL: import.meta.env?.VITE_API_BASE_URL || '/api',
  timeout: 15000,
})

async function request<T>(method: 'GET' | 'POST', url: string, data?: NewTransaction): Promise<T> {
  const response = await api.request<ApiResponse<T>>({ method, url, data })
  const body = response.data
  if (!body || typeof body !== 'object' || typeof body.ok !== 'boolean') {
    throw new Error('The server returned an unexpected response. Check the API address and retry.')
  }
  if (!body.ok) throw new Error(body.error)
  if (!('data' in body)) throw new Error('The server response is missing its data.')
  return body.data
}

export const getTransactions = (page = 1) =>
  request<TransactionPage>('GET', `/transactions?page=${page}&pageSize=20`)
export const getSummary = () => request<Summary>('GET', '/transactions/summary')
export const getIntegrityStatus = () =>
  request<{ report: IntegrityReport | null }>('GET', '/integrity/status')
export const getAlerts = () =>
  request<{ alerts: TamperingAlert[] }>('GET', '/alerts')
export const createTransaction = (transaction: NewTransaction) =>
  request<Transaction>('POST', '/transactions', transaction)
export const verifyIntegrity = () => request<IntegrityReport>('POST', '/integrity/verify')

export function errorMessage(error: unknown): string {
  if (axios.isAxiosError(error)) {
    if (typeof error.response?.data?.error === 'string') return error.response.data.error
    if (!error.response || error.response.status === 502 || error.response.status === 503) {
      return 'Could not reach the backend. Start the backend server and retry.'
    }
  }
  return error instanceof Error ? error.message : 'The request failed. Please retry.'
}

const currency = new Intl.NumberFormat('en-IN', { style: 'currency', currency: 'INR' })
export const formatMoney = (paise: number) => currency.format(paise / 100)

// Reports describe the last verification, not an ongoing guarantee. New rows
// must remain unverified until a report actually covers their sequence number.
export function lastVerification(transaction: Transaction, report: IntegrityReport | null) {
  if (transaction.integrity === 'verification_failed') return 'failed'
  if (!report || transaction.seq > report.chainEndSeq) return 'unverified'
  if (report.findings.some(finding => finding.seq === transaction.seq && finding.txnId === transaction.txnId)) {
    return 'failed'
  }
  return 'valid'
}
