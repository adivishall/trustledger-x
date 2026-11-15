// TrustLedger X — /api/v2 client.
//
// * One request() function: attaches the bearer token, unwraps the
//   {ok, data} envelope, and turns every failure into an ApiError carrying
//   the backend's machine code + human message.
// * The token lives only in memory and sessionStorage (cleared when the tab
//   closes). No keys or secrets are ever sent to or stored in the browser;
//   approval signing happens server-side with the user's unlocked key.

import type {
  Account, AccountDetail, ActivityEntry, AnalyticsSummary, AnomalyFlag, AttackType, Checkpoint, ChainEvent,
  Conflict, DailyPoint, Device, DeviceDetail, Dispute, Envelope, EvidenceReport, ImportResult, Incident, LoginResponse,
  Notification, OfflineEventView, Overview, Page, PendingApproval, Policy, Reconciliation, SyncSession, Transaction,
  TransactionDetail, UserInfo, VerificationRun, WitnessStatus, Approval,
} from './types.ts'

export class ApiError extends Error {
  readonly status: number
  readonly code: string
  constructor(status: number, code: string, message: string) {
    super(message)
    this.status = status
    this.code = code
  }
}

const TOKEN_KEY = 'tlx.session'
let token: string | null = null
let onUnauthorized: (() => void) | null = null

export function setToken(value: string | null) {
  token = value
  try {
    if (value) sessionStorage.setItem(TOKEN_KEY, value)
    else sessionStorage.removeItem(TOKEN_KEY)
  } catch { /* storage unavailable: keep in memory only */ }
}

export function restoreToken(): string | null {
  try {
    token = sessionStorage.getItem(TOKEN_KEY)
  } catch {
    token = null
  }
  return token
}

export function setUnauthorizedHandler(handler: (() => void) | null) {
  onUnauthorized = handler
}

const base = (import.meta.env?.VITE_API_BASE_URL ?? '') + '/api/v2'

type Method = 'GET' | 'POST' | 'PUT'

export async function request<T>(method: Method, path: string, body?: unknown, extraHeaders: Record<string, string> = {},
  fetchImpl: typeof fetch = fetch): Promise<T> {
  const headers: Record<string, string> = { Accept: 'application/json', ...extraHeaders }
  if (body !== undefined) headers['Content-Type'] = 'application/json'
  if (token) headers.Authorization = `Bearer ${token}`
  let response: Response
  try {
    response = await fetchImpl(base + path, { method, headers, body: body === undefined ? undefined : JSON.stringify(body) })
  } catch {
    throw new ApiError(0, 'network', 'Cannot reach the TrustLedger X server. Is it still running? Start it with scripts/start-local-trustledger.sh.')
  }
  const text = await response.text()
  let parsed: unknown = null
  try {
    parsed = text ? JSON.parse(text) : null
  } catch {
    if (response.ok) return text as unknown as T     // markdown/text endpoints
    throw new ApiError(response.status, 'bad_response', `Unexpected response (${response.status}).`)
  }
  if (response.status === 401 && onUnauthorized) onUnauthorized()
  if (parsed && typeof parsed === 'object' && 'ok' in parsed) {
    const env = parsed as { ok: boolean; data?: T; error?: string; code?: string }
    if (!env.ok) throw new ApiError(response.status, env.code ?? 'error', env.error ?? 'Request failed.')
    return env.data as T
  }
  if (!response.ok) throw new ApiError(response.status, 'error', `Request failed (${response.status}).`)
  return parsed as T     // raw JSON documents, e.g. evidence packages
}

export function errorText(e: unknown): string {
  if (e instanceof ApiError) return e.message
  if (e instanceof Error) return e.message
  return 'Something went wrong. Please retry.'
}

const qs = (params: Record<string, string | number | undefined>) => {
  const p = Object.entries(params).filter(([, v]) => v !== undefined && v !== '')
  return p.length ? '?' + p.map(([k, v]) => `${encodeURIComponent(k)}=${encodeURIComponent(String(v))}`).join('&') : ''
}

// ---------------------------------------------------------------- endpoints
export interface ServerHealth { status: string; sandbox: boolean; deviceAttackSimulation?: boolean; legacyLogger?: boolean }

