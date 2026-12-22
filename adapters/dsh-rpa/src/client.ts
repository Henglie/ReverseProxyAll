import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'
import dns from 'node:dns'
import { RpaNativeBridge } from './native-bridge.js'

try {
  dns.setDefaultResultOrder('ipv4first')
} catch {
  // ignore on runtimes without dns order toggle
}

export interface RpaEndpointConfig {
  dataDir?: string
  baseUrl?: string
  token?: string
  pollIntervalMs?: number
  forceHttp?: boolean
  addonPath?: string
  nativeBridge?: RpaNativeBridge
}

export interface RpaRuntimeFile {
  host: string
  port: number
  token: string
  pid?: number
  version?: string
}

export interface RpaModelEntry {
  id: string
  name: string
  description?: string
  context_window?: number
  max_output_tokens?: number
  input_modalities?: ('text' | 'image')[]
}

export interface RpaTurnPayload {
  turn_id: string
  session_id: string
  turn_number: number
  request_nonce: string
  status: string
  sync_mode?: 'delta' | 'full' | 'checkpoint'
  protocol_format?: 'md' | 'json'
  error_code?: string
  error_message?: string
  prompt_text?: string
  raw_response?: string
  parsed_response?: {
    type?: 'tool_calls' | 'final' | 'question' | 'error'
    message?: string
    error_code?: string
    calls?: Array<{
      id: string
      name: string
      arguments?: Record<string, unknown>
      raw_arguments?: string
    }>
    artifacts?: Array<{ id: string; path: string; role?: string }>
  }
  artifacts?: {
    artifacts?: Array<{
      id: string
      relative_path: string
      isolated_path: string
      mime: string
      size_bytes: number
      sha256: string
    }>
  }
}

export class RpaClientError extends Error {
  readonly code: string
  readonly status?: number

  constructor(message: string, code: string, status?: number) {
    super(message)
    this.name = 'RpaClientError'
    this.code = code
    this.status = status
  }
}

/**
 * Dual-transport RPA client:
 * 1. Primary (default): In-process C++17 `rpa_core.node` via Node-API (~2-5 MB RSS, zero extra process).
 * 2. Fallback (opt-in via `forceHttp` / explicit `baseUrl+token` / `RPA_FORCE_HTTP=1`):
 *    Loopback HTTP to `rpa.exe serve`.
 */
export class RpaLocalClient {
  private readonly cfg: RpaEndpointConfig
  private readonly nativeBridge: RpaNativeBridge | null

  constructor(cfg: RpaEndpointConfig = {}) {
    this.cfg = cfg
    const forceHttp = Boolean(cfg.forceHttp || (cfg.baseUrl && cfg.token) || process.env.RPA_FORCE_HTTP === '1')
    if (forceHttp) {
      this.nativeBridge = null
    } else {
      const bridge = cfg.nativeBridge ?? new RpaNativeBridge({ dataDir: cfg.dataDir, addonPath: cfg.addonPath })
      this.nativeBridge = bridge.isAvailable() ? bridge : null
    }
  }

  getBridge(): RpaNativeBridge | null {
    return this.nativeBridge
  }

  isInProcess(): boolean {
    return this.nativeBridge !== null
  }

  private resolveConnection(): { baseUrl: string; token: string } {
    if (this.cfg.baseUrl && this.cfg.token) {
      return {
        baseUrl: this.cfg.baseUrl.replace(/\/+$/, ''),
        token: this.cfg.token,
      }
    }
    const dataDir = this.cfg.dataDir || process.env.RPA_DATA_DIR || path.join(os.homedir(), '.rpa')
    const runtimePath = path.join(dataDir, 'runtime.json')
    if (!fs.existsSync(runtimePath)) {
      throw new RpaClientError(
        `RPA local daemon is not running (missing ${runtimePath}) and rpa_core.node was not loaded. Reinstall dsh-rpa or run 'rpa serve'.`,
        'RPA_OFFLINE',
      )
    }
    let parsed: RpaRuntimeFile
    try {
      parsed = JSON.parse(fs.readFileSync(runtimePath, 'utf8')) as RpaRuntimeFile
    } catch (err) {
      throw new RpaClientError(`Failed to read RPA runtime.json: ${String(err)}`, 'RPA_CONFIG_ERROR')
    }
    if (!parsed.port || !parsed.token) {
      throw new RpaClientError('Invalid RPA runtime.json (missing port or token).', 'RPA_CONFIG_ERROR')
    }
    return {
      baseUrl: `http://127.0.0.1:${parsed.port}`,
      token: parsed.token,
    }
  }

