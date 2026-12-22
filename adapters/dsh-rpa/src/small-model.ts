import type { DshLlmService, RequestMessage, ToolSchema } from './dsh-types.js'
import type { SmartRouteConfig } from './smart-config.js'

export interface DshHostModelCandidate {
  provider: string
  providerName: string
  id: string
  name: string
}

export interface SmallModelMessage {
  role: 'user' | 'assistant' | 'tool'
  content: string
  toolCallId?: string
  toolName?: string
  isError?: boolean
  toolCalls?: Array<{ id: string; name: string; arguments: string }>
}

export interface SmallModelCallParams {
  system: string
  messages: SmallModelMessage[]
  tools?: ToolSchema[]
  maxTokens?: number
  temperature?: number
  signal?: AbortSignal
  timeoutMs?: number
}

export interface SmallModelToolCall {
  id: string
  name: string
  arguments: string
}

export interface SmallModelResponse {
  ok: boolean
  text: string
  toolCalls: SmallModelToolCall[]
  finishKind: 'stop' | 'tool-calls' | 'aborted' | 'error'
  errorCode?: string
  errorMessage?: string
  inputTokens: number
  outputTokens: number
  backendLabel: string
}

export interface SmallModelTestResult {
  ok: boolean
  backendLabel: string
  latencyMs: number
  replyPreview?: string
  error?: string
}

function smallModelScore(modelId: string, modelName: string): number {
  const s = `${modelId} ${modelName}`.toLowerCase()
  let score = 0
  if (s.includes('flash') || s.includes('lite') || s.includes('mini') || s.includes('nano')) score += 40
  if (s.includes('chat') || s.includes('fast') || s.includes('turbo') || s.includes('haiku')) score += 30
  if (s.includes('coder') || s.includes('7b') || s.includes('8b') || s.includes('4b') || s.includes('3b')) score += 20
  if (s.includes('reasoner') || s.includes('r1') || s.includes('opus') || s.includes('pro') || s.includes('o1')) {
    score -= 25
  }
  return score
}

function isValidHttpUrl(raw: string): boolean {
  try {
    const u = new URL(raw)
    return u.protocol === 'http:' || u.protocol === 'https:'
  } catch {
    return false
  }
}

/**
 * Unified dual-source small model client for `rpa-smart`:
 * 1. Primary: Reuses any non-RPA model already registered in DSH Desktop (`ctx.llm.stream`).
 * 2. Fallback / Custom: Standard OpenAI-compatible `/chat/completions` (Ollama, LM Studio, llama.cpp, API).
 */
export class SmallModelClient {
  private readonly ownProviderId: string
  private llmService: DshLlmService | null
  private callSeq = 0
  private cachedDshModels: DshHostModelCandidate[] | null = null
  private cachedDshModelsAt = 0
  private inflightModelsList: Promise<DshHostModelCandidate[]> | null = null
  private static readonly MODELS_CACHE_TTL_MS = 30000

  constructor(ownProviderId = 'rpa', llmService: DshLlmService | null = null) {
    this.ownProviderId = ownProviderId
    this.llmService = llmService
  }

  private nextCallId(): string {
    this.callSeq += 1
    return `sm_${this.callSeq}`
  }

  setLlmService(llm: DshLlmService | null): void {
    this.llmService = llm
    this.cachedDshModels = null
    this.cachedDshModelsAt = 0
  }

