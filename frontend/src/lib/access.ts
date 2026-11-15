// Which permission a page needs (any one of the listed permissions grants
// access). The sidebar and the router both read this table, so a page that is
// hidden from the navigation is also refused when its URL is typed directly —
// without firing API requests the server would answer with 403.
// The server enforces the same permissions on every endpoint; this table only
// keeps the interface consistent with it.
export const pagePermissions: Record<string, readonly string[] | undefined> = {
  overview: undefined,
  transactions: ['view_transactions'],
  accounts: ['view_transactions'],
  authorization: ['view_transactions'],
  integrity: ['verify_integrity'],
  investigations: ['run_forensics'],
  evidence: undefined,              // verifying a package is open to every signed-in user
  sync: ['manage_devices', 'resolve_conflicts'],
  analytics: ['view_analytics'],
  audit: ['view_audit'],
  legacy: undefined,
}

export function canOpen(page: string, can: (permission: string) => boolean): boolean {
  const needed = pagePermissions[page]
  return !needed || needed.some(can)
}