  async rawRequest(
    method: string,
    apiPath: string,
    bodyStr?: string,
    signal?: AbortSignal,
  ): Promise<{ status: number; contentType: string; body: string }> {
    if (signal?.aborted) {
      throw new RpaClientError('Request aborted by host signal', 'ABORTED')
    }

    if (this.nativeBridge) {
      try {
        return this.nativeBridge.callRaw(method, apiPath, bodyStr)
      } catch (err) {
        throw new RpaClientError(
          `In-process rpa_core.node call failed: ${err instanceof Error ? err.message : String(err)}`,
          'RPA_NATIVE_ERROR',
        )
      }
    }

    const { baseUrl, token } = this.resolveConnection()
    const headers: Record<string, string> = { 'X-RPA-Token': token }
    if (bodyStr !== undefined && bodyStr.length > 0 && method !== 'GET' && method !== 'HEAD') {
      headers['Content-Type'] = 'application/json'
    }
    let resp: Response
    try {
      resp = await fetch(`${baseUrl}${apiPath}`, {
        method,
        headers,
        body: method !== 'GET' && method !== 'HEAD' ? bodyStr : undefined,
        signal,
      })
    } catch (err) {
      if (signal?.aborted) {
        throw new RpaClientError('Request aborted by host signal', 'ABORTED')
      }
      throw new RpaClientError(
        `Cannot reach RPA loopback server at ${baseUrl}: ${err instanceof Error ? err.message : String(err)}`,
        'RPA_UNREACHABLE',
      )
    }
    return {
      status: resp.status,
      contentType: resp.headers.get('content-type') || 'application/json; charset=utf-8',
      body: await resp.text(),
    }
  }

  private async requestJson<T>(
    method: string,
    apiPath: string,
    body?: unknown,
    signal?: AbortSignal,
  ): Promise<T> {
    const bodyStr = body !== undefined ? JSON.stringify(body) : undefined
    const resp = await this.rawRequest(method, apiPath, bodyStr, signal)
    let data: Record<string, unknown> = {}
    if (resp.body.length > 0) {
      try {
        data = JSON.parse(resp.body) as Record<string, unknown>
      } catch {
        data = { raw: resp.body }
      }
    }
    if (resp.status < 200 || resp.status >= 300) {
      const code = typeof data.error_code === 'string' ? data.error_code : `HTTP_${resp.status}`
      const msg = typeof data.error === 'string' ? data.error : `RPA request failed with HTTP ${resp.status}`
      throw new RpaClientError(msg, code, resp.status)
    }
    return data as T
  }

  async listModels(signal?: AbortSignal): Promise<RpaModelEntry[]> {
    const data = await this.requestJson<{ models?: RpaModelEntry[] }>('GET', '/api/v1/models', undefined, signal)
    return Array.isArray(data.models) ? data.models : []
  }

  async createHostTurn(payload: Record<string, unknown>, signal?: AbortSignal): Promise<RpaTurnPayload> {
    const data = await this.requestJson<{ turn: RpaTurnPayload }>('POST', '/api/v1/host/turns', payload, signal)
    return data.turn
  }

  async pollTurn(turnId: string, waitMs: number, signal?: AbortSignal): Promise<RpaTurnPayload> {
    const clamped = Math.max(0, Math.min(25000, Math.floor(waitMs)))
    if (signal?.aborted) {
      throw new RpaClientError('Request aborted by host signal', 'ABORTED')
    }

    if (this.nativeBridge) {
      let rawJson: string
      const pollPromise = this.nativeBridge.pollTurnAsync(turnId, clamped)
      // Prevent unhandled rejection if abortPromise wins the race before pollPromise settles.
      pollPromise.catch(() => {})
      if (signal) {
        let onAbort: (() => void) | undefined
        const abortPromise = new Promise<never>((_resolve, reject) => {
          onAbort = () => reject(new RpaClientError('Request aborted by host signal', 'ABORTED'))
          if (signal.aborted) {
            onAbort()
          } else {
            signal.addEventListener('abort', onAbort, { once: true })
          }
        })
        try {
          rawJson = await Promise.race([pollPromise, abortPromise])
        } finally {
          if (onAbort) signal.removeEventListener('abort', onAbort)
        }
      } else {
        rawJson = await pollPromise
      }
      let parsed: { ok?: boolean; turn?: RpaTurnPayload; error_code?: string; error?: string }
      try {
        parsed = JSON.parse(rawJson) as typeof parsed
      } catch (err) {
        throw new RpaClientError(`Invalid JSON from pollTurnAsync: ${String(err)}`, 'RPA_NATIVE_ERROR')
      }
      if (!parsed.ok || !parsed.turn) {
        throw new RpaClientError(parsed.error || 'Turn not found', parsed.error_code || 'TURN_NOT_FOUND', 404)
      }
      return parsed.turn
    }

    const data = await this.requestJson<{ turn: RpaTurnPayload }>(
      'GET',
      `/api/v1/host/turns/${encodeURIComponent(turnId)}/poll?waitMs=${clamped}`,
      undefined,
      signal,
    )
    return data.turn
  }

  async markDispatched(turnId: string, isFinal: boolean): Promise<void> {
    try {
      await this.requestJson('POST', `/api/v1/host/turns/${encodeURIComponent(turnId)}/dispatched`, {
        is_final: isFinal,
      })
    } catch {
      // Non-fatal post-stream bookkeeping
    }
  }

  async cancelTurn(turnId: string, reason: string): Promise<void> {
    try {
      await this.requestJson('POST', `/api/v1/host/turns/${encodeURIComponent(turnId)}/cancel`, {
        reason,
      })
    } catch {
      // Best-effort cancellation propagation
    }
  }
}
