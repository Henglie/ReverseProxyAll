import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'

export type SmallModelSource = 'dsh' | 'openai'

export interface SmartRouteConfig {
  source: SmallModelSource
  dshProvider: string
  dshModel: string
  openaiBaseUrl: string
  openaiModel: string
  openaiApiKey: string
  enableReadOnlyRecon: boolean
  enableProtocolTranslation: boolean
  enableMechanicalExec: boolean
  maxReconSteps: number
  maxExecSteps: number
  maxConsecutiveErrors: number
  logCompressThreshold: number
}

export interface PublicSmartRouteConfig {
  source: SmallModelSource
  dshProvider: string
  dshModel: string
  openaiBaseUrl: string
  openaiModel: string
  openaiApiKeySet: boolean
  openaiApiKeyMasked: string
  enableReadOnlyRecon: boolean
  enableProtocolTranslation: boolean
  enableMechanicalExec: boolean
  maxReconSteps: number
  maxExecSteps: number
  maxConsecutiveErrors: number
  logCompressThreshold: number
}

export interface SmartRouteConfigPatch {
  source?: SmallModelSource
  dshProvider?: string
  dshModel?: string
  openaiBaseUrl?: string
  openaiModel?: string
  openaiApiKey?: string
  clearApiKey?: boolean
  enableReadOnlyRecon?: boolean
  enableProtocolTranslation?: boolean
  enableMechanicalExec?: boolean
  maxReconSteps?: number
  maxExecSteps?: number
  maxConsecutiveErrors?: number
  logCompressThreshold?: number
}

export function defaultSmartRouteConfig(): SmartRouteConfig {
  return {
    source: 'dsh',
    dshProvider: '',
    dshModel: '',
    openaiBaseUrl: 'http://127.0.0.1:11434/v1',
    openaiModel: '',
    openaiApiKey: '',
    enableReadOnlyRecon: true,
    enableProtocolTranslation: true,
    enableMechanicalExec: true,
    maxReconSteps: 3,
    maxExecSteps: 6,
    maxConsecutiveErrors: 2,
    logCompressThreshold: 8000,
  }
}

function clampInt(val: unknown, fallback: number, min: number, max: number): number {
  const n = typeof val === 'number' ? val : Number(val)
  if (!Number.isFinite(n)) return fallback
  return Math.max(min, Math.min(max, Math.round(n)))
}

export function maskSecretKey(raw: string): string {
  const s = String(raw || '').trim()
  if (!s) return ''
  if (s.length <= 8) return '••••••••'
  return `${s.slice(0, 4)}••••${s.slice(-4)}`
}

export function sanitizeSmartConfig(cfg: SmartRouteConfig): PublicSmartRouteConfig {
  return {
    source: cfg.source,
    dshProvider: cfg.dshProvider,
    dshModel: cfg.dshModel,
    openaiBaseUrl: cfg.openaiBaseUrl,
    openaiModel: cfg.openaiModel,
    openaiApiKeySet: cfg.openaiApiKey.trim().length > 0,
    openaiApiKeyMasked: maskSecretKey(cfg.openaiApiKey),
    enableReadOnlyRecon: cfg.enableReadOnlyRecon,
    enableProtocolTranslation: cfg.enableProtocolTranslation,
    enableMechanicalExec: cfg.enableMechanicalExec,
    maxReconSteps: cfg.maxReconSteps,
    maxExecSteps: cfg.maxExecSteps,
    maxConsecutiveErrors: cfg.maxConsecutiveErrors,
    logCompressThreshold: cfg.logCompressThreshold,
  }
}

export function normalizeSmartConfig(raw: Record<string, unknown> | null | undefined): SmartRouteConfig {
  const def = defaultSmartRouteConfig()
  if (!raw || typeof raw !== 'object') return def
  const source: SmallModelSource = raw.source === 'openai' ? 'openai' : 'dsh'
  const baseUrl =
    typeof raw.openaiBaseUrl === 'string' && raw.openaiBaseUrl.trim().length > 0
      ? raw.openaiBaseUrl.trim()
      : def.openaiBaseUrl
  return {
    source,
    dshProvider: typeof raw.dshProvider === 'string' ? raw.dshProvider.trim() : '',
    dshModel: typeof raw.dshModel === 'string' ? raw.dshModel.trim() : '',
    openaiBaseUrl: baseUrl,
    openaiModel: typeof raw.openaiModel === 'string' ? raw.openaiModel.trim() : '',
    openaiApiKey: typeof raw.openaiApiKey === 'string' ? raw.openaiApiKey.trim() : '',
    enableReadOnlyRecon:
      typeof raw.enableReadOnlyRecon === 'boolean' ? raw.enableReadOnlyRecon : def.enableReadOnlyRecon,
    enableProtocolTranslation:
      typeof raw.enableProtocolTranslation === 'boolean'
        ? raw.enableProtocolTranslation
        : def.enableProtocolTranslation,
    enableMechanicalExec:
      typeof raw.enableMechanicalExec === 'boolean' ? raw.enableMechanicalExec : def.enableMechanicalExec,
    maxReconSteps: clampInt(raw.maxReconSteps, def.maxReconSteps, 1, 8),
    maxExecSteps: clampInt(raw.maxExecSteps, def.maxExecSteps, 1, 15),
    maxConsecutiveErrors: clampInt(raw.maxConsecutiveErrors, def.maxConsecutiveErrors, 1, 5),
    logCompressThreshold: clampInt(raw.logCompressThreshold, def.logCompressThreshold, 2000, 60000),
  }
}

