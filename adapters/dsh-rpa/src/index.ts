import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'
import type {
  DshConnectionFence,
  DshHttpRequest,
  DshHttpResponse,
  DshIndexInjectRow,
  DshPluginContext,
} from './dsh-types.js'
import { RpaLlmAdapter, type RpaAdapterOptions } from './adapter.js'
import { RpaLocalClient } from './client.js'
import { RpaNativeBridge } from './native-bridge.js'
import { SmartConfigStore, type SmartRouteConfigPatch } from './smart-config.js'
import { SmallModelClient } from './small-model.js'
import { SmartRouter } from './smart-router.js'

export { RpaLlmAdapter } from './adapter.js'
export { RpaLocalClient, RpaClientError } from './client.js'
export { RpaNativeBridge } from './native-bridge.js'
export { SmartConfigStore } from './smart-config.js'
export { SmallModelClient } from './small-model.js'
export { SmartRouter } from './smart-router.js'
export { rpaTurnToDshChunks, serializeDshOptionsToRpaRequest } from './translate.js'
export type * from './dsh-types.js'

export interface Config {
  providerId?: string
  providerName?: string
  dataDir?: string
  pollIntervalMs?: number
  forceHttp?: boolean
  addonPath?: string
}

export const name = 'dsh-rpa'
// Intentionally omit top-level `inject` so apply() executes immediately at DSH boot
// and registers `webserver/index-inject` BEFORE desktop host's one-shot collectIndexInjections().

const distDir = path.dirname(fileURLToPath(import.meta.url))
const MAX_RPC_BODY_BYTES = 8 * 1024 * 1024

// Safe inline loader: creates <script src="/dsh-rpa/widget.js"> with silent onerror
// so unloading/disabling the plugin can NEVER break DSH Desktop boot.
const DESKTOP_WIDGET_INJECT_SCRIPT =
  '(function(){try{var d=document.body||document.head||document.documentElement;if(!d)return;' +
  'if(document.getElementById("rpa-dsh-widget-loader"))return;' +
  'var s=document.createElement("script");s.id="rpa-dsh-widget-loader";s.src="/dsh-rpa/widget.js";' +
  's.onerror=function(){};d.appendChild(s)}catch(e){}})()'

function isLoopbackHostname(hn: string): boolean {
  const h = String(hn || '')
    .toLowerCase()
    .replace(/^\[/, '')
    .replace(/\]$/, '')
  if (!h) return false
  if (h === 'localhost' || h.endsWith('.localhost') || h === '::1') return true
  const m = /^(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})$/.exec(h)
  if (!m || Number(m[1]) !== 127) return false
  return [m[2], m[3], m[4]].every((x) => Number(x) <= 255)
}

function readUiAsset(filename: string): string | null {
  const candidates = [
    path.join(distDir, 'ui', filename),
    path.resolve(distDir, '..', 'ui', filename),
  ]
  for (const p of candidates) {
    if (fs.existsSync(p)) {
      return fs.readFileSync(p, 'utf8')
    }
  }
  return null
}

function readUiBinaryAsset(filename: string): Buffer | null {
  const candidates = [
    path.join(distDir, 'ui', filename),
    path.resolve(distDir, '..', 'ui', filename),
  ]
  for (const p of candidates) {
    if (fs.existsSync(p)) {
      return fs.readFileSync(p)
    }
  }
  return null
}

function readRequestBody(req: DshHttpRequest): Promise<string> {
  return new Promise((resolve, reject) => {
    if (typeof req.on !== 'function') {
      resolve('')
      return
    }
    const chunks: Buffer[] = []
    let total = 0
    let failed = false
    req.on('data', (chunk: unknown) => {
      if (failed) return
      const buf = Buffer.isBuffer(chunk) ? chunk : Buffer.from(String(chunk), 'utf8')
      total += buf.length
      if (total > MAX_RPC_BODY_BYTES) {
        failed = true
        reject(new Error('RPC body exceeds 8 MB limit'))
        return
      }
      chunks.push(buf)
    })
    req.on('end', () => {
      if (!failed) resolve(Buffer.concat(chunks).toString('utf8'))
    })
    req.on('error', (err: unknown) => {
      if (!failed) {
        failed = true
        reject(err instanceof Error ? err : new Error(String(err)))
      }
    })
  })
}

