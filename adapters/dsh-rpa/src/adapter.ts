import type {
  GenerateOptions,
  LlmModelInfo,
  LlmProviderInfo,
  LlmResolvedModelInfo,
  PreparedAdapterCall,
  ResolvedRetryPolicy,
  StreamChunk,
} from './dsh-types.js'
import { RpaClientError, RpaLocalClient, type RpaEndpointConfig } from './client.js'
import type { SmartRouter } from './smart-router.js'
import { rpaTurnToDshChunks, serializeDshOptionsToRpaRequest } from './translate.js'

export interface RpaAdapterOptions extends RpaEndpointConfig {
  providerId?: string
  providerName?: string
  client?: RpaLocalClient
  smartRouter?: SmartRouter | null
  resolveWorkspaceRoot?: () => string
}

const DEFAULT_FALLBACK_MODELS: Array<{ id: string; name: string; description: string }> = [
  {
    id: 'rpa-text',
    name: '反代一切-仅文本',
    description: '反代一切 · 纯文本复制粘贴模式，兼容任意网页版 AI',
  },
  {
    id: 'rpa-files',
    name: '反代一切-多文件',
    description: '反代一切 · 有限多文件模式（最多 5 附件，自动聚合溢出文本）',
  },
  {
    id: 'rpa-zip',
    name: '反代一切-ZIP打包',
    description: '反代一切 · 无压缩 ZIP Store 整包上传模式',
  },
  {
    id: 'rpa-smart',
    name: '反代一切-智能路由',
    description: '反代一切 · 智能路由模式（小模型负责只读侦察、协议转译与指令落地，核心决策交网页端大模型）',
  },
]

const LEGACY_MODEL_ALIASES: Record<string, string> = {
  'web-ai-text': 'rpa-text',
  'web-ai-limited-files': 'rpa-files',
  'web-ai-zip-bundle': 'rpa-zip',
}

function normalizeModelId(model: string): string {
  return LEGACY_MODEL_ALIASES[model] ?? model
}

/**
 * Embedded DSH LlmAdapter bridging DeepSeek Harness Agent Loop directly to the in-process
 * C++17 `rpa_core.node` engine (or optional HTTP loopback fallback).
 *
 * Key guarantees:
 * - Zero automatic retries (`maxRetries: 0`) so human waits/cancels never generate duplicate turns.
 * - Non-blocking async long-poll (20s chunks on libuv worker thread) supports unbounded human waits
 *   with ZERO fake text tokens and ZERO event-loop stalls.
 * - Immediate AbortSignal cancellation propagation waking the native condition variable in < 1 ms.
 */
export class RpaLlmAdapter {
  private readonly client: RpaLocalClient
  private readonly smartRouter: SmartRouter | null
  private readonly providerId: string
  private readonly providerName: string
  private readonly pollIntervalMs: number
  private readonly resolveWorkspaceRoot: () => string

  constructor(opts: RpaAdapterOptions = {}) {
    this.client = opts.client ?? new RpaLocalClient(opts)
    this.smartRouter = opts.smartRouter ?? null
    this.providerId = opts.providerId || 'rpa'
    this.providerName = opts.providerName || '反代一切 (RPA)'
    this.pollIntervalMs = Math.max(500, Math.min(25000, opts.pollIntervalMs ?? 20000))
    this.resolveWorkspaceRoot = opts.resolveWorkspaceRoot ?? (() => process.cwd())
  }

  getClient(): RpaLocalClient {
    return this.client
  }

  getSmartRouter(): SmartRouter | null {
    return this.smartRouter
  }

  providerInfo(provider: string): LlmProviderInfo {
    return {
      id: provider,
      name: this.providerName,
    }
  }

  providerRetryPolicy(_provider: string): ResolvedRetryPolicy {
    return {
      mode: 'normal',
      maxRetries: 0,
      retryableCodes: ['NEVER_RETRY'],
      initialDelayMs: 1000,
      maxDelayMs: 1000,
      jitterRatio: 0,
    }
  }

  imageRequestPricing(_provider: string, _model: string): undefined {
    return undefined
  }

