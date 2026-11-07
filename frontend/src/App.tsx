import { Layout } from './components/Layout.tsx'
import { Spinner } from './components/ui.tsx'
import { SessionProvider, ToastProvider, useHashRoute, useSession } from './lib/hooks.tsx'
import Accounts from './pages/Accounts.tsx'
import Analytics from './pages/Analytics.tsx'
import AuditTrail from './pages/AuditTrail.tsx'
import Authorization from './pages/Authorization.tsx'
import Evidence from './pages/Evidence.tsx'
import Integrity from './pages/Integrity.tsx'
import Investigations from './pages/Investigations.tsx'
import LegacyLog from './pages/LegacyLog.tsx'
import Login from './pages/Login.tsx'
import Overview from './pages/Overview.tsx'
import SyncCenter from './pages/SyncCenter.tsx'
import Transactions from './pages/Transactions.tsx'

function Routes() {
  const { user, ready } = useSession()
  const [segments] = useHashRoute()
  if (!ready) return <Spinner label="Restoring session" />
  if (!user) return <Login />
  const [page = 'overview', id] = segments
  const content = (() => {
    switch (page) {
      case 'transactions': return <Transactions selectedId={id} />
      case 'accounts': return <Accounts selectedId={id} />
      case 'authorization': return <Authorization />
      case 'integrity': return <Integrity />
      case 'investigations': return <Investigations selectedId={id} />
      case 'evidence': return <Evidence initialTxn={id} />
      case 'sync': return <SyncCenter selectedId={id} />
      case 'analytics': return <Analytics />
      case 'audit': return <AuditTrail />
      case 'legacy': return <LegacyLog />
      default: return <Overview />
    }
  })()
  return <Layout active={page}>{content}</Layout>
}

export default function App() {
  return (
    <ToastProvider>
      <SessionProvider>
        <Routes />
      </SessionProvider>
    </ToastProvider>
  )
}
