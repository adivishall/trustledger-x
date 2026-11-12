// Visit every page as each role at three viewport sizes on the QA instance; record console errors,
// failed requests, horizontal overflow and take screenshots. Never targets port 18080.
import fs from 'node:fs'
import path from 'node:path'
import { ARTIFACTS, BASE, loadChromium, creds } from './lib.mjs'

const SHOTS = path.join(ARTIFACTS, 'survey')
fs.mkdirSync(SHOTS, { recursive: true })
const sizes = (process.env.SIZES ?? '1440x900,1280x800,390x844').split(',').map(s => s.split('x').map(Number))
const roles = (process.env.ROLES ?? 'admin,operator,approver1,auditor').split(',')
const pages = ['overview', 'transactions', 'accounts', 'authorization', 'integrity', 'investigations', 'evidence', 'sync', 'analytics', 'audit', 'legacy']
const issues = []
const chromium = await loadChromium()
if (!chromium) { console.log('BROWSER TESTS SKIPPED: set TLX_PLAYWRIGHT to an installed playwright/index.mjs'); process.exit(3) }
const browser = await chromium.launch()

async function loginCtx(user, [w, h]) {
  const ctx = await browser.newContext({ viewport: { width: w, height: h }, deviceScaleFactor: 1 })
  const page = await ctx.newPage()
  page.on('console', m => { if (m.type() === 'error' || m.type() === 'warning') issues.push(`${user}@${w} console.${m.type()}: ${m.text().slice(0, 200)} [${page.url()}]`) })
  page.on('pageerror', e => issues.push(`${user}@${w} pageerror: ${e.message} [${page.url()}]`))
  page.on('requestfailed', r => issues.push(`${user}@${w} requestfailed: ${r.url()} ${r.failure()?.errorText}`))
  page.on('response', r => { if (r.status() >= 500 || (r.status() >= 400 && !r.url().includes('/auth/login'))) issues.push(`${user}@${w} HTTP ${r.status()} ${r.request().method()} ${r.url().replace(BASE, '')} [${page.url().split('#')[1]}]`) })
  await page.goto(BASE + '/')
  await page.getByLabel(/username/i).fill(user)
  await page.getByLabel(/password/i).fill(creds[user])
  await page.getByRole('button', { name: /sign in/i }).click()
  await page.waitForSelector('nav[aria-label="Main"]', { timeout: 10000 })
  return { ctx, page }
}

for (const size of sizes) {
  for (const user of roles) {
    const { ctx, page } = await loginCtx(user, size)
    const visible = await page.$$eval('nav[aria-label="Main"] a', as => as.map(a => a.getAttribute('href')))
    for (const p of pages) {
      await page.goto(`${BASE}/#/${p}`)
      await page.waitForLoadState('networkidle').catch(() => {})
      await page.waitForTimeout(400)
      const ov = await page.evaluate(() => {
        const docOver = document.documentElement.scrollWidth - window.innerWidth
        const wide = []
        for (const el of document.querySelectorAll('main *')) {
          const r = el.getBoundingClientRect()
          if (r.right > window.innerWidth + 1 && r.width > 0 && getComputedStyle(el).position !== 'fixed') {
            let p = el.parentElement, clipped = false
            while (p) { const o = getComputedStyle(p).overflowX; if (o === 'auto' || o === 'scroll' || o === 'hidden') { clipped = true; break } p = p.parentElement }
            if (!clipped) wide.push(el.tagName + '.' + String(el.className).slice(0, 40))
          }
        }
        const text = document.querySelector('main')?.innerText ?? ''
        return { docOver, wide: wide.slice(0, 4), placeholder: /\blorem\b|\bTODO\b|\bundefined\b|\bNaN\b|\[object Object\]/.test(text) ? text.match(/.{0,40}(lorem|TODO|undefined|NaN|\[object Object\]).{0,40}/i)?.[0] : null }
      })
      if (ov.docOver > 0) issues.push(`${user}@${size[0]} ${p}: page scrolls horizontally by ${ov.docOver}px`)
      if (ov.wide.length) issues.push(`${user}@${size[0]} ${p}: unclipped overflow ${ov.wide.join(', ')}`)
      if (ov.placeholder) issues.push(`${user}@${size[0]} ${p}: suspicious text "${ov.placeholder}"`)
      const allowed = visible.includes(`#/${p}`) || p === 'overview'
      if (user === 'admin' || allowed) await page.screenshot({ path: `${SHOTS}/${user}-${size[0]}-${p}.png`, fullPage: size[0] < 500 ? false : true })
      if (!allowed) {
        const t = await page.locator('main').innerText()
        issues.push(`INFO ${user} direct-nav to hidden page ${p}: ${t.replace(/\s+/g, ' ').slice(0, 120)}`)
      }
    }
    issues.push(`INFO ${user}@${size[0]} nav: ${visible.join(' ')}`)
    await ctx.close()
  }
}
await browser.close()
fs.writeFileSync(path.join(ARTIFACTS, 'ui-survey-issues.txt'), issues.join('\n') + '\n')
const real = issues.filter(i => !i.startsWith('INFO'))
console.log(real.join('\n'))
console.log(`\nRESULT: ${real.length} issue(s) across ${roles.length} roles x ${pages.length} pages x ${sizes.length} sizes (console errors, failed requests, HTTP >= 400, horizontal overflow, suspicious text)`)
if (real.length) process.exitCode = 1
