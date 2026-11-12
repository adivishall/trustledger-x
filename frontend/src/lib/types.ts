// TrustLedger X — typed contracts for /api/v2 (mirrors backend serializers in
// backend/src/tlx/api/TlxApi.cpp). Money is always integer minor units plus a
// backend-formatted decimal string — the browser never does float arithmetic
// on balances.

export interface MoneyValue {
  minor: number
  currency: string
  decimal: string
  display: string
}

export type Role = 'admin' | 'operator' | 'approver' | 'auditor'

export interface UserInfo {
  id: string
  username: string
  displayName: string
  roles: Role[]
  active: boolean
  signingKeyId: string
  permissions?: string[]
}

export interface LoginResponse {
  token: string
  expiresAt: string
  user: UserInfo
}

export interface Page<T> {
  items: T[]
  total: number
  page: number
  pageSize: number
  totalPages: number
}

export interface Account {
  id: string
  holderName: string
  currency: string
  kind: 'customer' | 'internal' | 'external'
  status: 'active' | 'frozen' | 'closed'
  balance: MoneyValue
  perTransactionLimit: MoneyValue | null
  dailyDebitLimit: MoneyValue | null
  createdAt: string
}

export interface JournalLine {
  lineId: number
  journalId: string
  transactionId: string
  accountId: string
  side: 'debit' | 'credit'
  amount: MoneyValue
  createdAt: string
}

export interface AccountDetail extends Account {
  journalBalance: MoneyValue
  reconciled: boolean
  lines: Page<JournalLine>
  transactions: Page<Transaction>
}

export type TxnState =
  | 'draft' | 'pending_validation' | 'pending_approval' | 'approved' | 'scheduled' | 'processing'
  | 'completed' | 'failed' | 'rejected' | 'expired' | 'cancelled' | 'disputed' | 'reversed'

export type TxnKind = 'credit' | 'debit' | 'transfer' | 'refund' | 'reversal'

export interface Transaction {
  id: string
  kind: TxnKind
  state: TxnState
  amount: MoneyValue
  sourceAccountId: string
  destinationAccountId: string
  originalTransactionId: string
  memo: string
  category: string
  createdBy: string
  createdAt: string
  updatedAt: string
  executedAt: string | null
  scheduledFor: string | null
  requiredApprovals: number
  version: number
  digest: string
  refunded: MoneyValue
  failureReason: string
  originDevice: string
  description: string
  replayed?: boolean
}

export interface Approval {
  id: string
  transactionId: string
  version: number
  digest: string
  approverId: string
  decision: 'approve' | 'reject'
  reason: string
  signedAt: string
  expiresAt: string
  publicKeyId: string
  signature: string
  signatureValid: boolean
  status: 'valid' | 'stale_version' | 'expired'
}

export interface ChainEvent {
  seq: number
  eventId: string
  type: string
  subjectId: string
  payload: string
  payloadHash: string
  prevHash: string
  hash: string
  createdAt: string
}

export interface Dispute {
  id: string
  transactionId: string
  openedBy: string
  reason: string
  status: 'open' | 'upheld' | 'rejected'
  resolution: string
  resolvedBy: string
  compensatingTransactionId: string
  openedAtMs: number
  resolvedAtMs: number
  /** State of the compensating refund/reversal ('' when there is none). */
  compensationState?: string
  /** Derived by the server from the compensation's real state. */
  settlement?: 'awaiting_decision' | 'closed_original_stands' | 'awaiting_compensation' | 'settled' | 'compensation_unsuccessful'
}

export interface TransactionDetail extends Transaction {
  approvals: Approval[]
  validApprovals: number
  journal: JournalLine[]
  events: ChainEvent[]
  compensations: Transaction[]
  disputes: Dispute[]
  nextStates: TxnState[]
  canonicalJson: string
}

export interface PendingApproval extends Transaction {
  validApprovals: number
  approvals: Approval[]
  decidedByMe: boolean
  canDecide: boolean
  ageMs: number
}

export interface Finding {
  category: string
  severity: 'critical' | 'high' | 'medium' | 'info'
  seq: number
  eventId: string
  subjectId: string
  expected: string
  actual: string
  detail: string
}

export interface VerificationRun {
  id: string
  strategy: string
  status: 'valid' | 'invalid'
  requestedBy: string
  startedAtMs: number
  completedAtMs: number
  durationMicros: number
  fromSeq: number
  toSeq: number
  eventsChecked: number
  threadsUsed: number
  witnessStatus: string
  rollbackSuspected: boolean
  checkpointTreeSize: number
  findings: Finding[]
}

export interface Checkpoint {
  id: number
  treeSize: number
  headHash: string
  merkleRoot: string
  createdAt: string
  previousCheckpointHash: string
  witnessId: string
  witnessKeyId: string
  signatureValid: boolean
  checkpointHash: string
}

export interface WitnessStatus {
  witnessId: string
  status: string
  detail: string
  witnessedTreeSize: number
  liveTreeSize: number
  publicKey?: string
  keyId?: string
  history?: Checkpoint[]
}

export interface Reconciliation {
  status: 'balanced' | 'discrepancies'
  accountsChecked: number
  journalLines: number
  currencyTotals: Record<string, number>
  findings: Finding[]
  at: string
}

export interface ActivityEntry {
  at: string
  actor: string
  category: string
  message: string
  subjectId: string
  chainSeq: number
  id?: number
}