  async listAvailableDshModels(forceRefresh = false): Promise<DshHostModelCandidate[]> {
    const llm = this.llmService
    if (!llm || typeof llm.listProviders !== 'function' || typeof llm.listModels !== 'function') {
      return []
    }
    const now = Date.now()
    if (
      !forceRefresh &&
      this.cachedDshModels !== null &&
      now - this.cachedDshModelsAt < SmallModelClient.MODELS_CACHE_TTL_MS
    ) {
      return this.cachedDshModels
    }
    if (!forceRefresh && this.inflightModelsList) {
      return this.inflightModelsList
    }

    const fetchAll = async (): Promise<DshHostModelCandidate[]> => {
      const out: DshHostModelCandidate[] = []
      let providers: Array<{ id: string; name: string }> = []
      try {
        providers = llm.listProviders() || []
      } catch {
        return []
      }
      const eligible = providers.filter((p) => p && p.id && p.id !== this.ownProviderId)
      const results = await Promise.allSettled(
        eligible.map(async (p) => {
          const timeoutPromise = new Promise<never>((_res, rej) => {
            const tm = setTimeout(() => rej(new Error('listModels timeout')), 3000)
            if (typeof tm.unref === 'function') tm.unref()
          })
          const models = (await Promise.race([Promise.resolve(llm.listModels(p.id)), timeoutPromise])) || []
          return { provider: p, models }
        }),
      )
      for (const r of results) {
        if (r.status !== 'fulfilled') continue
        const { provider: p, models } = r.value
        for (const m of models) {
          if (!m || !m.id) continue
          out.push({
            provider: p.id,
            providerName: p.name || p.id,
            id: m.id,
            name: m.name || m.id,
          })
        }
      }
      out.sort((a, b) => smallModelScore(b.id, b.name) - smallModelScore(a.id, a.name))
      this.cachedDshModels = out
      this.cachedDshModelsAt = Date.now()
      return out
    }

    const task = fetchAll().finally(() => {
      if (this.inflightModelsList === task) this.inflightModelsList = null
    })
    this.inflightModelsList = task
    return task
  }

  async resolveBackend(cfg: SmartRouteConfig): Promise<{
    ready: boolean
    source: 'dsh' | 'openai'
    provider?: string
    model?: string
    label: string
    reason?: string
  }> {
    if (cfg.source === 'openai') {
      if (!isValidHttpUrl(cfg.openaiBaseUrl)) {
        return { ready: false, source: 'openai', label: 'OpenAI 兼容（未配置有效 URL）', reason: 'Invalid Base URL' }
      }
      if (!cfg.openaiModel) {
        return { ready: false, source: 'openai', label: 'OpenAI 兼容（未填写模型名）', reason: 'Missing model name' }
      }
      return {
        ready: true,
        source: 'openai',
        model: cfg.openaiModel,
        label: `OpenAI · ${cfg.openaiModel}`,
      }
    }

    // Primary: DSH host llm service
    const llm = this.llmService
    if (!llm || typeof llm.stream !== 'function') {
      // Fallback transparently to OpenAI-compat if the user configured one
      if (isValidHttpUrl(cfg.openaiBaseUrl) && cfg.openaiModel) {
        return {
          ready: true,
          source: 'openai',
          model: cfg.openaiModel,
          label: `OpenAI · ${cfg.openaiModel}`,
        }
      }
      return { ready: false, source: 'dsh', label: 'DSH 宿主模型（不可用）', reason: 'DSH host llm.stream unavailable' }
    }

    if (cfg.dshProvider && cfg.dshModel) {
      if (cfg.dshProvider === this.ownProviderId) {
        return {
          ready: false,
          source: 'dsh',
          label: 'DSH 宿主模型（禁止自路由）',
          reason: 'Cannot route rpa-smart to rpa provider itself',
        }
      }
      return {
        ready: true,
        source: 'dsh',
        provider: cfg.dshProvider,
        model: cfg.dshModel,
        label: `DSH · ${cfg.dshProvider}/${cfg.dshModel}`,
      }
    }

    const candidates = await this.listAvailableDshModels()
    const hit = cfg.dshProvider ? candidates.find((c) => c.provider === cfg.dshProvider) : candidates[0]
    if (hit) {
      return {
        ready: true,
        source: 'dsh',
        provider: hit.provider,
        model: hit.id,
        label: `DSH · ${hit.provider}/${hit.id}`,
      }
    }

    // If DSH has no other providers yet, check if OpenAI-compatible fallback is configured
    if (isValidHttpUrl(cfg.openaiBaseUrl) && cfg.openaiModel) {
      return {
        ready: true,
        source: 'openai',
        model: cfg.openaiModel,
        label: `OpenAI · ${cfg.openaiModel}`,
      }
    }

    return {
      ready: false,
      source: 'dsh',
      label: '未检测到可用小模型',
      reason: 'No non-RPA DSH host model found and no OpenAI-compatible endpoint configured',
    }
  }