  imageRequestTarget(
    _provider: string,
    _model: string,
    image: { width: number; height: number; bytes: number },
  ): { width: number; height: number; maxImageBytes: number; imageTargetBytes: number } {
    return {
      width: image.width,
      height: image.height,
      maxImageBytes: image.bytes,
      imageTargetBytes: image.bytes,
    }
  }

  async listModels(provider: string): Promise<readonly LlmModelInfo[]> {
    try {
      const models = await this.client.listModels()
      if (models.length > 0) {
        return models.map((m) => ({
          provider,
          id: m.id,
          name: m.name,
          description: m.description,
          context: {
            contextWindow: m.context_window ?? 128000,
            maxOutputTokens: m.max_output_tokens ?? 16384,
          },
          inputModalities: m.input_modalities ?? ['text'],
        }))
      }
    } catch {
      // Return offline fallback catalog so user can still select RPA in DSH GUI.
    }
    return DEFAULT_FALLBACK_MODELS.map((m) => ({
      provider,
      id: m.id,
      name: m.name,
      description: m.description,
      context: { contextWindow: 128000, maxOutputTokens: 16384 },
      inputModalities: ['text'],
    }))
  }

  async resolveModel(provider: string, model: string, signal?: AbortSignal): Promise<LlmResolvedModelInfo> {
    const targetId = normalizeModelId(model)
    try {
      const models = await this.client.listModels(signal)
      const hit = models.find((m) => m.id === targetId || m.id === model)
      if (hit) {
        return {
          provider,
          id: hit.id,
          name: hit.name,
          description: hit.description,
          context: {
            contextWindow: hit.context_window ?? 128000,
            maxOutputTokens: hit.max_output_tokens ?? 16384,
          },
          inputModalities: hit.input_modalities ?? ['text'],
        }
      }
    } catch {
      // Fall back to safe defaults
    }
    const fb = DEFAULT_FALLBACK_MODELS.find((m) => m.id === targetId)
    return {
      provider,
      id: fb?.id ?? targetId,
      name: fb?.name ?? targetId,
      description: fb?.description,
      context: { contextWindow: 128000, maxOutputTokens: 16384 },
      inputModalities: ['text'],
    }
  }

  async prepareCall(provider: string, model: string, signal?: AbortSignal): Promise<PreparedAdapterCall> {
    return {
      model: await this.resolveModel(provider, model, signal),
      stream: (options: GenerateOptions) => this.stream(options),
    }
  }

  private tryHandleBackgroundUtilityCall(options: GenerateOptions): string | null {
    const purpose = String(options.purpose || '').toLowerCase()
    const toolCount = Array.isArray(options.tools) ? options.tools.length : 0

    // Inspect individual message blocks so a leading context block never hides DSH's title-generation call.
    const textBlocks: string[] = []
    for (const m of options.messages ?? []) {
      if (!m || typeof m !== 'object') continue
      if (typeof m.content === 'string') {
        textBlocks.push(m.content)
      } else if (Array.isArray(m.content)) {
        for (const b of m.content) {
          if (b && typeof b === 'object' && b.type === 'text' && typeof b.text === 'string') {
            textBlocks.push(b.text)
          }
        }
      }
    }
    const titlePrefix = 'Generate the session title from this JSON array'
    const matchedBlock = textBlocks.find((tb) => tb.trim().startsWith(titlePrefix))
    const isTitlePrompt =
      purpose === 'title' ||
      purpose.includes('title') ||
      (toolCount === 0 && Boolean(matchedBlock))

    if (!isTitlePrompt) return null

    const trimmed = (matchedBlock || textBlocks.join('\n')).trim()
    // Extract human text cleanly from JSON array payload even when followed by trailing instructions after `]`.
    let seed = ''
    const arrStart = trimmed.indexOf('[')
    const arrEnd = trimmed.lastIndexOf(']')
    if (arrStart >= 0 && arrEnd > arrStart) {
      try {
        const parsed = JSON.parse(trimmed.slice(arrStart, arrEnd + 1)) as Array<{ text?: string }>
        if (Array.isArray(parsed) && parsed.length > 0 && typeof parsed[0]?.text === 'string') {
          seed = parsed[0].text.trim()
        }
      } catch {
        // ignore JSON parse failure, fall back to raw line
      }
    }
    if (!seed) seed = trimmed.split(/\r?\n/)[0] || 'New Chat'
    seed = seed.replace(/\s+/g, ' ').trim()
    return seed.length > 24 ? `${seed.slice(0, 24)}…` : seed
  }

