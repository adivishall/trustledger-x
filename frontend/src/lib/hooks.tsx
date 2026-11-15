// Shared React plumbing: hash router, session context, async data loading,
// toasts. Kept dependency-free (no router/state libraries needed for this size).
import { createContext, useCallback, useContext, useEffect, useMemo, useRef, useState, type ReactNode } from 'react'
import { errorText, restoreToken, setToken, setUnauthorizedHandler, tlx } from './client.ts'
import type { UserInfo } from './types.ts'

// ------------------------------------------------------------------ router
export function useHashRoute(): [string[], (path: string) => void] {
  const parse = () => window.location.hash.replace(/^#\/?/, '').split('/').filter(Boolean).map(decodeURIComponent)
  const [segments, setSegments] = useState<string[]>(parse)
  useEffect(() => {
    const onChange = () => setSegments(parse())
    window.addEventListener('hashchange', onChange)
    return () => window.removeEventListener('hashchange', onChange)
  }, [])
  const navigate = useCallback((path: string) => { window.location.hash = path.startsWith('/') ? path : '/' + path }, [])
  return [segments, navigate]
}

export function go(path: string) {
  window.location.hash = path.startsWith('/') ? path : '/' + path
}

// ----------------------------------------------------------------- session
interface SessionValue {
  user: UserInfo | null
  ready: boolean
  login: (username: string, password: string) => Promise<void>
  logout: () => Promise<void>
  can: (permission: string) => boolean
}

const SessionContext = createContext<SessionValue | null>(null)

export function SessionProvider({ children }: { children: ReactNode }) {
  const [user, setUser] = useState<UserInfo | null>(null)
  const [ready, setReady] = useState(false)

  useEffect(() => {
    setUnauthorizedHandler(() => { setToken(null); setUser(null) })
    if (!restoreToken()) { setReady(true); return }
    tlx.me().then(setUser).catch(() => setToken(null)).finally(() => setReady(true))
    return () => setUnauthorizedHandler(null)
  }, [])

  const login = useCallback(async (username: string, password: string) => {
    const res = await tlx.login(username, password)
    setToken(res.token)
    setUser(res.user)
  }, [])
  const logout = useCallback(async () => {
    try { await tlx.logout() } catch { /* session may already be gone */ }
    setToken(null)
    setUser(null)
  }, [])
  const can = useCallback((p: string) => !!user?.permissions?.includes(p), [user])
  const value = useMemo(() => ({ user, ready, login, logout, can }), [user, ready, login, logout, can])
  return <SessionContext.Provider value={value}>{children}</SessionContext.Provider>
}

export function useSession(): SessionValue {
  const ctx = useContext(SessionContext)
  if (!ctx) throw new Error('useSession outside SessionProvider')
  return ctx
}

// ------------------------------------------------------------------ async
export interface AsyncState<T> {
  data: T | undefined
  error: string
  loading: boolean
  reload: () => void
}

// Loads data when deps change; keeps previous data while reloading so the UI
// does not flash; ignores responses from superseded requests.
export function useAsync<T>(fn: () => Promise<T>, deps: unknown[]): AsyncState<T> {
  const [data, setData] = useState<T>()
  const [error, setError] = useState('')
  const [loading, setLoading] = useState(true)
  const [tick, setTick] = useState(0)
  const seq = useRef(0)
  useEffect(() => {
    const id = ++seq.current
    setLoading(true)
    fn().then(d => { if (id === seq.current) { setData(d); setError('') } })
      .catch(e => { if (id === seq.current) setError(errorText(e)) })
      .finally(() => { if (id === seq.current) setLoading(false) })
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [...deps, tick])
  const reload = useCallback(() => setTick(t => t + 1), [])
  return { data, error, loading, reload }
}

// ------------------------------------------------------------------ toasts
export interface Toast { id: number; tone: 'success' | 'error' | 'info'; message: string }
const ToastContext = createContext<(tone: Toast['tone'], message: string) => void>(() => {})

export function ToastProvider({ children }: { children: ReactNode }) {
  const [toasts, setToasts] = useState<Toast[]>([])
  const push = useCallback((tone: Toast['tone'], message: string) => {
    const id = Date.now() + Math.random()
    setToasts(t => [...t, { id, tone, message }].slice(-3))   // at most three on screen
    setTimeout(() => setToasts(t => t.filter(x => x.id !== id)), tone === 'error' ? 7000 : 4000)
  }, [])
  return (
    <ToastContext.Provider value={push}>
      {children}
      <div aria-live="polite" className="fixed bottom-4 right-4 z-[60] flex w-[min(420px,calc(100vw-2rem))] flex-col gap-2">
        {toasts.map(t => (
          <div key={t.id} role={t.tone === 'error' ? 'alert' : 'status'}
            className={`flex items-start gap-3 rounded-lg border px-4 py-3 text-sm shadow-lg ${t.tone === 'error' ? 'border-rose-200 bg-rose-50 text-rose-900'
              : t.tone === 'success' ? 'border-emerald-200 bg-emerald-50 text-emerald-900' : 'border-slate-200 bg-white text-slate-800'}`}>
            <span className="min-w-0 flex-1 break-words">{t.message}</span>
            <button type="button" aria-label="Dismiss notification" className="-mr-1 rounded px-1 leading-none opacity-60 hover:opacity-100"
              onClick={() => setToasts(all => all.filter(x => x.id !== t.id))}>×</button>
          </div>
        ))}
      </div>
    </ToastContext.Provider>
  )
}

export function useToast() {
  return useContext(ToastContext)
}

// Runs an action with busy state + toast feedback; returns the result or undefined.
export function useAction() {
  const toast = useToast()
  const [busy, setBusy] = useState(false)
  const run = useCallback(async <T,>(fn: () => Promise<T>, success?: string | ((r: T) => string)) => {
    setBusy(true)
    try {
      const r = await fn()
      if (success) toast('success', typeof success === 'function' ? success(r) : success)
      return r
    } catch (e) {
      toast('error', errorText(e))
      return undefined
    } finally {
      setBusy(false)
    }
  }, [toast])
  return { busy, run }
}