function sendResponse(res: DshHttpResponse, status: number, contentType: string, body: string | Uint8Array): void {
  res.statusCode = status
  const byteLen = typeof body === 'string' ? Buffer.byteLength(body, 'utf8') : body.byteLength
  if (typeof res.writeHead === 'function') {
    res.writeHead(status, {
      'Content-Type': contentType,
      'Content-Length': String(byteLen),
      'Cache-Control': 'no-store',
      'X-Content-Type-Options': 'nosniff',
    })
  } else if (typeof res.setHeader === 'function') {
    res.setHeader('Content-Type', contentType)
    res.setHeader('Content-Length', String(byteLen))
    res.setHeader('Cache-Control', 'no-store')
    res.setHeader('X-Content-Type-Options', 'nosniff')
  }
  res.end(body)
}

function createTrustFence(ctx: DshPluginContext) {
  const trustedAuthorities = String(process.env.RPA_TRUSTED_HOSTS || '')
    .split(',')
    .map((s) => s.trim().toLowerCase())
    .filter(Boolean)

  function getHostConnection(): DshConnectionFence | null {
    try {
      const conn = (ctx.get?.('connection') || ctx.connection) as DshConnectionFence | undefined
      return conn && typeof conn.requestRejection === 'function' ? conn : null
    } catch {
      return null
    }
  }

  function selfRejection(req: DshHttpRequest, fenceAvailable: boolean): number | null {
    try {
      const headers = req.headers || {}
      const rawHost = Array.isArray(headers.host) ? headers.host[0] : headers.host
      let hostUrl: URL
      try {
        hostUrl = new URL(`http://${String(rawHost || '')}`)
      } catch {
        return 403
      }
      const hostname = hostUrl.hostname
      const authority = hostUrl.host.toLowerCase()
      if (!isLoopbackHostname(hostname)) {
        const listed = trustedAuthorities.some((e) =>
          e.includes(':') ? e === authority : e === hostname.toLowerCase(),
        )
        if (!listed) return 403
      }

      const site = String(headers['sec-fetch-site'] || '').toLowerCase()
      if (site === 'cross-site') return 403

      const rawOrigin = Array.isArray(headers.origin) ? headers.origin[0] : headers.origin
      if (typeof rawOrigin === 'string' && rawOrigin.length > 0) {
        if (rawOrigin.trim().toLowerCase() === 'null') return 403
        let originUrl: URL
        try {
          originUrl = new URL(rawOrigin)
        } catch {
          return 403
        }
        // Allow Electron desktop shell origin (`dsh-app://app`) or exact same host authority.
        if (originUrl.protocol !== 'dsh-app:' && originUrl.host.toLowerCase() !== authority) {
          return 403
        }
      }

      // Write methods strictly require loopback Host (or explicit RPA_TRUSTED_HOSTS).
      const method = String(req.method || 'GET').toUpperCase()
      if (method === 'POST' || method === 'PUT' || method === 'PATCH' || method === 'DELETE') {
        if (!isLoopbackHostname(hostname)) {
          const listed = trustedAuthorities.some((e) =>
            e.includes(':') ? e === authority : e === hostname.toLowerCase(),
          )
          if (!listed) return 403
        }
      }
      return null
    } catch {
      return 403 // Fail-closed on validator error
    }
  }

  return function rejectIfUntrusted(req: DshHttpRequest, res: DshHttpResponse): boolean {
    const deny = (code: number) => {
      sendResponse(res, code || 403, 'application/json; charset=utf-8', JSON.stringify({ ok: false, error: 'Forbidden' }))
      return true
    }
    const conn = getHostConnection()
    const selfCode = selfRejection(req, Boolean(conn))
    if (selfCode !== null) return deny(selfCode)
    if (!conn || !conn.requestRejection) return false
    try {
      const hostCode = conn.requestRejection(req)
      if (hostCode === undefined || hostCode === null || hostCode === false) return false
      return deny(typeof hostCode === 'number' ? hostCode : 403)
    } catch {
      return deny(403) // Fail-closed if host fence throws
    }
  }
}