/**
 * Local-only persistence for Smart Router settings (`<dataDir>/smart_router.json`).
 * Keeps any optional OpenAI-compatible API key isolated from SQLite audit logs and public dashboard payloads.
 */
export class SmartConfigStore {
  private readonly filePath: string
  private cached: SmartRouteConfig

  constructor(dataDir?: string) {
    const dir = dataDir || process.env.RPA_DATA_DIR || path.join(os.homedir(), '.rpa')
    this.filePath = path.join(dir, 'smart_router.json')
    this.cached = this.loadFromDisk()
  }

  private loadFromDisk(): SmartRouteConfig {
    try {
      if (!fs.existsSync(this.filePath)) return defaultSmartRouteConfig()
      const parsed = JSON.parse(fs.readFileSync(this.filePath, 'utf8')) as Record<string, unknown>
      return normalizeSmartConfig(parsed)
    } catch {
      return defaultSmartRouteConfig()
    }
  }

  get(): SmartRouteConfig {
    return { ...this.cached }
  }

  getPublic(): PublicSmartRouteConfig {
    return sanitizeSmartConfig(this.cached)
  }

  update(patch: SmartRouteConfigPatch): SmartRouteConfig {
    const cur = this.get()
    const nextRaw: Record<string, unknown> = { ...cur }
    if (patch.source === 'dsh' || patch.source === 'openai') nextRaw.source = patch.source
    if (typeof patch.dshProvider === 'string') nextRaw.dshProvider = patch.dshProvider.trim()
    if (typeof patch.dshModel === 'string') nextRaw.dshModel = patch.dshModel.trim()
    if (typeof patch.openaiBaseUrl === 'string' && patch.openaiBaseUrl.trim()) {
      nextRaw.openaiBaseUrl = patch.openaiBaseUrl.trim()
    }
    if (typeof patch.openaiModel === 'string') nextRaw.openaiModel = patch.openaiModel.trim()
    if (patch.clearApiKey === true) {
      nextRaw.openaiApiKey = ''
    } else if (typeof patch.openaiApiKey === 'string' && patch.openaiApiKey.trim().length > 0) {
      nextRaw.openaiApiKey = patch.openaiApiKey.trim()
    }
    if (typeof patch.enableReadOnlyRecon === 'boolean') nextRaw.enableReadOnlyRecon = patch.enableReadOnlyRecon
    if (typeof patch.enableProtocolTranslation === 'boolean') {
      nextRaw.enableProtocolTranslation = patch.enableProtocolTranslation
    }
    if (typeof patch.enableMechanicalExec === 'boolean') nextRaw.enableMechanicalExec = patch.enableMechanicalExec
    if (patch.maxReconSteps !== undefined) nextRaw.maxReconSteps = patch.maxReconSteps
    if (patch.maxExecSteps !== undefined) nextRaw.maxExecSteps = patch.maxExecSteps
    if (patch.maxConsecutiveErrors !== undefined) nextRaw.maxConsecutiveErrors = patch.maxConsecutiveErrors
    if (patch.logCompressThreshold !== undefined) nextRaw.logCompressThreshold = patch.logCompressThreshold

    const normalized = normalizeSmartConfig(nextRaw)
    this.cached = normalized
    this.saveToDisk(normalized)
    return { ...normalized }
  }

  private saveToDisk(cfg: SmartRouteConfig): void {
    const dir = path.dirname(this.filePath)
    fs.mkdirSync(dir, { recursive: true })
    const tmp = `${this.filePath}.tmp`
    fs.writeFileSync(tmp, JSON.stringify(cfg, null, 2), 'utf8')
    try {
      fs.renameSync(tmp, this.filePath)
    } catch {
      fs.copyFileSync(tmp, this.filePath)
      try {
        fs.unlinkSync(tmp)
      } catch {
        // ignore
      }
    }
  }
}
