// TrustLedger X — integrity coverage shown on the Overview.
//
// Computed from persisted data only (the latest verification run's toSeq and
// each witness's signed tree size), never from in-memory counters that reset
// when the server restarts, so the dashboard can never present an old
// verification as covering events recorded after it.
import type { Overview } from './types.ts'

export interface Coverage {
  /** Events recorded after the latest verification run (0 if none ran). */
  unverified: number
  /** Events not yet covered by every witness's latest checkpoint. */
  unwitnessed: number
  /** True only if the latest run is valid AND covers the whole chain. */
  fullyVerified: boolean
}

export function integrityCoverage(o: Pick<Overview, 'chainEvents' | 'latestVerification' | 'witnesses'>): Coverage {
  const v = o.latestVerification
  const unverified = v ? Math.max(0, o.chainEvents - v.toSeq) : o.chainEvents
  const unwitnessed = o.witnesses.length
    ? Math.max(0, o.chainEvents - Math.min(...o.witnesses.map(w => w.witnessedTreeSize)))
    : o.chainEvents
  return { unverified, unwitnessed, fullyVerified: !!v && v.status === 'valid' && unverified === 0 }
}