  async call(cfg: SmartRouteConfig, params: SmallModelCallParams): Promise<SmallModelResponse> {
    const resolved = await this.resolveBackend(cfg)
    if (!resolved.ready) {
      return {
        ok: false,
        text: '',
        toolCalls: [],
        finishKind: 'error',
        errorCode: 'SMALL_MODEL_UNAVAILABLE',
        errorMessage: resolved.reason || 'Small model backend is not configured',
        inputTokens: 0,
        outputTokens: 0,
        backendLabel: resolved.label,
      }
    }

    if (resolved.source === 'dsh') {
      return this.callDshHost(resolved.provider || '', resolved.model || '', resolved.label, params)
    }
    return this.callOpenAiCompat(cfg, resolved.label, params)
  }

  private async callDshHost(
    provider: string,
    model: string,
    backendLabel: string,
    params: SmallModelCallParams,
  ): Promise<SmallModelResponse> {
    const llm = this.llmService
    if (!llm || typeof llm.stream !== 'function') {
      return {
        ok: false,
        text: '',
        toolCalls: [],
        finishKind: 'error',
        errorCode: 'DSH_LLM_UNAVAILABLE',
        errorMessage: 'ctx.llm.stream is unavailable',
        inputTokens: 0,
        outputTokens: 0,
        backendLabel,
      }
    }
    if (provider === this.ownProviderId) {
      return {
        ok: false,
        text: '',
        toolCalls: [],
        finishKind: 'error',
        errorCode: 'SELF_RECURSION_BLOCKED',
        errorMessage: 'Refused routing rpa-smart back to rpa provider',
        inputTokens: 0,
        outputTokens: 0,
        backendLabel,
      }
    }

    const dshMessages: RequestMessage[] = []
    for (const m of params.messages) {
      if (m.role === 'tool') {
        dshMessages.push({
          role: 'tool',
          source: { kind: 'tool', callId: m.toolCallId || 'c_1', toolName: m.toolName || 'tool' },
          isError: Boolean(m.isError),
          content: [{ type: 'text', text: m.content }],
        })
      } else if (m.role === 'assistant') {
        const blocks: Array<Record<string, unknown>> = []
        if (m.content) blocks.push({ type: 'text', text: m.content })
        for (const tc of m.toolCalls || []) {
          blocks.push({ type: 'tool-call', id: tc.id, name: tc.name, arguments: tc.arguments })
        }
        dshMessages.push({ role: 'assistant', content: blocks })
      } else {
        dshMessages.push({ role: 'user', content: [{ type: 'text', text: m.content }] })
      }
    }

    const timeoutMs = params.timeoutMs ?? 45000
    const timeoutCtrl = new AbortController()
    const onParentAbort = () => timeoutCtrl.abort(params.signal?.reason)
    if (params.signal) {
      if (params.signal.aborted) {
        return {
          ok: false,
          text: '',
          toolCalls: [],
          finishKind: 'aborted',
          errorCode: 'ABORTED',
          errorMessage: 'Aborted before calling DSH small model',
          inputTokens: 0,
          outputTokens: 0,
          backendLabel,
        }
      }
      params.signal.addEventListener('abort', onParentAbort, { once: true })
    }
    const timer = setTimeout(() => timeoutCtrl.abort(new Error('Small model request timed out')), timeoutMs)

    const textParts: string[] = []
    const toolCalls: SmallModelToolCall[] = []
    const partialToolCalls = new Map<number, { id: string; name: string; args: string }>()
    let inputTokens = 0
    let outputTokens = 0
    let finishKind: SmallModelResponse['finishKind'] = 'stop'
    let errorCode: string | undefined
    let errorMessage: string | undefined

    try {
      const stream = llm.stream({
        provider,
        model,
        system: params.system,
        messages: dshMessages,
        tools: params.tools && params.tools.length > 0 ? params.tools : undefined,
        temperature: params.temperature ?? 0.1,
        maxTokens: params.maxTokens ?? 4096,
        signal: timeoutCtrl.signal,
      })

      for await (const chunk of stream) {
        if (!chunk || typeof chunk !== 'object') continue
        if (chunk.type === 'text-delta' && typeof chunk.text === 'string') {
          textParts.push(chunk.text)
        } else if (chunk.type === 'tool-call-delta') {
          const cur = partialToolCalls.get(chunk.index) || {
            id: chunk.id || this.nextCallId(),
            name: chunk.name || '',
            args: '',
          }
          if (chunk.id) cur.id = chunk.id
          if (chunk.name) cur.name = chunk.name
          if (typeof chunk.argumentsDelta === 'string') cur.args += chunk.argumentsDelta
          partialToolCalls.set(chunk.index, cur)
        } else if (chunk.type === 'block-end' && chunk.block && typeof chunk.block === 'object') {
          const blk = chunk.block as Record<string, unknown>
          if (blk.type === 'tool-call' && typeof blk.name === 'string') {
            const argsStr =
              typeof blk.arguments === 'string' ? blk.arguments : JSON.stringify(blk.arguments ?? {})
            const partial = partialToolCalls.get(chunk.index)
            toolCalls.push({
              id: typeof blk.id === 'string' && blk.id ? blk.id : (partial?.id || this.nextCallId()),
              name: blk.name,
              arguments: argsStr,
            })
            partialToolCalls.delete(chunk.index)
          }
        } else if (chunk.type === 'usage' && chunk.usage) {
          inputTokens = chunk.usage.inputTokens ?? inputTokens
          outputTokens = chunk.usage.outputTokens ?? outputTokens
        } else if (chunk.type === 'finish' && chunk.reason) {
          if (chunk.reason.kind === 'error') {
            finishKind = 'error'
            errorCode = chunk.reason.failure?.code || 'DSH_SMALL_MODEL_ERROR'
            errorMessage = chunk.reason.failure?.message || 'DSH small model stream error'
          } else if (chunk.reason.kind === 'aborted') {
            finishKind = 'aborted'
            errorCode = 'ABORTED'
            errorMessage = chunk.reason.failure?.message || 'Aborted'
          } else if (chunk.reason.kind === 'tool-calls') {
            finishKind = 'tool-calls'
          } else {
            finishKind = 'stop'
          }
        }
      }

      // Flush any partial tool calls that didn't emit block-end
      for (const p of partialToolCalls.values()) {
        if (p.name) {
          toolCalls.push({ id: p.id, name: p.name, arguments: p.args || '{}' })
        }
      }
      if (toolCalls.length > 0 && finishKind === 'stop') {
        finishKind = 'tool-calls'
      }

      return {
        ok: finishKind !== 'error' && finishKind !== 'aborted',
        text: textParts.join(''),
        toolCalls,
        finishKind,
        errorCode,
        errorMessage,
        inputTokens,
        outputTokens,
        backendLabel,
      }
    } catch (err) {
      const aborted = timeoutCtrl.signal.aborted
      return {
        ok: false,
        text: textParts.join(''),
        toolCalls: [],
        finishKind: aborted ? 'aborted' : 'error',
        errorCode: aborted ? 'ABORTED' : 'DSH_SMALL_MODEL_THROW',
        errorMessage: err instanceof Error ? err.message : String(err),
        inputTokens,
        outputTokens,
        backendLabel,
      }
    } finally {
      clearTimeout(timer)
      if (params.signal) params.signal.removeEventListener('abort', onParentAbort)
    }
  }

