import type { GenerateOptions, StreamChunk, ToolSchema } from './dsh-types.js'
import type { RpaLocalClient, RpaTurnPayload } from './client.js'
import type { SmartConfigStore, SmartRouteConfig } from './smart-config.js'
import type { SmallModelClient, SmallModelMessage, SmallModelToolCall } from './small-model.js'
import { rpaTurnToDshChunks, serializeDshOptionsToRpaRequest } from './translate.js'

export type SmartPhase =
  | 'IDLE'
  | 'RECON_RUNNING'
  | 'WAITING_WEB_BRAIN'
  | 'TRANSLATING_REPLY'
  | 'EXEC_FOLLOWING_PLAN'
  | 'ESCALATED_MANUAL'

export interface SmartSessionView {
  hostSessionId: string
  rpaSessionId: string
  activeTurnId: string
  phase: SmartPhase
  reconSteps: number
  maxReconSteps: number
  execSteps: number
  maxExecSteps: number
  consecutiveErrors: number
  maxConsecutiveErrors: number
  escalationReason: string
  lastNote: string
  updatedAt: string
}

interface SmartSessionInternal {
  hostSessionId: string
  rpaSessionId: string
  activeTurnId: string
  lastUserMsgKey: string
  phase: SmartPhase
  reconSteps: number
  execSteps: number
  execToolsRunSinceDirective: number
  consecutiveErrors: number
  webBrainConsulted: boolean
  hasWebBrainDirective: boolean
  activeWebDirective: string
  forceEscalateToWeb: boolean
  escalationReason: string
  lastNote: string
  activeSmallCtrl: AbortController | null
  activeTurnTools: ToolSchema[]
  updatedAt: string
}

export interface SmartDashboardSnapshot {
  configured: boolean
  backendLabel: string
  backendSource: 'dsh' | 'openai'
  activeSessions: SmartSessionView[]
}

export interface SmartSubmitReplyResult {
  status: number
  contentType: string
  body: string
  smartTranslated?: boolean
}

const READ_ONLY_RECON_TOOLS = new Set([
  'read',
  'read_file',
  'glob',
  'grep',
  'list',
  'ls',
  'list_files',
  'list_dir',
  'find',
  'search',
  'view',
  'stat',
  'dir',
])

export function isReadOnlyReconTool(toolName: string): boolean {
  return READ_ONLY_RECON_TOOLS.has(toolName.toLowerCase())
}

function nowIso(): string {
  return new Date().toISOString()
}

function extractCompactMessages(options: GenerateOptions): {
  messages: SmallModelMessage[]
  lastHumanUserKey: string
  lastHumanUserText: string
  latestRole: string
  latestTurnAllToolErrors: boolean
  latestTurnHadAnyToolError: boolean
  latestTurnAllToolSuccess: boolean
} {
  const payload = serializeDshOptionsToRpaRequest(options, '')
  const rawMsgs = Array.isArray(payload.messages)
    ? (payload.messages as Array<Record<string, unknown>>)
    : []

  const messages: SmallModelMessage[] = []
  let lastHumanUserIdx = -1
  let lastHumanUserText = ''

  for (let i = 0; i < rawMsgs.length; i++) {
    const m = rawMsgs[i]
    const role = String(m.role || 'user')
    const content = typeof m.content === 'string' ? m.content : ''
    if (role === 'user') {
      lastHumanUserIdx = i
      lastHumanUserText = content
      messages.push({ role: 'user', content })
    } else if (role === 'assistant') {
      const tcs = Array.isArray(m.tool_calls)
        ? (m.tool_calls as Array<{ id?: string; name?: string; arguments?: string }>).map((tc) => ({
            id: String(tc.id || ''),
            name: String(tc.name || ''),
            arguments: typeof tc.arguments === 'string' ? tc.arguments : JSON.stringify(tc.arguments ?? {}),
          }))
        : undefined
      messages.push({ role: 'assistant', content, toolCalls: tcs })
    } else if (role === 'tool') {
      messages.push({
        role: 'tool',
        content,
        toolCallId: typeof m.tool_call_id === 'string' ? m.tool_call_id : undefined,
        toolName: typeof m.tool_name === 'string' ? m.tool_name : undefined,
        isError: m.is_error === true,
      })
    }
  }

  // Inspect trailing tool outputs (since the last non-tool message) for error circuit-breaker accounting
  let trailingToolCount = 0
  let trailingToolErrors = 0
  for (let i = messages.length - 1; i >= 0; i--) {
    if (messages[i].role !== 'tool') break
    trailingToolCount++
    if (messages[i].isError) trailingToolErrors++
  }

  const latestRole = messages.length > 0 ? messages[messages.length - 1].role : ''
  const lastHumanUserKey = `${lastHumanUserIdx}:${lastHumanUserText.slice(0, 120)}:${lastHumanUserText.length}`

  return {
    messages,
    lastHumanUserKey,
    lastHumanUserText,
    latestRole,
    latestTurnAllToolErrors: trailingToolCount > 0 && trailingToolErrors === trailingToolCount,
    latestTurnHadAnyToolError: trailingToolErrors > 0,
    latestTurnAllToolSuccess: trailingToolCount > 0 && trailingToolErrors === 0,
  }
}

function findBalancedJsonObjectEnd(text: string, start: number): number {
  if (start < 0 || start >= text.length || text[start] !== '{') return -1
  let depth = 0
  let inStr = false
  let escaped = false
  for (let i = start; i < text.length; i++) {
    const c = text[i]
    if (inStr) {
      if (escaped) escaped = false
      else if (c === '\\') escaped = true
      else if (c === '"') inStr = false
      continue
    }
    if (c === '"') {
      inStr = true
      continue
    }
    if (c === '/' && i + 1 < text.length && text[i + 1] === '/') {
      while (i < text.length && text[i] !== '\n') i++
      continue
    }
    if (c === '{') depth++
    else if (c === '}') {
      depth--
      if (depth === 0) return i
    }
  }
  return -1
}

function looksLikeControlJsonObject(objText: string): boolean {
  const tagMatch = /"tag"\s*:\s*"([^"]+)"/.exec(objText)
  if (!tagMatch) return false
  const tagVal = tagMatch[1]
  const isStructuredTag =
    /^#?[A-Za-z0-9_.-]+\/\d+\/[A-Za-z0-9_.-]+$/.test(tagVal) ||
    /^[A-Za-z0-9_]{3,}-\d+-[A-Za-z0-9_]{3,}$/.test(tagVal)
  if (isStructuredTag) return true
  return (
    /"calls"\s*:/.test(objText) ||
    /"done"\s*:/.test(objText) ||
    /"ask"\s*:/.test(objText) ||
    /"protocol"\s*:\s*"RPA\/1"/.test(objText)
  )
}