export interface Overview {
  accounts: number
  /** Customer accounts only (system, internal and envelope-hold accounts excluded). */
  customerAccounts?: number
  /** Sum of customer account balances per currency. */
  aggregateBalanceMinor: Record<string, number>
  /** Funds reserved for offline devices in envelope hold accounts, per currency. */
  reservedInEnvelopesMinor?: Record<string, number>
  internalBalanceMinor?: Record<string, number>
  transactionsByState: Record<string, number>
  transactions: number
  executedVolumeMinor: Record<string, number>
  chainEvents: number
  journalLines: number
  openIncidents: number
  openConflicts: number
  devices: number
  riskIndicators: number
  live: Record<string, number>
  latestVerification: VerificationRun | null
  witnesses: WitnessStatus[]
  eventsSinceCheckpoint: number
  reconciliation: Reconciliation | null
  schedulerError: string
  recentActivity: ActivityEntry[]
}

export interface TimelineEntry {
  atMs: number
  label: string
  detail: string
}

export interface Incident {
  id: string
  sandbox: boolean
  attackType: string
  status: 'open' | 'investigating' | 'closed'
  title: string
  summary: string
  detectedAtMs: number
  affectedTransactions: string[]
  accountImpact: string[]
  findings: Finding[]
  integrityStatus: string
  witnessStatus: string
  checkpointTreeSize: number
  rollbackSuspected: boolean
  evidenceStrength: 'strong' | 'moderate' | 'weak' | 'none'
  evidenceRationale: string
  timeline: TimelineEntry[]
  reproduction: string
  verificationRunId: string
  closedBy: string
  closingNote: string
}

export interface AttackType {
  id: string
  title: string
  description: string
  expectedDetection: string
}

export interface EvidenceCheck {
  name: string
  passed: boolean
  detail: string
}

export interface EvidenceReport {
  status: 'VERIFIED' | 'VERIFIED_UNPINNED' | 'FAILED'
  transactionId: string
  transactionDigest: string
  checkpointTreeSize: number
  checks: EvidenceCheck[]
  warnings: string[]
  text: string
}

export interface Device {
  id: string
  name: string
  publicKey: string
  status: 'online' | 'offline' | 'suspended'
  registeredBy: string
  registeredAtMs: number
  lastSyncAtMs: number
  lastAppliedSeq: number
  lastAppliedHash: string
  baseServerSeq: number
  localHeadSeq?: number
  unsynced?: number
}

export interface Envelope {
  id: string
  deviceId: string
  accountId: string
  holdAccountId: string
  currency: string
  amountMinor: number
  settledMinor: number
  status: 'active' | 'released'
  createdAtMs: number
  expiresAtMs: number
  allocationTxnId: string
  releaseTxnId: string
  deviceRemainingMinor?: number
}

export interface OfflineEventView {
  deviceSeq: number
  eventId: string
  hash: string
  prevHash: string
  signature: string
  outcome: string
  recordedAt: string
  payload: {
    kind: string
    amountMinor: number
    currency: string
    source: string
    destination: string
    envelopeId: string
    baseServerSeq: number
    lamport: number
  }
}

export interface ServerOfflineEvent {
  eventId: string
  deviceSeq: number
  hash: string
  status: string
  txnId: string
  detail: string
  kind: string
  amountMinor: number
  currency: string
  source: string
  destination: string
  envelopeId: string
  receivedAtMs: number
}

export interface SyncSession {
  id: string
  deviceId: string
  status: 'running' | 'completed' | 'interrupted'
  startedAtMs: number
  completedAtMs: number
  received: number
  applied: number
  duplicates: number
  conflicts: number
  rejected: number
  cursorSeq: number
  receipt: string
  receiptSignature: string
}

export interface DeviceDetail extends Device {
  localLog: OfflineEventView[]
  envelopes: Envelope[]
  serverEvents: ServerOfflineEvent[]
  sessions: Page<SyncSession>
}

export interface Conflict {
  id: string
  type: string
  status: 'open' | 'resolved'
  deviceIds: string[]
  eventIds: string[]
  accountId: string
  description: string
  evidence: string
  createdAtMs: number
  resolvedBy: string
  resolvedAtMs: number
  resolution: string
  decisions: string[]
}

export interface AnomalyFlag {
  transactionId: string
  accountId: string
  rule: string
  severity: 'low' | 'medium' | 'high'
  score: number
  explanation: string
  at: string
}

export interface AnalyticsSummary {
  byKind: Record<string, number>
  byState: Record<string, number>
  failureReasons: Record<string, number>
  approvalDelays: {
    decided: number
    pending: number
    averageMs: number
    p50Ms: number
    p90Ms: number
    maxMs: number
    oldestPendingMs: number
  }
  topAccounts: { accountId: string; currency?: string; volumeMinor: number }[]
}

export interface DailyPoint {
  day: string
  completed: number
  failed: number
  volumeMinor: Record<string, number>
}

export interface PolicyRule {
  currency: string
  minAmount: MoneyValue
  requiredApprovals: number
}

export interface Policy {
  rules: PolicyRule[]
  approvalValidityHours: number
  pendingExpiryHours: number
}

export interface Notification {
  id: string
  role: string
  message: string
  subjectId: string
  createdAtMs: number
  read: boolean
}

export interface ImportResult {
  mode: string
  rows: number
  imported: number
  rejected: number
  committed: boolean
  results: { line: number; ok: boolean; message: string; transactionId: string; state: string }[]
}
