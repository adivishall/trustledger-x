// Records the QA ledger's state just before the server is restarted, so that
// restart-and-clone.mjs can prove nothing was lost or changed by the restart.
import fs from 'node:fs'
import path from 'node:path'
import { pathToFileURL } from 'node:url'
import { ARTIFACTS, call, login } from './lib.mjs'

export async function ledgerState() {
  await login('auditor')
  const transactions = (await call('GET', '/transactions?pageSize=1', 'auditor')).data.total
  const chainHead = (await call('GET', '/integrity/chain?limit=1', 'auditor')).data.headSeq
  const accounts = (await call('GET', '/accounts?pageSize=200', 'auditor')).data.items.map(a => [a.id, a.status, a.balance.minor]).sort()
  const approvals = (await call('GET', '/approvals/history?pageSize=1', 'auditor')).data.total
  return { transactions, chainHead, accounts, approvals }
}

if (import.meta.url === pathToFileURL(process.argv[1]).href) {
  const s = await ledgerState()
  fs.writeFileSync(path.join(ARTIFACTS, 'pre-restart.json'), JSON.stringify(s))
  console.log(`RESULT: snapshot of ${s.transactions} transactions, chain head ${s.chainHead}, ${s.accounts.length} accounts`)
}