  private async callOpenAiCompat(
    cfg: SmartRouteConfig,
    backendLabel: string,
    params: SmallModelCallParams,
  ): Promise<SmallModelResponse> {
    const url = `${cfg.openaiBaseUrl.replace(/\/+$/, '')}/chat/completions`
    const oaiMessages: Array<Record<string, unknown>> = [{ role: 'system', content: params.system }]

    for (const m of params.messages) {
      if (m.role === 'tool') {
        oaiMessages.push({
          role: 'tool',
          tool_call_id: m.toolCallId || 'c_1',
          content: m.content,
        })
      } else if (m.role === 'assistant') {
        const entry: Record<string, unknown> = {
          role: 'assistant',
          content: m.content || null,
        }
        if (m.toolCalls && m.toolCalls.length > 0) {
          entry.tool_calls = m.toolCalls.map((tc) => ({
            id: tc.id,
            type: 'function',
            function: { name: tc.name, arguments: tc.arguments },
          }))
        }
        oaiMessages.push(entry)
      } else {
        oaiMessages.push({ role: 'user', content: m.content })
      }
    }

    const body: Record<string, unknown> = {
      model: cfg.openaiModel,
      messages: oaiMessages,
      temperature: params.temperature ?? 0.1,
      max_tokens: params.maxTokens ?? 4096,
      stream: false,
    }
    if (params.tools && params.tools.length > 0) {
      body.tools = params.tools.map((t) => ({
        type: 'function',
        function: {
          name: t.name,
          description: t.description || '',
          parameters: t.parameters || { type: 'object', properties: {} },
        },
      }))
      body.tool_choice = 'auto'
    }

    const headers: Record<string, string> = { 'Content-Type': 'application/json' }
    if (cfg.openaiApiKey) {
      headers.Authorization = `Bearer ${cfg.openaiApiKey}`
    }

    const timeoutMs = params.timeoutMs ?? 45000
    const timeoutCtrl = new AbortController()
    const onParentAbort = () => timeoutCtrl.abort(params.signal?.reason)
    if (params.signal) {
      if (params.signal.aborted) {
        return {
          ok: false,
          text: '',
          toolCalls: [],
          finishKind: 'aborted',
          errorCode: 'ABORTED',
          errorMessage: 'Aborted before calling OpenAI-compatible small model',
          inputTokens: 0,
          outputTokens: 0,
          backendLabel,
        }
      }
      params.signal.addEventListener('abort', onParentAbort, { once: true })
    }
    const timer = setTimeout(() => timeoutCtrl.abort(new Error('OpenAI-compatible request timed out')), timeoutMs)

    try {
      const resp = await fetch(url, {
        method: 'POST',
        headers,
        body: JSON.stringify(body),
        signal: timeoutCtrl.signal,
      })
      const rawText = await resp.text()
      if (!resp.ok) {
        return {
          ok: false,
          text: '',
          toolCalls: [],
          finishKind: 'error',
          errorCode: `HTTP_${resp.status}`,
          errorMessage: `Endpoint returned HTTP ${resp.status}: ${rawText.slice(0, 240)}`,
          inputTokens: 0,
          outputTokens: 0,
          backendLabel,
        }
      }

      const data = JSON.parse(rawText) as {
        error?: { message?: string; code?: string; type?: string } | string
        choices?: Array<{
          message?: {
            content?: string | Array<{ type?: string; text?: string }> | null
            tool_calls?: Array<{
              id?: string
              function?: { name?: string; arguments?: string | Record<string, unknown> }
            }>
          }
          finish_reason?: string
        }>
        usage?: { prompt_tokens?: number; completion_tokens?: number }
      }

      if (!data || typeof data !== 'object' || data.error) {
        const errMsg =
          typeof data?.error === 'string'
            ? data.error
            : (data?.error && typeof data.error === 'object' && typeof data.error.message === 'string'
                ? data.error.message
                : 'OpenAI-compatible endpoint returned an error payload')
        return {
          ok: false,
          text: '',
          toolCalls: [],
          finishKind: 'error',
          errorCode: 'OPENAI_API_ERROR',
          errorMessage: errMsg,
          inputTokens: 0,
          outputTokens: 0,
          backendLabel,
        }
      }

      const choice = Array.isArray(data.choices) && data.choices.length > 0 ? data.choices[0] : undefined
      const msg = choice?.message
      if (!choice || !msg || typeof msg !== 'object') {
        return {
          ok: false,
          text: '',
          toolCalls: [],
          finishKind: 'error',
          errorCode: 'INVALID_OPENAI_RESPONSE',
          errorMessage: 'OpenAI-compatible response missing choices[0].message',
          inputTokens: 0,
          outputTokens: 0,
          backendLabel,
        }
      }

      let text = ''
      if (typeof msg.content === 'string') {
        text = msg.content
      } else if (Array.isArray(msg.content)) {
        text = msg.content
          .filter((part) => part && typeof part === 'object' && typeof part.text === 'string')
          .map((part) => part.text as string)
          .join('')
      }
      const toolCalls: SmallModelToolCall[] = []
      for (const tc of msg.tool_calls || []) {
        const fn = tc?.function
        if (!fn || typeof fn.name !== 'string' || !fn.name) continue
        const argsStr =
          typeof fn.arguments === 'string' ? fn.arguments : JSON.stringify(fn.arguments ?? {})
        toolCalls.push({
          id: typeof tc.id === 'string' && tc.id ? tc.id : this.nextCallId(),
          name: fn.name,
          arguments: argsStr,
        })
      }

      return {
        ok: true,
        text,
        toolCalls,
        finishKind: toolCalls.length > 0 ? 'tool-calls' : 'stop',
        inputTokens: data.usage?.prompt_tokens ?? Math.max(1, Math.ceil(JSON.stringify(body).length / 4)),
        outputTokens: data.usage?.completion_tokens ?? Math.max(1, Math.ceil(text.length / 4)),
        backendLabel,
      }
    } catch (err) {
      const aborted = timeoutCtrl.signal.aborted
      return {
        ok: false,
        text: '',
        toolCalls: [],
        finishKind: aborted ? 'aborted' : 'error',
        errorCode: aborted ? 'ABORTED' : 'OPENAI_FETCH_ERROR',
        errorMessage: err instanceof Error ? err.message : String(err),
        inputTokens: 0,
        outputTokens: 0,
        backendLabel,
      }
    } finally {
      clearTimeout(timer)
      if (params.signal) params.signal.removeEventListener('abort', onParentAbort)
    }
  }

  async testConnection(cfg: SmartRouteConfig): Promise<SmallModelTestResult> {
    const t0 = Date.now()
    const resolved = await this.resolveBackend(cfg)
    if (!resolved.ready) {
      return {
        ok: false,
        backendLabel: resolved.label,
        latencyMs: Date.now() - t0,
        error: resolved.reason || 'Small model not configured',
      }
    }
    const resp = await this.call(cfg, {
      system: 'Reply concisely with OK.',
      messages: [{ role: 'user', content: 'ping' }],
      maxTokens: 16,
      temperature: 0,
      timeoutMs: 15000,
    })
    return {
      ok: resp.ok,
      backendLabel: resp.backendLabel,
      latencyMs: Date.now() - t0,
      replyPreview: resp.text.trim().slice(0, 80),
      error: resp.ok ? undefined : resp.errorMessage || resp.errorCode,
    }
  }
}