function normalizeValidatedToolCalls(
  calls: SmallModelToolCall[],
  allowedNames: Set<string>,
): { ok: true; calls: SmallModelToolCall[] } | { ok: false; badTool: string } {
  const out: SmallModelToolCall[] = []
  for (const c of calls) {
    if (!allowedNames.has(c.name)) continue
    const rawArgs = typeof c.arguments === 'string' ? c.arguments.trim() : ''
    if (!rawArgs) {
      out.push({ ...c, arguments: '{}' })
      continue
    }
    try {
      const parsed = JSON.parse(rawArgs)
      if (!parsed || typeof parsed !== 'object' || Array.isArray(parsed)) {
        return { ok: false, badTool: c.name }
      }
      out.push({ ...c, arguments: rawArgs })
    } catch {
      return { ok: false, badTool: c.name }
    }
  }
  return { ok: true, calls: out }
}

function looksActionableNaturalReply(rawText: string): boolean {
  const t = rawText.trim()
  if (!t) return false
  // Has fenced code blocks (e.g. ```cpp, ```html, ```ts, ```bash, ```powershell)
  if (t.includes('```')) return true
  // Explicit file-creation / command / edit directive cues in Chinese or English
  const cues = [
    /(?:写入|创建|保存|修改|更新|编辑|运行|执行|编译|测试)\s*[`"'“「]?[A-Za-z0-9_.\-/\\]+/i,
    /(?:write|create|save|edit|modify|update|run|execute|compile|build)\s+[`"']?[A-Za-z0-9_.\-/\\]+/i,
    /\b(?:cl\.exe|cmake|node|npm|python|py|pytest|cargo|go\s+test|gcc|g\+\+)\b/i,
  ]
  return cues.some((re) => re.test(t))
}

export function hasExplicitProtocolEnvelope(rawText: string): boolean {
  const trimmedAll = rawText.trim()
  // Recognize Markdown rich-text-copied escaped JSON envelopes (`\`\`\`json\` ... `\`\`\``)
  // so rpa-smart passes them straight to C++ RestoreMarkdownCopiedJson / RestoreEscapedJsonFences in 0ms!
  if (/^ {0,4}(?:\\`){3,}jsonc?\\?\s*(?:\r?\n|$)/im.test(trimmedAll)) {
    if (/(?:\\?"tag\\?"|\\?"calls\\?"|\\?"done\\?"|\\?"ask\\?")/.test(trimmedAll)) {
      return true
    }
  }
  const lines = rawText.split(/\r?\n/)
  let inFence = false
  let fenceChar = ''
  let fenceCount = 0
  let fenceIndent = 0
  let fenceLang = ''
  let fenceBodyLines: string[] = []
  const outsideLines: string[] = []
  const anchorRe =
    /^\s*(?:>\s*)*(?:[-*]\s+)?(?:\*\*)?(?:编号|记录号|参考号|轮次编号|记号|标识|ref|reference|tag|turn[\s_-]?ref|record)(?:\*\*)?\s*[:：]\s*(?:\*\*)?`?#?(?:[A-Za-z0-9_.-]+\/\d+\/[A-Za-z0-9_.-]+|[A-Za-z0-9_]{3,}-\d+-[A-Za-z0-9_]{3,})`?/i

  for (const line of lines) {
    if (inFence) {
      const closeMaxIndent = Math.max(3, fenceIndent + 1)
      const mClose = new RegExp(`^ {0,${closeMaxIndent}}${fenceChar}{${fenceCount},}\\s*$`)
      if (mClose.test(line)) {
        if (fenceLang === '' || fenceLang === 'json' || fenceLang === 'jsonc') {
          const body = fenceBodyLines.join('\n').trim()
          if (body.startsWith('{')) {
            const end = findBalancedJsonObjectEnd(body, 0)
            const objText = end > 0 ? body.slice(0, end + 1) : body
            if (looksLikeControlJsonObject(objText)) return true
          }
        }
        inFence = false
        fenceBodyLines = []
      } else {
        fenceBodyLines.push(line)
      }
      continue
    }

    const mOpen = /^( {0,4})(`{3,}|~{3,})(.*)$/.exec(line)
    if (mOpen && !(mOpen[2][0] === '`' && mOpen[3].includes('`'))) {
      inFence = true
      fenceIndent = mOpen[1].length
      fenceChar = mOpen[2][0]
      fenceCount = mOpen[2].length
      fenceLang = mOpen[3].trim().toLowerCase().split(/\s+/)[0] || ''
      fenceBodyLines = []
      continue
    }

    if (anchorRe.test(line.trim())) return true
    outsideLines.push(line)
  }

  // Also detect unfenced top-level JSON control objects outside code blocks (e.g. HTML selection copy)
  const outsideText = outsideLines.join('\n')
  let idx = 0
  while (idx < outsideText.length) {
    const brace = outsideText.indexOf('{', idx)
    if (brace < 0) break
    const end = findBalancedJsonObjectEnd(outsideText, brace)
    if (end > brace) {
      if (looksLikeControlJsonObject(outsideText.slice(brace, end + 1))) return true
      idx = end + 1
    } else {
      idx = brace + 1
    }
  }
  return false
}

export function extractFirstJsonBlock(raw: string): string | null {
  // Scan fenced JSON blocks using JSON-string-aware balanced brace matching so nested ``` inside strings never truncate!
  let pos = 0
  while (pos < raw.length) {
    const nl = raw.indexOf('\n', pos)
    const lineEnd = nl < 0 ? raw.length : nl
    const line = raw.slice(pos, lineEnd).replace(/\r$/, '')
    const nextPos = nl < 0 ? raw.length : nl + 1
    const mOpen = /^( {0,4})(`{3,}|~{3,})(.*)$/.exec(line)
    if (mOpen && !(mOpen[2][0] === '`' && mOpen[3].includes('`'))) {
      const lang = mOpen[3].trim().toLowerCase().split(/\s+/)[0] || ''
      if (lang === '' || lang === 'json' || lang === 'jsonc') {
        let bracePos = nextPos
        while (bracePos < raw.length && /\s/.test(raw[bracePos])) bracePos++
        if (bracePos < raw.length && raw[bracePos] === '{') {
          const end = findBalancedJsonObjectEnd(raw, bracePos)
          if (end > bracePos) {
            return raw.slice(bracePos, end + 1).trim()
          }
        }
      }
    }
    if (nl < 0) break
    pos = nextPos
  }

  const firstBrace = raw.indexOf('{')
  if (firstBrace >= 0) {
    const balancedEnd = findBalancedJsonObjectEnd(raw, firstBrace)
    if (balancedEnd > firstBrace) {
      return raw.slice(firstBrace, balancedEnd + 1).trim()
    }
    const lastBrace = raw.lastIndexOf('}')
    if (lastBrace > firstBrace) {
      return raw.slice(firstBrace, lastBrace + 1).trim()
    }
  }
  return null
}

function buildToolCatalogText(tools: ToolSchema[]): string {
  return tools
    .map((t) => {
      const schema = (t.parameters || {}) as {
        required?: string[]
        properties?: Record<string, { type?: string }>
      }
      const req = new Set(Array.isArray(schema.required) ? schema.required : [])
      const props = schema.properties && typeof schema.properties === 'object' ? Object.keys(schema.properties) : []
      const paramsStr = props.map((k) => `${k}${req.has(k) ? '*' : '?'}:${schema.properties?.[k]?.type || 'any'}`).join(', ')
      return `- ${t.name}(${paramsStr}): ${(t.description || '').replace(/\s+/g, ' ').slice(0, 120)}`
    })
    .join('\n')
}

function emitToolCallChunks(
  calls: SmallModelToolCall[],
  inputTokens: number,
  outputTokens: number,
): StreamChunk[] {
  const chunks: StreamChunk[] = []
  let idx = 0
  for (const call of calls) {
    const rawArgs = typeof call.arguments === 'string' ? call.arguments : JSON.stringify(call.arguments ?? {})
    chunks.push({ type: 'block-start', index: idx, blockType: 'tool-call' })
    chunks.push({
      type: 'tool-call-delta',
      index: idx,
      id: call.id,
      name: call.name,
      argumentsDelta: rawArgs,
    })
    chunks.push({
      type: 'block-end',
      index: idx,
      block: { type: 'tool-call', id: call.id, name: call.name, arguments: rawArgs },
    })
    idx++
  }
  chunks.push({
    type: 'usage',
    usage: {
      inputTokens: Math.max(1, inputTokens),
      outputTokens: Math.max(1, outputTokens),
      totalTokens: Math.max(2, inputTokens + outputTokens),
    },
  })
  chunks.push({ type: 'finish', reason: { kind: 'tool-calls' } })
  return chunks
}

function emitFinalTextChunks(text: string, inputTokens: number, outputTokens: number): StreamChunk[] {
  return [
    { type: 'block-start', index: 0, blockType: 'text' },
    { type: 'text-delta', index: 0, text },
    { type: 'block-end', index: 0, block: { type: 'text', text } },
    {
      type: 'usage',
      usage: {
        inputTokens: Math.max(1, inputTokens),
        outputTokens: Math.max(1, outputTokens),
        totalTokens: Math.max(2, inputTokens + outputTokens),
      },
    },
    { type: 'finish', reason: { kind: 'stop' } },
  ]
}

/**
 * Smart Router for `rpa-smart` (反代一切-智能路由).
 *
 * Iron architectural rule:
 * - The Web Large Model is the ONLY intelligent decision-maker ("the brain").
 * - The small model NEVER takes over intelligent tasks or answers complex tasks on its own.
 * - The small model strictly serves as:
 *   1) Read-only workspace scout (gather context -> escalate to Web Large Model)
 *   2) Protocol translator & verbose log compressor (faithful natural/malformed web reply -> strict C++-validated calls)
 *   3) Mechanical execution relay carrying out the Web Large Model's approved plan/directive (bounded by step & error circuit breakers).
 */
export class SmartRouter {
  private readonly configStore: SmartConfigStore
  private readonly smallModel: SmallModelClient
  private readonly rpaClient: RpaLocalClient
  private readonly sessions = new Map<string, SmartSessionInternal>()
  private readonly turnIdToHostSession = new Map<string, string>()

  constructor(configStore: SmartConfigStore, smallModel: SmallModelClient, rpaClient: RpaLocalClient) {
    this.configStore = configStore
    this.smallModel = smallModel
    this.rpaClient = rpaClient
  }

  getConfigStore(): SmartConfigStore {
    return this.configStore
  }

  getSmallModelClient(): SmallModelClient {
    return this.smallModel
  }

  private getOrCreateSession(hostSessionId: string): SmartSessionInternal {
    const key = hostSessionId || 'default'
    let s = this.sessions.get(key)
    if (!s) {
      s = {
        hostSessionId: key,
        rpaSessionId: '',
        activeTurnId: '',
        lastUserMsgKey: '',
        phase: 'IDLE',
        reconSteps: 0,
        execSteps: 0,
        execToolsRunSinceDirective: 0,
        consecutiveErrors: 0,
        webBrainConsulted: false,
        hasWebBrainDirective: false,
        activeWebDirective: '',
        forceEscalateToWeb: false,
        escalationReason: '',
        lastNote: '',
        activeSmallCtrl: null,
        activeTurnTools: [],
        updatedAt: nowIso(),
      }
      this.sessions.set(key, s)
    }
    return s
  }

  private toView(s: SmartSessionInternal, cfg: SmartRouteConfig): SmartSessionView {
    return {
      hostSessionId: s.hostSessionId,
      rpaSessionId: s.rpaSessionId,
      activeTurnId: s.activeTurnId,
      phase: s.phase,
      reconSteps: s.reconSteps,
      maxReconSteps: cfg.maxReconSteps,
      execSteps: s.execSteps,
      maxExecSteps: cfg.maxExecSteps,
      consecutiveErrors: s.consecutiveErrors,
      maxConsecutiveErrors: cfg.maxConsecutiveErrors,
      escalationReason: s.escalationReason,
      lastNote: s.lastNote,
      updatedAt: s.updatedAt,
    }
  }

  async getDashboardSnapshot(): Promise<SmartDashboardSnapshot> {
    const cfg = this.configStore.get()
    const resolved = await this.smallModel.resolveBackend(cfg)
    const activeSessions: SmartSessionView[] = []
    for (const s of this.sessions.values()) {
      if (s.phase !== 'IDLE') {
        activeSessions.push(this.toView(s, cfg))
      }
    }
    activeSessions.sort((a, b) => (b.updatedAt > a.updatedAt ? 1 : -1))
    return {
      configured: resolved.ready,
      backendLabel: resolved.label,
      backendSource: resolved.source,
      activeSessions: activeSessions.slice(0, 10),
    }
  }

  /**
   * Immediately interrupts any in-flight small model call for a session and escalates to Web Large Model.
   */
  escalateToWebBrain(hostSessionId?: string): boolean {
    let target: SmartSessionInternal | undefined
    if (hostSessionId) {
      target = this.sessions.get(hostSessionId)
    } else {
      for (const s of this.sessions.values()) {
        if (s.phase === 'RECON_RUNNING' || s.phase === 'EXEC_FOLLOWING_PLAN' || s.phase === 'TRANSLATING_REPLY') {
          target = s
          break
        }
      }
    }
    if (!target) return false
    target.forceEscalateToWeb = true
    target.escalationReason = '用户一键转交网页端大模型'
    target.phase = 'ESCALATED_MANUAL'
    target.lastNote = '正在中断小模型并转交网页端大模型…'
    target.updatedAt = nowIso()
    if (target.activeSmallCtrl) {
      try {
        target.activeSmallCtrl.abort(new Error('Escalated to Web Large Model by user'))
      } catch {
        // ignore
      }
    }
    return true
  }

  /**
   * Main `rpa-smart` stream orchestrator called by `RpaLlmAdapter.stream()` when model === 'rpa-smart'.
   */
  async *streamSmart(
    options: GenerateOptions,
    workspaceRoot: string,
    pollIntervalMs: number,
  ): AsyncIterable<StreamChunk> {
    const cfg = this.configStore.get()
    const sessionKey = options.sessionId || 'smart-default'
    const sess = this.getOrCreateSession(sessionKey)
    const extracted = extractCompactMessages(options)
    const allTools = Array.isArray(options.tools) ? options.tools : []
    sess.activeTurnTools = allTools

    // Detect a brand-new human prompt -> reset per-request recon & execution budgets
    if (extracted.lastHumanUserKey !== sess.lastUserMsgKey) {
      sess.lastUserMsgKey = extracted.lastHumanUserKey
      sess.reconSteps = 0
      sess.execSteps = 0
      sess.execToolsRunSinceDirective = 0
      sess.consecutiveErrors = 0
      sess.webBrainConsulted = false
      sess.hasWebBrainDirective = false
      sess.activeWebDirective = ''
      sess.forceEscalateToWeb = false
      sess.escalationReason = ''
      sess.lastNote = ''
      sess.phase = 'IDLE'
      sess.updatedAt = nowIso()
    } else {
      // Continuing tool-result turn: any failing tool in a parallel batch increments consecutiveErrors;
      // reset to 0 only when ALL trailing tool calls succeeded.
      if (extracted.latestTurnHadAnyToolError) {
        sess.consecutiveErrors += 1
      } else if (extracted.latestTurnAllToolSuccess) {
        sess.consecutiveErrors = 0
      }
    }

    const backend = await this.smallModel.resolveBackend(cfg)

    // ─── PHASE 1: Read-Only Reconnaissance (before Web Brain has decided) ───
    if (
      backend.ready &&
      cfg.enableReadOnlyRecon &&
      !sess.webBrainConsulted &&
      !sess.forceEscalateToWeb &&
      sess.reconSteps < cfg.maxReconSteps
    ) {
      const readOnlyTools = allTools.filter((t) => isReadOnlyReconTool(t.name))
      if (readOnlyTools.length > 0) {
        const reconResult = await this.runReadOnlyReconStep(cfg, sess, extracted.messages, readOnlyTools, options.signal)
        if (reconResult.kind === 'aborted') {
          yield {
            type: 'finish',
            reason: {
              kind: 'aborted',
              failure: { message: 'Aborted by host signal during smart recon', code: 'ABORTED' },
            },
          }
          return
        }
        if (reconResult.kind === 'tool-calls' && reconResult.calls.length > 0) {
          sess.reconSteps += 1
          sess.lastNote = `只读侦察第 ${sess.reconSteps}/${cfg.maxReconSteps} 步（${reconResult.calls.map((c) => c.name).join(', ')}）`
          sess.updatedAt = nowIso()
          for (const ch of emitToolCallChunks(reconResult.calls, reconResult.inputTokens, reconResult.outputTokens)) {
            yield ch
          }
          return
        }
        // Otherwise: small model finished recon (READY_FOR_BRAIN) or failed/escalated -> preserve exact reason!
        if (!sess.escalationReason) {
          sess.escalationReason =
            reconResult.reason ||
            (sess.reconSteps > 0
              ? `已完成 ${sess.reconSteps} 步只读侦察，请交网页端大模型决策`
              : '无需额外侦察，直接交网页端大模型决策')
        }
      }
    }

    // ─── PHASE 3: Mechanical Execution Loop (strictly following Web Brain's approved plan) ───
    if (
      backend.ready &&
      cfg.enableMechanicalExec &&
      sess.webBrainConsulted &&
      sess.hasWebBrainDirective &&
      !sess.forceEscalateToWeb &&
      extracted.latestRole === 'tool'
    ) {
      if (sess.consecutiveErrors >= cfg.maxConsecutiveErrors) {
        sess.escalationReason = `连续执行报错 ${sess.consecutiveErrors} 次，已触发熔断转交网页端大模型`
      } else if (sess.execSteps >= cfg.maxExecSteps) {
        sess.escalationReason = `已自动执行 ${sess.execSteps}/${cfg.maxExecSteps} 步，暂停汇报并交网页端大模型确认`
      } else {
        const execResult = await this.runMechanicalExecStep(cfg, sess, extracted.messages, allTools, options.signal)
        if (execResult.kind === 'aborted') {
          yield {
            type: 'finish',
            reason: {
              kind: 'aborted',
              failure: { message: 'Aborted by host signal during smart execution', code: 'ABORTED' },
            },
          }
          return
        }
        if (execResult.kind === 'tool-calls' && execResult.calls.length > 0) {
          sess.execSteps += 1
          sess.execToolsRunSinceDirective += execResult.calls.length
          sess.lastNote = `按网页大模型方案自动执行第 ${sess.execSteps}/${cfg.maxExecSteps} 步（${execResult.calls.map((c) => c.name).join(', ')}）`
          sess.updatedAt = nowIso()
          for (const ch of emitToolCallChunks(execResult.calls, execResult.inputTokens, execResult.outputTokens)) {
            yield ch
          }
          return
        }
        if (
          execResult.kind === 'plan-verified' &&
          !extracted.latestTurnHadAnyToolError &&
          execResult.summary.length > 0
        ) {
          // Verified mechanical execution completion of Web Brain's plan!
          sess.hasWebBrainDirective = false
          sess.phase = 'IDLE'
          sess.lastNote = '网页大模型方案已全部落地并校验通过'
          sess.updatedAt = nowIso()
          for (const ch of emitFinalTextChunks(execResult.summary, execResult.inputTokens, execResult.outputTokens)) {
            yield ch
          }
          return
        }
        if (!sess.escalationReason) {
          sess.escalationReason = execResult.reason || '需网页端大模型进一步判断与指导'
        }
      }
    }

    // ─── PHASE 2: Escalate to Web Large Model (Human Copy-Paste Relay via C++ Engine) ───
    if (!backend.ready && !sess.escalationReason) {
      sess.escalationReason = '未检测到可用小模型，已自动回退人工模式'
    }
    sess.phase = 'WAITING_WEB_BRAIN'
    sess.forceEscalateToWeb = false
    sess.lastNote = sess.escalationReason || '等待网页端大模型决策'
    sess.updatedAt = nowIso()

    const payload = serializeDshOptionsToRpaRequest(options, workspaceRoot)
    // Optional Scope 2: compress ultra-verbose tool logs before handing to Web Brain (neutral factual summary only)
    if (backend.ready && cfg.enableProtocolTranslation) {
      await this.compressVerboseToolLogsInPayload(cfg, payload, options.signal)
    }

    let turnId = ''
    try {
      const created = await this.rpaClient.createHostTurn(payload, options.signal)
      turnId = created.turn_id
      sess.rpaSessionId = created.session_id
      sess.activeTurnId = turnId
      this.turnIdToHostSession.set(turnId, sess.hostSessionId)
      sess.updatedAt = nowIso()
    } catch (err) {
      sess.phase = 'IDLE'
      sess.updatedAt = nowIso()
      const msg = err instanceof Error ? err.message : String(err)
      yield {
        type: 'finish',
        reason: options.signal?.aborted
          ? { kind: 'aborted', failure: { message: msg, code: 'ABORTED' } }
          : { kind: 'error', failure: { message: msg, code: 'RPA_ERROR' } },
      }
      return
    }

    const onAbort = () => {
      if (turnId) void this.rpaClient.cancelTurn(turnId, 'Aborted by DSH host signal')
    }
    options.signal?.addEventListener('abort', onAbort, { once: true })
    if (options.signal?.aborted) {
      await this.rpaClient.cancelTurn(turnId, 'Aborted by DSH host signal')
    }

    try {
      while (true) {
        if (options.signal?.aborted) {
          await this.rpaClient.cancelTurn(turnId, 'Aborted by DSH host signal')
          sess.phase = 'IDLE'
          if (!sess.webBrainConsulted) sess.lastUserMsgKey = ''
          sess.updatedAt = nowIso()
          yield {
            type: 'finish',
            reason: { kind: 'aborted', failure: { message: 'Cancelled by DSH host', code: 'ABORTED' } },
          }
          return
        }

        const polled: RpaTurnPayload = await this.rpaClient.pollTurn(turnId, pollIntervalMs, options.signal)
        if (
          polled.status === 'READY' ||
          polled.status === 'CANCELLED' ||
          polled.status === 'FAILED' ||
          polled.status === 'DESYNCED'
        ) {
          const { chunks, isFinalStop } = rpaTurnToDshChunks(polled)
          // Commit markDispatched and session transitions BEFORE yielding chunks so consumers that
          // `break` on `finish` never skip state updates!
          if (polled.status === 'READY') {
            await this.rpaClient.markDispatched(turnId, isFinalStop)
            sess.webBrainConsulted = true
            sess.consecutiveErrors = 0
            sess.execSteps = 0
            if (isFinalStop) {
              sess.hasWebBrainDirective = false
              sess.phase = 'IDLE'
              sess.lastNote = '网页端大模型已完成回复'
            } else {
              // Ensure turns committed via artifact rescan still activate Phase 3 mechanical execution.
              sess.hasWebBrainDirective = true
              if (!sess.activeWebDirective && polled.raw_response) {
                sess.activeWebDirective = String(polled.raw_response).slice(0, 16000)
              }
              sess.phase = cfg.enableMechanicalExec ? 'EXEC_FOLLOWING_PLAN' : 'IDLE'
              sess.lastNote = '已向 DSH 派发网页端大模型操作指令'
            }
          } else {
            sess.phase = 'IDLE'
            if (!sess.webBrainConsulted) {
              // Allow retrying the exact same prompt cleanly with fresh recon budgets after cancellation/failure.
              sess.lastUserMsgKey = ''
            }
          }
          sess.updatedAt = nowIso()
          for (const chunk of chunks) {
            yield chunk
          }
          return
        }
      }
    } catch (err) {
      sess.phase = 'IDLE'
      if (!sess.webBrainConsulted) sess.lastUserMsgKey = ''
      sess.updatedAt = nowIso()
      const msg = err instanceof Error ? err.message : String(err)
      yield {
        type: 'finish',
        reason: options.signal?.aborted
          ? { kind: 'aborted', failure: { message: msg, code: 'ABORTED' } }
          : { kind: 'error', failure: { message: msg, code: 'RPA_POLL_ERROR' } },
      }
    } finally {
      options.signal?.removeEventListener('abort', onAbort)
      if (turnId) this.turnIdToHostSession.delete(turnId)
    }
  }

  /**
   * Intercepts `POST /api/v1/turns/<turnId>/reply` for `rpa-smart` turns:
   * - Scope 2 (Protocol Translation & Fault Tolerance):
   *   If the Web Large Model replied in natural language with actionable code/instructions, OR emitted
   *   malformed JSON that C++ deterministic repair cannot fix, the small model faithfully translates
   *   the Web Large Model's exact intent/code into a valid ```json envelope, which is STILL strictly
   *   validated by C++ (tag, tool allowlist, JSON Schema, call_id idempotency)!
   */
  async submitReplyWithOptionalTranslation(turnId: string, rawText: string): Promise<SmartSubmitReplyResult> {
    const apiPath = `/api/v1/turns/${encodeURIComponent(turnId)}/reply`
    const hostSessionId = this.turnIdToHostSession.get(turnId)
    const sess = hostSessionId ? this.sessions.get(hostSessionId) : undefined

    // Non-smart turns (`rpa-text` / `rpa-files` / `rpa-zip`): 100% pass-through with zero overhead!
    if (!sess) {
      return this.rpaClient.rawRequest('POST', apiPath, JSON.stringify({ raw_text: rawText }))
    }

    const cfg = this.configStore.get()
    const backend = await this.smallModel.resolveBackend(cfg)
    const turnTools = sess.activeTurnTools

    // Fetch turn metadata (tag, turn_number) from C++
    let expectedTag = ''
    let turnNumber = 1
    try {
      const turnResp = await this.rpaClient.rawRequest('GET', `/api/v1/turns/${encodeURIComponent(turnId)}`)
      if (turnResp.status === 200) {
        const parsed = JSON.parse(turnResp.body) as {
          turn?: { session_id?: string; turn_number?: number; request_nonce?: string }
        }
        if (parsed.turn?.session_id && parsed.turn?.request_nonce) {
          turnNumber = parsed.turn.turn_number ?? 1
          expectedTag = `${parsed.turn.session_id}/${turnNumber}/${parsed.turn.request_nonce}`
        }
      }
    } catch {
      // proceed gracefully
    }

    const recordAcceptedDirective = (respBody: string, originalWebText: string) => {
      try {
        const data = JSON.parse(respBody) as {
          ok?: boolean
          turn?: { parsed_response?: { type?: string; calls?: unknown[] } }
        }
        if (data.ok && data.turn?.parsed_response?.type === 'tool_calls') {
          sess.webBrainConsulted = true
          sess.hasWebBrainDirective = true
          sess.activeWebDirective = originalWebText.slice(0, 16000)
          sess.execSteps = 0
          sess.execToolsRunSinceDirective = 0
          sess.consecutiveErrors = 0
          sess.escalationReason = ''
          sess.updatedAt = nowIso()
        } else if (data.ok) {
          sess.webBrainConsulted = true
          sess.hasWebBrainDirective = false
          sess.activeWebDirective = ''
          sess.updatedAt = nowIso()
        }
      } catch {
        // ignore
      }
    }

    const canTranslate = backend.ready && cfg.enableProtocolTranslation && expectedTag.length > 0 && turnTools.length > 0

    // Path A: Natural-language Web Brain reply that contains concrete code / editing / command instructions
    if (canTranslate && !hasExplicitProtocolEnvelope(rawText) && looksActionableNaturalReply(rawText)) {
      sess.phase = 'TRANSLATING_REPLY'
      sess.forceEscalateToWeb = false
      sess.lastNote = '小模型正在将网页大模型方案无损转译为可执行指令…'
      sess.updatedAt = nowIso()
      const translated = await this.translateWebReplyToEnvelope(cfg, sess, rawText, expectedTag, turnNumber, turnTools)
      if (sess.forceEscalateToWeb || sess.activeTurnId !== turnId || sess.phase !== 'TRANSLATING_REPLY') {
        if (sess.phase === 'TRANSLATING_REPLY') {
          sess.phase = 'WAITING_WEB_BRAIN'
          sess.updatedAt = nowIso()
        }
        return {
          status: 409,
          contentType: 'application/json; charset=utf-8',
          body: JSON.stringify({
            ok: false,
            error_code: 'TRANSLATION_ABORTED',
            error_message: 'Small-model translation was interrupted; please submit directly.',
          }),
          smartTranslated: false,
        }
      }
      if (translated) {
        // Only commit translated JSON if it actually contains actionable `calls`;
        // if it is purely a final answer (`done`), preserve the Web Large Model's original prose verbatim!
        let hasCalls = false
        try {
          const inner = extractFirstJsonBlock(translated)
          if (inner) {
            const parsedTr = JSON.parse(inner) as { calls?: unknown[] }
            hasCalls = Array.isArray(parsedTr.calls) && parsedTr.calls.length > 0
          }
        } catch {
          hasCalls = false
        }
        if (hasCalls) {
          const cppResp = await this.rpaClient.rawRequest('POST', apiPath, JSON.stringify({ raw_text: translated }))
          if (cppResp.status >= 200 && cppResp.status < 300) {
            recordAcceptedDirective(cppResp.body, rawText)
            return this.attachSmartTranslatedFlag(cppResp, true)
          }
          let cppErrCode = ''
          let cppErrMsg = ''
          let cppTurnStatus = ''
          try {
            const parsedCpp = JSON.parse(cppResp.body) as {
              error_code?: string
              error_message?: string
              turn?: { status?: string }
            }
            cppErrCode = parsedCpp.error_code || ''
            cppErrMsg = parsedCpp.error_message || ''
            cppTurnStatus = parsedCpp.turn?.status || ''
          } catch {
            // ignore
          }
          // NEVER overwrite WAITING_ARTIFACTS with plain natural-language `final`!
          if (cppErrCode === 'MISSING_ARTIFACTS' || cppTurnStatus === 'WAITING_ARTIFACTS') {
            sess.phase = 'WAITING_WEB_BRAIN'
            sess.updatedAt = nowIso()
            return this.attachSmartTranslatedFlag(cppResp, true)
          }
          // If small model had a repairable schema/tool error, run one diagnostic repair retry
          // instead of silently committing actionable rawText as a finished `final` stop!
          const canRetry =
            cppErrCode === 'INVALID_JSON' ||
            cppErrCode === 'INVALID_TOOL_ARGUMENTS' ||
            cppErrCode === 'UNKNOWN_TOOL' ||
            cppErrCode === 'MISSING_REQUIRED_PARAM' ||
            cppErrCode === 'EMPTY_TOOL_CALLS'
          if (canRetry) {
            const retried = await this.translateWebReplyToEnvelope(
              cfg,
              sess,
              rawText,
              expectedTag,
              turnNumber,
              turnTools,
              `Previous translated JSON failed C++ validation (${cppErrCode}: ${cppErrMsg}). Fix parameter names/types strictly against the tool catalog.`,
            )
            if (retried && !sess.forceEscalateToWeb && sess.activeTurnId === turnId && sess.phase === 'TRANSLATING_REPLY') {
              const retryResp = await this.rpaClient.rawRequest('POST', apiPath, JSON.stringify({ raw_text: retried }))
              if (retryResp.status >= 200 && retryResp.status < 300) {
                recordAcceptedDirective(retryResp.body, rawText)
                return this.attachSmartTranslatedFlag(retryResp, true)
              }
              sess.phase = 'WAITING_WEB_BRAIN'
              sess.updatedAt = nowIso()
              return this.attachSmartTranslatedFlag(retryResp, false)
            }
          }
          sess.phase = 'WAITING_WEB_BRAIN'
          sess.updatedAt = nowIso()
          return this.attachSmartTranslatedFlag(cppResp, false)
        }
      }
      // Lossless fallback ONLY when translated response had no actionable calls (pure prose/final answer) or model unavailable
      sess.phase = 'WAITING_WEB_BRAIN'
      sess.updatedAt = nowIso()
      const origResp = await this.rpaClient.rawRequest('POST', apiPath, JSON.stringify({ raw_text: rawText }))
      recordAcceptedDirective(origResp.body, rawText)
      return origResp
    }

    // Path B: Fast path straight to C++ first (handles clean ```json & deterministic Level-1 repairs in 0ms!)
    const firstResp = await this.rpaClient.rawRequest('POST', apiPath, JSON.stringify({ raw_text: rawText }))
    if (firstResp.status >= 200 && firstResp.status < 300) {
      recordAcceptedDirective(firstResp.body, rawText)
      return firstResp
    }

    // Path C: C++ strict validation failed on malformed JSON/arguments -> try small-model Level-2 faithful repair!
    if (canTranslate) {
      let errCode = ''
      let errMsg = ''
      try {
        const parsedErr = JSON.parse(firstResp.body) as { error_code?: string; error_message?: string }
        errCode = parsedErr.error_code || ''
        errMsg = parsedErr.error_message || ''
      } catch {
        // ignore
      }
      // Never auto-override stale session/turn/nonce mismatches or genuine mid-stream truncation
      const repairableByTranslator =
        errCode === 'INVALID_JSON' ||
        errCode === 'INVALID_TOOL_ARGUMENTS' ||
        errCode === 'UNKNOWN_TOOL' ||
        errCode === 'EMPTY_TOOL_CALLS' ||
        errCode === 'INCOMPLETE_TOOL_CALL'

      if (repairableByTranslator) {
        sess.phase = 'TRANSLATING_REPLY'
        sess.forceEscalateToWeb = false
        sess.lastNote = `小模型正在修复网页端格式异常（${errCode}）…`
        sess.updatedAt = nowIso()
        const translated = await this.translateWebReplyToEnvelope(
          cfg,
          sess,
          rawText,
          expectedTag,
          turnNumber,
          turnTools,
          `Previous C++ validation failed (${errCode}: ${errMsg}). Fix syntax/tool-mapping faithfully without inventing values.`,
        )
        if (translated && !sess.forceEscalateToWeb && sess.activeTurnId === turnId && sess.phase === 'TRANSLATING_REPLY') {
          const retryResp = await this.rpaClient.rawRequest('POST', apiPath, JSON.stringify({ raw_text: translated }))
          if (retryResp.status >= 200 && retryResp.status < 300) {
            recordAcceptedDirective(retryResp.body, rawText)
            return this.attachSmartTranslatedFlag(retryResp, true)
          }
        }
        if (sess.phase === 'TRANSLATING_REPLY') {
          sess.phase = 'WAITING_WEB_BRAIN'
          sess.updatedAt = nowIso()
        }
      }
    }

    return firstResp
  }

  private attachSmartTranslatedFlag(
    resp: { status: number; contentType: string; body: string },
    translated: boolean,
  ): SmartSubmitReplyResult {
    try {
      const obj = JSON.parse(resp.body) as Record<string, unknown>
      obj.smart_translated = translated
      return {
        status: resp.status,
        contentType: resp.contentType,
        body: JSON.stringify(obj),
        smartTranslated: translated,
      }
    } catch {
      return { ...resp, smartTranslated: translated }
    }
  }

  private async runReadOnlyReconStep(
    cfg: SmartRouteConfig,
    sess: SmartSessionInternal,
    messages: SmallModelMessage[],
    readOnlyTools: ToolSchema[],
    hostSignal?: AbortSignal,
  ): Promise<
    | { kind: 'tool-calls'; calls: SmallModelToolCall[]; inputTokens: number; outputTokens: number }
    | { kind: 'escalate'; reason: string }
    | { kind: 'aborted' }
  > {
    sess.phase = 'RECON_RUNNING'
    sess.lastNote = `小模型正在只读侦察工作区（第 ${sess.reconSteps + 1}/${cfg.maxReconSteps} 步）…`
    sess.updatedAt = nowIso()

    const localCtrl = new AbortController()
    sess.activeSmallCtrl = localCtrl
    const onHostAbort = () => localCtrl.abort(hostSignal?.reason)
    if (hostSignal) {
      if (hostSignal.aborted) return { kind: 'aborted' }
      hostSignal.addEventListener('abort', onHostAbort, { once: true })
    }

    const readOnlyNames = new Set(readOnlyTools.map((t) => t.name))
    const systemPrompt = [
      'You are a READ-ONLY workspace scout assisting a senior engineer.',
      'STRICT RULES:',
      '1. NEVER answer the user task yourself, NEVER write solutions, and NEVER modify anything.',
      '2. ONLY invoke the provided read-only inspection tools to locate relevant existing files, project layout, or error contexts.',
      '3. If the task is greenfield in an empty workspace, a pure knowledge question needing no file reads, or you have already gathered enough file context for the senior engineer, do NOT call any tool — reply ONLY with "READY_FOR_BRAIN".',
    ].join('\n')

    try {
      const resp = await this.smallModel.call(cfg, {
        system: systemPrompt,
        messages,
        tools: readOnlyTools,
        maxTokens: 1024,
        temperature: 0,
        signal: localCtrl.signal,
      })

      if (hostSignal?.aborted) return { kind: 'aborted' }
      if (sess.forceEscalateToWeb) return { kind: 'escalate', reason: sess.escalationReason || '用户手动转交网页端大模型' }
      if (!resp.ok) {
        return { kind: 'escalate', reason: `小模型侦察不可用（${resp.errorCode || 'ERROR'}），已转交网页端大模型` }
      }

      const normalized = normalizeValidatedToolCalls(resp.toolCalls, readOnlyNames)
      if (!normalized.ok) {
        return { kind: 'escalate', reason: `小模型只读侦察参数 JSON 畸形（${normalized.badTool}），已转交网页端大模型` }
      }
      if (normalized.calls.length > 0) {
        return {
          kind: 'tool-calls',
          calls: normalized.calls,
          inputTokens: resp.inputTokens,
          outputTokens: resp.outputTokens,
        }
      }
      return {
        kind: 'escalate',
        reason:
          sess.reconSteps > 0
            ? `已完成 ${sess.reconSteps} 步只读侦察，请交网页端大模型决策`
            : '侦察就绪，请交网页端大模型决策',
      }
    } finally {
      sess.activeSmallCtrl = null
      if (hostSignal) hostSignal.removeEventListener('abort', onHostAbort)
    }
  }

  private async runMechanicalExecStep(
    cfg: SmartRouteConfig,
    sess: SmartSessionInternal,
    messages: SmallModelMessage[],
    allTools: ToolSchema[],
    hostSignal?: AbortSignal,
  ): Promise<
    | { kind: 'tool-calls'; calls: SmallModelToolCall[]; inputTokens: number; outputTokens: number }
    | { kind: 'plan-verified'; summary: string; inputTokens: number; outputTokens: number }
    | { kind: 'escalate'; reason: string }
    | { kind: 'aborted' }
  > {
    sess.phase = 'EXEC_FOLLOWING_PLAN'
    sess.lastNote = `小模型正在按网页大模型方案推进执行（第 ${sess.execSteps + 1}/${cfg.maxExecSteps} 步）…`
    sess.updatedAt = nowIso()

    const localCtrl = new AbortController()
    sess.activeSmallCtrl = localCtrl
    const onHostAbort = () => localCtrl.abort(hostSignal?.reason)
    if (hostSignal) {
      if (hostSignal.aborted) return { kind: 'aborted' }
      hostSignal.addEventListener('abort', onHostAbort, { once: true })
    }

    const allowedNames = new Set(allTools.map((t) => t.name))
    const systemPrompt = [
      'You are a faithful mechanical execution relay carrying out the senior engineer\'s approved plan below.',
      'STRICT RULES:',
      '- NEVER make independent architectural decisions, NEVER invent requirements, and NEVER deviate from the senior engineer\'s plan.',
      '- Inspect the latest local tool execution results and pick STRICTLY one of three actions:',
      '  (A) If concrete steps explicitly specified in the approved plan remain (e.g. writing remaining planned files, compiling, running verification/tests, or fixing a trivial 1-line typo/path/flag), invoke the required tool(s) directly.',
      '  (B) If a non-trivial compile/runtime/logic error occurs, or anything needs reasoning/design judgment not covered by the plan, do NOT call tools and do NOT answer the user — reply ONLY with: ESCALATE_TO_BRAIN: <brief reason>',
      '  (C) ONLY if ALL concrete steps in the approved plan have been executed AND verified passing with zero errors, reply with: PLAN_VERIFIED: <concise factual summary of files written and verified command results>',
      '',
      '=== Senior Engineer Approved Plan ===',
      sess.activeWebDirective,
      '=== End Plan ===',
    ].join('\n')

    try {
      const resp = await this.smallModel.call(cfg, {
        system: systemPrompt,
        messages,
        tools: allTools,
        maxTokens: 4096,
        temperature: 0,
        signal: localCtrl.signal,
      })

      if (hostSignal?.aborted) return { kind: 'aborted' }
      if (sess.forceEscalateToWeb) return { kind: 'escalate', reason: sess.escalationReason || '用户手动转交网页端大模型' }
      if (!resp.ok) {
        return { kind: 'escalate', reason: `小模型执行异常（${resp.errorCode || 'ERROR'}），已转交网页端大模型` }
      }

      const normalized = normalizeValidatedToolCalls(resp.toolCalls, allowedNames)
      if (!normalized.ok) {
        return { kind: 'escalate', reason: `小模型执行参数 JSON 畸形（${normalized.badTool}），已转交网页端大模型` }
      }
      if (normalized.calls.length > 0) {
        return {
          kind: 'tool-calls',
          calls: normalized.calls,
          inputTokens: resp.inputTokens,
          outputTokens: resp.outputTokens,
        }
      }

      const trimmed = resp.text.trim()
      if (trimmed.startsWith('PLAN_VERIFIED:')) {
        const summary = trimmed.slice('PLAN_VERIFIED:'.length).trim()
        if (summary.length > 0) {
          return {
            kind: 'plan-verified',
            summary,
            inputTokens: resp.inputTokens,
            outputTokens: resp.outputTokens,
          }
        }
      }
      if (trimmed.startsWith('ESCALATE_TO_BRAIN:')) {
        return { kind: 'escalate', reason: trimmed.slice('ESCALATE_TO_BRAIN:'.length).trim() || '需网页端大模型诊断' }
      }
      return { kind: 'escalate', reason: '小模型已暂停并转交网页端大模型决策' }
    } finally {
      sess.activeSmallCtrl = null
      if (hostSignal) hostSignal.removeEventListener('abort', onHostAbort)
    }
  }

  private async translateWebReplyToEnvelope(
    cfg: SmartRouteConfig,
    sess: SmartSessionInternal,
    rawWebReply: string,
    expectedTag: string,
    turnNumber: number,
    tools: ToolSchema[],
    extraDiagnostic = '',
  ): Promise<string | null> {
    const toolCatalog = buildToolCatalogText(tools)
    const systemPrompt = [
      'You are a strict, zero-invention JSON protocol translator.',
      'Convert the senior engineer\'s reply below into EXACTLY ONE valid ```json code block using the exact tag.',
      'RULES:',
      `1. Exact required tag: "${expectedTag}"`,
      '2. If the reply specifies concrete files to write/edit, files to read, or local commands to execute, output:',
      `   {"tag":"${expectedTag}","calls":[{"id":"c${turnNumber}_1","name":"<listed_tool>","args":{...}}]}`,
      '   - Preserve ALL code/file content and command strings verbatim; NEVER omit, truncate, or invent values.',
      '   - Use ONLY listed tool names and their declared parameters.',
      '3. If the reply is purely a final answer, explanation, or question with NO local actions to run, output:',
      `   {"tag":"${expectedTag}","done":"<original reply preserved faithfully>"}`,
      '4. Output ONLY the single ```json code block and NOTHING else.',
      '',
      'Available tools:',
      toolCatalog,
      extraDiagnostic ? `\nDiagnostic context:\n${extraDiagnostic}` : '',
    ].join('\n')

    const localCtrl = new AbortController()
    sess.activeSmallCtrl = localCtrl
    try {
      const resp = await this.smallModel.call(cfg, {
        system: systemPrompt,
        messages: [{ role: 'user', content: rawWebReply }],
        // Keep maxTokens <= 8192 for broad compatibility (including deepseek-chat hard 8192 ceiling).
        maxTokens: Math.max(2048, Math.min(8192, Math.ceil(rawWebReply.length * 0.65) + 512)),
        temperature: 0,
        timeoutMs: 45000,
        signal: localCtrl.signal,
      })

      if (!resp.ok || !resp.text.trim()) return null
      const jsonInner = extractFirstJsonBlock(resp.text)
      if (!jsonInner) return null
      return '```json\n' + jsonInner + '\n```'
    } finally {
      if (sess.activeSmallCtrl === localCtrl) {
        sess.activeSmallCtrl = null
      }
    }
  }

  private async compressVerboseToolLogsInPayload(
    cfg: SmartRouteConfig,
    payload: Record<string, unknown>,
    signal?: AbortSignal,
  ): Promise<void> {
    const msgs = payload.messages
    if (!Array.isArray(msgs)) return
    const threshold = Math.max(2000, cfg.logCompressThreshold)

    // Compress at most the 2 most recent oversized tool outputs to stay fast
    let compressedCount = 0
    for (let i = msgs.length - 1; i >= 0 && compressedCount < 2; i--) {
      const m = msgs[i] as Record<string, unknown>
      if (!m || m.role !== 'tool' || typeof m.content !== 'string') continue
      if (m.content.length <= threshold) continue
      compressedCount++
      try {
        const resp = await this.smallModel.call(cfg, {
          system:
            'Condense the verbose command/tool log below into a dense factual summary (max 1200 chars). ' +
            'Preserve exact exit codes, file paths, line numbers, and ALL error/warning messages verbatim. ' +
            'Do not add commentary or advice.',
          messages: [{ role: 'user', content: m.content.slice(0, 40000) }],
          maxTokens: 700,
          temperature: 0,
          signal,
          timeoutMs: 20000,
        })
        if (resp.ok && resp.text.trim().length > 0) {
          m.content = `[摘要 · 原输出 ${m.content.length} 字符]\n${resp.text.trim()}`
        }
      } catch {
        // Fall back silently to C++ SummarizeLargeToolOutput
      }
    }
  }
}