export function apply(root: DshPluginContext, config: Config = {}): void {
  const disposers: Array<() => void> = []
  const registerDisposer = (fn: (() => void) | undefined) => {
    if (typeof fn === 'function') disposers.push(fn)
  }

  // 1. Register DSH Desktop index injection IMMEDIATELY before any async inject().
  if (typeof root.on === 'function') {
    registerDisposer(
      root.on('webserver/index-inject', (tableRaw: unknown) => {
        try {
          if (!Array.isArray(tableRaw)) return
          const table = tableRaw as DshIndexInjectRow[]
          for (const row of table) {
            if (!row) continue
            if (row.kind === 'script-src' && row.src === '/dsh-rpa/widget.js') return
            if (row.kind === 'script' && typeof row.text === 'string' && row.text.includes('/dsh-rpa/widget.js')) {
              return
            }
          }
          table.push({
            kind: 'script',
            placement: 'body',
            text: DESKTOP_WIDGET_INJECT_SCRIPT,
          })
        } catch {
          // Never interfere with DSH Desktop boot
        }
      }),
    )
  }

  // 2. Initialize shared in-process C++17 native engine (falling back cleanly to HTTP if native init fails).
  const forceHttp = Boolean(config.forceHttp || process.env.RPA_FORCE_HTTP === '1')
  let readyNativeBridge: RpaNativeBridge | undefined
  if (!forceHttp) {
    const candidateBridge = new RpaNativeBridge({ dataDir: config.dataDir, addonPath: config.addonPath })
    if (candidateBridge.isAvailable()) {
      try {
        candidateBridge.ensureReady()
        readyNativeBridge = candidateBridge
      } catch (err) {
        root.logger?.warn?.(`[dsh-rpa] Failed pre-initializing rpa_core.node, falling back to HTTP: ${String(err)}`)
      }
    }
  }
  const sharedClient = new RpaLocalClient({
    dataDir: config.dataDir,
    pollIntervalMs: config.pollIntervalMs,
    forceHttp: forceHttp || !readyNativeBridge,
    addonPath: config.addonPath,
    nativeBridge: readyNativeBridge,
  })

  registerDisposer(() => {
    sharedClient.getBridge()?.shutdown()
  })

  // 2b. Initialize Smart Route (`rpa-smart`) store, dual-source small model client, and router.
  const providerId = config.providerId || 'rpa'
  const smartConfigStore = new SmartConfigStore(config.dataDir)
  const smallModelClient = new SmallModelClient(providerId, null)
  const smartRouter = new SmartRouter(smartConfigStore, smallModelClient, sharedClient)

  // 3. Register LLM adapter once `llm` service is available.
  const mountLlm = (ctx: DshPluginContext) => {
    if (!ctx.llm) return
    smallModelClient.setLlmService(ctx.llm)
    const adapterOpts: RpaAdapterOptions = {
      providerId,
      providerName: config.providerName || '反代一切 (RPA)',
      dataDir: config.dataDir,
      pollIntervalMs: config.pollIntervalMs,
      client: sharedClient,
      smartRouter,
      resolveWorkspaceRoot: () => {
        try {
          const ws = ctx.get?.('workspace') as { root?: string; cwd?: string } | undefined
          return ws?.root || ws?.cwd || process.cwd()
        } catch {
          return process.cwd()
        }
      },
    }
    const adapter = new RpaLlmAdapter(adapterOpts)
    const disposeLlm = ctx.llm.registerAdapter([providerId], adapter)
    if (typeof ctx.effect === 'function') {
      ctx.effect(() => () => {
        smallModelClient.setLlmService(null)
        disposeLlm()
      }, 'dsh-rpa: unregister LLM adapter')
    } else {
      registerDisposer(() => {
        smallModelClient.setLlmService(null)
        disposeLlm()
      })
    }
    ctx.logger?.info?.(
      `[dsh-rpa] Registered embedded RPA LLM provider "${providerId}" (mode=${sharedClient.isInProcess() ? 'in-process N-API' : 'http'}, smart-route enabled)`,
    )
  }

  if (typeof root.inject === 'function') {
    root.inject(['llm'], mountLlm)
  } else if (root.llm) {
    mountLlm(root)
  }

  // 4. Register embedded Material 3 Indigo UI & fail-closed RPC routes onto DSH WebServer.
  const mountWebUi = (ctx: DshPluginContext) => {
    const ws = ctx.webServer
    if (!ws || typeof ws.register !== 'function') return

    const rejectIfUntrusted = createTrustFence(ctx)
    const webDisposers: Array<() => void> = []

    const registerGuarded = (
      routePath: string,
      handler: (req: DshHttpRequest, res: DshHttpResponse) => void | Promise<void>,
    ) => {
      webDisposers.push(
        ws.register({
          kind: 'exact',
          path: routePath,
          handler: async (req, res) => {
            if (rejectIfUntrusted(req, res)) return
            try {
              await handler(req, res)
            } catch (err) {
              sendResponse(
                res,
                500,
                'application/json; charset=utf-8',
                JSON.stringify({ ok: false, error: err instanceof Error ? err.message : String(err) }),
              )
            }
          },
        }),
      )
    }

    registerGuarded('/dsh-rpa/widget.js', (_req, res) => {
      const js = readUiAsset('widget.js')
      if (js === null) {
        sendResponse(res, 404, 'text/plain; charset=utf-8', 'widget.js not found')
        return
      }
      sendResponse(res, 200, 'application/javascript; charset=utf-8', js)
    })

    registerGuarded('/dsh-rpa/widget.css', (_req, res) => {
      const css = readUiAsset('widget.css')
      if (css === null) {
        sendResponse(res, 404, 'text/plain; charset=utf-8', 'widget.css not found')
        return
      }
      sendResponse(res, 200, 'text/css; charset=utf-8', css)
    })

    registerGuarded('/dsh-rpa/icon.png', (_req, res) => {
      const png = readUiBinaryAsset('icon.png')
      if (png === null) {
        sendResponse(res, 404, 'text/plain; charset=utf-8', 'icon.png not found')
        return
      }
      sendResponse(res, 200, 'image/png', png)
    })

    registerGuarded('/dsh-rpa/dashboard.json', async (_req, res) => {
      const resp = await sharedClient.rawRequest('GET', '/api/v1/dashboard')
      if (resp.status >= 200 && resp.status < 300) {
        try {
          const parsed = JSON.parse(resp.body) as Record<string, unknown>
          parsed.smart = await smartRouter.getDashboardSnapshot()
          sendResponse(res, resp.status, 'application/json; charset=utf-8', JSON.stringify(parsed))
          return
        } catch {
          // fall through to raw body
        }
      }
      sendResponse(res, resp.status, resp.contentType, resp.body)
    })

    registerGuarded('/dsh-rpa/smart-config', async (req, res) => {
      const m = String(req.method || 'GET').toUpperCase()
      if (m === 'GET') {
        sendResponse(
          res,
          200,
          'application/json; charset=utf-8',
          JSON.stringify({ ok: true, config: smartConfigStore.getPublic() }),
        )
        return
      }
      if (m === 'POST') {
        const raw = await readRequestBody(req)
        let patch: SmartRouteConfigPatch
        try {
          const parsed = JSON.parse(raw || '{}')
          if (!parsed || typeof parsed !== 'object' || Array.isArray(parsed)) {
            sendResponse(res, 400, 'application/json; charset=utf-8', JSON.stringify({ ok: false, error: 'Expected JSON object' }))
            return
          }
          patch = parsed as SmartRouteConfigPatch
        } catch {
          sendResponse(res, 400, 'application/json; charset=utf-8', JSON.stringify({ ok: false, error: 'Invalid JSON' }))
          return
        }
        smartConfigStore.update(patch)
        sendResponse(
          res,
          200,
          'application/json; charset=utf-8',
          JSON.stringify({
            ok: true,
            config: smartConfigStore.getPublic(),
            smart: await smartRouter.getDashboardSnapshot(),
          }),
        )
        return
      }
      sendResponse(res, 405, 'application/json; charset=utf-8', JSON.stringify({ ok: false, error: 'Method not allowed' }))
    })

    registerGuarded('/dsh-rpa/smart-models', async (_req, res) => {
      const models = await smallModelClient.listAvailableDshModels(true)
      sendResponse(res, 200, 'application/json; charset=utf-8', JSON.stringify({ ok: true, models }))
    })

    registerGuarded('/dsh-rpa/smart-test', async (req, res) => {
      if (String(req.method || '').toUpperCase() !== 'POST') {
        sendResponse(res, 405, 'application/json; charset=utf-8', JSON.stringify({ ok: false, error: 'POST required' }))
        return
      }
      const raw = await readRequestBody(req)
      let overridePatch: SmartRouteConfigPatch = {}
      if (raw.trim()) {
        try {
          const parsed = JSON.parse(raw)
          if (!parsed || typeof parsed !== 'object' || Array.isArray(parsed)) {
            sendResponse(res, 400, 'application/json; charset=utf-8', JSON.stringify({ ok: false, error: 'Expected JSON object' }))
            return
          }
          overridePatch = parsed as SmartRouteConfigPatch
        } catch {
          sendResponse(res, 400, 'application/json; charset=utf-8', JSON.stringify({ ok: false, error: 'Invalid JSON' }))
          return
        }
      }
      const cur = smartConfigStore.get()
      const testCfg = {
        ...cur,
        ...(overridePatch.source ? { source: overridePatch.source } : {}),
        ...(typeof overridePatch.dshProvider === 'string' ? { dshProvider: overridePatch.dshProvider.trim() } : {}),
        ...(typeof overridePatch.dshModel === 'string' ? { dshModel: overridePatch.dshModel.trim() } : {}),
        ...(typeof overridePatch.openaiBaseUrl === 'string' && overridePatch.openaiBaseUrl.trim()
          ? { openaiBaseUrl: overridePatch.openaiBaseUrl.trim() }
          : {}),
        ...(typeof overridePatch.openaiModel === 'string' ? { openaiModel: overridePatch.openaiModel.trim() } : {}),
        ...(overridePatch.clearApiKey
          ? { openaiApiKey: '' }
          : typeof overridePatch.openaiApiKey === 'string' && overridePatch.openaiApiKey.trim()
            ? { openaiApiKey: overridePatch.openaiApiKey.trim() }
            : {}),
      }
      const result = await smallModelClient.testConnection(testCfg)
      sendResponse(res, 200, 'application/json; charset=utf-8', JSON.stringify(result))
    })

    registerGuarded('/dsh-rpa/smart-escalate', async (req, res) => {
      if (String(req.method || '').toUpperCase() !== 'POST') {
        sendResponse(res, 405, 'application/json; charset=utf-8', JSON.stringify({ ok: false, error: 'POST required' }))
        return
      }
      const raw = await readRequestBody(req)
      let hostSessionId = ''
      if (raw.trim()) {
        try {
          const obj = JSON.parse(raw) as { hostSessionId?: string } | null
          if (obj && typeof obj === 'object' && !Array.isArray(obj)) {
            hostSessionId = typeof obj.hostSessionId === 'string' ? obj.hostSessionId : ''
          }
        } catch {
          // ignore
        }
      }
      const escalated = smartRouter.escalateToWebBrain(hostSessionId || undefined)
      sendResponse(res, 200, 'application/json; charset=utf-8', JSON.stringify({ ok: true, escalated }))
    })

    registerGuarded('/dsh-rpa/rpc', async (req, res) => {
      if (String(req.method || '').toUpperCase() !== 'POST') {
        sendResponse(res, 405, 'application/json; charset=utf-8', JSON.stringify({ ok: false, error: 'POST required' }))
        return
      }
      const raw = await readRequestBody(req)
      let envelope: { method?: string; path?: string; body?: unknown }
      try {
        const parsed = JSON.parse(raw || '{}')
        if (!parsed || typeof parsed !== 'object' || Array.isArray(parsed)) {
          sendResponse(res, 400, 'application/json; charset=utf-8', JSON.stringify({ ok: false, error: 'Expected RPC JSON object' }))
          return
        }
        envelope = parsed as typeof envelope
      } catch {
        sendResponse(res, 400, 'application/json; charset=utf-8', JSON.stringify({ ok: false, error: 'Invalid RPC JSON' }))
        return
      }
      const method = String(envelope.method || 'GET').toUpperCase()
      const apiPath = String(envelope.path || '')
      if (!['GET', 'POST', 'DELETE'].includes(method) || !apiPath.startsWith('/api/v1/')) {
        sendResponse(res, 400, 'application/json; charset=utf-8', JSON.stringify({ ok: false, error: 'Invalid RPC method or path' }))
        return
      }
      // Decode path segments safely before checking forbidden /poll or traversal (blocks /%70oll bypass!)
      const pathWithoutQuery = apiPath.split('?')[0]
      let decodedPath = ''
      try {
        decodedPath = decodeURIComponent(pathWithoutQuery)
      } catch {
        sendResponse(res, 400, 'application/json; charset=utf-8', JSON.stringify({ ok: false, error: 'Malformed URL encoding in RPC path' }))
        return
      }
      if (
        decodedPath.includes('/poll') ||
        decodedPath.includes('..') ||
        decodedPath.includes('\0') ||
        apiPath.includes('/poll')
      ) {
        sendResponse(res, 400, 'application/json; charset=utf-8', JSON.stringify({ ok: false, error: 'Blocking poll or traversal not permitted on UI RPC' }))
        return
      }
      // Intercept reply submissions so `rpa-smart` turns benefit from optional small-model protocol translation
      const replyMatch = method === 'POST' ? /^\/api\/v1\/turns\/([^/]+)\/reply$/.exec(pathWithoutQuery) : null
      if (replyMatch && envelope.body && typeof envelope.body === 'object' && !Array.isArray(envelope.body)) {
        const rawField = (envelope.body as { raw_text?: unknown }).raw_text
        if (typeof rawField === 'string') {
          let turnId = ''
          try {
            turnId = decodeURIComponent(replyMatch[1])
          } catch {
            sendResponse(res, 400, 'application/json; charset=utf-8', JSON.stringify({ ok: false, error: 'Invalid turnId encoding' }))
            return
          }
          const resp = await smartRouter.submitReplyWithOptionalTranslation(turnId, rawField)
          sendResponse(res, resp.status, resp.contentType, resp.body)
          return
        }
      }
      const bodyStr = envelope.body !== undefined ? JSON.stringify(envelope.body) : ''
      const resp = await sharedClient.rawRequest(method, apiPath, bodyStr)
      sendResponse(res, resp.status, resp.contentType, resp.body)
    })

    // Also inject into `dsh web` HTML responses when tapIndex is available.
    if (typeof ws.tapIndex === 'function') {
      webDisposers.push(
        ws.tapIndex((html: string) => {
          if (html.includes('/dsh-rpa/widget.js')) return html
          const tag = '<script defer src="/dsh-rpa/widget.js"></script>'
          if (html.includes('</body>')) return html.replace('</body>', `${tag}</body>`)
          return html + tag
        }),
      )
    }

    if (typeof ctx.effect === 'function') {
      ctx.effect(
        () => () => {
          for (const d of webDisposers) {
            try {
              d()
            } catch {
              // ignore cleanup errors
            }
          }
        },
        'dsh-rpa: unregister embedded UI routes',
      )
    } else {
      for (const d of webDisposers) registerDisposer(d)
    }
    ctx.logger?.info?.('[dsh-rpa] Mounted embedded Material 3 Indigo drawer routes at /dsh-rpa/*')
  }

  if (typeof root.inject === 'function') {
    root.inject(['webServer'], mountWebUi)
  } else if (root.webServer) {
    mountWebUi(root)
  }

  if (typeof root.effect === 'function') {
    root.effect(() => () => {
      for (const d of disposers) {
        try {
          d()
        } catch {
          // ignore cleanup errors
        }
      }
    }, 'dsh-rpa: plugin lifecycle cleanup')
  }
}

export default { name, apply }