  async *stream(options: GenerateOptions): AsyncIterable<StreamChunk> {
    if (options.signal?.aborted) {
      yield {
        type: 'finish',
        reason: {
          kind: 'aborted',
          failure: { message: 'Request aborted before dispatch to RPA', code: 'ABORTED' },
        },
      }
      return
    }

    // Never bother the human or corrupt session turn counters for DSH background title generation!
    const localTitle = this.tryHandleBackgroundUtilityCall(options)
    if (localTitle !== null) {
      yield { type: 'block-start', index: 0, blockType: 'text' }
      yield { type: 'text-delta', index: 0, text: localTitle }
      yield { type: 'block-end', index: 0, block: { type: 'text', text: localTitle } }
      yield { type: 'usage', usage: { inputTokens: 1, outputTokens: 1, totalTokens: 2 } }
      yield { type: 'finish', reason: { kind: 'stop' } }
      return
    }

    // Delegate `rpa-smart` (反代一切-智能路由) to SmartRouter while keeping classic 3 modes 100% pure manual.
    if (normalizeModelId(options.model) === 'rpa-smart' && this.smartRouter) {
      yield* this.smartRouter.streamSmart(options, this.resolveWorkspaceRoot(), this.pollIntervalMs)
      return
    }

    const payload = serializeDshOptionsToRpaRequest(options, this.resolveWorkspaceRoot())
    let turnId = ''

    try {
      const created = await this.client.createHostTurn(payload, options.signal)
      turnId = created.turn_id
    } catch (err) {
      const code = err instanceof RpaClientError ? err.code : 'RPA_ERROR'
      const msg = err instanceof Error ? err.message : String(err)
      yield {
        type: 'finish',
        reason:
          options.signal?.aborted || code === 'ABORTED'
            ? { kind: 'aborted', failure: { message: msg, code: 'ABORTED' } }
            : { kind: 'error', failure: { message: msg, code } },
      }
      return
    }

    const onAbort = () => {
      if (turnId) {
        void this.client.cancelTurn(turnId, 'Aborted by DSH host signal')
      }
    }
    options.signal?.addEventListener('abort', onAbort, { once: true })
    if (options.signal?.aborted) {
      await this.client.cancelTurn(turnId, 'Aborted by DSH host signal')
    }

    try {
      while (true) {
        if (options.signal?.aborted) {
          await this.client.cancelTurn(turnId, 'Aborted by DSH host signal')
          yield {
            type: 'finish',
            reason: {
              kind: 'aborted',
              failure: { message: 'Cancelled by DSH host', code: 'ABORTED' },
            },
          }
          return
        }

        const polled = await this.client.pollTurn(turnId, this.pollIntervalMs, options.signal)
        if (
          polled.status === 'READY' ||
          polled.status === 'CANCELLED' ||
          polled.status === 'FAILED' ||
          polled.status === 'DESYNCED'
        ) {
          const { chunks, isFinalStop } = rpaTurnToDshChunks(polled)
          // Mark dispatched BEFORE yielding chunks so consumers that `break` on `finish` never skip it!
          if (polled.status === 'READY') {
            await this.client.markDispatched(turnId, isFinalStop)
          }
          for (const chunk of chunks) {
            yield chunk
          }
          return
        }
        // Still waiting for human reply or artifacts; continue silently with zero fake tokens.
      }
    } catch (err) {
      const code = err instanceof RpaClientError ? err.code : 'RPA_POLL_ERROR'
      const msg = err instanceof Error ? err.message : String(err)
      yield {
        type: 'finish',
        reason:
          options.signal?.aborted || code === 'ABORTED'
            ? { kind: 'aborted', failure: { message: msg, code: 'ABORTED' } }
            : { kind: 'error', failure: { message: msg, code } },
      }
    } finally {
      options.signal?.removeEventListener('abort', onAbort)
    }
  }
}
