import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'
import { createRequire } from 'node:module'
import { fileURLToPath } from 'node:url'

export interface NativeCallResponse {
  status: number
  contentType: string
  body: string
}

export interface NativeInitResult {
  ok: boolean
  version: string
  data_dir?: string
  error?: string
}

interface RpaCoreAddon {
  init(dataDir?: string): NativeInitResult
  shutdown(): { ok: boolean }
  call(method: string, apiPath: string, bodyJson?: string): NativeCallResponse
  pollTurnAsync(turnId: string, waitMs?: number): Promise<string>
  version(): string
}

const moduleDir = path.dirname(fileURLToPath(import.meta.url))
const requireFn = createRequire(import.meta.url)

function resolveAddonPath(customPath?: string): string | null {
  const candidates = [
    customPath,
    process.env.RPA_CORE_ADDON_PATH,
    path.join(moduleDir, 'rpa_core.node'),
    path.resolve(moduleDir, '..', '..', '..', 'build', 'release', 'bin', 'rpa_core.node'),
  ].filter((p): p is string => typeof p === 'string' && p.length > 0)

  for (const candidate of candidates) {
    if (fs.existsSync(candidate)) {
      return candidate
    }
  }
  return null
}

/**
 * In-process C++17 Node-API bridge to `rpa_core.node`.
 * Runs directly inside DSH Desktop (Electron Node) or standard Node with ~2-5 MB RSS,
 * zero extra processes, and zero extra TCP ports.
 */
export class RpaNativeBridge {
  private addon: RpaCoreAddon | null = null
  private initialized = false
  private readonly dataDir: string
  private readonly addonPath: string | null

  constructor(opts: { dataDir?: string; addonPath?: string } = {}) {
    this.dataDir = opts.dataDir || process.env.RPA_DATA_DIR || path.join(os.homedir(), '.rpa')
    this.addonPath = resolveAddonPath(opts.addonPath)
  }

  isAvailable(): boolean {
    return this.addonPath !== null
  }

  ensureReady(): RpaCoreAddon {
    if (this.addon && this.initialized) {
      return this.addon
    }
    if (!this.addonPath) {
      throw new Error('rpa_core.node native addon not found in plugin dist directory.')
    }
    const loaded = requireFn(this.addonPath) as RpaCoreAddon
    const initRes = loaded.init(this.dataDir)
    if (!initRes || !initRes.ok) {
      throw new Error(`rpa_core.node init failed: ${initRes?.error || 'unknown error'}`)
    }
    this.addon = loaded
    this.initialized = true
    return loaded
  }

  callRaw(method: string, apiPath: string, bodyStr?: string): NativeCallResponse {
    const addon = this.ensureReady()
    return addon.call(method.toUpperCase(), apiPath, bodyStr ?? '')
  }

  callJson<T = Record<string, unknown>>(
    method: string,
    apiPath: string,
    body?: unknown,
  ): { status: number; data: T } {
    const bodyStr = body !== undefined ? JSON.stringify(body) : ''
    const resp = this.callRaw(method, apiPath, bodyStr)
    let data: unknown = {}
    if (resp.body && resp.body.length > 0) {
      try {
        data = JSON.parse(resp.body)
      } catch {
        data = { raw: resp.body }
      }
    }
    return { status: resp.status, data: data as T }
  }

  async pollTurnAsync(turnId: string, waitMs: number): Promise<string> {
    const addon = this.ensureReady()
    const clamped = Math.max(0, Math.min(25000, Math.floor(waitMs)))
    return addon.pollTurnAsync(turnId, clamped)
  }

  version(): string {
    return this.ensureReady().version()
  }

  shutdown(): void {
    if (this.addon && this.initialized) {
      try {
        this.addon.shutdown()
      } catch {
        // ignore shutdown errors
      }
      this.initialized = false
    }
  }
}