export const tlx = {
  health: () => request<ServerHealth>('GET', '/health'),
  login: (username: string, password: string) => request<LoginResponse>('POST', '/auth/login', { username, password }),
  logout: () => request<boolean>('POST', '/auth/logout'),
  me: () => request<UserInfo>('GET', '/auth/me'),
  directory: () => request<UserInfo[]>('GET', '/directory'),
  createUser: (u: { username: string; displayName: string; roles: string[]; password: string }) =>
    request<UserInfo>('POST', '/users', u),
  setUserActive: (id: string, active: boolean) => request<boolean>('POST', `/users/${id}/active`, { active }),

  overview: () => request<Overview>('GET', '/overview'),
  notifications: () => request<Notification[]>('GET', '/notifications'),
  audit: (page = 1, subject = '') => request<Page<ActivityEntry>>('GET', '/audit' + qs({ page, pageSize: 50, subject })),

  accounts: (page = 1, kind = '', status = '', q = '') =>
    request<Page<Account>>('GET', '/accounts' + qs({ page, pageSize: 50, kind, status, q })),
  account: (id: string, page = 1) => request<AccountDetail>('GET', `/accounts/${id}` + qs({ page, pageSize: 15 })),
  openAccount: (holderName: string, currency: string, kind = 'customer') =>
    request<Account>('POST', '/accounts', { holderName, currency, kind }),
  accountStatus: (id: string, action: 'freeze' | 'unfreeze' | 'close') =>
    request<Account>('POST', `/accounts/${id}/status`, { action }),
  accountLimits: (id: string, perTransaction: string, daily: string) =>
    request<Account>('POST', `/accounts/${id}/limits`, { perTransaction, daily }),

  transactions: (filter: Record<string, string | number | undefined>) =>
    request<Page<Transaction>>('GET', '/transactions' + qs(filter)),
  transaction: (id: string) => request<TransactionDetail>('GET', `/transactions/${id}`),
  createTransaction: (body: Record<string, string>, idempotencyKey: string) =>
    request<Transaction>('POST', '/transactions', body, { 'Idempotency-Key': idempotencyKey }),
  execute: (id: string) => request<Transaction>('POST', `/transactions/${id}/execute`),
  approve: (id: string, reason: string) => request<Transaction>('POST', `/transactions/${id}/approve`, { reason }),
  reject: (id: string, reason: string) => request<Transaction>('POST', `/transactions/${id}/reject`, { reason }),
  amend: (id: string, amount: string, memo?: string) =>
    request<Transaction>('POST', `/transactions/${id}/amend`, memo === undefined ? { amount } : { amount, memo }),
  cancel: (id: string, reason: string) => request<Transaction>('POST', `/transactions/${id}/cancel`, { reason }),
  refund: (id: string, amount: string, memo: string) => request<Transaction>('POST', `/transactions/${id}/refund`, { amount, memo }),
  reverse: (id: string, memo: string) => request<Transaction>('POST', `/transactions/${id}/reverse`, { memo }),
  dispute: (id: string, reason: string) => request<Dispute>('POST', `/transactions/${id}/dispute`, { reason }),

  pendingApprovals: () => request<PendingApproval[]>('GET', '/approvals/pending'),
  approvalHistory: (page = 1) => request<Page<Approval>>('GET', '/approvals/history' + qs({ page, pageSize: 25 })),
  policy: () => request<Policy>('GET', '/policy'),
  updatePolicy: (p: { rules: { currency: string; minAmount: string; requiredApprovals: number }[]; approvalValidityHours: number; pendingExpiryHours: number }) =>
    request<boolean>('PUT', '/policy', p),
  disputes: (status = '') => request<Page<Dispute>>('GET', '/disputes' + qs({ status, pageSize: 50 })),
  resolveDispute: (id: string, upheld: boolean, resolution: string) =>
    request<Dispute>('POST', `/disputes/${id}/resolve`, { upheld, resolution }),

  strategies: () => request<{ name: string; description: string }[]>('GET', '/integrity/strategies'),
  verify: (strategy: string) => request<VerificationRun>('POST', '/integrity/verify', { strategy }),
  runs: (page = 1) => request<Page<VerificationRun>>('GET', '/integrity/runs' + qs({ page, pageSize: 15 })),
  chain: (to?: number, limit = 24) =>
    request<{ events: ChainEvent[]; headSeq: number; latestCheckpoint: Checkpoint | null }>('GET', '/integrity/chain' + qs({ to, limit })),
  checkpoints: () => request<Checkpoint[]>('GET', '/integrity/checkpoints'),
  checkpointNow: () => request<Checkpoint[]>('POST', '/integrity/checkpoints'),
  witnesses: () => request<WitnessStatus[]>('GET', '/integrity/witnesses'),
  reconciliation: () => request<Reconciliation>('GET', '/integrity/reconciliation'),

  attacks: () => request<AttackType[]>('GET', '/forensics/attacks'),
  simulate: (attack: string) => request<Incident>('POST', '/forensics/simulate', { attack }),
  investigate: () => request<{ clean: boolean; incident: Incident | null }>('POST', '/forensics/investigate'),
  incidents: (status = '', scope = '') => request<Page<Incident>>('GET', '/forensics/incidents' + qs({ status, scope, pageSize: 50 })),
  incident: (id: string) => request<Incident>('GET', `/forensics/incidents/${id}`),
  incidentReport: (id: string) => request<string>('GET', `/forensics/incidents/${id}/report`),
  closeIncident: (id: string, note: string) => request<Incident>('POST', `/forensics/incidents/${id}/close`, { note }),

  evidence: (txnId: string) => request<unknown>('GET', `/evidence/${txnId}`),
  anchors: () => request<{ witnessKeys: string[]; organizationKeys: string[] }>('GET', '/evidence/anchors'),
  verifyEvidence: (pkg: unknown, anchors: 'deployment' | 'none', witnessKeys: string[] = [], organizationKeys: string[] = []) =>
    request<EvidenceReport>('POST', '/evidence/verify', { package: pkg, anchors, witnessKeys, organizationKeys }),

  devices: () => request<Device[]>('GET', '/sync/devices'),
  device: (id: string) => request<DeviceDetail>('GET', `/sync/devices/${id}`),
  provisionDevice: (name: string) => request<Device>('POST', '/sync/devices', { name }),
  setOnline: (id: string, online: boolean) => request<Device>('POST', `/sync/devices/${id}/online`, { online }),
  reinstate: (id: string) => request<Device>('POST', `/sync/devices/${id}/reinstate`),
  recordOffline: (id: string, body: { amount: string; sourceAccountId: string; destinationAccountId: string; kind: string }) =>
    request<OfflineEventView>('POST', `/sync/devices/${id}/offline-transactions`, body),
  sync: (id: string, opts: { interruptAfter?: number; dropReceipt?: boolean }) =>
    request<SyncSession>('POST', `/sync/devices/${id}/sync`, opts),
  allocateEnvelope: (id: string, accountId: string, amount: string, validityHours: number) =>
    request<Envelope>('POST', `/sync/devices/${id}/envelopes`, { accountId, amount, validityHours }),
  releaseEnvelope: (id: string) => request<Envelope>('POST', `/sync/envelopes/${id}/release`),
  equivocate: (id: string, deviceSeq: number, amount: string, sourceAccountId: string, destinationAccountId: string) =>
    request<OfflineEventView>('POST', `/sync/devices/${id}/equivocate`, { deviceSeq, amount, sourceAccountId, destinationAccountId }),
  conflicts: (status = '') => request<Page<Conflict>>('GET', '/sync/conflicts' + qs({ status, pageSize: 50 })),
  resolveConflict: (id: string, decisions: Record<string, 'accept' | 'reject'>, note: string) =>
    request<Conflict>('POST', `/sync/conflicts/${id}/resolve`, { decisions, note }),

  analyticsSummary: () => request<AnalyticsSummary>('GET', '/analytics/summary'),
  daily: (days = 30) => request<DailyPoint[]>('GET', '/analytics/daily' + qs({ days })),
  anomalies: () => request<AnomalyFlag[]>('GET', '/analytics/anomalies'),

  importCsv: (csv: string, mode: string) => request<ImportResult>('POST', '/imports', { csv, mode }),
  backups: () => request<{ path: string; createdAt: string; chainHeadSeq: number; plaintextSha256: string; bytes: number }[]>('GET', '/backups'),
  createBackup: () => request<{ path: string; chainHeadSeq: number; bytes: number }>('POST', '/backups'),
  auditReport: () => request<{ path: string }>('POST', '/reports/audit'),
}

export function newIdempotencyKey(): string {
  const bytes = new Uint8Array(12)
  crypto.getRandomValues(bytes)
  return Array.from(bytes, b => b.toString(16).padStart(2, '0')).join('')
}
